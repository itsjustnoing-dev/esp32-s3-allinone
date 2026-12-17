// Browser: a simple web browser. It downloads a page (http / https), turns the HTML into text with links
// and pictures, and shows it. Search goes through FrogFind (made for old computers: simple pages).
// Made simple:
//   home = our logo + one search box (like a search engine), round shortcut buttons, your last searches
//   on a page: up / down = go to the next link (it scrolls by itself)   left / right = page up / down
//              click = open the link   C = back   MENU = menu
// Pictures (JPG / PNG / GIF) load after the text and are kept on the SD card as .thb files, pages for a day:
// see webimg.c. A page or picture you saw before comes back at once.
// Search results have tabs like a search engine (push up at the top of the results to reach them):
//   All = FrogFind   Images = a grid of pictures (Bing, SafeSearch strict): click = big, MODE = save it in
//   /sd/pictures/web for the Media Player   News = Bing news as a simple page.
#include "station.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "sfx.h"
#include "webimg.h"
#include "logo.h"
#include "nvs.h"
#include "freertos/semphr.h"

static const char *TAG = "browser";

#define MAX_DOWNLOAD (384 * 1024)
#define MAX_TEXT (160 * 1024)
#define MAX_LINKS 600
#define MAX_LINES 4000
#define TEXT_X 6
#define TEXT_W (SCREEN_W - 14)
#define TOP_Y 44
#define LINE_H 16
#define VIS_LINES 11
#define HISTORY 12
#define IMG_MAX_W (TEXT_W - 4)
#define IMG_MAX_H 150

typedef struct { int start, end; char *href; } link_t;
typedef struct { int start, len; int16_t img, part; } line_t;   // img >= 0: this row shows (a part of) a picture

static char *text;              // the page as plain text
static int text_len;
static int16_t *link_of;        // for every character: which link (-1 = none)
static uint8_t *head_of;        // for every character: ST_ bits (bold, web address...)
#define ST_BOLD 1               // headings, <b>: bold
#define ST_URL  2               // a web address under a search result: green
#define IMG_MARK 1              // in text: IMG_MARK, 'A' + picture number, '\n'
#define MAX_IMGS 72             // (a page uses up to 32, the picture search up to 72)
#define PAGE_IMGS 32
typedef struct { char *url; char alt[40]; volatile int state; webimg_t im; int16_t mw, mh; } pimg_t;   // mw x mh: the biggest size it gets   // state 0 wait, 1 loading, 2 ok, 3 failed
static EXT_RAM_BSS_ATTR pimg_t imgs[MAX_IMGS];
static int img_count;
static volatile int img_gen;           // a new page: pictures still loading for the old one are thrown away
static volatile bool img_new;          // a picture arrived: lay the page out again
static volatile bool page_loading;     // the picture task waits while a page loads
static SemaphoreHandle_t img_mx;
static EXT_RAM_BSS_ATTR link_t links[MAX_LINKS];
static EXT_RAM_BSS_ATTR int16_t link_line[MAX_LINKS];   // the line where each link starts
static int link_count;
static bool at_home;
static EXT_RAM_BSS_ATTR line_t lines[MAX_LINES];
static int line_count;
static char title[96];
static char page_url[512];
static EXT_RAM_BSS_ATTR char history[HISTORY][512];
static int hist_n;
static char status[96];

// search tabs (like a search engine): All = FrogFind, Images + News = Bing (SafeSearch "strict")
enum { TAB_ALL, TAB_IMAGES, TAB_NEWS, TAB_N };
static const char *TAB_NAME[TAB_N] = {"All", "Images", "News"};
static bool tab_focus;                 // the tabs are chosen (up at the top of the results)
static int tab_sel;
static enum { V_PAGE, V_GRID, V_PHOTO } view;   // a page / the picture grid / one picture big
typedef struct { char *thumb, *page; char title[80]; char site[40]; int16_t w, h; } gres_t;   // a picture result
static EXT_RAM_BSS_ATTR gres_t gres[MAX_IMGS];
static int gres_n;

// ------------------------------------------------------------------ downloading

typedef struct { char *buf; int len; char ctype[48]; char location[512]; } dl_t;

static esp_err_t on_http(esp_http_client_event_t *e)
{
    dl_t *d = e->user_data;
    if (e->event_id == HTTP_EVENT_ON_HEADER && !strcasecmp(e->header_key, "Content-Type"))
        strlcpy(d->ctype, e->header_value, sizeof(d->ctype));
    if (e->event_id == HTTP_EVENT_ON_HEADER && !strcasecmp(e->header_key, "Location"))
        strlcpy(d->location, e->header_value, sizeof(d->location));
    if (e->event_id == HTTP_EVENT_ON_DATA && d->len + e->data_len < MAX_DOWNLOAD)
    {
        memcpy(d->buf + d->len, e->data, e->data_len);
        d->len += e->data_len;
    }
    return ESP_OK;
}

static bool resolve(const char *base, const char *href, char *out, int out_len);

// downloads url into *out (0-terminated). final_url = the address after redirects. returns HTTP status or -1
// (redirects are followed here, not by esp_http_client: it got "//host/path" addresses wrong)
static int download_one(const char *url, dl_t *d, const char *accept);
static int download_as(const char *url, const char *accept, char **out, int *len, char *final_url, int final_len, char *ctype, int ctype_len)
{
    dl_t d = {.buf = heap_caps_malloc(MAX_DOWNLOAD + 1, MALLOC_CAP_SPIRAM)};
    if (!d.buf) return -1;
    char cur[512], next[512];
    strlcpy(cur, url, sizeof(cur));
    int st = -1;
    for (int hop = 0; hop < 7; hop++)
    {
        d.len = 0;
        d.ctype[0] = d.location[0] = 0;
        st = download_one(cur, &d, accept);
        if ((st == 301 || st == 302 || st == 303 || st == 307 || st == 308) && d.location[0] &&
            resolve(cur, d.location, next, sizeof(next)))
        {
            ESP_LOGI(TAG, "redirect -> %s", next);
            strlcpy(cur, next, sizeof(cur));
            continue;
        }
        break;
    }
    if (final_url) strlcpy(final_url, cur, final_len);
    d.buf[d.len] = 0;
    *out = d.buf;
    *len = d.len;
    if (ctype) strlcpy(ctype, d.ctype, ctype_len);
    ESP_LOGI(TAG, "%s -> %d, %d bytes, %s", cur, st, d.len, d.ctype);
    return st;
}

static int download(const char *url, char **out, int *len, char *final_url, int final_len, char *ctype, int ctype_len)
{
    return download_as(url, "text/html,text/plain;q=0.9,*/*;q=0.5", out, len, final_url, final_len, ctype, ctype_len);
}

// pictures: only the kinds we can show (no WEBP / AVIF, so the website sends JPG / PNG)
static int download_image(const char *url, char **buf, int *len)
{
    return download_as(url, "image/jpeg,image/png,image/gif;q=0.9", buf, len, NULL, 0, NULL, 0);
}

static int download_one(const char *url, dl_t *dp, const char *accept)
{
    dl_t d = *dp;   // (copied back at the end)
    esp_http_client_config_t hc = {
        .url = url,
        .event_handler = on_http,
        .user_data = &d,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 15000,
        .buffer_size = 4096,
        .buffer_size_tx = 1024,
        .disable_auto_redirect = true,
        .user_agent = "Mozilla/5.0 (Linux; Android 10; ESP32) Mobile TextBrowser/1.0",   // "phone" = lighter pages
    };
    hc.user_data = dp;
    esp_http_client_handle_t h = esp_http_client_init(&hc);
    if (!h) return -1;
    esp_http_client_set_header(h, "Accept", accept);
    esp_err_t err = esp_http_client_perform(h);
    int st = err == ESP_OK ? esp_http_client_get_status_code(h) : -1;
    esp_http_client_cleanup(h);
    (void)d;
    return st;
}

// ------------------------------------------------------------------ addresses

static void url_encode(const char *in, char *out, int out_len)
{
    int o = 0;
    for (; *in && o < out_len - 4; in++)
    {
        unsigned char c = *in;
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out[o++] = c;
        else if (c == ' ') out[o++] = '+';
        else o += sprintf(out + o, "%%%02X", c);
    }
    out[o] = 0;
}

static int hexval(int c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }

static void url_decode(char *s)
{
    char *o = s;
    for (; *s; s++)
    {
        if (*s == '%' && hexval(s[1]) >= 0 && hexval(s[2]) >= 0) { *o++ = hexval(s[1]) * 16 + hexval(s[2]); s += 2; }
        else if (*s == '+') *o++ = ' ';
        else *o++ = *s;
    }
    *o = 0;
}

// a link on a page -> a full address
static bool resolve(const char *base, const char *href, char *out, int out_len)
{
    while (*href == ' ') href++;
    if (!strncmp(href, "about:", 6)) { snprintf(out, out_len, "%s", href); return true; }   // our own pages
    if (!*href || *href == '#' || !strncasecmp(href, "javascript:", 11) || !strncasecmp(href, "mailto:", 7) ||
        !strncasecmp(href, "tel:", 4) || !strncasecmp(href, "data:", 5))
        return false;
    if (!strncasecmp(href, "http://", 7) || !strncasecmp(href, "https://", 8))
        snprintf(out, out_len, "%s", href);
    else
    {
        const char *p = strstr(base, "://");
        if (!p) return false;
        int scheme_len = p - base;            // "https"
        const char *host = p + 3;
        const char *path = strchr(host, '/');
        int host_len = path ? path - host : (int)strlen(host);
        if (href[0] == '/' && href[1] == '/')
            snprintf(out, out_len, "%.*s:%s", scheme_len, base, href);
        else if (href[0] == '/')
            snprintf(out, out_len, "%.*s%s", (int)(host - base) + host_len, base, href);
        else
        {
            // relative to the folder of the page
            const char *q = strpbrk(path ? path : "", "?#");
            int plen = path ? (q ? q - path : (int)strlen(path)) : 0;
            while (plen > 0 && path[plen - 1] != '/') plen--;
            snprintf(out, out_len, "%.*s%.*s%s%s", (int)(host - base) + host_len, base, plen, path ? path : "",
                     plen ? "" : "/", href);
        }
    }
    // DuckDuckGo result links: //duckduckgo.com/l/?uddg=<the real address>
    char *u = strstr(out, "duckduckgo.com/l/?");
    if (u && (u = strstr(u, "uddg=")))
    {
        char real[512];
        snprintf(real, sizeof(real), "%s", u + 5);
        char *amp = strchr(real, '&');
        if (amp) *amp = 0;
        url_decode(real);
        snprintf(out, out_len, "%s", real);
    }
    // spaces are not allowed in addresses: " " -> "%20"
    if (strchr(out, ' '))
    {
        char tmp[512];
        int o = 0;
        for (const char *s = out; *s && o < (int)sizeof(tmp) - 4; s++)
        {
            if (*s == ' ') { memcpy(tmp + o, "%20", 3); o += 3; }
            else tmp[o++] = *s;
        }
        tmp[o] = 0;
        snprintf(out, out_len, "%s", tmp);
    }
    return true;
}

// ------------------------------------------------------------------ HTML -> text

static int cur_link = -1, in_head = 0, in_bold = 0, in_url = 0, last_nl = 2;
static uint8_t font_url[8];   // the <font> tags that are open: 1 = a small (address) one
static int font_depth;

static void put_char(char c)
{
    if (text_len >= MAX_TEXT - 2) return;
    if (c == '\n')
    {
        if (last_nl >= 2) return;   // no more than one empty line
        last_nl++;
    }
    else if (c == ' ')
    {
        if (last_nl || (text_len && text[text_len - 1] == ' ')) return;
    }
    else last_nl = 0;
    link_of[text_len] = cur_link;
    head_of[text_len] = (in_head > 0 || in_bold > 0 ? ST_BOLD : 0) | (in_url > 0 ? ST_URL : 0);
    text[text_len++] = c;
}

static void put_str(const char *s) { while (*s) put_char(*s++); }

// a picture: its own line in the text (the layout makes room for it)
static void put_image(const char *src, const char *alt)
{
    if (img_count >= PAGE_IMGS || text_len >= MAX_TEXT - 8) return;
    char full[512];
    if (!resolve(page_url, src, full, sizeof(full))) return;
    pimg_t *m = &imgs[img_count];
    m->url = strdup(full);
    if (!m->url) return;
    strlcpy(m->alt, alt ? alt : "", sizeof(m->alt));
    m->state = 0;
    m->im.px = NULL;
    m->mw = IMG_MAX_W;
    m->mh = IMG_MAX_H;
    int save = cur_link;
    cur_link = -1;
    last_nl = 0;
    put_char('\n');
    link_of[text_len] = -1; head_of[text_len] = 0; text[text_len++] = IMG_MARK;
    link_of[text_len] = -1; head_of[text_len] = 0; text[text_len++] = 'A' + img_count;
    last_nl = 0;
    put_char('\n');
    cur_link = save;
    img_count++;
}

static void put_utf8(unsigned cp)
{
    // common symbols the font doesn't have -> simple ones
    switch (cp)
    {
    case 160: put_char(' '); return;
    case 173: return;   // a soft hyphen: invisible
    case 8211: case 8212: case 8722: put_char('-'); return;
    case 8216: case 8217: case 8242: put_char('\''); return;
    case 8220: case 8221: case 8243: put_char('"'); return;
    case 8226: case 183: put_char('*'); return;
    case 8230: put_str("..."); return;
    case 8364: put_str("EUR"); return;
    }
    if (cp < 0x80) put_char(cp);
    else if (cp < 0x800) { put_char(0xC0 | (cp >> 6)); put_char(0x80 | (cp & 63)); }
    else if (cp < 0x10000) { put_char(0xE0 | (cp >> 12)); put_char(0x80 | ((cp >> 6) & 63)); put_char(0x80 | (cp & 63)); }
    else if (cp < 0x110000) { put_char(0xF0 | (cp >> 18)); put_char(0x80 | ((cp >> 12) & 63)); put_char(0x80 | ((cp >> 6) & 63)); put_char(0x80 | (cp & 63)); }   // emoji
}

// &amp; &#233; &#x2019; ... -> characters. returns how many bytes were used
static int entity(const char *s)
{
    static const struct { const char *n; unsigned cp; } E[] = {
        {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}, {"nbsp", 160}, {"mdash", 8212},
        {"ndash", 8211}, {"rsquo", 8217}, {"lsquo", 8216}, {"rdquo", 8221}, {"ldquo", 8220}, {"hellip", 8230},
        {"copy", 169}, {"reg", 174}, {"deg", 176}, {"eacute", 233}, {"egrave", 232}, {"euml", 235}, {"auml", 228},
        {"ouml", 246}, {"uuml", 252}, {"iuml", 239}, {"ccedil", 231}, {"middot", 183}, {"bull", 8226}, {"times", 215},
        {"euro", 8364}, {"laquo", 171}, {"raquo", 187}, {"shy", 173},
    };
    const char *semi = strchr(s, ';');
    if (!semi || semi - s > 10) { put_char('&'); return 1; }
    if (s[1] == '#')
    {
        unsigned cp = s[2] == 'x' || s[2] == 'X' ? strtoul(s + 3, NULL, 16) : strtoul(s + 2, NULL, 10);
        put_utf8(cp);
        return semi - s + 1;
    }
    for (size_t i = 0; i < sizeof(E) / sizeof(E[0]); i++)
        if ((int)strlen(E[i].n) == semi - s - 1 && !strncmp(s + 1, E[i].n, semi - s - 1)) { put_utf8(E[i].cp); return semi - s + 1; }
    put_char('&');
    return 1;
}

// the value of attribute "name" inside a tag (between < and >)
static bool attr(const char *tag, const char *tag_end, const char *name, char *out, int out_len)
{
    int nl = strlen(name);
    for (const char *p = tag; p < tag_end - nl; p++)
    {
        if (strncasecmp(p, name, nl) || isalnum((unsigned char)p[-1])) continue;
        const char *q = p + nl;
        while (*q == ' ') q++;
        if (*q != '=') continue;
        q++;
        while (*q == ' ') q++;
        char quote = (*q == '"' || *q == '\'') ? *q++ : 0;
        int o = 0;
        while (q < tag_end && (quote ? *q != quote : (*q != ' ' && *q != '>')) && o < out_len - 1)
        {
            // HTML writes "&" in addresses as "&amp;" (and sometimes &#38; / &#x26;)
            if (*q == '&' && !strncmp(q, "&amp;", 5)) { out[o++] = '&'; q += 5; }
            else if (*q == '&' && !strncmp(q, "&#38;", 5)) { out[o++] = '&'; q += 5; }
            else if (*q == '&' && !strncasecmp(q, "&#x26;", 6)) { out[o++] = '&'; q += 6; }
            else if (*q == '&' && !strncmp(q, "&quot;", 6)) { out[o++] = '"'; q += 6; }
            else out[o++] = *q++;
        }
        out[o] = 0;
        return true;
    }
    return false;
}

// the '>' that ends a tag (a '>' inside "quotes" belongs to an attribute: <span data-x="a>b">)
static const char *tag_end(const char *t, const char *end)
{
    if (t + 3 <= end && !strncmp(t, "!--", 3)) return memchr(t, '>', end - t);
    char q = 0;
    for (const char *c = t; c < end; c++)
    {
        if (q) { if (*c == q) q = 0; }
        else if (*c == '"' || *c == '\'')
        {
            // only a quote right after "=" starts a value (a lone ' in broken HTML must not eat the page)
            const char *b = c - 1;
            while (b > t && (*b == ' ' || *b == '\t' || *b == '\n')) b--;
            if (*b == '=') q = *c;
        }
        else if (*c == '>') return c;
    }
    return NULL;
}

static void parse_html(const char *html, int len, bool plain)
{
    text_len = 0;
    link_count = 0;
    cur_link = -1;
    in_head = in_bold = in_url = font_depth = 0;
    last_nl = 2;
    title[0] = 0;
    if (plain)
    {
        for (int i = 0; i < len; i++) put_char(html[i] == '\r' ? ' ' : html[i] == '\t' ? ' ' : html[i]);
        return;
    }
    const char *p = html, *end = html + len;
    bool pre = false;
    while (p < end)
    {
        if (*p == '<')
        {
            const char *t = p + 1;
            const char *close = tag_end(t, end);
            if (!close) break;
            if (!strncmp(t, "!--", 3))
            {
                const char *c = strstr(t, "-->");
                p = c ? c + 3 : end;
                continue;
            }
            bool closing = *t == '/';
            if (closing) t++;
            char name[12];
            int n = 0;
            while (isalnum((unsigned char)t[n]) && n < 11) { name[n] = tolower((unsigned char)t[n]); n++; }
            name[n] = 0;
            // skip everything inside these
            if (!closing && (!strcmp(name, "script") || !strcmp(name, "style") || !strcmp(name, "noscript") ||
                             !strcmp(name, "svg") || !strcmp(name, "template") || !strcmp(name, "select") ||
                             !strcmp(name, "nav") || !strcmp(name, "aside") || !strcmp(name, "footer")))   // menus: skip
            {
                char endtag[16];
                snprintf(endtag, sizeof(endtag), "</%s", name);
                const char *c = close;
                while (c < end && strncasecmp(c, endtag, strlen(endtag))) c++;
                const char *c2 = c < end ? memchr(c, '>', end - c) : NULL;
                p = c2 ? c2 + 1 : end;
                continue;
            }
            if (!closing && !strcmp(name, "title"))
            {
                const char *c = close + 1;
                const char *e2 = c;
                while (e2 < end && strncasecmp(e2, "</title", 7)) e2++;
                int tl = e2 - c < (int)sizeof(title) - 1 ? e2 - c : (int)sizeof(title) - 1;
                memcpy(title, c, tl);
                title[tl] = 0;
                for (char *q = title; *q; q++) if (*q == '\n' || *q == '\r' || *q == '\t') *q = ' ';
                const char *c2 = e2 < end ? memchr(e2, '>', end - e2) : NULL;
                p = c2 ? c2 + 1 : end;
                continue;
            }
            if (!strcmp(name, "a"))
            {
                if (closing) cur_link = -1;
                else
                {
                    char href[512];
                    if (attr(t, close, "href", href, sizeof(href)) && link_count < MAX_LINKS)
                    {
                        char full[512];
                        if (resolve(page_url, href, full, sizeof(full)))
                        {
                            links[link_count].href = strdup(full);
                            links[link_count].start = text_len;
                            cur_link = link_count++;
                        }
                    }
                }
            }
            else if (!strcmp(name, "br") || !strcmp(name, "p") || !strcmp(name, "div") || !strcmp(name, "tr") ||
                     !strcmp(name, "ul") || !strcmp(name, "ol") || !strcmp(name, "table") || !strcmp(name, "section") ||
                     !strcmp(name, "article") || !strcmp(name, "header") || !strcmp(name, "footer") || !strcmp(name, "nav") ||
                     !strcmp(name, "form") || !strcmp(name, "blockquote") || !strcmp(name, "dd") || !strcmp(name, "dt") ||
                     !strcmp(name, "hr") || !strcmp(name, "center"))
            {
                put_char('\n');
                if (!strcmp(name, "p") || !strcmp(name, "table")) put_char('\n');
            }
            else if (!strcmp(name, "li") && !closing) { put_char('\n'); put_str("* "); }
            else if (name[0] == 'h' && name[1] >= '1' && name[1] <= '6' && !name[2])
            {
                put_char('\n');
                if (!closing) { put_char('\n'); in_head++; }
                else { if (in_head) in_head--; put_char('\n'); }
            }
            else if (!strcmp(name, "b") || !strcmp(name, "strong")) { if (closing) { if (in_bold) in_bold--; } else in_bold++; }
            else if (!strcmp(name, "font") || !strcmp(name, "cite"))
            {
                if (!closing)
                {
                    char sz[8] = "";
                    bool small = !strcmp(name, "cite") || (attr(t, close, "size", sz, sizeof(sz)) && (sz[0] == '1' || sz[0] == '2' || sz[0] == '-'));
                    if (font_depth < 8) font_url[font_depth++] = small;
                    if (small) in_url++;
                }
                else if (font_depth > 0 && font_url[--font_depth] && in_url) in_url--;
            }
            else if (!strcmp(name, "td") || !strcmp(name, "th")) put_str("  ");
            else if (!strcmp(name, "pre")) { pre = !closing; put_char('\n'); }
            else if ((!strcmp(name, "img") || !strcmp(name, "span")) && !closing)
            {
                char src[512] = "", alt[64] = "", wv[12] = "", hv[12] = "";
                bool has = attr(t, close, "data-src", src, sizeof(src)) || (!strcmp(name, "img") && attr(t, close, "src", src, sizeof(src)));
                if (!strcmp(name, "img")) attr(t, close, "alt", alt, sizeof(alt));
                attr(t, close, "width", wv, sizeof(wv));
                attr(t, close, "height", hv, sizeof(hv));
                bool tiny = (wv[0] && atoi(wv) < 32) || (hv[0] && atoi(hv) < 24);   // icons, spacers, counters
                // a drawing (.svg) can't be shown, but "x.svg/250px-x.svg.png" (a PNG made from it) can
                size_t pl = strcspn(src, "?#");
                bool svg = pl > 4 && !strncasecmp(src + pl - 4, ".svg", 4);
                bool junk = strstr(src, "donate") || strstr(src, "/pixel") || strstr(src, "tracking");
                if (has && src[0] && strncmp(src, "data:", 5) && !tiny && !svg && !junk) put_image(src, alt);
                else if (!strcmp(name, "img") && alt[0] && strlen(alt) < 40) { put_str("["); put_str(alt); put_str("]"); }
            }
            else if (!strcmp(name, "input") && !closing)
            {
                char v[48], ty[16] = "";
                attr(t, close, "type", ty, sizeof(ty));
                if (strcasecmp(ty, "hidden") && attr(t, close, "value", v, sizeof(v)) && v[0]) { put_str("["); put_str(v); put_str("]"); }
            }
            p = close + 1;
            continue;
        }
        if (*p == '&') { p += entity(p); continue; }
        char c = *p++;
        if (c == '\r') continue;
        if (c == '\n' || c == '\t') put_char(pre && c == '\n' ? '\n' : ' ');
        else put_char(c);
    }
    // close the link ranges
    for (int i = 0; i < link_count; i++)
    {
        int e2 = links[i].start;
        while (e2 < text_len && link_of[e2] == i) e2++;
        links[i].end = e2;
    }
}

// ------------------------------------------------------------------ layout

static int span_width(int start, int len, const font_t *f)
{
    char tmp[256];
    if (len > 255) len = 255;
    memcpy(tmp, text + start, len);
    tmp[len] = 0;
    return gfx_text_width(tmp, f);
}

static int top_line, sel_link = -1;


// how many text rows a picture takes
static int img_rows(int i)
{
    if (imgs[i].state == 2) return (imgs[i].im.h + 6 + LINE_H - 1) / LINE_H;
    if (imgs[i].state == 3) return 1;
    return 3;   // still loading: a box
}

static void layout(void)
{
    line_count = 0;
    int i = 0;
    while (i < text_len && line_count < MAX_LINES)
    {
        if (text[i] == IMG_MARK && i + 1 < text_len)
        {
            int k = text[i + 1] - 'A';
            int rows = k >= 0 && k < img_count ? img_rows(k) : 0;
            for (int r = 0; r < rows && line_count < MAX_LINES; r++)
            {
                lines[line_count] = (line_t){.start = i, .len = 0, .img = k, .part = r};
                line_count++;
            }
            i += 2;
            if (i < text_len && text[i] == '\n') i++;
            continue;
        }
        int start = i, last_space = -1, w = 0;
        while (i < text_len && text[i] != '\n')
        {
            // measure word by word
            int j = i;
            while (j < text_len && text[j] != ' ' && text[j] != '\n') j++;
            int ww = span_width(i, j - i + (j < text_len && text[j] == ' '), head_of[i] & ST_BOLD ? F_BOLD_S : F_SMALL);
            if (w + ww > TEXT_W && i > start)
            {
                if (last_space < 0) last_space = i;
                break;
            }
            if (ww > TEXT_W)
            {
                // one very long word: cut it
                int k = i;
                while (k < j && span_width(i, k - i + 1, F_SMALL) < TEXT_W - w) k++;
                i = k > i ? k : i + 1;
                last_space = -1;
                break;
            }
            w += ww;
            i = j;
            if (i < text_len && text[i] == ' ') { i++; last_space = i; }
        }
        lines[line_count] = (line_t){.start = start, .len = i - start, .img = -1, .part = 0};
        line_count++;
        if (i < text_len && text[i] == '\n') i++;
    }
}

static void find_link_lines(void)
{
    // where every link starts (links are in text order, so one walk is enough)
    for (int i = 0, l = 0; i < link_count; i++)
    {
        while (l < line_count - 1 && (lines[l].img >= 0 || links[i].start >= lines[l].start + lines[l].len) &&
               lines[l + 1].start <= links[i].start) l++;
        link_line[i] = l;
    }
}

// a picture arrived: lay out again, but keep showing the same text
static void relayout_keep(void)
{
    int anchor = top_line < line_count ? lines[top_line].start : 0;
    int part = top_line < line_count ? lines[top_line].part : 0;
    layout();
    find_link_lines();
    top_line = 0;
    for (int l = 0; l < line_count; l++)
        if (lines[l].start >= anchor) { top_line = l + (lines[l].start == anchor && lines[l].img >= 0 ? part : 0); break; }
    if (top_line >= line_count) top_line = line_count ? line_count - 1 : 0;
}

// ------------------------------------------------------------------ drawing


// a picture, cut to the text area
static void blit(const webimg_t *im, int x, int y, int y_min, int y_max)
{
    uint16_t *fb = lcd_framebuffer();
    for (int r = 0; r < im->h; r++)
    {
        int yy = y + r;
        if (yy < y_min || yy >= y_max) continue;
        int w = im->w;
        if (x + w > SCREEN_W) w = SCREEN_W - x;
        if (w > 0) memcpy(fb + yy * SCREEN_W + x, im->px + r * im->w, w * 2);
    }
}

static uint16_t link_col(void) { return th.light ? HEX(0x1A5FD0) : C_BLUE; }
static uint16_t url_col(void) { return th.light ? HEX(0x188038) : HEX(0x6FD08C); }

// which search tab a page is (and the words searched for), -1 = not a search
static int search_tab_of(const char *url, char *q, int qlen)
{
    const char *p = NULL;
    int t = -1;
    if ((p = strstr(url, "frogfind.com/?q="))) { p += 16; t = TAB_ALL; }
    else if (!strncmp(url, "about:images?q=", 15)) { p = url + 15; t = TAB_IMAGES; }
    else if (!strncmp(url, "about:news?q=", 13)) { p = url + 13; t = TAB_NEWS; }
    if (t >= 0 && q)
    {
        int n = strcspn(p, "&");
        if (n >= qlen) n = qlen - 1;
        memcpy(q, p, n);
        q[n] = 0;
        url_decode(q);
    }
    return t;
}

static void search_url(int tab, const char *q, char *out, int len)
{
    char e[300];
    url_encode(q, e, sizeof(e));
    if (tab == TAB_IMAGES) snprintf(out, len, "about:images?q=%s", e);
    else if (tab == TAB_NEWS) snprintf(out, len, "about:news?q=%s&first=1", e);
    else snprintf(out, len, "http://frogfind.com/?q=%s", e);
}

// the bar at the top. On search results: the words + the tabs All / Images / News under it
static void draw_top(void)
{
    char q[128];
    int tab = search_tab_of(page_url, q, sizeof(q));
    gfx_rect(0, 0, SCREEN_W, 40, C_HEADER);
    logo_mark(12, 10, 7);
    draw_wifi(SCREEN_W - 24, 1);
    if (tab < 0)
    {
        gfx_text(24, 2, title[0] ? title : "Browser", F_BOLD_S, C_WHITE, 264);
        gfx_round_rect(4, 19, SCREEN_W - 8, 18, 8, C_CARD);
        gfx_text(10, 21, page_url[0] ? page_url : "about:home", F_SMALL, C_MUTED, SCREEN_W - 40);
        return;
    }
    gfx_round_rect(24, 2, SCREEN_W - 56, 16, 8, C_CARD);
    gfx_text(32, 2, q, F_SMALL, C_WHITE, SCREEN_W - 72);
    int x = 14;
    for (int i = 0; i < TAB_N; i++)
    {
        bool on = i == tab, f = tab_focus && i == tab_sel;
        const font_t *fn = on ? F_BOLD_S : F_SMALL;
        int w = gfx_text_width(TAB_NAME[i], fn);
        if (f) gfx_round_rect(x - 7, 21, w + 14, 17, 8, C_ACCENT);
        gfx_text(x, on ? 23 : 22, TAB_NAME[i], fn, f ? C_SEL_TEXT : on ? C_WHITE : C_MUTED, 0);
        if (on && !f) gfx_rect(x - 3, 37, w + 6, 3, C_ACCENT);
        x += w + 28;
    }
}

#define TAB_HINT "</>: choose a tab   click: open   v: back"

static void draw_browser(bool loading)
{
    gfx_clear(C_BG);
    draw_top();
    if (loading)
    {
        draw_spinner(SCREEN_W / 2, 110, 16, C_ACCENT);
        gfx_text_center(SCREEN_W / 2, 140, status, F_SMALL, C_MUTED);
        draw_footer("Loading...");
        return;
    }
    char tmp[256];
    int area_top = TOP_Y, area_bot = TOP_Y + VIS_LINES * LINE_H;
    for (int k = 0; k < VIS_LINES && top_line + k < line_count; k++)
    {
        const line_t *ln = &lines[top_line + k];
        int y = TOP_Y + k * LINE_H, x = TEXT_X;
        if (ln->img >= 0)
        {
            // a picture: drawn once, from its first row (or from the top row if its start scrolled away)
            if (ln->part != 0 && k != 0) continue;
            pimg_t *m = &imgs[ln->img];
            int y0 = y - ln->part * LINE_H + 3;
            if (m->state == 2 && m->im.px)
                blit(&m->im, TEXT_X + (IMG_MAX_W - m->im.w) / 2, y0, area_top, area_bot);
            else
            {
                int h = img_rows(ln->img) * LINE_H - 6;
                if (y0 >= area_top && y0 + h <= area_bot) gfx_round_rect(TEXT_X, y0, IMG_MAX_W, h, 6, C_CARD);
                snprintf(tmp, sizeof(tmp), "\U0001F5BC %s", m->alt[0] ? m->alt : m->state == 3 ? "(a picture we can't show)" : "loading the picture...");
                int ty = y0 + (h - 15) / 2;
                if (ty >= area_top && ty + 15 <= area_bot) gfx_text(TEXT_X + 8, ty, tmp, F_SMALL, C_DIM, IMG_MAX_W - 16);
            }
            continue;
        }
        int i = ln->start, end = ln->start + ln->len;
        while (i < end)
        {
            int l = link_of[i], hd = head_of[i], j = i;
            while (j < end && link_of[j] == l && head_of[j] == hd) j++;
            int n = j - i < 255 ? j - i : 255;
            memcpy(tmp, text + i, n);
            tmp[n] = 0;
            const font_t *f = hd & ST_BOLD ? F_BOLD_S : F_SMALL;
            uint16_t col = l >= 0 && l == sel_link ? C_SEL_TEXT : hd & ST_URL ? url_col() : l >= 0 ? link_col() : hd & ST_BOLD ? C_WHITE : C_TEXT;
            int w = gfx_text_width(tmp, f);
            if (l >= 0 && l == sel_link) gfx_round_rect(x - 2, y, w + 4, LINE_H, 4, C_ACCENT);
            int nx = gfx_text(x, y, tmp, f, col, 0);
            if (l >= 0 && l != sel_link && !(hd & ST_URL)) gfx_rect(x, y + LINE_H - 2, nx - x, 1, th.light ? HEX(0xA8C4EE) : HEX(0x3A6EA8));
            x = nx;
            i = j;
        }
    }
    // scroll bar
    if (line_count > VIS_LINES)
    {
        int track = VIS_LINES * LINE_H;
        int bh = track * VIS_LINES / line_count;
        if (bh < 10) bh = 10;
        int by = TOP_Y + (track - bh) * top_line / (line_count - VIS_LINES);
        gfx_rect(SCREEN_W - 5, TOP_Y, 3, track, C_LINE);
        gfx_rect(SCREEN_W - 5, by, 3, bh, C_ACCENT);
    }
    if (tab_focus) draw_footer(TAB_HINT);
    else if (top_line == 0 && search_tab_of(page_url, NULL, 0) >= 0) draw_footer("^: Images / News tabs   v: move   click: open");
    else draw_footer(sel_link >= 0 ? "^v: move   click: open   B: back   #: menu" : "^v: move   </>: page   B: back   #: menu");
}

// ------------------------------------------------------------------ home: logo + search box (like a search engine)

#define RECENT_N 5
static char recent[RECENT_N][48];     // the last searches (newest first), kept in NVS "browser"/"recent"
static int recent_n;
static int home_row, home_col;        // 0 = the search box, 1 = the round buttons, 2 = recent searches

static const struct { const char *label; uint32_t col; const char *mark; } SHORTCUT[] = {
    {"Wikipedia", 0xE9EDF2, "W"},
    {"Pictures", 0x34B36A, ""},
    {"News", 0xFF9F43, "N"},
    {"Surprise!", 0xA97CFF, "?"},
    {"Website", 0x3A8EE6, ""},
};
#define SHORT_N 5

static void recent_load(void)
{
    recent_n = 0;
    nvs_handle_t h;
    if (nvs_open("browser", NVS_READONLY, &h) != ESP_OK) return;
    char all[RECENT_N * 48];
    size_t len = sizeof(all);
    if (nvs_get_str(h, "recent", all, &len) == ESP_OK)
    {
        char *save, *tok = strtok_r(all, "\n", &save);
        while (tok && recent_n < RECENT_N) { strlcpy(recent[recent_n++], tok, sizeof(recent[0])); tok = strtok_r(NULL, "\n", &save); }
    }
    nvs_close(h);
}

static void recent_add(const char *q)
{
    for (int i = 0; i < recent_n; i++)
        if (!strcasecmp(recent[i], q)) { memmove(recent[i], recent[i + 1], (recent_n - i - 1) * sizeof(recent[0])); recent_n--; break; }
    if (recent_n == RECENT_N) recent_n--;
    memmove(recent[1], recent[0], recent_n * sizeof(recent[0]));
    strlcpy(recent[0], q, sizeof(recent[0]));
    recent_n++;
    char all[RECENT_N * 48] = "";
    for (int i = 0; i < recent_n; i++) { strlcat(all, recent[i], sizeof(all)); strlcat(all, "\n", sizeof(all)); }
    nvs_handle_t h;
    if (nvs_open("browser", NVS_READWRITE, &h) == ESP_OK) { nvs_set_str(h, "recent", all); nvs_commit(h); nvs_close(h); }
}

// the chips of the recent searches that fit on one line: returns how many, their x and width
static int recent_chips(int *xs, int *ws)
{
    int x = 12, n = 0;
    for (int i = 0; i < recent_n; i++)
    {
        int w = gfx_text_width(recent[i], F_SMALL) + 16;
        if (w > 140) w = 140;
        if (x + w > SCREEN_W - 10) break;
        xs[n] = x; ws[n] = w; n++;
        x += w + 6;
    }
    return n;
}

static void draw_home(void)
{
    gfx_clear(C_BG);
    draw_wifi(SCREEN_W - 24, 3);
    gfx_text(8, 3, "#: menu", F_SMALL, C_DIM, 0);

    // our logo, big in the middle
    logo_draw(SCREEN_W / 2, 28, true);

    // the search box
    bool s0 = home_row == 0;
    gfx_round_rect(16, 84, SCREEN_W - 32, 32, 16, s0 ? C_ACCENT : C_LINE);   // the outline (thick + colored when chosen)
    gfx_round_rect(s0 ? 18 : 17, s0 ? 86 : 85, SCREEN_W - (s0 ? 36 : 34), s0 ? 28 : 30, s0 ? 14 : 15, th.light ? HEX(0xFFFFFF) : C_CARD2);
    int gx = 38, gy = 99;   // magnifying glass
    gfx_circle(gx, gy - 1, 6, C_MUTED);
    gfx_circle(gx, gy - 1, 4, th.light ? HEX(0xFFFFFF) : C_CARD2);
    gfx_triangle(gx + 3, gy + 3, gx + 5, gy + 1, gx + 9, gy + 6, C_MUTED);
    gfx_triangle(gx + 3, gy + 3, gx + 9, gy + 6, gx + 7, gy + 8, C_MUTED);
    gfx_text(54, 92, "Search the web", F_NORMAL, s0 ? C_WHITE : C_MUTED, SCREEN_W - 90);

    // the round shortcut buttons
    for (int i = 0; i < SHORT_N; i++)
    {
        int cx = 32 + i * 64, cy = 142;
        bool s = home_row == 1 && home_col == i;
        if (s) gfx_circle(cx, cy, 21, C_ACCENT);
        gfx_circle(cx, cy, 18, th.light ? HEX(0xFFFFFF) : C_CARD2);
        uint16_t c = HEX(SHORTCUT[i].col);
        gfx_circle(cx, cy, 13, c);
        if (SHORTCUT[i].mark[0]) gfx_text_center(cx, cy - 8, SHORTCUT[i].mark, F_BOLD, i == 0 ? HEX(0x222831) : HEX(0xFFFFFF));
        else if (i == 1)
        {   // a little photo: a frame, a mountain, a sun
            gfx_round_rect(cx - 8, cy - 6, 17, 13, 2, HEX(0xFFFFFF));
            gfx_rect(cx - 6, cy - 4, 13, 9, c);
            gfx_triangle(cx - 6, cy + 5, cx - 1, cy - 2, cx + 4, cy + 5, HEX(0xFFFFFF));
            gfx_triangle(cx + 1, cy + 5, cx + 4, cy + 1, cx + 7, cy + 5, HEX(0xFFFFFF));
            gfx_circle(cx + 4, cy - 1, 2, HEX(0xFFE07A));
        }
        else
        {   // a little globe
            gfx_circle(cx, cy, 8, HEX(0xFFFFFF));
            gfx_circle(cx, cy, 6, c);
            gfx_rect(cx - 7, cy - 1, 15, 2, HEX(0xFFFFFF));
            gfx_rect(cx - 1, cy - 7, 2, 15, HEX(0xFFFFFF));
        }
        gfx_text_center(cx, cy + 22, SHORTCUT[i].label, F_SMALL, s ? C_WHITE : C_MUTED);
    }

    // the last searches
    if (recent_n)
    {
        gfx_text(12, 186, "Last searches", F_SMALL, C_DIM, 0);
        int xs[RECENT_N], ws[RECENT_N], n = recent_chips(xs, ws);
        for (int i = 0; i < n; i++)
        {
            bool s = home_row == 2 && home_col == i;
            gfx_round_rect(xs[i], 202, ws[i], 18, 9, s ? C_ACCENT : C_CARD);
            gfx_text(xs[i] + 8, 203, recent[i], F_SMALL, s ? C_SEL_TEXT : C_TEXT, ws[i] - 14);
        }
    }
    draw_footer(home_row == 0 ? "click: type a search   ^v: move   B: exit" : "</>: choose   click: open   B: exit");
}

// ------------------------------------------------------------------ pages

static void free_page(void)
{
    for (int i = 0; i < link_count; i++) free(links[i].href);
    link_count = 0;
    // the pictures: the loading task leaves anything of an old page alone (img_gen)
    xSemaphoreTake(img_mx, portMAX_DELAY);
    img_gen++;
    for (int i = 0; i < img_count; i++) { free(imgs[i].url); free(imgs[i].im.px); imgs[i].url = NULL; imgs[i].im.px = NULL; }
    img_count = 0;
    for (int i = 0; i < gres_n; i++) { free(gres[i].thumb); free(gres[i].page); }
    gres_n = 0;
    xSemaphoreGive(img_mx);
}

// ------------------------------------------------------------------ the picture task (loads while you read)

static void img_task(void *arg)
{
    while (1)
    {
        vTaskDelay(pdMS_TO_TICKS(80));
        if (page_loading) continue;
        char url[512];
        int idx = -1, gen, mw = IMG_MAX_W, mh = IMG_MAX_H;
        xSemaphoreTake(img_mx, portMAX_DELAY);
        gen = img_gen;
        for (int i = 0; i < img_count; i++)
            if (imgs[i].state == 0 && imgs[i].url) { idx = i; strlcpy(url, imgs[i].url, sizeof(url)); mw = imgs[i].mw; mh = imgs[i].mh; imgs[i].state = 1; break; }
        xSemaphoreGive(img_mx);
        if (idx < 0) continue;
        ESP_LOGI(TAG, "picture %d: %.120s", idx, url);
        webimg_t im = {0};
        bool ok = webimg_get(url, mw, mh, download_image, &im);
        if (ok && (im.w < 24 || im.h < 16)) { ok = false; free(im.px); im.px = NULL; }   // a tiny icon: not worth a row
        xSemaphoreTake(img_mx, portMAX_DELAY);
        if (gen == img_gen && idx < img_count)
        {
            imgs[idx].im = im;
            imgs[idx].state = ok ? 2 : 3;
            img_new = true;
        }
        else free(im.px);
        xSemaphoreGive(img_mx);
    }
}

static bool ask(const char *t, const char *sub, char *buf, int len, const char *placeholder)
{
    buf[0] = 0;
    return keyboard_input(t, sub, buf, len, placeholder, false) && buf[0];
}

static void open_url(const char *url, bool remember);

static void show_html(const char *html, int len, bool plain)
{
    free_page();
    // FrogFind search results: skip its own search form, start at the first result
    const char *res = strstr(page_url, "frogfind.com/?q=") ? strstr(html, "Search Results for") : NULL;
    if (res)
    {
        const char *first = strstr(res, "<hr>");
        if (first) { len -= first - html; html = first; }
    }
    parse_html(html, len, plain);
    if (res) strlcpy(title, "Search results", sizeof(title));
    layout();
    find_link_lines();
    top_line = 0;
    sel_link = -1;
    for (int i = 0; i < link_count; i++)
        if (link_line[i] < VIS_LINES) { sel_link = i; break; }
    ESP_LOGI(TAG, "page: %d chars, %d lines, %d links", text_len, line_count, link_count);
}

static void search_with(const char *fmt, const char *title_txt, const char *sub, const char *ph)
{
    char q[128], e[300], u[512];
    if (!ask(title_txt, sub, q, sizeof(q), ph)) return;
    recent_add(q);
    url_encode(q, e, sizeof(e));
    snprintf(u, sizeof(u), fmt, e);
    open_url(u, true);
}

static void search_for(const char *q, int tab)
{
    char u[512];
    recent_add(q);
    search_url(tab, q, u, sizeof(u));
    open_url(u, true);
}

static void special(const char *url)
{
    if (!strcmp(url, "about:search"))
        search_with("http://frogfind.com/?q=%s", "SEARCH", "What do you want to find?", "cats");
    else if (!strcmp(url, "about:wiki"))
        search_with("https://en.m.wikipedia.org/w/index.php?search=%s&go=Go", "WIKIPEDIA", "What do you want to look up?",
                    "volcano");
    else if (!strcmp(url, "about:ddg"))
        search_with("https://html.duckduckgo.com/html/?q=%s", "SEARCH", "DuckDuckGo", "dinosaurs");
    else if (!strcmp(url, "about:url"))
    {
        char q[128], u[512];
        if (!ask("WEBSITE", "Like nasa.gov or wikipedia.org", q, sizeof(q), "nasa.gov")) return;
        if (strstr(q, "://")) snprintf(u, sizeof(u), "%s", q);
        else snprintf(u, sizeof(u), "https://%s", q);
        open_url(u, true);
    }
}

static void go_home(void)
{
    free_page();
    line_count = 0;
    text_len = 0;
    top_line = 0;
    sel_link = -1;
    strlcpy(title, "Browser", sizeof(title));
    strlcpy(page_url, "about:home", sizeof(page_url));
    at_home = true;
    view = V_PAGE;
    tab_focus = false;
}

static bool force_reload;   // "Reload": don't take the saved page

static void images_open(void);
static void news_open(void);

static void open_url(const char *url, bool remember)
{
    bool virt = !strncmp(url, "about:images?", 13) || !strncmp(url, "about:news?", 11);   // our Images / News tabs
    if (!strncmp(url, "about:", 6) && strcmp(url, "about:home") && !virt)
    {
        special(url);
        return;
    }
    if (remember && page_url[0])
    {
        if (hist_n == HISTORY) { memmove(history[0], history[1], sizeof(history[0]) * (HISTORY - 1)); hist_n--; }
        strlcpy(history[hist_n++], page_url, sizeof(history[0]));
    }
    if (!strcmp(url, "about:home"))
    {
        go_home();
        return;
    }
    at_home = false;
    tab_focus = false;
    view = V_PAGE;
    strlcpy(page_url, url, sizeof(page_url));
    if (virt)
    {
        if (url[6] == 'i') images_open();
        else news_open();
        return;
    }
    snprintf(status, sizeof(status), "Loading %.80s", url);
    draw_browser(true);
    lcd_flush();
    char *html = NULL, ctype[48] = "", final[512] = "";
    int len = 0, st;
    page_loading = true;
    if (!force_reload && webpage_get(url, &html, &len, final, sizeof(final), ctype, sizeof(ctype)))
    {
        st = 200;   // saved on the SD card earlier today: no waiting
        ESP_LOGI(TAG, "%s: from the SD card", url);
    }
    else
    {
        st = download(url, &html, &len, final, sizeof(final), ctype, sizeof(ctype));
        if (st == 200 && html && len > 200 && (!ctype[0] || strstr(ctype, "html") || strstr(ctype, "text")))
            webpage_put(url, html, len, final[0] ? final : url, ctype);
    }
    force_reload = false;
    page_loading = false;
    if (final[0]) strlcpy(page_url, final, sizeof(page_url));
    if (st == 200 && html && (!ctype[0] || strstr(ctype, "html") || strstr(ctype, "text") || strstr(ctype, "xml")))
        show_html(html, len, ctype[0] && !strstr(ctype, "html") && !strstr(ctype, "xml"));
    else
    {
        // a friendly page with buttons: try the simple version (FrogFind cleans the page up) / home
        static EXT_RAM_BSS_ATTR char msg[1600];
        char simple[700] = "";
        if (st != 200 && !strstr(url, "frogfind.com"))
            snprintf(simple, sizeof(simple), "<a href='http://frogfind.com/read.php?a=%s'>Try the simple version</a><br>", url);
        if (st < 0) snprintf(msg, sizeof(msg), "<title>Can't open the page</title><h1>Can't open the page</h1>"
                                               "<p>No answer from %s. Is the WiFi working? Is the address right?</p>"
                                               "%s<a href='about:home'>Home</a>", url, simple);
        else if (st == 200) snprintf(msg, sizeof(msg), "<title>Can't show this</title><h1>Can't show this</h1>"
                                                       "<p>It's a %s, not a web page (pictures and videos can't be shown).</p>"
                                                       "<a href='about:home'>Home</a>", ctype);
        else snprintf(msg, sizeof(msg), "<title>Error %d</title><h1>The website said: error %d</h1>"
                                        "<p>%s</p><p>404 = page not found, 403 = not allowed, 5xx = the website has a problem.</p>"
                                        "%s<a href='about:home'>Home</a>", st, st, url, simple);
        show_html(msg, strlen(msg), false);
    }
    free(html);
}

// ------------------------------------------------------------------ moving around a page

static int max_top(void) { return line_count > VIS_LINES ? line_count - VIS_LINES : 0; }
static bool link_visible(int i) { return i >= 0 && link_line[i] >= top_line && link_line[i] < top_line + VIS_LINES; }

static void scroll_by(int d)
{
    top_line += d;
    if (top_line > max_top()) top_line = max_top();
    if (top_line < 0) top_line = 0;
}

static void first_visible_link(void)
{
    sel_link = -1;
    for (int i = 0; i < link_count; i++)
        if (link_visible(i)) { sel_link = i; break; }
}

// down: the next link if it's on the screen, otherwise scroll a bit (so text without links can be read too)
static void move_down(void)
{
    int cand = -1;
    if (link_visible(sel_link)) cand = sel_link + 1 < link_count ? sel_link + 1 : -1;
    else
        for (int i = 0; i < link_count; i++)
            if (link_line[i] >= top_line) { cand = i; break; }
    if (cand >= 0 && link_visible(cand)) { sel_link = cand; snd_move(); return; }
    if (top_line >= max_top()) return;
    scroll_by(3);
    if (cand >= 0 && link_visible(cand)) sel_link = cand;
    else if (!link_visible(sel_link)) sel_link = -1;
}

static void move_up(void)
{
    int cand = -1;
    if (link_visible(sel_link)) cand = sel_link - 1;
    else
        for (int i = link_count - 1; i >= 0; i--)
            if (link_line[i] < top_line + VIS_LINES) { cand = i; break; }
    if (cand >= 0 && link_visible(cand)) { sel_link = cand; snd_move(); return; }
    if (top_line <= 0) return;
    scroll_by(-3);
    if (cand >= 0 && link_visible(cand)) sel_link = cand;
    else if (!link_visible(sel_link)) sel_link = -1;
}

// ------------------------------------------------------------------ Images + News tabs (Bing, SafeSearch strict)

#define TILE_W 100
#define TILE_H 72
#define GRID_ROWS 2
#define GRID_GAP 5
#define BING_PAGE 36

static char g_q[128];                  // the words of the picture search
static int g_sel, g_top;               // the chosen picture, the first row on the screen
static bool g_more;                    // Bing may have more pictures
static char g_last_url[512];           // coming back to the same search: the same picture is chosen again
static int g_last_sel;
static webimg_t ph;                    // the big picture
static int ph_k = -1;

// "&quot;" "&amp;" ... in an attribute -> the characters
static void unescape_html(char *s)
{
    static const struct { const char *e; char c; } E[] = {{"&quot;", '"'}, {"&amp;", '&'}, {"&#39;", '\''}, {"&lt;", '<'}, {"&gt;", '>'}};
    char *o = s;
    while (*s)
    {
        bool done = false;
        if (*s == '&')
            for (size_t i = 0; i < sizeof(E) / sizeof(E[0]); i++)
                if (!strncmp(s, E[i].e, strlen(E[i].e))) { *o++ = E[i].c; s += strlen(E[i].e); done = true; break; }
        if (!done) *o++ = *s++;
    }
    *o = 0;
}

// a "key":"text" value from Bing's little JSON (\" \/ é ...). Bing's bold marks and soft hyphens are left out
static bool json_str(const char *j, const char *key, char *out, int n)
{
    char k[24];
    snprintf(k, sizeof(k), "\"%s\":\"", key);
    const char *p = strstr(j, k);
    if (!p) return false;
    p += strlen(k);
    int o = 0;
    while (*p && *p != '"' && o < n - 5)
    {
        unsigned cp = (unsigned char)*p++;
        if (cp == '\\' && *p)
        {
            char c = *p++;
            if (c == 'u' && hexval(p[0]) >= 0 && hexval(p[1]) >= 0 && hexval(p[2]) >= 0 && hexval(p[3]) >= 0)
            {
                cp = hexval(p[0]) << 12 | hexval(p[1]) << 8 | hexval(p[2]) << 4 | hexval(p[3]);
                p += 4;
            }
            else cp = c == 'n' || c == 't' ? ' ' : (unsigned char)c;
            if (cp == 0xAD || (cp >= 0xE000 && cp <= 0xF8FF)) continue;
            if (cp < 0x80) out[o++] = cp;
            else if (cp < 0x800) { out[o++] = 0xC0 | (cp >> 6); out[o++] = 0x80 | (cp & 63); }
            else { out[o++] = 0xE0 | (cp >> 12); out[o++] = 0x80 | ((cp >> 6) & 63); out[o++] = 0x80 | (cp & 63); }
            continue;
        }
        if (cp == 0xC2 && (unsigned char)*p == 0xAD) { p++; continue; }   // a soft hyphen (UTF-8)
        if (cp == 0xEE && (unsigned char)p[0] == 0x80 && ((unsigned char)p[1] == 0x80 || (unsigned char)p[1] == 0x81)) { p += 2; continue; }   // Bing's bold marks
        out[o++] = cp;
    }
    out[o] = 0;
    return o > 0;
}

// the picture results of one Bing page -> gres[] + imgs[] (the small pictures load in the picture task)
static int grid_parse(const char *h)
{
    int added = 0;
    char *m = heap_caps_malloc(4096, MALLOC_CAP_SPIRAM);
    if (!m) return 0;
    const char *p = h;
    while ((p = strstr(p, "class=\"iusc\"")) && gres_n < MAX_IMGS)
    {
        p += 12;
        const char *tag_close = strchr(p, '>');
        const char *mv = strstr(p, " m=\"");
        if (!tag_close || !mv || mv > tag_close) continue;
        mv += 4;
        const char *me = strchr(mv, '"');
        if (!me || me - mv >= 4096) continue;
        memcpy(m, mv, me - mv);
        m[me - mv] = 0;
        unescape_html(m);
        char turl[300], purl[400], t[80];
        if (!json_str(m, "turl", turl, sizeof(turl)) || strncmp(turl, "http", 4)) continue;
        if (!json_str(m, "purl", purl, sizeof(purl))) purl[0] = 0;
        if (!json_str(m, "t", t, sizeof(t))) t[0] = 0;
        // the size of the real picture (in the link after it): "exph=1414&amp;expw=2121"
        int w = 0, hh = 0;
        const char *e = strstr(me, "expw=");
        if (e && e < tag_close) w = atoi(e + 5);
        e = strstr(me, "exph=");
        if (e && e < tag_close) hh = atoi(e + 5);
        gres_t *g = &gres[gres_n];
        char u[400];
        snprintf(u, sizeof(u), "%s&w=%d&h=%d&c=7", turl, TILE_W, TILE_H);   // Bing makes the small picture just the right size
        g->thumb = strdup(turl);
        g->page = strdup(purl);
        pimg_t *im = &imgs[gres_n];
        im->url = strdup(u);
        if (!g->thumb || !g->page || !im->url) { free(g->thumb); free(g->page); free(im->url); im->url = NULL; break; }
        strlcpy(g->title, t, sizeof(g->title));
        // the website's name: "https://www.example.com/x" -> "example.com"
        const char *s = strstr(purl, "://");
        s = s ? s + 3 : purl;
        if (!strncmp(s, "www.", 4)) s += 4;
        int sl = strcspn(s, "/?#");
        snprintf(g->site, sizeof(g->site), "%.*s", sl < 39 ? sl : 39, s);
        g->w = w;
        g->h = hh;
        im->alt[0] = 0;
        im->state = 0;
        im->im.px = NULL;
        im->mw = TILE_W;
        im->mh = TILE_H;
        gres_n++;
        img_count = gres_n;
        added++;
        p = tag_close;
    }
    free(m);
    return added;
}

static bool grid_fetch(void)
{
    char e[300], u[512], *html = NULL, ctype[48], final[512];
    int len = 0, st = 200;
    url_encode(g_q, e, sizeof(e));
    snprintf(u, sizeof(u), "https://www.bing.com/images/async?q=%s&first=%d&count=%d&adlt=strict&mmasync=1", e, gres_n, BING_PAGE);
    page_loading = true;
    if (!webpage_get(u, &html, &len, final, sizeof(final), ctype, sizeof(ctype)))
    {
        st = download(u, &html, &len, NULL, 0, NULL, 0);
        if (st == 200 && html && len > 2000) webpage_put(u, html, len, u, "text/html");
    }
    page_loading = false;
    int added = 0;
    if (st == 200 && html)
    {
        xSemaphoreTake(img_mx, portMAX_DELAY);
        added = grid_parse(html);
        xSemaphoreGive(img_mx);
    }
    free(html);
    g_more = added > 0 && gres_n < MAX_IMGS;
    ESP_LOGI(TAG, "pictures of '%s': %d more, %d in all", g_q, added, gres_n);
    return st == 200;
}

static void images_open(void)
{
    search_tab_of(page_url, g_q, sizeof(g_q));
    free_page();
    text_len = line_count = 0;
    top_line = 0;
    sel_link = -1;
    g_sel = g_top = 0;
    g_more = true;
    title[0] = 0;
    snprintf(status, sizeof(status), "Looking for pictures of %.60s", g_q);
    draw_browser(true);
    lcd_flush();
    bool ok = grid_fetch();
    if (!gres_n)
    {
        static EXT_RAM_BSS_ATTR char msg[600];
        snprintf(msg, sizeof(msg), "<title>Images</title><h2>%s</h2><p>%s</p><a href='about:home'>Home</a>",
                 ok ? "No pictures found" : "Can't reach the picture search",
                 ok ? "Try other words, or fewer words." : "Is the WiFi working? Try again in a moment.");
        show_html(msg, strlen(msg), false);
        view = V_PAGE;
        return;
    }
    if (!strcmp(g_last_url, page_url))   // came back: the same picture is chosen again
    {
        while (g_last_sel >= gres_n && g_more) grid_fetch();
        if (g_last_sel < gres_n) g_sel = g_last_sel;
    }
    g_last_sel = g_sel;
    g_top = g_sel / 3 > 0 ? g_sel / 3 - 1 : 0;
    strlcpy(g_last_url, page_url, sizeof(g_last_url));
    view = V_GRID;
}

static void draw_grid(void)
{
    gfx_clear(C_BG);
    draw_top();
    for (int r = 0; r < GRID_ROWS; r++)
        for (int c = 0; c < 3; c++)
        {
            int k = (g_top + r) * 3 + c;
            if (k >= gres_n) continue;
            int x = GRID_GAP + c * (TILE_W + GRID_GAP), y = TOP_Y + r * (TILE_H + 4);
            if (k == g_sel && !tab_focus) gfx_round_rect(x - 3, y - 3, TILE_W + 6, TILE_H + 6, 6, C_ACCENT);
            pimg_t *m = &imgs[k];
            if (m->state == 2 && m->im.px) blit(&m->im, x + (TILE_W - m->im.w) / 2, y + (TILE_H - m->im.h) / 2, 0, SCREEN_H);
            else
            {
                gfx_round_rect(x, y, TILE_W, TILE_H, 6, C_CARD);
                gfx_text_center(x + TILE_W / 2, y + TILE_H / 2 - 8, m->state == 3 ? "\U0001F5BC" : "...", F_SMALL, C_DIM);
            }
        }
    // the chosen picture: its name and website
    int iy = TOP_Y + GRID_ROWS * (TILE_H + 4);
    if (g_sel < gres_n)
    {
        gfx_text(6, iy, gres[g_sel].title[0] ? gres[g_sel].title : "(no name)", F_SMALL, C_WHITE, SCREEN_W - 12);
        gfx_text(6, iy + 14, gres[g_sel].site, F_SMALL, url_col(), SCREEN_W - 70);
        char n[16];
        snprintf(n, sizeof(n), "%d / %d%s", g_sel + 1, gres_n, g_more ? "+" : "");
        gfx_text(SCREEN_W - 6 - gfx_text_width(n, F_SMALL), iy + 14, n, F_SMALL, C_DIM, 0);
    }
    // scroll bar
    int rows = (gres_n + 2) / 3;
    if (rows > GRID_ROWS)
    {
        int track = GRID_ROWS * (TILE_H + 4) - 4, bh = track * GRID_ROWS / rows;
        int by = TOP_Y + (track - bh) * g_top / (rows - GRID_ROWS);
        gfx_rect(SCREEN_W - 3, TOP_Y, 2, track, C_LINE);
        gfx_rect(SCREEN_W - 3, by, 2, bh, C_ACCENT);
    }
    draw_footer(tab_focus ? TAB_HINT : "move: choose   click: see it big   B: back   #: menu");
}

// the big picture: Bing makes it just the right size too (the real one can be huge, or WEBP)
static void photo_url(int k, int max_w, int max_h, char *out, int len)
{
    int w = gres[k].w, h = gres[k].h;
    if (w > 0 && h > 0)
    {
        float s = (float)max_w / w;
        if (h * s > max_h) s = (float)max_h / h;
        if (s > 1) s = 1;
        int tw = w * s + 0.5f, th_ = h * s + 0.5f;
        snprintf(out, len, "%s&w=%d&h=%d&c=7", gres[k].thumb, tw > 8 ? tw : 8, th_ > 8 ? th_ : 8);
    }
    else snprintf(out, len, "%s&w=%d", gres[k].thumb, max_w);
}

#define PH_W 316
#define PH_H 184

static void photo_load(int k)
{
    free(ph.px);
    ph.px = NULL;
    ph_k = k;
    char u[512];
    photo_url(k, PH_W, PH_H, u, sizeof(u));
    gfx_rect(0, 0, SCREEN_W, PH_H + 4, HEX(0x000000));
    draw_spinner(SCREEN_W / 2, PH_H / 2, 16, C_ACCENT);
    lcd_flush();
    if (!webimg_get(u, PH_W, PH_H, download_image, &ph)) { ph.px = NULL; toast("Can't load this picture"); }
}

static void draw_photo(void)
{
    gfx_clear(HEX(0x000000));
    if (ph.px) blit(&ph, (SCREEN_W - ph.w) / 2, 2 + (PH_H - ph.h) / 2, 0, PH_H + 4);
    else gfx_text_center(SCREEN_W / 2, PH_H / 2 - 8, "\U0001F5BC  (can't show this one)", F_SMALL, HEX(0x8A93A6));
    gres_t *g = &gres[ph_k];
    int y = PH_H + 5;
    gfx_text(6, y, g->title[0] ? g->title : "(no name)", F_BOLD_S, HEX(0xFFFFFF), SCREEN_W - 12);
    gfx_text(6, y + 15, g->site, F_SMALL, HEX(0x6FD08C), SCREEN_W - 120);
    char n[24];
    if (g->w) snprintf(n, sizeof(n), "%dx%d  %d/%d", g->w, g->h, ph_k + 1, gres_n);
    else snprintf(n, sizeof(n), "%d/%d", ph_k + 1, gres_n);
    gfx_text(SCREEN_W - 6 - gfx_text_width(n, F_SMALL), y + 15, n, F_SMALL, HEX(0x8A93A6), 0);
    draw_footer("</>: next   click: website   D: save   B: back");
}

// MODE: keep the picture (a bigger one, up to 1024 x 768) in /sd/pictures/web for the Media Player
static void photo_save(void)
{
    if (!sd_ok() && !sd_mount()) { toast("No SD card"); return; }
    show_message("Saving...", "Putting it in your Pictures", NULL, C_ACCENT, 0);
    char u[512], path[64];
    photo_url(ph_k, 1024, 768, u, sizeof(u));
    char *buf = NULL;
    int len = 0;
    int st = download_image(u, &buf, &len);
    if (st == 200 && buf && len > 100 && (uint8_t)buf[0] == 0xFF && (uint8_t)buf[1] == 0xD8)
    {
        mkdir("/sd/pictures", 0775);
        mkdir("/sd/pictures/web", 0775);
        snprintf(path, sizeof(path), "/sd/pictures/web/web_%08lX.jpg", (unsigned long)web_hash(gres[ph_k].thumb));
        FILE *f = fopen(path, "wb");
        bool ok = f && fwrite(buf, 1, len, f) == (size_t)len;
        if (f) fclose(f);
        toast(ok ? "Saved! Media Player > Pictures > web" : "Can't write on the SD card");
    }
    else toast("Can't download this picture");
    free(buf);
}

static void grid_keep_visible(void)
{
    int row = g_sel / 3;
    if (row < g_top) g_top = row;
    if (row >= g_top + GRID_ROWS) g_top = row - GRID_ROWS + 1;
    // near the end: ask Bing for more
    if (g_more && row >= (gres_n - 1) / 3 - 1)
    {
        int iy = TOP_Y + GRID_ROWS * (TILE_H + 4);
        gfx_rect(0, iy, SCREEN_W, 28, C_BG);
        gfx_text(6, iy + 6, "Loading more pictures...", F_SMALL, C_MUTED, 0);
        lcd_flush();
        grid_fetch();
    }
}

static void grid_input(input_event_t ev)
{
    if (ev == EV_LEFT && g_sel > 0) { g_sel--; snd_move(); grid_keep_visible(); }
    if (ev == EV_RIGHT && g_sel < gres_n - 1) { g_sel++; snd_move(); grid_keep_visible(); }
    if (ev == EV_DOWN || ev == EV_OPTION)
    {
        if (g_sel + 3 < gres_n) g_sel += 3;
        else if (g_sel / 3 < (gres_n - 1) / 3) g_sel = gres_n - 1;
        else return;
        snd_move();
        grid_keep_visible();
    }
    if (ev == EV_UP)
    {
        if (g_sel >= 3) { g_sel -= 3; snd_move(); grid_keep_visible(); }
        else { tab_focus = true; tab_sel = TAB_IMAGES; snd_move(); }
    }
    g_last_sel = g_sel;
    if (ev == EV_SELECT && g_sel < gres_n) { snd_select(); view = V_PHOTO; photo_load(g_sel); }
}

static void photo_input(input_event_t ev)
{
    if (ev == EV_LEFT || ev == EV_RIGHT)
    {
        int k = ph_k + (ev == EV_RIGHT ? 1 : -1);
        if (k < 0 || k >= gres_n) return;
        snd_move();
        g_sel = g_last_sel = k;
        grid_keep_visible();
        photo_load(k);
    }
    if (ev == EV_SELECT && gres[ph_k].page && gres[ph_k].page[0])
    {
        snd_select();
        char u[512];
        strlcpy(u, gres[ph_k].page, sizeof(u));
        free(ph.px);
        ph.px = NULL;
        open_url(u, true);   // (C on that page comes back to the pictures)
        return;
    }
    if (ev == EV_OPTION) { snd_select(); photo_save(); }
    if (ev == EV_STOP || ev == EV_START) { snd_back(); free(ph.px); ph.px = NULL; view = V_GRID; }
}

// News: Bing's news cards -> a simple page (title link, newspaper, a few lines)
static int news_cat(char *o, int n, int cap, const char *s, int len)
{
    for (int i = 0; i < len && n < cap - 1; i++)
    {
        if ((uint8_t)s[i] == 0xC2 && i + 1 < len && (uint8_t)s[i + 1] == 0xAD) { i++; continue; }
        o[n++] = s[i] == '\n' || s[i] == '\r' ? ' ' : s[i];
    }
    o[n] = 0;
    return n;
}

// the value of attribute name="..." between p and end (still HTML-escaped)
static int news_attr(const char *p, const char *end, const char *name, const char **v)
{
    char k[24];
    snprintf(k, sizeof(k), " %s=\"", name);
    const char *a = strstr(p, k);
    if (!a || a > end) return 0;
    a += strlen(k);
    const char *e = strchr(a, '"');
    if (!e) return 0;
    *v = a;
    return e - a;
}

static int news_parse(const char *h, char *o, int n, int cap, int *count)
{
    const char *p = h;
    while ((p = strstr(p, "class=\"news-card newsitem")) && n < cap - 3000)
    {
        const char *next = strstr(p + 10, "class=\"news-card newsitem");
        const char *end = next ? next : p + strlen(p);
        const char *tag_close = strchr(p, '>');
        const char *t, *u, *a;
        int tl = news_attr(p, tag_close, "data-title", &t), ul = news_attr(p, tag_close, "data-url", &u);
        int al = news_attr(p, tag_close, "data-author", &a);
        p = end;
        if (!tl || !ul) continue;
        n = news_cat(o, n, cap, "<p><a href=\"", 12);
        n = news_cat(o, n, cap, u, ul);
        n = news_cat(o, n, cap, "\"><b>", 5);
        n = news_cat(o, n, cap, t, tl);
        n = news_cat(o, n, cap, "</b></a><br>", 12);
        if (al) { n = news_cat(o, n, cap, "<font size=1>", 13); n = news_cat(o, n, cap, a, al); n = news_cat(o, n, cap, "</font><br>", 11); }
        const char *sd = strstr(tag_close, "class=\"snippet\"");
        if (sd && sd < end && (sd = strchr(sd, '>')))
        {
            const char *se = strstr(sd, "</div>");
            if (se && se < end) n = news_cat(o, n, cap, sd + 1, se - sd - 1 < 400 ? se - sd - 1 : 400);
        }
        n = news_cat(o, n, cap, "</p>", 4);
        (*count)++;
    }
    return n;
}

static void news_open(void)
{
    char q[128], e[300], u[512];
    search_tab_of(page_url, q, sizeof(q));
    const char *f = strstr(page_url, "&first=");
    int first = f ? atoi(f + 7) : 1;
    if (first < 1) first = 1;
    snprintf(status, sizeof(status), "Looking for news about %.60s", q);
    draw_browser(true);
    lcd_flush();
    url_encode(q, e, sizeof(e));
    int cap = 48 * 1024, n = 0, count = 0;
    char *o = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
    if (!o) return;
    n = snprintf(o, cap, "<title>News</title>");
    page_loading = true;
    for (int round = 0; round < 2; round++)   // Bing gives about 6 at a time: ask twice
    {
        char *html = NULL;
        int len = 0, before = count;
        snprintf(u, sizeof(u), "https://www.bing.com/news/infinitescrollajax?q=%s&InfiniteScroll=1&first=%d&adlt=strict", e, first);
        int st = download(u, &html, &len, NULL, 0, NULL, 0);
        if (st == 200 && html) n = news_parse(html, o, n, cap, &count);
        free(html);
        if (count == before) break;
        first += count - before;
    }
    page_loading = false;
    if (count)
    {
        char more[400];
        snprintf(more, sizeof(more), "<p><a href=\"about:news?q=%s&first=%d\">More news &gt;</a></p>", e, first);
        n = news_cat(o, n, cap, more, strlen(more));
    }
    else
    {
        static const char *none = "<h2>No news found</h2><p>Try other words, or check the WiFi.</p><a href='about:home'>Home</a>";
        n = news_cat(o, n, cap, none, strlen(none));
    }
    show_html(o, n, false);
    free(o);
}

// the tabs are chosen: left / right = which one, click = open it
static void tab_input(input_event_t ev)
{
    if (ev == EV_LEFT && tab_sel > 0) { tab_sel--; snd_move(); }
    if (ev == EV_RIGHT && tab_sel < TAB_N - 1) { tab_sel++; snd_move(); }
    if (ev == EV_DOWN || ev == EV_STOP)
    {
        tab_focus = false;
        snd_move();
        if (view == V_PAGE) first_visible_link();
    }
    if (ev == EV_SELECT)
    {
        snd_select();
        tab_focus = false;
        char q[128], u[512];
        int cur = search_tab_of(page_url, q, sizeof(q));
        if (tab_sel != cur && cur >= 0)
        {
            search_url(tab_sel, q, u, sizeof(u));
            open_url(u, true);
        }
        else if (view == V_PAGE) first_visible_link();
    }
}

// ------------------------------------------------------------------ the app

static void menu(void)
{
    static const char *items[] = {"Search the web", "Home", "Make this page simpler", "Reload", "Go to a website",
                                  "Clear saved pictures + pages", "Close the menu"};
    int sel = 0, n = 7;
    while (1)
    {
        if (at_home) draw_home();
        else if (view == V_GRID) draw_grid();
        else if (view == V_PHOTO) draw_photo();
        else draw_browser(false);
        gfx_round_rect(40, 40, 240, 30 + n * 22, 12, C_CARD);
        gfx_text_center(SCREEN_W / 2, 46, "MENU", F_BOLD_S, C_ACCENT);
        for (int i = 0; i < n; i++)
        {
            int y = 66 + i * 22;
            if (i == sel) gfx_round_rect(46, y - 2, 228, 20, 6, C_ACCENT);
            gfx_text(56, y, items[i], F_SMALL, i == sel ? C_SEL_TEXT : C_TEXT, 0);
        }
        lcd_flush();
        input_event_t ev = get_input();
        if (ev == EV_UP) { sel = (sel + n - 1) % n; snd_move(); }
        if (ev == EV_DOWN) { sel = (sel + 1) % n; snd_move(); }
        if (ev == EV_STOP || ev == EV_START) return;
        if (ev == EV_SELECT)
        {
            snd_select();
            char u[600];
            switch (sel)
            {
            case 0: special("about:search"); break;
            case 1: open_url("about:home", true); break;
            case 2:
                if (!strncmp(page_url, "http", 4) && !strstr(page_url, "frogfind.com"))
                {
                    snprintf(u, sizeof(u), "http://frogfind.com/read.php?a=%s", page_url);
                    open_url(u, true);
                }
                else toast("This page is already simple");
                break;
            case 3:
                if (!at_home) { char again[512]; strlcpy(again, page_url, sizeof(again)); force_reload = true; open_url(again, false); }
                break;
            case 4: special("about:url"); break;
            case 5:
            {
                char m[48];
                snprintf(m, sizeof(m), "About %d MB will be freed", webcache_mb());
                show_message("Clearing...", m, NULL, C_ACCENT, 600);
                webcache_clear();
                toast("Saved pictures + pages cleared");
                break;
            }
            }
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

static void home_click(void)
{
    if (home_row == 0) { special("about:search"); return; }
    if (home_row == 2) { char q[48]; strlcpy(q, recent[home_col], sizeof(q)); search_for(q, TAB_ALL); return; }
    switch (home_col)
    {
    case 0: special("about:wiki"); break;
    case 1:
    {
        char q[128];
        if (ask("PICTURES", "Pictures of what?", q, sizeof(q), "puppies")) search_for(q, TAB_IMAGES);
        break;
    }
    case 2: open_url("http://68k.news/", true); break;
    case 3: open_url("https://en.m.wikipedia.org/wiki/Special:Random", true); break;
    case 4: special("about:url"); break;
    }
}

static void home_move(input_event_t ev)
{
    int xs[RECENT_N], ws[RECENT_N], chips = recent_chips(xs, ws);
    int rows = chips ? 3 : 2;
    if (ev == EV_DOWN && home_row < rows - 1) { home_row++; home_col = 0; snd_move(); }
    if (ev == EV_UP && home_row > 0) { home_row--; home_col = 0; snd_move(); }
    int n = home_row == 1 ? SHORT_N : home_row == 2 ? chips : 1;
    if (ev == EV_LEFT && home_col > 0) { home_col--; snd_move(); }
    if (ev == EV_RIGHT && home_col < n - 1) { home_col++; snd_move(); }
}

void browser_app(void)
{
    text = heap_caps_malloc(MAX_TEXT, MALLOC_CAP_SPIRAM);
    link_of = heap_caps_malloc(MAX_TEXT * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    head_of = heap_caps_malloc(MAX_TEXT, MALLOC_CAP_SPIRAM);
    if (!text || !link_of || !head_of)
    {
        show_message("Browser", "Not enough memory", NULL, C_RED, 2000);
        exit_to_bootmenu();
    }
    if (!wait_for_wifi("BROWSER")) exit_to_bootmenu();
    img_mx = xSemaphoreCreateMutex();
    // (WiFi + https use most of the fast memory: if there is no room, the task's stack goes in PSRAM)
    if (xTaskCreatePinnedToCore(img_task, "webimg", 12288, NULL, 3, NULL, 0) != pdPASS &&
        xTaskCreatePinnedToCoreWithCaps(img_task, "webimg", 12288, NULL, 3, NULL, 0, MALLOC_CAP_SPIRAM) != pdPASS)
        ESP_LOGE(TAG, "no memory for the picture task: pages show without pictures");
    ESP_LOGI(TAG, "picture task started, free internal %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    recent_load();
    webcache_tidy();   // the saved pictures + pages stay under 50 MB
    go_home();
    while (1)
    {
        if (!net_connected() && !wait_for_wifi("BROWSER")) exit_to_bootmenu();
        if (at_home)
        {
            draw_home();
            draw_toast();
            lcd_flush();
            input_event_t ev = get_input();
            home_move(ev);
            if (ev == EV_SELECT) { snd_select(); home_click(); }
            if (ev == EV_START) { snd_select(); menu(); }
            if (ev == EV_STOP) { snd_back(); exit_to_bootmenu(); }
            vTaskDelay(pdMS_TO_TICKS(15));
            continue;
        }
        if (img_new)
        {
            xSemaphoreTake(img_mx, portMAX_DELAY);
            img_new = false;
            if (view == V_PAGE) relayout_keep();
            xSemaphoreGive(img_mx);
        }
        if (view == V_PHOTO) draw_photo();
        else if (view == V_GRID) draw_grid();
        else draw_browser(false);
        draw_toast();
        lcd_flush();
        input_event_t ev = get_input();
        if (view == V_PHOTO)
        {
            photo_input(ev);
            vTaskDelay(pdMS_TO_TICKS(15));
            continue;
        }
        if (tab_focus)
        {
            tab_input(ev);
            if (ev == EV_START) { snd_select(); menu(); }
            vTaskDelay(pdMS_TO_TICKS(15));
            continue;
        }
        if (view == V_GRID)
        {
            grid_input(ev);
            if (ev != EV_START && ev != EV_STOP) ev = EV_NONE;   // (the grid used the rest)
        }
        if (ev == EV_DOWN) move_down();
        if (ev == EV_UP)
        {
            int s0 = sel_link, t0 = top_line, tab = search_tab_of(page_url, NULL, 0);
            move_up();
            if (tab >= 0 && s0 == sel_link && t0 == top_line) { tab_focus = true; tab_sel = tab; sel_link = -1; snd_move(); }   // at the top: the tabs
        }
        if (ev == EV_RIGHT || ev == EV_OPTION) { scroll_by(VIS_LINES - 1); first_visible_link(); snd_move(); }   // page down
        if (ev == EV_LEFT) { scroll_by(-(VIS_LINES - 1)); first_visible_link(); snd_move(); }                   // page up
        if (ev == EV_SELECT && sel_link >= 0)
        {
            snd_select();
            char u[512];
            strlcpy(u, links[sel_link].href, sizeof(u));
            open_url(u, true);
        }
        if (ev == EV_START) { snd_select(); menu(); }
        if (ev == EV_STOP)
        {
            snd_back();
            if (hist_n > 0) { char u[512]; strlcpy(u, history[--hist_n], sizeof(u)); open_url(u, false); }
            else go_home();
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}
