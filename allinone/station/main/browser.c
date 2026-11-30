// Browser: a simple text web browser. It downloads a page (http / https), turns the HTML into plain text
// with links, and shows it. Search goes through FrogFind (made for old computers: simple pages) or
// DuckDuckGo Lite.
// Made simple:
//   home = 5 big buttons (search, Wikipedia, surprise, news, website)
//   on a page: up / down = go to the next link (it scrolls by itself)   left / right = page up / down
//              click = open the link   B = back   START = menu
#include "station.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "sfx.h"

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

typedef struct { int start, end; char *href; } link_t;
typedef struct { int start, len; } line_t;

static char *text;              // the page as plain text
static int text_len;
static int16_t *link_of;        // for every character: which link (-1 = none)
static uint8_t *head_of;        // for every character: 1 = heading (bold)
static link_t links[MAX_LINKS];
static int16_t link_line[MAX_LINKS];   // the line where each link starts
static int link_count;
static bool at_home;
static int home_sel;
static line_t lines[MAX_LINES];
static int line_count;
static char title[96];
static char page_url[512];
static char history[HISTORY][512];
static int hist_n;
static char status[96];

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
static int download_one(const char *url, dl_t *d);
static int download(const char *url, char **out, int *len, char *final_url, int final_len, char *ctype, int ctype_len)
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
        st = download_one(cur, &d);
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

static int download_one(const char *url, dl_t *dp)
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
    esp_http_client_set_header(h, "Accept", "text/html,text/plain;q=0.9,*/*;q=0.5");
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

static int cur_link = -1, in_head = 0, last_nl = 2;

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
    head_of[text_len] = in_head > 0;
    text[text_len++] = c;
}

static void put_str(const char *s) { while (*s) put_char(*s++); }

static void put_utf8(unsigned cp)
{
    // common symbols the font doesn't have -> simple ones
    switch (cp)
    {
    case 160: put_char(' '); return;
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
}

// &amp; &#233; &#x2019; ... -> characters. returns how many bytes were used
static int entity(const char *s)
{
    static const struct { const char *n; unsigned cp; } E[] = {
        {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}, {"nbsp", 160}, {"mdash", 8212},
        {"ndash", 8211}, {"rsquo", 8217}, {"lsquo", 8216}, {"rdquo", 8221}, {"ldquo", 8220}, {"hellip", 8230},
        {"copy", 169}, {"reg", 174}, {"deg", 176}, {"eacute", 233}, {"egrave", 232}, {"euml", 235}, {"auml", 228},
        {"ouml", 246}, {"uuml", 252}, {"iuml", 239}, {"ccedil", 231}, {"middot", 183}, {"bull", 8226}, {"times", 215},
        {"euro", 8364}, {"laquo", 171}, {"raquo", 187},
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

static void parse_html(const char *html, int len, bool plain)
{
    text_len = 0;
    link_count = 0;
    cur_link = -1;
    in_head = 0;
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
            const char *close = memchr(t, '>', end - t);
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
            else if (!strcmp(name, "td") || !strcmp(name, "th")) put_str("  ");
            else if (!strcmp(name, "pre")) { pre = !closing; put_char('\n'); }
            else if (!strcmp(name, "img") && !closing)
            {
                char alt[64];
                if (attr(t, close, "alt", alt, sizeof(alt)) && alt[0] && strlen(alt) < 40) { put_str("["); put_str(alt); put_str("]"); }
            }
            else if (!strcmp(name, "input") && !closing)
            {
                char v[48];
                if (attr(t, close, "value", v, sizeof(v)) && v[0]) { put_str("["); put_str(v); put_str("]"); }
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

static void layout(void)
{
    line_count = 0;
    int i = 0;
    while (i < text_len && line_count < MAX_LINES)
    {
        int start = i, last_space = -1, w = 0;
        while (i < text_len && text[i] != '\n')
        {
            // measure word by word
            int j = i;
            while (j < text_len && text[j] != ' ' && text[j] != '\n') j++;
            int ww = span_width(i, j - i + (j < text_len && text[j] == ' '), head_of[i] ? F_BOLD_S : F_SMALL);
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
        lines[line_count].start = start;
        lines[line_count].len = i - start;
        line_count++;
        if (i < text_len && text[i] == '\n') i++;
    }
}

// ------------------------------------------------------------------ drawing

static int top_line, sel_link = -1;

static void draw_browser(bool loading)
{
    gfx_clear(C_BG);
    gfx_rect(0, 0, SCREEN_W, 40, C_HEADER);
    gfx_text(6, 2, title[0] ? title : "Browser", F_BOLD_S, C_WHITE, 280);
    gfx_round_rect(4, 19, SCREEN_W - 8, 18, 8, C_CARD);
    gfx_text(10, 21, page_url[0] ? page_url : "about:home", F_SMALL, C_MUTED, SCREEN_W - 40);
    if (net_connected()) wifi_bars(SCREEN_W - 24, 2, net_rssi(), C_ACCENT, C_LINE);
    if (loading)
    {
        draw_spinner(SCREEN_W / 2, 110, 16, C_ACCENT);
        gfx_text_center(SCREEN_W / 2, 140, status, F_SMALL, C_MUTED);
        draw_footer("Loading...");
        return;
    }
    char tmp[256];
    for (int k = 0; k < VIS_LINES && top_line + k < line_count; k++)
    {
        const line_t *ln = &lines[top_line + k];
        int y = TOP_Y + k * LINE_H, x = TEXT_X;
        int i = ln->start, end = ln->start + ln->len;
        while (i < end)
        {
            int l = link_of[i], hd = head_of[i], j = i;
            while (j < end && link_of[j] == l && head_of[j] == hd) j++;
            int n = j - i < 255 ? j - i : 255;
            memcpy(tmp, text + i, n);
            tmp[n] = 0;
            const font_t *f = hd ? F_BOLD_S : F_SMALL;
            uint16_t col = l >= 0 ? (l == sel_link ? C_SEL_TEXT : C_BLUE) : hd ? C_WHITE : C_TEXT;
            int w = gfx_text_width(tmp, f);
            if (l >= 0 && l == sel_link) gfx_round_rect(x - 2, y, w + 4, LINE_H, 4, C_ACCENT);
            int nx = gfx_text(x, y, tmp, f, col, 0);
            if (l >= 0 && l != sel_link) gfx_rect(x, y + LINE_H - 2, nx - x, 1, HEX(0x3A6EA8));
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
    draw_footer(sel_link >= 0 ? "^v: move   click: open   B: back   START: menu" : "^v: move   </>: page   B: back   START: menu");
}

// ------------------------------------------------------------------ home: big buttons

static const struct { const char *t, *s; uint16_t c; } HOME[] = {
    {"Search the web", "Type what you want to find", C_ACCENT},
    {"Wikipedia", "Look up anything", C_WHITE},
    {"Surprise me!", "A random Wikipedia page", C_PURPLE},
    {"News", "Simple world news", C_ORANGE},
    {"Go to a website", "Type an address, like nasa.gov", C_BLUE},
};
#define HOME_N 5

static void draw_home(void)
{
    gfx_clear(C_BG);
    draw_header("BROWSER", C_BLUE);
    for (int i = 0; i < HOME_N; i++)
    {
        int y = 28 + i * 38;
        bool s = i == home_sel;
        if (s) gfx_round_rect(5, y - 1, SCREEN_W - 10, 36, 10, C_ACCENT);
        gfx_round_rect(7, y + 1, SCREEN_W - 14, 32, 9, s ? C_CARD2 : C_CARD);
        int cx = 28, cy = y + 17;
        uint16_t c = HOME[i].c;
        gfx_circle(cx, cy, 12, c);
        if (i == 0)
        {   // magnifying glass
            gfx_circle(cx - 2, cy - 2, 6, C_BG);
            gfx_circle(cx - 2, cy - 2, 3, c);
            gfx_triangle(cx + 1, cy + 3, cx + 3, cy + 1, cx + 8, cy + 6, C_BG);
            gfx_triangle(cx + 1, cy + 3, cx + 8, cy + 6, cx + 6, cy + 8, C_BG);
        }
        else if (i == 4)
        {   // globe
            gfx_circle(cx, cy, 8, C_BG);
            gfx_circle(cx, cy, 6, c);
            gfx_rect(cx - 7, cy - 1, 15, 2, C_BG);
            gfx_rect(cx - 1, cy - 7, 2, 15, C_BG);
        }
        else gfx_text_center(cx, cy - 8, i == 1 ? "W" : i == 2 ? "?" : "N", F_BOLD, C_BG);
        gfx_text(48, y + 3, HOME[i].t, F_BOLD, s ? C_WHITE : C_TEXT, 0);
        gfx_text(48, y + 19, HOME[i].s, F_SMALL, C_MUTED, SCREEN_W - 60);
    }
    draw_footer("^v: choose   click: open   B: exit");
}

// ------------------------------------------------------------------ pages

static void free_page(void)
{
    for (int i = 0; i < link_count; i++) free(links[i].href);
    link_count = 0;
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
    parse_html(html, len, plain);
    layout();
    // where every link starts (links are in text order, so one walk is enough)
    for (int i = 0, l = 0; i < link_count; i++)
    {
        while (l < line_count - 1 && links[i].start >= lines[l].start + lines[l].len) l++;
        link_line[i] = l;
    }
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
    url_encode(q, e, sizeof(e));
    snprintf(u, sizeof(u), fmt, e);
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
}

static void open_url(const char *url, bool remember)
{
    if (!strncmp(url, "about:", 6) && strcmp(url, "about:home"))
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
    strlcpy(page_url, url, sizeof(page_url));
    snprintf(status, sizeof(status), "Loading %.80s", url);
    draw_browser(true);
    lcd_flush();
    char *html = NULL, ctype[48] = "", final[512] = "";
    int len = 0;
    int st = download(url, &html, &len, final, sizeof(final), ctype, sizeof(ctype));
    if (final[0]) strlcpy(page_url, final, sizeof(page_url));
    if (st == 200 && html && (!ctype[0] || strstr(ctype, "html") || strstr(ctype, "text") || strstr(ctype, "xml")))
        show_html(html, len, ctype[0] && !strstr(ctype, "html") && !strstr(ctype, "xml"));
    else
    {
        // a friendly page with buttons: try the simple version (FrogFind cleans the page up) / home
        static char msg[1600];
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

// ------------------------------------------------------------------ the app

static void menu(void)
{
    static const char *items[] = {"Search the web", "Home", "Make this page simpler", "Reload", "Go to a website",
                                  "Close the menu"};
    int sel = 0, n = 6;
    while (1)
    {
        if (at_home) draw_home();
        else draw_browser(false);
        gfx_round_rect(40, 50, 240, 30 + n * 22, 12, C_CARD);
        gfx_text_center(SCREEN_W / 2, 56, "MENU", F_BOLD_S, C_ACCENT);
        for (int i = 0; i < n; i++)
        {
            int y = 76 + i * 22;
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
                if (!at_home) { char again[512]; strlcpy(again, page_url, sizeof(again)); open_url(again, false); }
                break;
            case 4: special("about:url"); break;
            }
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

static void home_click(int i)
{
    switch (i)
    {
    case 0: special("about:search"); break;
    case 1: special("about:wiki"); break;
    case 2: open_url("https://en.m.wikipedia.org/wiki/Special:Random", true); break;
    case 3: open_url("http://68k.news/", true); break;
    case 4: special("about:url"); break;
    }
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
            if (ev == EV_UP) { home_sel = (home_sel + HOME_N - 1) % HOME_N; snd_move(); }
            if (ev == EV_DOWN) { home_sel = (home_sel + 1) % HOME_N; snd_move(); }
            if (ev == EV_SELECT) { snd_select(); home_click(home_sel); }
            if (ev == EV_START) { snd_select(); menu(); }
            if (ev == EV_STOP) { snd_back(); exit_to_bootmenu(); }
            vTaskDelay(pdMS_TO_TICKS(15));
            continue;
        }
        draw_browser(false);
        draw_toast();
        lcd_flush();
        input_event_t ev = get_input();
        if (ev == EV_DOWN) move_down();
        if (ev == EV_UP) move_up();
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
