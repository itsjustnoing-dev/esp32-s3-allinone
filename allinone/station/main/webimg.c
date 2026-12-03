// Pictures on web pages + the browser's SD card memory: see webimg.h
#include "webimg.h"
#include "station.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>
#include <dirent.h>
#include <errno.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_jpeg_dec.h"
#include "pngle/pngle.h"
#include "gifdec/gifdec.h"

static const char *TAG = "webimg";

#define DIR_       "/sd/browser"
#define PAGES      "/sd/browser/pages"
#define INDEX      "/sd/browser/index.txt"
#define MAX_MB     50                 // the folder may grow to this
#define AFTER_MB   40                 // ...then the oldest files go until it is this small
#define PAGE_KEEP  (24 * 3600)        // a saved page is used for 1 day

uint32_t web_hash(const char *s)
{
    uint32_t h = 2166136261u;
    while (*s) { h ^= (uint8_t)*s++; h *= 16777619u; }
    return h;
}

static void thb_path(const char *url, char *out, int len) { snprintf(out, len, DIR_ "/%08lX.thb", (unsigned long)web_hash(url)); }
static void page_path(const char *url, char *out, int len) { snprintf(out, len, PAGES "/%08lX.htm", (unsigned long)web_hash(url)); }

// the SD card (it's on the camera board): mounted the first time it's needed, tried only once
static bool sd_here(void)
{
    static int tried;
    if (sd_ok()) return true;
    if (tried) return false;
    tried = 1;
    bool ok = sd_mount();
    ESP_LOGI(TAG, "SD card %s", ok ? "ready: pictures + pages are saved in /sd/browser" : "not found: nothing is saved");
    return ok;
}

static void remember(const char *path, long size)
{
    FILE *f = fopen(INDEX, "a");
    if (!f) return;
    fprintf(f, "%s %ld\n", path + strlen(DIR_) + 1, size);
    fclose(f);
}

// ------------------------------------------------------------------ the .thb files

typedef struct __attribute__((packed)) { char magic[4]; uint16_t w, h; } thb_head_t;

bool webimg_cached(const char *url, webimg_t *out)
{
    if (!sd_here()) return false;
    char p[64];
    thb_path(url, p, sizeof(p));
    FILE *f = fopen(p, "rb");
    if (!f) return false;
    thb_head_t hd;
    bool ok = false;
    if (fread(&hd, sizeof(hd), 1, f) == 1 && !memcmp(hd.magic, "THBW", 4) && hd.w && hd.h && hd.w <= 320 && hd.h <= 320)
    {
        out->px = heap_caps_malloc(hd.w * hd.h * 2, MALLOC_CAP_SPIRAM);
        if (out->px && fread(out->px, 2, hd.w * hd.h, f) == (size_t)(hd.w * hd.h))
        {
            out->w = hd.w;
            out->h = hd.h;
            ok = true;
        }
        else { free(out->px); out->px = NULL; }
    }
    fclose(f);
    return ok;
}

static void thb_save(const char *url, const webimg_t *im)
{
    if (!sd_here()) return;
    mkdir(DIR_, 0775);
    char p[64];
    thb_path(url, p, sizeof(p));
    FILE *f = fopen(p, "wb");
    if (!f) { ESP_LOGW(TAG, "can't save %s (error %d)", p, errno); return; }
    thb_head_t hd = {.magic = {'T', 'H', 'B', 'W'}, .w = im->w, .h = im->h};
    fwrite(&hd, sizeof(hd), 1, f);
    fwrite(im->px, 2, im->w * im->h, f);
    fclose(f);
    remember(p, sizeof(hd) + im->w * im->h * 2);
}

// ------------------------------------------------------------------ shrinking

// the size it gets on the screen: as big as it fits, never bigger than it is
static void fit(int w, int h, int max_w, int max_h, int *tw, int *th_)
{
    float s = 1.0f;
    if (w > max_w) s = (float)max_w / w;
    if (h * s > max_h) s = (float)max_h / h;
    *tw = (int)(w * s + 0.5f);
    *th_ = (int)(h * s + 0.5f);
    if (*tw < 1) *tw = 1;
    if (*th_ < 1) *th_ = 1;
}

// colors added up per screen pixel, then divided: a smooth shrink
typedef struct { uint32_t *acc; int w, h, tw, th; unsigned bg; } shrink_t;

static bool shrink_begin(shrink_t *s, int w, int h, int max_w, int max_h)
{
    s->w = w; s->h = h;
    fit(w, h, max_w, max_h, &s->tw, &s->th);
    s->acc = heap_caps_calloc(s->tw * s->th * 4, sizeof(uint32_t), MALLOC_CAP_SPIRAM);
    s->bg = th.light ? 0xF1F4F9 : 0x0B0F17;   // see-through parts get the page color
    return s->acc != NULL;
}

static inline void shrink_add(shrink_t *s, int x, int y, int r, int g, int b, int a)
{
    if (a < 255)
    {
        r = (r * a + ((s->bg >> 16) & 255) * (255 - a)) / 255;
        g = (g * a + ((s->bg >> 8) & 255) * (255 - a)) / 255;
        b = (b * a + (s->bg & 255) * (255 - a)) / 255;
    }
    uint32_t *p = &s->acc[((y * s->th / s->h) * s->tw + x * s->tw / s->w) * 4];
    p[0] += r; p[1] += g; p[2] += b; p[3]++;
}

static bool shrink_end(shrink_t *s, webimg_t *out)
{
    out->px = heap_caps_malloc(s->tw * s->th * 2, MALLOC_CAP_SPIRAM);
    if (!out->px) { free(s->acc); return false; }
    for (int i = 0; i < s->tw * s->th; i++)
    {
        uint32_t *p = &s->acc[i * 4];
        uint32_t n = p[3] ? p[3] : 1;
        int r = p[0] / n, g = p[1] / n, b = p[2] / n;
        out->px[i] = RGB(r, g, b);
    }
    out->w = s->tw;
    out->h = s->th;
    free(s->acc);
    return true;
}

// ------------------------------------------------------------------ JPEG / PNG / GIF

static bool from_jpeg(const uint8_t *d, int n, int max_w, int max_h, webimg_t *out)
{
    jpeg_dec_config_t cfg = DEFAULT_JPEG_DEC_CONFIG();
    cfg.output_type = JPEG_PIXEL_FORMAT_RGB888;
    jpeg_dec_handle_t dec;
    jpeg_dec_header_info_t hi;
    if (jpeg_dec_open(&cfg, &dec) != JPEG_ERR_OK) return false;
    jpeg_dec_io_t io = {.inbuf = (uint8_t *)d, .inbuf_len = n};
    bool hdr = jpeg_dec_parse_header(dec, &io, &hi) == JPEG_ERR_OK;
    jpeg_dec_close(dec);
    if (!hdr || !hi.width || !hi.height) return false;
    int tw, th_;
    fit(hi.width, hi.height, max_w, max_h, &tw, &th_);
    // let the decoder shrink by 2, 4 or 8 first (much less memory)
    int sw = hi.width, sh = hi.height, k = 1;
    while (k < 8 && sw / (k * 2) >= tw && sh / (k * 2) >= th_ && ((sw / (k * 2)) & ~7) && ((sh / (k * 2)) & ~7)) k *= 2;
    if (k > 1)
    {
        cfg.scale.width = (sw / k) & ~7;
        cfg.scale.height = (sh / k) & ~7;
        sw = cfg.scale.width;
        sh = cfg.scale.height;
    }
    if ((long)sw * sh > 1400L * 1000) return false;   // too big to unpack here
    uint8_t *rgb = jpeg_calloc_align(sw * sh * 3, 16);
    bool ok = false;
    if (rgb && jpeg_dec_open(&cfg, &dec) == JPEG_ERR_OK)
    {
        io = (jpeg_dec_io_t){.inbuf = (uint8_t *)d, .inbuf_len = n, .outbuf = rgb};
        if (jpeg_dec_parse_header(dec, &io, &hi) == JPEG_ERR_OK && jpeg_dec_process(dec, &io) == JPEG_ERR_OK)
        {
            shrink_t s;
            if (shrink_begin(&s, sw, sh, max_w, max_h))
            {
                for (int y = 0; y < sh; y++)
                    for (int x = 0; x < sw; x++)
                    {
                        const uint8_t *p = rgb + (y * sw + x) * 3;
                        shrink_add(&s, x, y, p[0], p[1], p[2], 255);
                    }
                ok = shrink_end(&s, out);
            }
        }
        jpeg_dec_close(dec);
    }
    if (rgb) jpeg_free_align(rgb);
    return ok;
}

typedef struct { shrink_t s; int max_w, max_h; bool started, failed; } png_job_t;

static void png_init(pngle_t *p, uint32_t w, uint32_t h)
{
    png_job_t *j = pngle_get_user_data(p);
    if ((long)w * h > 4000L * 4000 || !shrink_begin(&j->s, w, h, j->max_w, j->max_h)) j->failed = true;
    else j->started = true;
}

static void png_pixel(pngle_t *p, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint8_t rgba[4])
{
    png_job_t *j = pngle_get_user_data(p);
    if (!j->started) return;
    for (uint32_t yy = y; yy < y + h && yy < (uint32_t)j->s.h; yy++)
        for (uint32_t xx = x; xx < x + w && xx < (uint32_t)j->s.w; xx++)
            shrink_add(&j->s, xx, yy, rgba[0], rgba[1], rgba[2], rgba[3]);
}

static bool from_png(const uint8_t *d, int n, int max_w, int max_h, webimg_t *out)
{
    pngle_t *p = pngle_new();
    if (!p) return false;
    png_job_t j = {.max_w = max_w, .max_h = max_h};
    pngle_set_user_data(p, &j);
    pngle_set_init_callback(p, png_init);
    pngle_set_draw_callback(p, png_pixel);
    int pos = 0;
    while (pos < n && !j.failed)
    {
        int fed = pngle_feed(p, d + pos, n - pos > 1024 ? 1024 : n - pos);
        if (fed <= 0) break;
        pos += fed;
    }
    pngle_destroy(p);
    if (!j.started) return false;
    if (j.failed || pos < n) { free(j.s.acc); return false; }
    return shrink_end(&j.s, out);
}

static bool from_gif(const uint8_t *d, int n, int max_w, int max_h, webimg_t *out)
{
    // the GIF reader wants a file: put it on the SD card for a moment
    if (!sd_here()) return false;
    mkdir(DIR_, 0775);
    const char *tmp = DIR_ "/tmp.gif";
    FILE *f = fopen(tmp, "wb");
    if (!f) return false;
    fwrite(d, 1, n, f);
    fclose(f);
    bool ok = false;
    gd_GIF *g = gd_open_gif(tmp);
    if (g)
    {
        uint8_t *rgb = heap_caps_malloc(g->width * g->height * 3, MALLOC_CAP_SPIRAM);
        shrink_t s;
        if (rgb && gd_get_frame(g) > 0 && shrink_begin(&s, g->width, g->height, max_w, max_h))
        {
            gd_render_frame(g, rgb);
            for (int y = 0; y < g->height; y++)
                for (int x = 0; x < g->width; x++)
                {
                    const uint8_t *p = rgb + (y * g->width + x) * 3;
                    shrink_add(&s, x, y, p[0], p[1], p[2], 255);
                }
            ok = shrink_end(&s, out);
        }
        free(rgb);
        gd_close_gif(g);
    }
    unlink(tmp);
    return ok;
}

bool webimg_get(const char *url, int max_w, int max_h, web_dl_fn dl, webimg_t *out)
{
    out->px = NULL;
    if (webimg_cached(url, out)) return true;
    char *buf = NULL;
    int len = 0;
    int st = dl(url, &buf, &len);
    bool ok = false;
    if (st == 200 && buf && len > 8)
    {
        const uint8_t *b = (const uint8_t *)buf;
        if (b[0] == 0xFF && b[1] == 0xD8) ok = from_jpeg(b, len, max_w, max_h, out);
        else if (!memcmp(b, "\x89PNG", 4)) ok = from_png(b, len, max_w, max_h, out);
        else if (!memcmp(b, "GIF8", 4)) ok = from_gif(b, len, max_w, max_h, out);
        // (WEBP, SVG... can't be shown: the page shows a little picture box instead)
    }
    free(buf);
    if (ok) thb_save(url, out);
    ESP_LOGI(TAG, "%s: %s", url, ok ? "ok" : "can't show");
    return ok;
}

// ------------------------------------------------------------------ pages

bool webpage_get(const char *url, char **html, int *len, char *final_url, int final_len, char *ctype, int ctype_len)
{
    if (!sd_here()) return false;
    char p[64];
    page_path(url, p, sizeof(p));
    FILE *f = fopen(p, "rb");
    if (!f) return false;
    char line[600];
    bool ok = false;
    if (fgets(line, sizeof(line), f))
    {
        long saved = atol(line);
        time_t now = time(NULL);
        bool fresh = now < 1700000000 || now - saved < PAGE_KEEP;   // (no clock yet: use it)
        char fu[600], ct[64];
        if (fresh && fgets(fu, sizeof(fu), f) && fgets(ct, sizeof(ct), f))
        {
            fu[strcspn(fu, "\r\n")] = 0;
            ct[strcspn(ct, "\r\n")] = 0;
            long start = ftell(f);
            fseek(f, 0, SEEK_END);
            long n = ftell(f) - start;
            fseek(f, start, SEEK_SET);
            if (n > 0 && n < 400 * 1024 && (*html = heap_caps_malloc(n + 1, MALLOC_CAP_SPIRAM)))
            {
                *len = fread(*html, 1, n, f);
                (*html)[*len] = 0;
                if (final_url) strlcpy(final_url, fu, final_len);
                if (ctype) strlcpy(ctype, ct, ctype_len);
                ok = true;
            }
        }
    }
    fclose(f);
    return ok;
}

void webpage_put(const char *url, const char *html, int len, const char *final_url, const char *ctype)
{
    if (!sd_here() || len <= 0) return;
    mkdir(DIR_, 0775);
    mkdir(PAGES, 0775);
    char p[64];
    page_path(url, p, sizeof(p));
    FILE *f = fopen(p, "wb");
    if (!f) { ESP_LOGW(TAG, "can't save %s (error %d)", p, errno); return; }
    fprintf(f, "%ld\n%s\n%s\n", (long)time(NULL), final_url ? final_url : url, ctype ? ctype : "");
    fwrite(html, 1, len, f);
    long size = ftell(f);
    fclose(f);
    remember(p, size);
}

// ------------------------------------------------------------------ keeping it small

typedef struct { char name[24]; long size; } ent_t;

static int read_index(ent_t **out, long *total)
{
    *out = NULL;
    *total = 0;
    FILE *f = fopen(INDEX, "r");
    if (!f) return 0;
    int n = 0, cap = 0;
    ent_t *e = NULL;
    char line[64];
    while (fgets(line, sizeof(line), f))
    {
        char name[24];
        long size;
        if (sscanf(line, "%23s %ld", name, &size) != 2) continue;
        // the same file saved again: only the newest line counts
        for (int i = 0; i < n; i++)
            if (!strcmp(e[i].name, name)) { *total -= e[i].size; memmove(&e[i], &e[i + 1], (n - i - 1) * sizeof(ent_t)); n--; break; }
        if (n == cap)
        {
            cap = cap ? cap * 2 : 256;
            ent_t *ne = heap_caps_realloc(e, cap * sizeof(ent_t), MALLOC_CAP_SPIRAM);
            if (!ne) break;
            e = ne;
        }
        strlcpy(e[n].name, name, sizeof(e[n].name));
        e[n].size = size;
        *total += size;
        n++;
    }
    fclose(f);
    *out = e;
    return n;
}

int webcache_mb(void)
{
    ent_t *e;
    long total;
    read_index(&e, &total);
    free(e);
    return (int)((total + 512 * 1024) / (1024 * 1024));
}

void webcache_tidy(void)
{
    if (!sd_here()) return;
    ent_t *e;
    long total;
    int n = read_index(&e, &total);
    if (total <= MAX_MB * 1024L * 1024)
    {
        free(e);
        return;
    }
    int k = 0;
    while (k < n && total > AFTER_MB * 1024L * 1024)   // the oldest first
    {
        char p[64];
        snprintf(p, sizeof(p), DIR_ "/%s", e[k].name);
        unlink(p);
        total -= e[k].size;
        k++;
    }
    FILE *f = fopen(INDEX, "w");
    if (f)
    {
        for (int i = k; i < n; i++) fprintf(f, "%s %ld\n", e[i].name, e[i].size);
        fclose(f);
    }
    ESP_LOGI(TAG, "cache: removed %d old files", k);
    free(e);
}

static void clear_dir(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *de;
    char p[300];
    while ((de = readdir(d)))
    {
        size_t l = strlen(de->d_name);
        if (l > 4 && (!strcasecmp(de->d_name + l - 4, ".thb") || !strcasecmp(de->d_name + l - 4, ".htm")))
        {
            snprintf(p, sizeof(p), "%s/%s", dir, de->d_name);
            unlink(p);
        }
    }
    closedir(d);
}

void webcache_clear(void)
{
    if (!sd_here()) return;
    clear_dir(DIR_);
    clear_dir(PAGES);
    unlink(INDEX);
}
