// Pictures: a thumbnail grid, a full screen viewer and a slideshow.
//
//   Formats : JPG (baseline), PNG (any kind, also transparent / interlaced), GIF (also animated), BMP
//   Folder  : /sd/pictures  (sub folders are included, up to 3 levels)
//   Extras  : phone photos are turned the right way up (EXIF orientation), thumbnails come from the
//             photo's built-in EXIF preview when there is one and are saved in /sd/pictures/.thumbs,
//             zoom + pan, rotate, slideshow with cross-fade and a slow "Ken Burns" zoom,
//             the next picture is loaded in the background so flipping through is quick,
//             music keeps playing.
#include "pictures.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <strings.h>
#include <ctype.h>
#include <math.h>
#include <dirent.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "nvs.h"
#include "esp_jpeg_dec.h"
#include "pngle/pngle.h"
#include "gifdec/gifdec.h"
#include "board.h"
#include "lcd.h"
#include "gfx.h"
#include "input.h"
#include "audio.h"
#include "library.h"
#include "ui.h"

#define PIC_DIR    SD_MOUNT "/pictures"
#define THUMB_DIR  PIC_DIR "/.thumbs"
#define MAX_PICS   1000
#define VIEW_W     960          // pictures are kept at most this big (enough for 4x zoom)
#define VIEW_H     720
#define GIF_W      320          // animated GIFs are kept screen sized so they play smoothly
#define GIF_H      240
#define THUMB_W    70
#define THUMB_H    52
#define MAX_THUMBS 150          // thumbnails kept in memory
#define THUMB_MAGIC 0x54484231u // "THB1"

#include "theme.h"
// the grid follows Dark / Light + the accent color (see theme.h); the full screen viewer stays black
#define C_BG       th.bg
#define C_HEADER   th.bar
#define C_CARD     th.card
#define C_CARD2    th.card2
#define C_ACCENT   th.accent
#define C_WHITE    th.bright
#define C_MUTED    th.muted
#define C_DIM      th.dim
// the viewer draws over photos: always the dark colors there
#define V_WHITE    HEX(0xFFFFFF)
#define V_MUTED    HEX(0x91A9C2)
#define V_BAR      HEX(0x111F32)
#define C_RED      HEX(0xFF6868)
#define C_YELLOW   HEX(0xFFE066)
#define C_BLACK    HEX(0x000000)
#define F_SMALL  (&font_DejaVu12)
#define F_NORMAL (&font_DejaVu15)
#define F_BOLD   (&font_VeraBold14)

enum { T_UNKNOWN, T_JPG, T_PNG, T_GIF, T_BMP };
static const char *TYPE_NAME[] = {"?", "JPG", "PNG", "GIF", "BMP"};

typedef struct {
    uint16_t *px;          // RGB565, same byte order as the screen
    bool aligned;          // px came from jpeg_calloc_align
    int w, h;              // size of px
    int src_w, src_h;      // size of the real picture
    int type, rot;         // rot = EXIF orientation as 90 degree steps clockwise
    bool anim;             // animated GIF
    uint32_t file_size;
    char err[48];
} image_t;

typedef struct {
    char *path;            // relative to PIC_DIR
    uint16_t *thumb;
    uint8_t tw, th;
    uint8_t state;         // 0 = not made yet, 1 = ok, 2 = failed
    uint16_t src_w, src_h;
    int type;
} pic_t;

static pic_t *pics;
static int pic_count;
static char *name_pool;
static int pool_used;
#define POOL_SIZE (96 * 1024)

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }
static float rnd_sign(void) { return (esp_random() & 1) ? 1.0f : -1.0f; }

static void image_free(image_t *im)
{
    if (im->px) { if (im->aligned) jpeg_free_align(im->px); else heap_caps_free(im->px); }
    memset(im, 0, sizeof(*im));
}

static uint16_t rgb565(int r, int g, int b)
{
    uint16_t v = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
    return (v >> 8) | (v << 8);   // screen byte order
}

static void fit_box(int sw, int sh, int bw, int bh, int *dw, int *dh)
{
    if (sw <= bw && sh <= bh) { *dw = sw; *dh = sh; return; }
    float s = fminf((float)bw / sw, (float)bh / sh);
    *dw = (int)(sw * s); if (*dw < 1) *dw = 1;
    *dh = (int)(sh * s); if (*dh < 1) *dh = 1;
}

static uint16_t *alloc_px(int w, int h)
{
    return heap_caps_malloc((size_t)w * h * 2, MALLOC_CAP_SPIRAM);
}

static void resample(const uint16_t *src, int sw, int sh, uint16_t *dst, int dw, int dh)
{
    for (int y = 0; y < dh; y++)
    {
        const uint16_t *srow = src + (size_t)(y * sh / dh) * sw;
        uint16_t *drow = dst + (size_t)y * dw;
        for (int x = 0; x < dw; x++) drow[x] = srow[x * sw / dw];
    }
}

static int detect_type(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return T_UNKNOWN;
    uint8_t m[8] = {0};
    fread(m, 1, 8, f);
    fclose(f);
    if (m[0] == 0xFF && m[1] == 0xD8) return T_JPG;
    if (m[0] == 0x89 && m[1] == 'P' && m[2] == 'N' && m[3] == 'G') return T_PNG;
    if (m[0] == 'G' && m[1] == 'I' && m[2] == 'F') return T_GIF;
    if (m[0] == 'B' && m[1] == 'M') return T_BMP;
    return T_UNKNOWN;
}

static uint8_t *read_file(const char *path, size_t limit, size_t *len_out, size_t max_read)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len <= 0 || (size_t)len > limit) { fclose(f); return NULL; }
    if (max_read && (size_t)len > max_read) len = max_read;
    uint8_t *buf = heap_caps_malloc(len, MALLOC_CAP_SPIRAM);
    if (buf && fread(buf, 1, len, f) != (size_t)len) { heap_caps_free(buf); buf = NULL; }
    fclose(f);
    *len_out = len;
    return buf;
}

// ------------------------------------------------------------------ JPEG

typedef struct { int w, h; bool progressive; int rot; uint32_t thumb_off, thumb_len; } jpeg_probe_t;

static uint16_t rd16(const uint8_t *p, bool le) { return le ? p[0] | p[1] << 8 : p[0] << 8 | p[1]; }
static uint32_t rd32(const uint8_t *p, bool le) { return le ? p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24 : (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

// Reads the size, the EXIF orientation and where the EXIF preview picture is.
static void jpeg_probe(const uint8_t *b, size_t len, jpeg_probe_t *out)
{
    memset(out, 0, sizeof(*out));
    size_t p = 2;
    while (p + 4 <= len)
    {
        if (b[p] != 0xFF) { p++; continue; }
        uint8_t m = b[p + 1];
        if (m == 0xFF) { p++; continue; }
        if (m == 0xD8 || (m >= 0xD0 && m <= 0xD7) || m == 0x01) { p += 2; continue; }
        uint16_t seg = b[p + 2] << 8 | b[p + 3];
        const uint8_t *s = b + p + 4;
        if (m == 0xE1 && p + 4 + 14 <= len && !memcmp(s, "Exif\0\0", 6))
        {
            const uint8_t *t = s + 6;               // TIFF header
            size_t tlen = (p + 2 + seg <= len ? seg : len - p - 2) - 8;
            bool le = t[0] == 'I';
            uint32_t ifd = rd32(t + 4, le);
            for (int pass = 0; pass < 2 && ifd && ifd + 2 < tlen; pass++)
            {
                int n = rd16(t + ifd, le);
                for (int i = 0; i < n && ifd + 2 + i * 12 + 12 <= tlen; i++)
                {
                    const uint8_t *e = t + ifd + 2 + i * 12;
                    uint16_t tag = rd16(e, le);
                    uint32_t val = rd16(e + 2, le) == 3 ? rd16(e + 8, le) : rd32(e + 8, le);
                    if (pass == 0 && tag == 0x0112)
                        out->rot = val == 6 ? 1 : val == 3 ? 2 : val == 8 ? 3 : 0;
                    if (pass == 1 && tag == 0x0201) out->thumb_off = (uint32_t)(t - b) + val;
                    if (pass == 1 && tag == 0x0202) out->thumb_len = val;
                }
                size_t next = ifd + 2 + n * 12;
                ifd = next + 4 <= tlen ? rd32(t + next, le) : 0;
            }
        }
        if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC && p + 9 <= len)
        {
            out->h = s[1] << 8 | s[2];
            out->w = s[3] << 8 | s[4];
            out->progressive = m == 0xC2 || m == 0xC6 || m == 0xCA || m == 0xCE;
            return;
        }
        if (m == 0xDA) return;
        p += 2 + seg;
    }
}

// Decodes a JPEG held in memory so it fits in bw x bh.
static bool jpeg_decode(const uint8_t *buf, size_t len, int bw, int bh, image_t *im)
{
    jpeg_dec_config_t cfg = DEFAULT_JPEG_DEC_CONFIG();
    cfg.output_type = JPEG_PIXEL_FORMAT_RGB565_BE;
    jpeg_dec_handle_t dec = NULL;
    jpeg_dec_header_info_t info;
    jpeg_dec_io_t io = {.inbuf = (uint8_t *)buf, .inbuf_len = len};
    if (jpeg_dec_open(&cfg, &dec) != JPEG_ERR_OK) { strcpy(im->err, "Out of memory"); return false; }
    bool ok = jpeg_dec_parse_header(dec, &io, &info) == JPEG_ERR_OK;
    jpeg_dec_close(dec);
    if (!ok) { strcpy(im->err, "Can't read this JPG"); return false; }

    int w = info.width, h = info.height, dw = w, dh = h;
    if (w > bw || h > bh)
    {
        fit_box(w, h, bw, bh, &dw, &dh);
        int minw = (w + 7) / 8, minh = (h + 7) / 8;          // the decoder can shrink 8x at most
        if (dw < minw) dw = minw;
        if (dh < minh) dh = minh;
        dw = (dw + 7) & ~7; dh = (dh + 7) & ~7;              // ... to a multiple of 8
        if (dw > (w & ~7)) dw = w & ~7;
        if (dh > (h & ~7)) dh = h & ~7;
        if (dw < 8 || dh < 8) { dw = w; dh = h; }
        else { cfg.scale.width = dw; cfg.scale.height = dh; }
    }
    if (jpeg_dec_open(&cfg, &dec) != JPEG_ERR_OK) { strcpy(im->err, "Out of memory"); return false; }
    io = (jpeg_dec_io_t){.inbuf = (uint8_t *)buf, .inbuf_len = len};
    int out_len = 0;
    ok = jpeg_dec_parse_header(dec, &io, &info) == JPEG_ERR_OK && jpeg_dec_get_outbuf_len(dec, &out_len) == JPEG_ERR_OK;
    uint8_t *out = ok ? jpeg_calloc_align(out_len, 16) : NULL;
    if (out)
    {
        io.outbuf = out;
        ok = jpeg_dec_process(dec, &io) == JPEG_ERR_OK;
    }
    jpeg_dec_close(dec);
    if (!out) { strcpy(im->err, ok ? "Picture too big for the memory" : "Can't read this JPG"); return false; }
    if (!ok) { jpeg_free_align(out); strcpy(im->err, "Can't read this JPG"); return false; }
    im->px = (uint16_t *)out; im->aligned = true; im->w = dw; im->h = dh;
    // still bigger than wanted (the 8x limit): shrink it ourselves
    int fw, fh;
    fit_box(dw, dh, bw, bh, &fw, &fh);
    if (fw != dw || fh != dh)
    {
        uint16_t *s = alloc_px(fw, fh);
        if (s)
        {
            resample(im->px, dw, dh, s, fw, fh);
            jpeg_free_align(im->px);
            im->px = s; im->aligned = false; im->w = fw; im->h = fh;
        }
    }
    return true;
}

static bool load_jpeg(const char *path, int bw, int bh, bool thumb, image_t *im)
{
    // thumbnails: try the small preview picture inside the photo first (much faster)
    size_t len = 0;
    if (thumb)
    {
        uint8_t *head = read_file(path, 64u << 20, &len, 128 * 1024);
        if (head)
        {
            jpeg_probe_t pr;
            jpeg_probe(head, len, &pr);
            im->src_w = pr.w; im->src_h = pr.h; im->rot = pr.rot;
            bool ok = pr.thumb_len > 0 && pr.thumb_off + pr.thumb_len <= len &&
                      jpeg_decode(head + pr.thumb_off, pr.thumb_len, bw, bh, im);
            heap_caps_free(head);
            if (ok) return true;
            im->err[0] = 0;
        }
    }
    uint8_t *buf = read_file(path, 12u << 20, &len, 0);
    if (!buf)
    {
        strcpy(im->err, heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) < 1024 * 1024 ? "Not enough memory" : "Can't open this file");
        return false;
    }
    jpeg_probe_t pr;
    jpeg_probe(buf, len, &pr);
    im->src_w = pr.w; im->src_h = pr.h; im->rot = pr.rot;
    bool ok = !pr.progressive && jpeg_decode(buf, len, bw, bh, im);
    if (pr.progressive) strcpy(im->err, "Progressive JPG isn't supported");
    heap_caps_free(buf);
    return ok;
}

// ------------------------------------------------------------------ PNG (streamed, so big PNGs work too)

typedef struct { image_t *im; int bw, bh; bool fail; } png_ctx_t;

static void png_init_cb(pngle_t *p, uint32_t w, uint32_t h)
{
    png_ctx_t *c = pngle_get_user_data(p);
    c->im->src_w = w; c->im->src_h = h;
    fit_box(w, h, c->bw, c->bh, &c->im->w, &c->im->h);
    c->im->px = alloc_px(c->im->w, c->im->h);
    if (!c->im->px) { c->fail = true; return; }
    uint16_t bg = rgb565(0x20, 0x20, 0x24);
    for (int i = 0; i < c->im->w * c->im->h; i++) c->im->px[i] = bg;
}

static void png_draw_cb(pngle_t *p, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint8_t rgba[4])
{
    png_ctx_t *c = pngle_get_user_data(p);
    image_t *im = c->im;
    if (!im->px) return;
    int a = rgba[3];   // blend transparent parts with a dark grey
    int r = (rgba[0] * a + 0x20 * (255 - a)) / 255, g = (rgba[1] * a + 0x20 * (255 - a)) / 255, b = (rgba[2] * a + 0x24 * (255 - a)) / 255;
    uint16_t v = rgb565(r, g, b);
    int x0 = (int)((uint64_t)x * im->w / im->src_w), x1 = (int)((uint64_t)(x + w) * im->w / im->src_w);
    int y0 = (int)((uint64_t)y * im->h / im->src_h), y1 = (int)((uint64_t)(y + h) * im->h / im->src_h);
    if (x1 <= x0) x1 = x0 + 1;
    if (y1 <= y0) y1 = y0 + 1;
    if (x0 >= im->w || y0 >= im->h) return;
    if (x1 > im->w) x1 = im->w;
    if (y1 > im->h) y1 = im->h;
    for (int yy = y0; yy < y1; yy++)
        for (int xx = x0; xx < x1; xx++) im->px[yy * im->w + xx] = v;
}

static bool load_png(const char *path, int bw, int bh, image_t *im)
{
    FILE *f = fopen(path, "rb");
    if (!f) { strcpy(im->err, "Can't open this file"); return false; }
    pngle_t *p = pngle_new();
    png_ctx_t c = {im, bw, bh, false};
    pngle_set_user_data(p, &c);
    pngle_set_init_callback(p, png_init_cb);
    pngle_set_draw_callback(p, png_draw_cb);
    static uint8_t buf[4096];
    size_t remain = 0, n;
    bool ok = true;
    while (ok && !c.fail && (n = fread(buf + remain, 1, sizeof(buf) - remain, f)) > 0)
    {
        int fed = pngle_feed(p, buf, remain + n);
        if (fed < 0) { ok = false; break; }
        remain = remain + n - fed;
        if (remain) memmove(buf, buf + fed, remain);
    }
    fclose(f);
    pngle_destroy(p);
    if (c.fail) { strcpy(im->err, "Picture too big for the memory"); return false; }
    if (!ok || !im->px) { strcpy(im->err, "Can't read this PNG"); image_free(im); return false; }
    return true;
}

// ------------------------------------------------------------------ GIF

static void gif_frame_to(gd_GIF *g, uint8_t *rgb, image_t *im)
{
    gd_render_frame(g, rgb);
    for (int y = 0; y < im->h; y++)
    {
        const uint8_t *srow = rgb + (size_t)(y * g->height / im->h) * g->width * 3;
        uint16_t *drow = im->px + y * im->w;
        for (int x = 0; x < im->w; x++)
        {
            const uint8_t *s = srow + (x * g->width / im->w) * 3;
            drow[x] = rgb565(s[0], s[1], s[2]);
        }
    }
}

static bool load_gif(const char *path, int bw, int bh, image_t *im)
{
    gd_GIF *g = gd_open_gif(path);
    if (!g) { strcpy(im->err, "Can't read this GIF"); return false; }
    im->src_w = g->width; im->src_h = g->height;
    uint8_t *rgb = heap_caps_malloc((size_t)g->width * g->height * 3, MALLOC_CAP_SPIRAM);
    fit_box(g->width, g->height, bw, bh, &im->w, &im->h);
    im->px = alloc_px(im->w, im->h);
    bool ok = rgb && im->px && gd_get_frame(g) > 0;
    if (ok)
    {
        gif_frame_to(g, rgb, im);
        im->anim = gd_get_frame(g) > 0;   // a second frame = animated
    }
    heap_caps_free(rgb);
    gd_close_gif(g);
    if (!ok) { strcpy(im->err, rgb ? "Can't read this GIF" : "Picture too big for the memory"); image_free(im); }
    return ok;
}

// ------------------------------------------------------------------ BMP

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static bool load_bmp(const char *path, int bw, int bh, image_t *im)
{
    FILE *f = fopen(path, "rb");
    if (!f) { strcpy(im->err, "Can't open this file"); return false; }
    uint8_t h[138] = {0};
    fread(h, 1, sizeof(h), f);
    uint32_t data = le32(h + 10), dib = le32(h + 14), comp = le32(h + 30), ncol = le32(h + 46);
    int32_t w = (int32_t)le32(h + 18), hh = (int32_t)le32(h + 22);
    int bpp = h[28] | h[29] << 8;
    bool top_down = hh < 0;
    if (hh < 0) hh = -hh;
    bool rgb565_mode = bpp == 16 && comp == 3 && le32(h + 54) == 0xF800;
    if (w <= 0 || hh <= 0 || w > 16000 || hh > 16000 || (comp != 0 && comp != 3) ||
        !(bpp == 1 || bpp == 4 || bpp == 8 || bpp == 16 || bpp == 24 || bpp == 32))
    {
        fclose(f);
        strcpy(im->err, "This kind of BMP isn't supported");
        return false;
    }
    uint8_t pal[256 * 4] = {0};
    if (bpp <= 8)
    {
        if (!ncol || ncol > 256) ncol = 1u << bpp;
        fseek(f, 14 + dib, SEEK_SET);
        fread(pal, 4, ncol, f);
    }
    im->src_w = w; im->src_h = hh;
    fit_box(w, hh, bw, bh, &im->w, &im->h);
    im->px = alloc_px(im->w, im->h);
    size_t stride = ((size_t)w * bpp + 31) / 32 * 4;
    uint8_t *row = heap_caps_malloc(stride, MALLOC_CAP_SPIRAM);
    if (!im->px || !row) { fclose(f); heap_caps_free(row); image_free(im); strcpy(im->err, "Picture too big for the memory"); return false; }
    for (int y = 0; y < im->h; y++)
    {
        int sy = y * hh / im->h;
        int fy = top_down ? sy : hh - 1 - sy;
        fseek(f, data + (size_t)fy * stride, SEEK_SET);
        if (fread(row, 1, stride, f) != stride) memset(row, 0, stride);
        for (int x = 0; x < im->w; x++)
        {
            int sx = x * w / im->w;
            int r, g, b;
            if (bpp == 24) { const uint8_t *p = row + sx * 3; b = p[0]; g = p[1]; r = p[2]; }
            else if (bpp == 32) { const uint8_t *p = row + sx * 4; b = p[0]; g = p[1]; r = p[2]; }
            else if (bpp == 16)
            {
                uint16_t v = row[sx * 2] | row[sx * 2 + 1] << 8;
                if (rgb565_mode) { r = (v >> 8) & 0xF8; g = (v >> 3) & 0xFC; b = (v << 3) & 0xF8; }
                else { r = (v >> 7) & 0xF8; g = (v >> 2) & 0xF8; b = (v << 3) & 0xF8; }
            }
            else
            {
                int bits = sx * bpp, i = (row[bits >> 3] >> (8 - bpp - (bits & 7))) & ((1 << bpp) - 1);
                b = pal[i * 4]; g = pal[i * 4 + 1]; r = pal[i * 4 + 2];
            }
            im->px[y * im->w + x] = rgb565(r, g, b);
        }
    }
    heap_caps_free(row);
    fclose(f);
    return true;
}

// ------------------------------------------------------------------ loading any picture

static void full_path(char *out, int n, int i) { snprintf(out, n, PIC_DIR "/%s", pics[i].path); }

static bool load_picture(int i, int bw, int bh, bool thumb, image_t *im)
{
    memset(im, 0, sizeof(*im));
    char path[320];
    full_path(path, sizeof(path), i);
    struct stat st;
    if (stat(path, &st) == 0) im->file_size = st.st_size;
    im->type = detect_type(path);
    bool ok = false;
    switch (im->type)
    {
    case T_JPG: ok = load_jpeg(path, bw, bh, thumb, im); break;
    case T_PNG: ok = load_png(path, bw, bh, im); break;
    case T_GIF: ok = load_gif(path, im->type == T_GIF && !thumb ? GIF_W : bw, !thumb ? GIF_H : bh, im); break;
    case T_BMP: ok = load_bmp(path, bw, bh, im); break;
    default: strcpy(im->err, "Not a picture this player knows");
    }
    // an animated GIF is kept screen sized; a still one can be loaded bigger for zooming
    if (ok && im->type == T_GIF && !im->anim && !thumb)
    {
        image_t big;
        memset(&big, 0, sizeof(big));
        if (load_gif(path, bw, bh, &big)) { big.file_size = im->file_size; big.type = T_GIF; image_free(im); *im = big; }
    }
    return ok;
}

// ------------------------------------------------------------------ drawing a picture (zoom, pan, rotate)

// Draws the picture rotated by rot*90 degrees clockwise into dst (dw x dh). s = screen pixels per picture
// pixel, (cx, cy) = the picture point (in rotated coordinates) shown in the middle.
static void render(const image_t *im, int rot, float s, float cx, float cy, uint16_t *dst, int dw, int dh, int stride, uint16_t bg)
{
    static int colmap[SCREEN_W], rowmap[SCREEN_H];
    int ew = rot & 1 ? im->h : im->w, eh = rot & 1 ? im->w : im->h;
    for (int x = 0; x < dw; x++)
    {
        int e = (int)floorf((x + 0.5f - dw / 2.0f) / s + cx);
        colmap[x] = e >= 0 && e < ew ? e : -1;
    }
    for (int y = 0; y < dh; y++)
    {
        int e = (int)floorf((y + 0.5f - dh / 2.0f) / s + cy);
        rowmap[y] = e >= 0 && e < eh ? e : -1;
    }
    const uint16_t *p = im->px;
    int W = im->w, H = im->h;
    for (int y = 0; y < dh; y++)
    {
        uint16_t *d = dst + y * stride;
        int ey = rowmap[y];
        if (ey < 0) { for (int x = 0; x < dw; x++) d[x] = bg; continue; }
        for (int x = 0; x < dw; x++)
        {
            int ex = colmap[x];
            if (ex < 0) { d[x] = bg; continue; }
            switch (rot)
            {
            case 0: d[x] = p[ey * W + ex]; break;
            case 1: d[x] = p[(H - 1 - ex) * W + ey]; break;
            case 2: d[x] = p[(H - 1 - ey) * W + (W - 1 - ex)]; break;
            default: d[x] = p[ex * W + (W - 1 - ey)]; break;
            }
        }
    }
}

static float fit_scale(const image_t *im, int rot, int dw, int dh)
{
    int ew = rot & 1 ? im->h : im->w, eh = rot & 1 ? im->w : im->h;
    return fminf((float)dw / ew, (float)dh / eh);
}

// ------------------------------------------------------------------ thumbnails

static uint32_t fnv(const char *s, uint32_t h)
{
    while (*s) { h ^= (uint8_t)*s++; h *= 16777619u; }
    return h;
}

typedef struct { uint32_t magic, size; uint16_t tw, th, sw, sh; uint8_t type, pad[3]; } thumb_hdr_t;

static void thumb_file(char *out, int n, int i, uint32_t size)
{
    snprintf(out, n, THUMB_DIR "/%08lx.thb", (unsigned long)fnv(pics[i].path, 2166136261u ^ size));
}

static bool thumb_from_cache(int i, uint32_t size)
{
    char path[96];
    thumb_file(path, sizeof(path), i, size);
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    thumb_hdr_t h;
    bool ok = fread(&h, sizeof(h), 1, f) == 1 && h.magic == THUMB_MAGIC && h.size == size && h.tw <= THUMB_W && h.th <= THUMB_H;
    uint16_t *px = ok ? heap_caps_malloc(h.tw * h.th * 2, MALLOC_CAP_SPIRAM) : NULL;
    ok = px && fread(px, 2, h.tw * h.th, f) == (size_t)h.tw * h.th;
    fclose(f);
    if (!ok) { heap_caps_free(px); return false; }
    pics[i].thumb = px; pics[i].tw = h.tw; pics[i].th = h.th;
    pics[i].src_w = h.sw; pics[i].src_h = h.sh; pics[i].type = h.type;
    return true;
}

static void make_thumb(int i)
{
    char path[320];
    full_path(path, sizeof(path), i);
    struct stat st;
    uint32_t size = stat(path, &st) == 0 ? st.st_size : 0;
    if (thumb_from_cache(i, size)) { pics[i].state = 1; return; }

    image_t im;
    if (!load_picture(i, THUMB_W * 3, THUMB_H * 3, true, &im)) { pics[i].state = 2; image_free(&im); return; }
    int ew = im.rot & 1 ? im.h : im.w, eh = im.rot & 1 ? im.w : im.h, tw, th;
    float s = fminf((float)THUMB_W / ew, (float)THUMB_H / eh);
    tw = (int)(ew * s); th = (int)(eh * s);
    if (tw < 1) tw = 1;
    if (th < 1) th = 1;
    uint16_t *px = heap_caps_malloc(tw * th * 2, MALLOC_CAP_SPIRAM);
    if (px) render(&im, im.rot, s, ew / 2.0f, eh / 2.0f, px, tw, th, tw, 0);
    pics[i].src_w = im.src_w; pics[i].src_h = im.src_h; pics[i].type = im.type;
    if (im.rot & 1) { pics[i].src_w = im.src_h; pics[i].src_h = im.src_w; }
    image_free(&im);
    if (!px) { pics[i].state = 2; return; }
    pics[i].thumb = px; pics[i].tw = tw; pics[i].th = th; pics[i].state = 1;
    // save it so next time is instant
    mkdir(THUMB_DIR, 0777);
    char tp[96];
    thumb_file(tp, sizeof(tp), i, size);
    FILE *f = fopen(tp, "wb");
    if (f)
    {
        thumb_hdr_t h = {THUMB_MAGIC, size, tw, th, pics[i].src_w, pics[i].src_h, pics[i].type, {0}};
        fwrite(&h, sizeof(h), 1, f);
        fwrite(px, 2, tw * th, f);
        fclose(f);
    }
}

// ------------------------------------------------------------------ background loader task

typedef enum { JOB_IDLE, JOB_BUSY, JOB_DONE } job_state_t;
static struct {
    volatile job_state_t state;
    int index;
    bool thumb;
    image_t img;
    bool ok;
} job;
static SemaphoreHandle_t job_go;

static void loader_task(void *arg)
{
    while (1)
    {
        xSemaphoreTake(job_go, portMAX_DELAY);
        if (job.thumb) { make_thumb(job.index); job.ok = pics[job.index].state == 1; }
        else job.ok = load_picture(job.index, VIEW_W, VIEW_H, false, &job.img);
        job.state = JOB_DONE;
    }
}

static void job_start(int index, bool thumb)
{
    job.index = index;
    job.thumb = thumb;
    job.ok = false;
    memset(&job.img, 0, sizeof(job.img));
    job.state = JOB_BUSY;
    xSemaphoreGive(job_go);
}

static void job_discard(void) // a finished job nobody wants
{
    if (job.state == JOB_DONE)
    {
        image_free(&job.img);
        job.state = JOB_IDLE;
    }
}

// ------------------------------------------------------------------ list of pictures

static bool is_picture(const char *name)
{
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    return !strcasecmp(dot, ".jpg") || !strcasecmp(dot, ".jpeg") || !strcasecmp(dot, ".png") ||
           !strcasecmp(dot, ".gif") || !strcasecmp(dot, ".bmp");
}

static void scan_dir(const char *rel, int depth)
{
    char dir_path[320];
    snprintf(dir_path, sizeof(dir_path), PIC_DIR "%s%s", rel[0] ? "/" : "", rel);
    DIR *d = opendir(dir_path);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && pic_count < MAX_PICS)
    {
        if (e->d_name[0] == '.') continue;   // also skips .thumbs
        char relp[300];
        snprintf(relp, sizeof(relp), "%s%s%s", rel, rel[0] ? "/" : "", e->d_name);
        if (e->d_type == DT_DIR) { if (depth < 3) scan_dir(relp, depth + 1); continue; }
        if (!is_picture(e->d_name)) continue;
        int n = strlen(relp) + 1;
        if (pool_used + n > POOL_SIZE) break;
        memcpy(name_pool + pool_used, relp, n);
        memset(&pics[pic_count], 0, sizeof(pic_t));
        pics[pic_count++].path = name_pool + pool_used;
        pool_used += n;
    }
    closedir(d);
}

static int natural_cmp(const char *a, const char *b)
{
    while (*a && *b)
    {
        if (isdigit((unsigned char)*a) && isdigit((unsigned char)*b))
        {
            char *ea, *eb;
            long x = strtol(a, &ea, 10), y = strtol(b, &eb, 10);
            if (x != y) return x < y ? -1 : 1;
            a = ea; b = eb;
            continue;
        }
        int ca = tolower((unsigned char)*a), cb = tolower((unsigned char)*b);
        if (ca != cb) return ca - cb;
        a++; b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

static int pic_cmp(const void *a, const void *b) { return natural_cmp(((const pic_t *)a)->path, ((const pic_t *)b)->path); }

int pictures_scan(void)
{
    // never rescan while the loader is using the list
    while (job.state == JOB_BUSY) vTaskDelay(pdMS_TO_TICKS(10));
    job_discard();
    if (!pics) pics = heap_caps_calloc(MAX_PICS, sizeof(pic_t), MALLOC_CAP_SPIRAM);
    if (!name_pool) name_pool = heap_caps_malloc(POOL_SIZE, MALLOC_CAP_SPIRAM);
    for (int i = 0; i < pic_count; i++) heap_caps_free(pics[i].thumb);
    pic_count = 0;
    pool_used = 0;
    if (!pics || !name_pool) return 0;
    scan_dir("", 0);
    qsort(pics, pic_count, sizeof(pic_t), pic_cmp);
    return pic_count;
}

int pictures_count(void) { return pic_count; }

static const char *base_name(int i)
{
    const char *s = strrchr(pics[i].path, '/');
    return s ? s + 1 : pics[i].path;
}

// ------------------------------------------------------------------ settings

static const int SLIDE_SECONDS[] = {3, 5, 10, 20};
static int slide_speed = 1;   // index into SLIDE_SECONDS

static void settings_load(void)
{
    nvs_handle_t h;
    if (nvs_open("pictures", NVS_READONLY, &h) == ESP_OK)
    {
        int32_t v;
        if (nvs_get_i32(h, "speed", &v) == ESP_OK && v >= 0 && v < 4) slide_speed = v;
        nvs_close(h);
    }
}

static void settings_save(void)
{
    nvs_handle_t h;
    if (nvs_open("pictures", NVS_READWRITE, &h) == ESP_OK)
    {
        nvs_set_i32(h, "speed", slide_speed);
        nvs_commit(h);
        nvs_close(h);
    }
}

// ------------------------------------------------------------------ small drawing helpers

static char toast[40];
static int64_t toast_until;

static void show_toast(const char *msg)
{
    strlcpy(toast, msg, sizeof(toast));
    toast_until = now_ms() + 1400;
}

static void draw_toast(void)
{
    if (now_ms() > toast_until) return;
    int w = gfx_text_width(toast, F_BOLD) + 28;
    gfx_round_rect(SCREEN_W / 2 - w / 2, 98, w, 30, 12, C_ACCENT);
    gfx_round_rect(SCREEN_W / 2 - w / 2 + 2, 100, w - 4, 26, 10, V_BAR);
    gfx_text_center(SCREEN_W / 2, 105, toast, F_BOLD, V_WHITE);
}

static void icon_picture(int x, int y, int w, int h, uint16_t fg, uint16_t bg)
{
    gfx_round_rect(x, y, w, h, 3, fg);
    gfx_rect(x + 2, y + 2, w - 4, h - 4, bg);
    gfx_circle(x + w * 3 / 4, y + h / 3, h / 7 + 1, C_YELLOW);
    gfx_triangle(x + 3, y + h - 3, x + w * 2 / 5, y + h / 3, x + w * 3 / 4, y + h - 3, fg);
}

static void icon_note(int x, int y, uint16_t c)
{
    gfx_circle(x + 3, y + 10, 3, c);
    gfx_rect(x + 5, y, 2, 10, c);
    gfx_rect(x + 5, y, 6, 2, c);
}

static void spinner(int cx, int cy, uint16_t c)
{
    int step = (int)(now_ms() / 90) % 8;
    for (int i = 0; i < 8; i++)
    {
        float a = i * 3.14159265f / 4;
        int r = i == step ? 4 : 2;
        gfx_circle(cx + (int)(13 * cosf(a)), cy + (int)(13 * sinf(a)), r, i == step ? c : C_DIM);
    }
}

static int volume_step(input_event_t ev)
{
    if (ev != EV_VOL_UP && ev != EV_VOL_DOWN) return 0;
    int v = ui_volume(ev == EV_VOL_UP ? 5 : -5);
    char msg[24];
    snprintf(msg, sizeof(msg), "Volume %d%%", v);
    show_toast(msg);
    return 1;
}

// ------------------------------------------------------------------ the viewer

typedef enum { VIEW_BACK, VIEW_EXIT } view_result_t;

static uint16_t *shot_a;   // copy of the screen for fades and slides

// Waits for picture i (it may already be loading in the background). false = cancelled with B.
static bool fetch(int i, image_t *out, bool *exit_req)
{
    if (job.state == JOB_DONE && (job.thumb || job.index != i)) job_discard();
    bool started = job.state != JOB_IDLE && !job.thumb && job.index == i;
    int64_t t0 = now_ms();
    while (1)
    {
        if (job.state == JOB_DONE && !job.thumb && job.index == i) break;
        if (job.state == JOB_DONE) job_discard();
        if (job.state == JOB_IDLE && !started) { job_start(i, false); started = true; }
        ui_background();
        input_event_t ev = input_nav(input_poll());   // (touch: tap = click, swipe = left / right, swipe down = back)
        if (ev == EV_EXIT) { *exit_req = true; return false; }
        if (ev == EV_BACK || ev == EV_STOP || ev == EV_NEXT) return false;
        volume_step(ev);
        if (now_ms() - t0 > 150) // only show "Loading" when it takes a moment
        {
            gfx_clear(C_BLACK);
            spinner(SCREEN_W / 2, 104, C_ACCENT);
            gfx_text_center(SCREEN_W / 2, 132, "Loading...", F_BOLD, V_WHITE);
            gfx_text_center(SCREEN_W / 2, 152, base_name(i), F_SMALL, V_MUTED);
            draw_toast();
            lcd_flush();
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    *out = job.img;
    memset(&job.img, 0, sizeof(job.img));
    job.state = JOB_IDLE;
    if (job.ok && out->px)
    {
        pics[i].src_w = out->rot & 1 ? out->src_h : out->src_w;
        pics[i].src_h = out->rot & 1 ? out->src_w : out->src_h;
    }
    return true;
}

static void blend_frames(const uint16_t *a, const uint16_t *b, uint16_t *d, int t /* 0..32 */)
{
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++)
    {
        uint16_t pa = a[i] >> 8 | a[i] << 8, pb = b[i] >> 8 | b[i] << 8;
        // blend red+blue and green separately (classic RGB565 trick)
        uint32_t rb = ((pa & 0xF81F) * (32 - t) + (pb & 0xF81F) * t) >> 5;
        uint32_t g = ((pa & 0x07E0) * (32 - t) + (pb & 0x07E0) * t) >> 5;
        uint16_t v = (rb & 0xF81F) | (g & 0x07E0);
        d[i] = v >> 8 | v << 8;
    }
}

static view_result_t viewer(int index, bool slideshow)
{
    image_t cur = {0};
    bool exit_req = false;
    int zoom = 0;                 // 0 = fit, 1 = 2x, 2 = 4x
    static const float ZOOMS[] = {1, 2, 4};
    int user_rot = 0;
    float cx = 0, cy = 0;
    bool info_on = false, paused = false;
    int64_t overlay_until = now_ms() + 2500, shown_at = 0;
    int way = 0;                  // how we got here: -1 / +1 = slide, 2 = fade, 0 = plain
    float kb_dx = 0, kb_dy = 0;   // Ken Burns drift
    gd_GIF *gif = NULL;
    uint8_t *gif_rgb = NULL;
    int64_t gif_next = 0;
    uint16_t *fb = lcd_framebuffer();
    if (!shot_a) shot_a = heap_caps_malloc(SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);

    // free far-away thumbnails so big photos have room
    for (int i = 0; i < pic_count; i++)
        if (pics[i].thumb && abs(i - index) > 24) { heap_caps_free(pics[i].thumb); pics[i].thumb = NULL; pics[i].state = 0; }

    bool need_load = true, redraw = true, last_overlay = false;
    while (1)
    {
        // ---- (re)load the picture
        if (need_load)
        {
            need_load = false;
            if (gif) { gd_close_gif(gif); gif = NULL; }
            heap_caps_free(gif_rgb); gif_rgb = NULL;
            if (way != 0 && shot_a) memcpy(shot_a, fb, SCREEN_W * SCREEN_H * 2);
            image_free(&cur);
            if (!fetch(index, &cur, &exit_req)) break;
            zoom = 0; user_rot = 0;
            int rot = cur.rot;
            int ew = rot & 1 ? cur.h : cur.w, eh = rot & 1 ? cur.w : cur.h;
            cx = ew / 2.0f; cy = eh / 2.0f;
            kb_dx = (rnd_sign() * 0.05f); kb_dy = (rnd_sign() * 0.04f);
            shown_at = now_ms();
            overlay_until = shown_at + 2500;
            redraw = true;
            if (cur.anim)   // animated GIF: keep the file open and play the frames
            {
                char path[320];
                full_path(path, sizeof(path), index);
                gif = gd_open_gif(path);
                gif_rgb = gif ? heap_caps_malloc((size_t)gif->width * gif->height * 3, MALLOC_CAP_SPIRAM) : NULL;
                if (!gif_rgb && gif) { gd_close_gif(gif); gif = NULL; }
                gif_next = now_ms();
            }
            // start loading the next one in the background
            if (job.state == JOB_IDLE && pic_count > 1)
                job_start((index + (way < 0 ? -1 : 1) + pic_count) % pic_count, false);
        }

        // ---- animated GIF: next frame
        if (gif && now_ms() >= gif_next && cur.px)
        {
            if (gd_get_frame(gif) <= 0) { gd_rewind(gif); gd_get_frame(gif); }
            gif_frame_to(gif, gif_rgb, &cur);
            int d = gif->gce.delay * 10;
            gif_next = now_ms() + (d < 20 ? 100 : d);
            redraw = true;
        }

        // ---- draw (only when something changed)
        int rot = (cur.rot + user_rot) & 3;
        int64_t now = now_ms();
        float t_show = (now - shown_at) / 1000.0f, interval = SLIDE_SECONDS[slide_speed];
        bool overlay_vis = info_on || now < overlay_until || (slideshow && paused);
        if (overlay_vis != last_overlay) { last_overlay = overlay_vis; redraw = true; }
        if ((slideshow && !paused && zoom == 0) || now < toast_until + 100 || way != 0) redraw = true;
        if (redraw)
        {
        redraw = false;
        if (cur.px)
        {
            int ew = rot & 1 ? cur.h : cur.w, eh = rot & 1 ? cur.w : cur.h;
            float s = fit_scale(&cur, rot, SCREEN_W, SCREEN_H) * ZOOMS[zoom];
            float vx = cx, vy = cy;
            if (slideshow && !paused && zoom == 0) // Ken Burns: slow zoom and drift
            {
                float k = fminf(t_show / interval, 1.0f);
                s *= 1.0f + 0.12f * k;
                vx = cx + kb_dx * ew * (k - 0.5f);
                vy = cy + kb_dy * eh * (k - 0.5f);
            }
            // keep the picture on screen
            float hw = SCREEN_W / 2.0f / s, hh = SCREEN_H / 2.0f / s;
            if (ew > 2 * hw) vx = fminf(fmaxf(vx, hw), ew - hw); else vx = ew / 2.0f;
            if (eh > 2 * hh) vy = fminf(fmaxf(vy, hh), eh - hh); else vy = eh / 2.0f;
            if (zoom) { cx = vx; cy = vy; }
            render(&cur, rot, s, vx, vy, fb, SCREEN_W, SCREEN_H, SCREEN_W, C_BLACK);
        }
        else
        {
            gfx_clear(C_BLACK);
            icon_picture(SCREEN_W / 2 - 22, 70, 44, 34, C_DIM, C_BLACK);
            gfx_text_center(SCREEN_W / 2, 120, cur.err[0] ? cur.err : "Can't show this picture", F_BOLD, C_RED);
            gfx_text_center(SCREEN_W / 2, 142, base_name(index), F_SMALL, V_MUTED);
        }

        // transition from the previous picture (slide when flipping, fade in a slideshow)
        if (way != 0 && shot_a && now - shown_at < 400)
        {
            static uint16_t *shot_b;
            if (!shot_b) shot_b = heap_caps_malloc(SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);
            if (shot_b)
            {
                memcpy(shot_b, fb, SCREEN_W * SCREEN_H * 2);
                if (way == 2)
                    for (int f = 1; f <= 10; f++) { blend_frames(shot_a, shot_b, fb, f * 32 / 10); lcd_flush(); }
                else
                    for (int f = 1; f <= 6; f++)
                    {
                        float e = f / 6.0f; e = e * e * (3 - 2 * e);
                        int off = (int)(e * SCREEN_W);
                        for (int y = 0; y < SCREEN_H; y++)
                        {
                            uint16_t *d = fb + y * SCREEN_W;
                            const uint16_t *ra = shot_a + y * SCREEN_W, *rb = shot_b + y * SCREEN_W;
                            for (int x = 0; x < SCREEN_W; x++)
                            {
                                int xa = x + way * off, xb = xa - way * SCREEN_W;
                                d[x] = (xa >= 0 && xa < SCREEN_W) ? ra[xa] : (xb >= 0 && xb < SCREEN_W) ? rb[xb] : C_BLACK;
                            }
                        }
                        lcd_flush();
                    }
                memcpy(fb, shot_b, SCREEN_W * SCREEN_H * 2);
            }
            way = 0;
        }
        way = 0;

        // overlays: name, size, music, hints
        if (overlay_vis)
        {
            gfx_rect(0, 0, SCREEN_W, 20, V_BAR);
            char left[64], right[48];
            snprintf(left, sizeof(left), "%d/%d  %s", index + 1, pic_count, base_name(index));
            if (cur.px)
                snprintf(right, sizeof(right), "%dx%d %s %s", pics[index].src_w, pics[index].src_h, TYPE_NAME[cur.type],
                         zoom ? (zoom == 1 ? "2x" : "4x") : "");
            else right[0] = 0;
            int rw = gfx_text_width(right, F_SMALL);
            gfx_text(6, 3, left, F_SMALL, V_WHITE, SCREEN_W - rw - 20);
            gfx_text(SCREEN_W - 6 - rw, 3, right, F_SMALL, V_MUTED, 0);

            gfx_rect(0, SCREEN_H - 20, SCREEN_W, 20, V_BAR);
            audio_status_t a;
            audio_get_status(&a);
            const song_t *song = library_get(a.song_index);
            char bottom[96];
            if (slideshow)
                snprintf(bottom, sizeof(bottom), "%s  %d s    B: %s   A: next   C: back", paused ? "Slideshow paused" : "Slideshow",
                         SLIDE_SECONDS[slide_speed], paused ? "play" : "pause");
            else if (zoom)
                snprintf(bottom, sizeof(bottom), "Stick: move   Click: zoom   C: back");
            else
                snprintf(bottom, sizeof(bottom), "<> or A: next  Click: zoom  Hold: turn  C: back");
            int x = 6;
            if (song && a.state == PLAYER_PLAYING)
            {
                icon_note(x, SCREEN_H - 17, C_ACCENT);
                x += 16;
                char m[60];
                snprintf(m, sizeof(m), "%s  |", a.title[0] ? a.title : song->name);
                x = gfx_text(x, SCREEN_H - 17, m, F_SMALL, C_ACCENT, 120) + 6;
            }
            gfx_text(x, SCREEN_H - 17, bottom, F_SMALL, V_MUTED, SCREEN_W - x - 4);
        }
        draw_toast();
        lcd_flush();
        }

        // ---- input
        ui_background();
        input_event_t ev = input_nav(input_poll());   // (touch: tap = click, swipe = left / right, swipe down = back)
        if (ev == EV_EXIT) { exit_req = true; break; }
        if (ev == EV_BACK || ev == EV_STOP) break; // C = back
        if (ev == EV_NEXT) ev = EV_RIGHT;   // A = next picture
        if (ev != EV_NONE) redraw = true;
        if (volume_step(ev)) continue;
        if (ev != EV_NONE && !(ev == EV_UP || ev == EV_DOWN)) overlay_until = now_ms() + 2500;

        int ew = rot & 1 ? cur.h : cur.w, eh = rot & 1 ? cur.w : cur.h;
        if (zoom && cur.px && (ev == EV_LEFT || ev == EV_RIGHT || ev == EV_UP || ev == EV_DOWN))
        {
            float step = 60.0f / (fit_scale(&cur, rot, SCREEN_W, SCREEN_H) * ZOOMS[zoom]);
            if (ev == EV_LEFT) cx -= step;
            if (ev == EV_RIGHT) cx += step;
            if (ev == EV_UP) cy -= step;
            if (ev == EV_DOWN) cy += step;
        }
        else if (ev == EV_LEFT || ev == EV_RIGHT)
        {
            index = (index + (ev == EV_RIGHT ? 1 : -1) + pic_count) % pic_count;
            way = ev == EV_RIGHT ? 1 : -1;
            need_load = true;
        }
        else if (ev == EV_UP || ev == EV_DOWN) info_on = !info_on;
        else if (ev == EV_SELECT && cur.px)
        {
            zoom = (zoom + 1) % 3;
            if (zoom == 0) { cx = ew / 2.0f; cy = eh / 2.0f; }
            if (zoom) paused = true;
        }
        else if (ev == EV_PLAY)
        {
            if (!slideshow) { slideshow = true; paused = false; shown_at = now_ms(); zoom = 0; cx = ew / 2.0f; cy = eh / 2.0f; }
            else { paused = !paused; if (!paused) shown_at = now_ms(); }
            show_toast(slideshow && !paused ? "Slideshow" : "Paused");
        }
        else if (ev == EV_SELECT_LONG && !slideshow && cur.px) // hold click: turn 90 degrees
        {
            user_rot = (user_rot + 1) & 3;
            zoom = 0;
            int r2 = (cur.rot + user_rot) & 3;
            cx = (r2 & 1 ? cur.h : cur.w) / 2.0f; cy = (r2 & 1 ? cur.w : cur.h) / 2.0f;
        }
        else if (ev == EV_SELECT_LONG && slideshow) // hold click in a slideshow: change the speed
        {
            slide_speed = (slide_speed + 1) % 4;
            settings_save();
            char msg[32];
            snprintf(msg, sizeof(msg), "Every %d seconds", SLIDE_SECONDS[slide_speed]);
            show_toast(msg);
        }

        // slideshow: time for the next picture
        if (slideshow && !paused && zoom == 0 && !need_load && now_ms() - shown_at > interval * 1000)
        {
            index = (index + 1) % pic_count;
            way = 2;
            need_load = true;
        }
        vTaskDelay(pdMS_TO_TICKS(gif || (slideshow && !paused) ? 5 : 15));
    }

    if (gif) gd_close_gif(gif);
    heap_caps_free(gif_rgb);
    image_free(&cur);
    // a background load may still be running; it is thrown away when it finishes
    return exit_req ? VIEW_EXIT : VIEW_BACK;
}

// ------------------------------------------------------------------ the grid

#define COLS 4
#define ROWS 3
#define TILE_W 74
#define TILE_H 55
#define GRID_X 5
#define GRID_Y 34
#define STEP_X 79
#define STEP_Y 59

static int grid_sel, grid_top;   // grid_top = first row shown

static void draw_grid(void)
{
    gfx_clear(C_BG);
    gfx_rect(0, 0, SCREEN_W, 28, C_HEADER);
    gfx_rect(0, 28, SCREEN_W, 2, C_ACCENT);
    icon_picture(8, 6, 20, 16, C_ACCENT, C_HEADER);
    gfx_text(34, 6, "Pictures", F_BOLD, C_WHITE, 0);
    char right[24];
    snprintf(right, sizeof(right), "%d / %d", pic_count ? grid_sel + 1 : 0, pic_count);
    gfx_text(SCREEN_W - 8 - gfx_text_width(right, F_SMALL), 8, right, F_SMALL, C_MUTED, 0);

    if (pic_count == 0)
    {
        icon_picture(SCREEN_W / 2 - 26, 62, 52, 40, C_DIM, C_BG);
        gfx_text_center(SCREEN_W / 2, 116, "No pictures found", F_BOLD, C_WHITE);
        gfx_text_center(SCREEN_W / 2, 140, "Put JPG / PNG / GIF / BMP files in", F_SMALL, C_MUTED);
        gfx_text_center(SCREEN_W / 2, 156, "the \"pictures\" folder on the SD card", F_SMALL, C_MUTED);
        gfx_text_center(SCREEN_W / 2, 222, "C: back", F_SMALL, C_DIM);
        draw_toast();
        lcd_flush();
        return;
    }
    int sel_row = grid_sel / COLS;
    if (sel_row < grid_top) grid_top = sel_row;
    if (sel_row >= grid_top + ROWS) grid_top = sel_row - ROWS + 1;
    for (int r = 0; r < ROWS; r++)
        for (int c = 0; c < COLS; c++)
        {
            int i = (grid_top + r) * COLS + c;
            if (i >= pic_count) break;
            int x = GRID_X + c * STEP_X, y = GRID_Y + r * STEP_Y;
            bool s = i == grid_sel;
            gfx_round_rect(x - 2, y - 2, TILE_W + 4, TILE_H + 4, 7, s ? C_WHITE : C_CARD);
            gfx_rect(x, y, TILE_W, TILE_H, C_CARD2);
            pic_t *p = &pics[i];
            if (p->state == 1 && p->thumb)
            {
                int ox = x + (TILE_W - p->tw) / 2, oy = y + (TILE_H - p->th) / 2;
                uint16_t *fb = lcd_framebuffer();
                for (int yy = 0; yy < p->th; yy++)
                    memcpy(fb + (oy + yy) * SCREEN_W + ox, p->thumb + yy * p->tw, p->tw * 2);
                if (p->type == T_GIF) // little GIF badge
                {
                    gfx_round_rect(x + TILE_W - 24, y + TILE_H - 13, 22, 11, 3, C_HEADER);
                    gfx_text(x + TILE_W - 21, y + TILE_H - 14, "GIF", &font_VeraBold11, C_ACCENT, 0);
                }
                else // a little drawing (frame + sun + mountain) = a picture
                {
                    gfx_round_rect(x + TILE_W - 21, y + TILE_H - 16, 19, 14, 3, C_HEADER);
                    icon_picture(x + TILE_W - 19, y + TILE_H - 14, 15, 10, C_WHITE, HEX(0x3A7BD5));
                }
            }
            else if (p->state == 2)
            {
                icon_picture(x + 25, y + 15, 24, 19, C_DIM, C_CARD2);
                gfx_rect(x + 22, y + 26, 30, 2, C_RED);
            }
            else
                spinner(x + TILE_W / 2, y + TILE_H / 2, C_ACCENT);
        }
    // scroll bar
    int rows = (pic_count + COLS - 1) / COLS;
    if (rows > ROWS)
    {
        int bh = 174 * ROWS / rows, by = GRID_Y + (174 - bh) * grid_top / (rows - ROWS);
        gfx_rect(SCREEN_W - 3, GRID_Y, 2, 174, C_CARD);
        gfx_rect(SCREEN_W - 3, by, 2, bh, C_ACCENT);
    }
    // name of the selected picture
    gfx_rect(0, 214, SCREEN_W, 26, C_HEADER);
    gfx_text(8, 215, pics[grid_sel].path, F_SMALL, C_WHITE, 200);
    char info[40] = "";
    if (pics[grid_sel].src_w)
        snprintf(info, sizeof(info), "%dx%d", pics[grid_sel].src_w, pics[grid_sel].src_h);
    gfx_text(SCREEN_W - 8 - gfx_text_width(info, F_SMALL), 215, info, F_SMALL, C_MUTED, 0);
    char hint[64];
    snprintf(hint, sizeof(hint), "Click: open  B: slideshow (%d s)  Hold: speed  C: back", SLIDE_SECONDS[slide_speed]);
    gfx_text(8, 227, hint, &font_DejaVu12, C_DIM, 304);
    draw_toast();
    lcd_flush();
}

static void keep_thumb_budget(void)
{
    int n = 0;
    for (int i = 0; i < pic_count; i++) if (pics[i].thumb) n++;
    while (n > MAX_THUMBS) // free the one farthest from the selection
    {
        int far = -1, dist = -1;
        for (int i = 0; i < pic_count; i++)
            if (pics[i].thumb && abs(i - grid_sel) > dist) { dist = abs(i - grid_sel); far = i; }
        if (far < 0) break;
        heap_caps_free(pics[far].thumb);
        pics[far].thumb = NULL;
        pics[far].state = 0;
        n--;
    }
}

pics_result_t pictures_browse(void)
{
    if (!job_go)
    {
        job_go = xSemaphoreCreateBinary();
        xTaskCreatePinnedToCore(loader_task, "pics", 8192, NULL, 3, NULL, 0);
        settings_load();
    }
    if (grid_sel >= pic_count) grid_sel = 0;
    int64_t last_draw = 0;
    bool dirty = true;
    while (1)
    {
        ui_background();

        // thumbnails are made one by one in the background: visible ones first, then the next rows
        if (job.state == JOB_DONE)
        {
            if (job.thumb) { job.state = JOB_IDLE; dirty = true; keep_thumb_budget(); }
            else job_discard();
        }
        if (job.state == JOB_IDLE && pic_count)
        {
            int first = grid_top * COLS, want = -1;
            for (int i = first; i < first + COLS * (ROWS + 2) && i < pic_count; i++)
                if (pics[i].state == 0) { want = i; break; }
            for (int i = first - 1; want < 0 && i >= 0 && i >= first - COLS; i--)
                if (pics[i].state == 0) want = i;
            if (want >= 0) job_start(want, true);
        }

        input_event_t ev = input_nav(input_poll());   // (touch: tap = click, swipe = left / right, swipe down = back)
        if (ev != EV_NONE) dirty = true;
        if (ev == EV_EXIT) return PICS_EXIT;
        if (ev == EV_BACK) return PICS_BACK; // C = back
        if (ev == EV_STOP) { audio_stop(); show_toast("Music stopped"); }
        volume_step(ev);
        if (pic_count)
        {
            int old = grid_sel;
            if (ev == EV_LEFT && grid_sel > 0) grid_sel--;
            else if (ev == EV_RIGHT && grid_sel < pic_count - 1) grid_sel++;
            else if (ev == EV_UP && grid_sel >= COLS) grid_sel -= COLS;
            else if (ev == EV_DOWN) grid_sel = grid_sel + COLS < pic_count ? grid_sel + COLS : (grid_sel / COLS < (pic_count - 1) / COLS ? pic_count - 1 : grid_sel);
            (void)old;
            if (ev == EV_SELECT_LONG) // hold click: slideshow speed
            {
                slide_speed = (slide_speed + 1) % 4;
                settings_save();
                char msg[32];
                snprintf(msg, sizeof(msg), "Slideshow: every %d s", SLIDE_SECONDS[slide_speed]);
                show_toast(msg);
            }
            if (ev == EV_SELECT || ev == EV_PLAY)
            {
                // wait for a running thumbnail job so the loader is free for the viewer
                while (job.state == JOB_BUSY && job.thumb) vTaskDelay(pdMS_TO_TICKS(10));
                if (job.state == JOB_DONE && job.thumb) job.state = JOB_IDLE;
                view_result_t r = viewer(grid_sel, ev == EV_PLAY);
                if (r == VIEW_EXIT) return PICS_EXIT;
                for (int i = 0; i < 10; i++) { input_poll(); vTaskDelay(pdMS_TO_TICKS(5)); }
                dirty = true;
            }
        }
        // keep the spinners moving while thumbnails load
        int64_t now = now_ms();
        bool loading = false;
        for (int i = grid_top * COLS; i < (grid_top + ROWS) * COLS && i < pic_count; i++)
            if (pics[i].state == 0) loading = true;
        if (dirty || (loading && now - last_draw > 120) || (toast_until && now < toast_until + 100 && now - last_draw > 100))
        {
            draw_grid();
            last_draw = now;
            dirty = false;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
