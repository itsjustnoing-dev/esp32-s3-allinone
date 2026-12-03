// Wallpapers for the home screen. The choice is saved (NVS "wp") and stays until you change it.
//   Aurora   : soft glowing color blobs, new random colors every shuffle (the default, phone style)
//   Waves    : layers of smooth waves
//   Sunset   : sky gradient, a big sun, mountains
//   Galaxy   : a night sky with a nebula and stars
//   Crystal  : low-poly triangles
//   Classic  : the plain dark background
//   Photo    : any JPG from /sd/wallpapers, /sd/pictures or /sd/pictures/camera
#include "wallpaper.h"
#include "theme.h"
#include "board.h"
#include "gfx.h"
#include "lcd.h"
#include "input.h"
#include "touch.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <strings.h>
#include <math.h>
#include <dirent.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_jpeg_dec.h"
#include "nvs.h"

#define F_SMALL (&font_DejaVu12)
#define F_BOLD  (&font_VeraBold14)
#define F_BOLDS (&font_VeraBold11)

static const char *NAMES[WP_STYLES] = {"Aurora", "Waves", "Sunset", "Galaxy", "Crystal", "Classic", "Photo"};
static int style = WP_AURORA;
static uint32_t seed = 12345;
static char photo[128];
static uint16_t *cache;
static int cache_w, cache_h, cache_style = -1;
static uint32_t cache_seed;
static bool cache_light;

// ------------------------------------------------------------------ colors

static uint32_t rng;
static uint32_t rnd32(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
static float rndf(void) { return (rnd32() & 0xFFFFFF) / 16777216.0f; }

static void hsv(float h, float s, float v, float *r, float *g, float *b)
{
    h = fmodf(h, 1.0f) * 6;
    int i = (int)h;
    float f = h - i, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
    switch (i % 6)
    {
    case 0: *r = v; *g = t; *b = p; break;
    case 1: *r = q; *g = v; *b = p; break;
    case 2: *r = p; *g = v; *b = t; break;
    case 3: *r = p; *g = q; *b = v; break;
    case 4: *r = t; *g = p; *b = v; break;
    default: *r = v; *g = p; *b = q; break;
    }
}

// float color (0..1) -> screen pixel, with a tiny ordered dither so gradients don't get stripes
static inline uint16_t px565(float r, float g, float b, int x, int y)
{
    static const float D[4] = {0.0f, 0.5f, 0.75f, 0.25f};
    float d = D[(x & 1) + ((y & 1) << 1)];
    int R = (int)(r * 31 + d), G = (int)(g * 63 + d), B = (int)(b * 31 + d);
    R = R < 0 ? 0 : R > 31 ? 31 : R;
    G = G < 0 ? 0 : G > 63 ? 63 : G;
    B = B < 0 ? 0 : B > 31 ? 31 : B;
    uint16_t v = (uint16_t)(R << 11 | G << 5 | B);
    return (uint16_t)((v >> 8) | (v << 8));   // the screen wants the bytes swapped
}

// ------------------------------------------------------------------ the styles

static void aurora(uint16_t *dst, int w, int h)
{
    // 5 big soft blobs of color on a dark base; the colors are picked around 2 random hues
    float bx[5], by[5], br[5], cr[5], cg[5], cb[5];
    float h0 = rndf(), h1 = h0 + 0.25f + rndf() * 0.5f;
    for (int i = 0; i < 5; i++)
    {
        bx[i] = rndf() * w;
        by[i] = rndf() * h;
        br[i] = (0.35f + rndf() * 0.45f) * (w > h ? w : h);
        hsv((i % 2 ? h1 : h0) + (rndf() - 0.5f) * 0.12f, 0.65f + rndf() * 0.3f, 0.75f + rndf() * 0.25f, &cr[i], &cg[i], &cb[i]);
    }
    float base[3];
    hsv(h0 + 0.5f, 0.6f, 0.12f, &base[0], &base[1], &base[2]);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
        {
            float r = base[0], g = base[1], b = base[2];
            for (int i = 0; i < 5; i++)
            {
                float dx = (x - bx[i]) / br[i], dy = (y - by[i]) / br[i];
                float k = 1.0f - (dx * dx + dy * dy);
                if (k <= 0) continue;
                k = k * k * 0.85f;   // soft edge
                r += (cr[i] - r) * k;
                g += (cg[i] - g) * k;
                b += (cb[i] - b) * k;
            }
            dst[y * w + x] = px565(r, g, b, x, y);
        }
}

static void waves(uint16_t *dst, int w, int h)
{
    float hue = rndf(), ph[6], fr[6];
    for (int i = 0; i < 6; i++) { ph[i] = rndf() * 6.28f; fr[i] = 1.2f + rndf() * 1.5f; }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
        {
            float u = (float)x / w, v = (float)y / h;
            int layer = 0;
            for (int i = 0; i < 6; i++)
            {
                float line = 0.12f + i * 0.15f + 0.05f * sinf(u * fr[i] * 6.28f + ph[i]);
                if (v > line) layer = i + 1;
            }
            float r, g, b;
            hsv(hue + layer * 0.035f, 0.55f + layer * 0.05f, 0.18f + layer * 0.12f, &r, &g, &b);
            dst[y * w + x] = px565(r, g, b, x, y);
        }
}

static void sunset(uint16_t *dst, int w, int h)
{
    float hue = rndf() * 0.15f - 0.05f;   // reds, oranges, pinks
    float sx = w * (0.3f + rndf() * 0.4f), sy = h * 0.55f, sr = (w < h ? w : h) * 0.18f;
    float m1 = rndf() * 6.28f, m2 = rndf() * 6.28f;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
        {
            float v = (float)y / h, r, g, b;
            hsv(0.72f + hue + v * 0.35f, 0.7f, 0.25f + v * 0.7f, &r, &g, &b);
            float dx = x - sx, dy = y - sy, d = sqrtf(dx * dx + dy * dy);
            if (d < sr) { r = 1; g = 0.85f; b = 0.45f; }
            else if (d < sr * 2.2f) { float k = (1 - (d - sr) / (sr * 1.2f)) * 0.35f; r += (1 - r) * k; g += (0.7f - g) * k; }
            float mt1 = h * (0.62f + 0.07f * sinf(x * 0.021f + m1) + 0.03f * sinf(x * 0.07f + m2));
            float mt2 = h * (0.75f + 0.05f * sinf(x * 0.013f + m2) + 0.02f * sinf(x * 0.05f + m1));
            if (y > mt2) { r = 0.07f; g = 0.04f; b = 0.10f; }
            else if (y > mt1) { r = 0.18f; g = 0.08f; b = 0.20f; }
            dst[y * w + x] = px565(r, g, b, x, y);
        }
}

static void galaxy(uint16_t *dst, int w, int h)
{
    float hue = rndf(), cx = rndf() * w, cy = rndf() * h, cx2 = rndf() * w, cy2 = rndf() * h;
    float R = (w > h ? w : h) * 0.55f;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
        {
            float r = 0.02f, g = 0.02f, b = 0.06f + 0.05f * y / h, nr, ng, nb;
            float d1 = ((x - cx) * (x - cx) + (y - cy) * (y - cy)) / (R * R);
            float d2 = ((x - cx2) * (x - cx2) + (y - cy2) * (y - cy2)) / (R * R * 0.5f);
            float k1 = d1 < 1 ? (1 - d1) * (1 - d1) * 0.6f : 0, k2 = d2 < 1 ? (1 - d2) * (1 - d2) * 0.5f : 0;
            hsv(hue, 0.8f, 0.8f, &nr, &ng, &nb);
            r += nr * k1; g += ng * k1; b += nb * k1;
            hsv(hue + 0.3f, 0.8f, 0.8f, &nr, &ng, &nb);
            r += nr * k2; g += ng * k2; b += nb * k2;
            dst[y * w + x] = px565(r, g, b, x, y);
        }
    for (int i = 0; i < w * h / 180; i++)   // stars
    {
        int x = rnd32() % w, y = rnd32() % h;
        float br = 0.5f + rndf() * 0.5f;
        dst[y * w + x] = px565(br, br, br, x, y);
        if (rnd32() % 12 == 0 && x + 1 < w && y + 1 < h) { dst[y * w + x + 1] = dst[(y + 1) * w + x] = px565(br * 0.6f, br * 0.6f, br, x, y); }
    }
}

static void crystal(uint16_t *dst, int w, int h)
{
    // a grid of points pushed around a bit, every cell = 2 triangles with their own shade
    const int GX = 7, GY = 6;
    float px[GX + 1][GY + 1], py[GX + 1][GY + 1];
    for (int i = 0; i <= GX; i++)
        for (int j = 0; j <= GY; j++)
        {
            float jx = (i > 0 && i < GX) ? (rndf() - 0.5f) * 0.7f : 0, jy = (j > 0 && j < GY) ? (rndf() - 0.5f) * 0.7f : 0;
            px[i][j] = (i + jx) * w / GX;
            py[i][j] = (j + jy) * h / GY;
        }
    float hue = rndf();
    for (int i = 0; i < GX; i++)
        for (int j = 0; j < GY; j++)
            for (int t = 0; t < 2; t++)
            {
                float u = (i + 0.5f) / GX, v = (j + 0.5f) / GY, r, g, b;
                hsv(hue + u * 0.25f - v * 0.1f, 0.6f, 0.25f + 0.45f * (1 - v) * (0.7f + rndf() * 0.3f) + t * 0.05f, &r, &g, &b);
                int x0 = px[i][j], y0 = py[i][j], x1 = px[i + 1][j], y1 = py[i + 1][j];
                int x2 = px[i][j + 1], y2 = py[i][j + 1], x3 = px[i + 1][j + 1], y3 = py[i + 1][j + 1];
                if (!t) gfx_triangle(x0, y0, x1, y1, x2, y2, px565(r, g, b, 0, 0));
                else gfx_triangle(x1, y1, x3, y3, x2, y2, px565(r, g, b, 0, 0));
            }
    memcpy(dst, lcd_framebuffer(), w * h * 2);   // (drawn on the screen picture, then kept)
}

// ------------------------------------------------------------------ photos

static bool load_photo(const char *path, uint16_t *dst, int w, int h)
{
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0 || n > 4 * 1024 * 1024) { fclose(f); return false; }
    uint8_t *jpg = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
    if (!jpg) { fclose(f); return false; }
    fread(jpg, 1, n, f);
    fclose(f);
    // 1) how big is it?
    jpeg_dec_config_t cfg = DEFAULT_JPEG_DEC_CONFIG();
    cfg.output_type = JPEG_PIXEL_FORMAT_RGB565_BE;
    jpeg_dec_handle_t dec;
    jpeg_dec_header_info_t hi;
    bool ok = false;
    if (jpeg_dec_open(&cfg, &dec) != JPEG_ERR_OK) { free(jpg); return false; }
    jpeg_dec_io_t io = {.inbuf = jpg, .inbuf_len = n};
    if (jpeg_dec_parse_header(dec, &io, &hi) != JPEG_ERR_OK) { jpeg_dec_close(dec); free(jpg); return false; }
    jpeg_dec_close(dec);
    // 2) decode a bit bigger than the screen (it can shrink up to 8x while decoding)
    int sw = hi.width, sh = hi.height, k = 1;
    while (k < 8 && sw / (k * 2) >= w && sh / (k * 2) >= h) k *= 2;
    if (k > 1)
    {
        cfg.scale.width = (sw / k) & ~7;
        cfg.scale.height = (sh / k) & ~7;
        sw = cfg.scale.width;
        sh = cfg.scale.height;
    }
    uint16_t *img = jpeg_calloc_align(sw * sh * 2, 16);
    if (img && jpeg_dec_open(&cfg, &dec) == JPEG_ERR_OK)
    {
        io = (jpeg_dec_io_t){.inbuf = jpg, .inbuf_len = n, .outbuf = (uint8_t *)img};
        if (jpeg_dec_parse_header(dec, &io, &hi) == JPEG_ERR_OK && jpeg_dec_process(dec, &io) == JPEG_ERR_OK)
        {
            // fill the screen (cut the sides that stick out), keep the middle
            float s = fmaxf((float)w / sw, (float)h / sh);
            int ox = (int)((sw - w / s) / 2), oy = (int)((sh - h / s) / 2);
            for (int y = 0; y < h; y++)
            {
                int yy = oy + (int)(y / s);
                if (yy >= sh) yy = sh - 1;
                for (int x = 0; x < w; x++)
                {
                    int xx = ox + (int)(x / s);
                    dst[y * w + x] = img[yy * sw + (xx < sw ? xx : sw - 1)];
                }
            }
            ok = true;
        }
        jpeg_dec_close(dec);
    }
    if (img) jpeg_free_align(img);
    free(jpg);
    return ok;
}

// ------------------------------------------------------------------ the cache

static void render(int st, uint32_t sd, uint16_t *dst, int w, int h)
{
    rng = sd ? sd : 1;
    switch (st)
    {
    case WP_AURORA: aurora(dst, w, h); break;
    case WP_WAVES: waves(dst, w, h); break;
    case WP_SUNSET: sunset(dst, w, h); break;
    case WP_GALAXY: galaxy(dst, w, h); break;
    case WP_CRYSTAL: crystal(dst, w, h); break;
    case WP_PHOTO:
        if (photo[0] && load_photo(photo, dst, w, h)) break;
        // (no photo: the classic one)
        __attribute__((fallthrough));
    default:
        for (int i = 0; i < w * h; i++) dst[i] = th.bg;
        break;
    }
}

void wp_load(void)
{
    nvs_handle_t h;
    if (nvs_open("wp", NVS_READONLY, &h) != ESP_OK) return;
    int32_t s = WP_AURORA;
    uint32_t sd = 12345;
    size_t len = sizeof(photo);
    nvs_get_i32(h, "style", &s);
    nvs_get_u32(h, "seed", &sd);
    if (nvs_get_str(h, "photo", photo, &len) != ESP_OK) photo[0] = 0;
    nvs_close(h);
    style = s >= 0 && s < WP_STYLES ? s : WP_AURORA;
    seed = sd;
}

static void save(void)
{
    nvs_handle_t h;
    if (nvs_open("wp", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_i32(h, "style", style);
    nvs_set_u32(h, "seed", seed);
    nvs_set_str(h, "photo", photo);
    nvs_commit(h);
    nvs_close(h);
}

int wp_style(void) { return style; }

// Light mode: the wallpaper gets paler (mixed with white) so dark text can be read on it
static void lighten(uint16_t *px, int n)
{
    for (int i = 0; i < n; i++)
    {
        uint16_t v = (uint16_t)(px[i] >> 8 | px[i] << 8);
        int r = v >> 11, g = (v >> 5) & 63, b = v & 31;
        r += (31 - r) * 150 >> 8; g += (63 - g) * 150 >> 8; b += (31 - b) * 150 >> 8;
        v = (uint16_t)(r << 11 | g << 5 | b);
        px[i] = (uint16_t)(v >> 8 | v << 8);
    }
}

const uint16_t *wp_get(int w, int h)
{
    if (!cache) cache = heap_caps_malloc(SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);
    if (!cache) return NULL;
    if (cache_style != style || cache_seed != seed || cache_w != w || cache_h != h || cache_light != th.light)
    {
        render(style, seed, cache, w, h);
        if (th.light) lighten(cache, w * h);
        cache_light = th.light;
        cache_style = style;
        cache_seed = seed;
        cache_w = w;
        cache_h = h;
    }
    return cache;
}

void wp_draw(void)
{
    const uint16_t *c = wp_get(lcd_width(), lcd_height());
    if (c) memcpy(lcd_framebuffer(), c, lcd_width() * lcd_height() * 2);
    else gfx_clear(th.bg);
}

// darker see-through glass over the wallpaper (for bars and cards)
void wp_shade(int x, int y, int w, int h, int k256)
{
    int W = lcd_width(), H = lcd_height();
    uint16_t *fb = lcd_framebuffer();
    for (int yy = y < 0 ? 0 : y; yy < y + h && yy < H; yy++)
        for (int xx = x < 0 ? 0 : x; xx < x + w && xx < W; xx++)
        {
            uint16_t p = fb[yy * W + xx];
            uint16_t v = (uint16_t)((p >> 8) | (p << 8));
            int r, g, b;
            if (th.light)   // Light mode: milky white glass instead of dark glass
            {
                int k = 256 - k256;
                r = (v >> 11) + ((31 - (v >> 11)) * k >> 8); g = ((v >> 5) & 63) + ((63 - ((v >> 5) & 63)) * k >> 8); b = (v & 31) + ((31 - (v & 31)) * k >> 8);
            }
            else { r = (v >> 11) * k256 >> 8; g = ((v >> 5) & 63) * k256 >> 8; b = (v & 31) * k256 >> 8; }
            v = (uint16_t)(r << 11 | g << 5 | b);
            fb[yy * W + xx] = (uint16_t)((v >> 8) | (v << 8));
        }
}

// text with a soft shadow (dark, or white in Light mode) so it can be read on any wallpaper
void wp_text_center(int cx, int y, const char *t, const font_t *f, uint16_t c)
{
    gfx_text_center(cx + 1, y + 1, t, f, th.light ? HEX(0xFFFFFF) : HEX(0x000000));
    gfx_text_center(cx, y, t, f, c);
}

// ------------------------------------------------------------------ Settings > Wallpaper

#define MAXP 60
static char *plist[MAXP];
static int pn;

static void scan_photos(void)
{
    for (int i = 0; i < pn; i++) free(plist[i]);
    pn = 0;
    static const char *dirs[] = {"/sd/wallpapers", "/sd/pictures", "/sd/pictures/camera"};
    for (int d = 0; d < 3; d++)
    {
        DIR *dir = opendir(dirs[d]);
        if (!dir) continue;
        struct dirent *e;
        while ((e = readdir(dir)) && pn < MAXP)
        {
            const char *x = strrchr(e->d_name, '.');
            if (!x || (strcasecmp(x, ".jpg") && strcasecmp(x, ".jpeg"))) continue;
            char p[300];
            snprintf(p, sizeof(p), "%s/%s", dirs[d], e->d_name);
            if (strlen(p) >= sizeof(photo)) continue;   // (too long to save)
            plist[pn++] = strdup(p);
        }
        closedir(dir);
    }
}

void wp_picker(uint16_t accent)
{
    int sel = style, pi = 0;
    uint32_t sd = seed;
    bool changed = true;
    scan_photos();
    for (int i = 0; i < pn; i++) if (!strcmp(plist[i], photo)) pi = i;
    char ph_keep[128];
    snprintf(ph_keep, sizeof(ph_keep), "%s", photo);
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        int W = lcd_width(), H = lcd_height();
        if (changed)
        {
            // show the wallpaper big, as a preview
            if (sel == WP_PHOTO && pn) snprintf(photo, sizeof(photo), "%s", plist[pi]);
            int keep_style = style;
            uint32_t keep_seed = seed;
            style = sel;
            seed = sd;
            wp_get(W, H);
            style = keep_style;
            seed = keep_seed;
            changed = false;
        }
        memcpy(lcd_framebuffer(), cache, W * H * 2);
        // a glass panel with the name and the buttons
        wp_shade(0, 0, W, 26, 110);
        wp_text_center(W / 2, 5, "WALLPAPER", F_BOLD, HEX(0xFFFFFF));
        wp_shade(8, H - 64, W - 16, 56, 90);
        char t[64];
        if (sel == WP_PHOTO) snprintf(t, sizeof(t), "< Photo %d of %d >", pn ? pi + 1 : 0, pn);
        else snprintf(t, sizeof(t), "<  %s  >", NAMES[sel]);
        wp_text_center(W / 2, H - 58, t, F_BOLD, accent);
        const char *hint = sel == WP_PHOTO ? (pn ? "up/down: other photo   click: set   C: back" : "Put JPG photos in /sd/wallpapers")
                         : sel == WP_CLASSIC ? "click: set   C: back" : "MODE: new colors   click: set   C: back";
        wp_text_center(W / 2, H - 36, hint, F_SMALL, HEX(0xFFFFFF));
        // little dots: which style
        for (int i = 0; i < WP_STYLES; i++) gfx_circle(W / 2 - (WP_STYLES - 1) * 6 + i * 12, H - 16, i == sel ? 4 : 2, i == sel ? accent : HEX(0xC0C0C0));
        lcd_flush();

        input_event_t ev = input_poll();
        if (ev == EV_LEFT) { sel = (sel + WP_STYLES - 1) % WP_STYLES; changed = true; }
        if (ev == EV_RIGHT) { sel = (sel + 1) % WP_STYLES; changed = true; }
        if (ev == EV_OPTION && sel != WP_CLASSIC && sel != WP_PHOTO) { sd = esp_random() | 1; changed = true; }
        if ((ev == EV_UP || ev == EV_DOWN) && sel == WP_PHOTO && pn) { pi = (pi + (ev == EV_DOWN ? 1 : pn - 1)) % pn; changed = true; }
        if (ev == EV_SELECT || (touch_tap(&tx, &ty) && ty > H - 70))
        {
            if (sel == WP_PHOTO && !pn) continue;
            style = sel;
            seed = sd;
            save();
            return;
        }
        if (ev == EV_STOP)
        {
            snprintf(photo, sizeof(photo), "%s", ph_keep);
            cache_style = -1;
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}
