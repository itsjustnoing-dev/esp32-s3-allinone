// Drawing on the framebuffer: see gfx.h.
#include "gfx.h"
#include "theme.h"
#include "board.h"
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "esp_heap_caps.h"
#include "emoji.h"

#define FB lcd_framebuffer()
int lcd_width(void);
int lcd_height(void);
#define FB_W lcd_width()
#define FB_H lcd_height()

// screen pixels are RGB565 with the 2 bytes swapped (see lcd.h)
static inline uint16_t unswap(uint16_t c) { return (uint16_t)((c >> 8) | (c << 8)); }

// a over b, k = 0 (b) .. 32 (a). Both swapped. (all three colors at once in one 32-bit number)
static inline uint16_t blend(uint16_t a, uint16_t b, int k)
{
    uint32_t x = unswap(a), y = unswap(b);
    x = (x | x << 16) & 0x07E0F81F;
    y = (y | y << 16) & 0x07E0F81F;
    uint32_t r = ((x * k + y * (32 - k)) >> 5) & 0x07E0F81F;
    return unswap((uint16_t)(r | r >> 16));
}

// ---------------------------------------------------------------- the materials

enum { M_BG, M_CARD, M_CARD2, M_BAR, M_N };
#define SETS 2                                   // 0 = the fixed dark colors (games), 1 = the theme, when it is Light
static uint16_t *mat[SETS][M_N];
static uint16_t key[SETS][M_N];
static int mat_w, mat_h;
static unsigned glow_rgb, made_glow = 1;
static bool made_light;

void gfx_glow(unsigned rgb) { glow_rgb = rgb; }

static inline float sq(float x) { return x * x; }

// paint the background once, and the frosted glass versions of it
static void make_set(int set, bool light, int w, int h, unsigned glow)
{
    for (int m = 0; m < M_N; m++)
        if (!mat[set][m] && !(mat[set][m] = heap_caps_malloc(320 * 240 * 2, MALLOC_CAP_SPIRAM))) return;
    static const uint8_t bayer[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
    float gr = glow >> 16 & 255, gg = glow >> 8 & 255, gb = glow & 255;
    // how much of the glass color comes on top: cards, stronger cards, bars
    static const float part[2][M_N][4] = {
        {{0, 0, 0, 0}, {122, 134, 190, 0.155f}, {138, 150, 214, 0.27f}, {110, 120, 180, 0.085f}},
        {{0, 0, 0, 0}, {255, 255, 255, 0.80f}, {176, 188, 214, 0.42f}, {255, 255, 255, 0.62f}}};
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
        {
            float u = (float)x / w, v = (float)y / h;
            float r, g, b;
            // two soft lights: the app's own color at the top right, its neighbour color at the bottom left
            float a1 = 1 - (sq(u - 0.92f) + sq((v + 0.10f) * 0.8f)) * 1.5f, a2 = 1 - (sq(u + 0.05f) + sq((v - 1.05f) * 0.8f)) * 1.8f;
            a1 = a1 < 0 ? 0 : a1 * a1; a2 = a2 < 0 ? 0 : a2 * a2;
            if (light)
            {
                r = 240 - 8 * v; g = 243 - 8 * v; b = 251 - 4 * v;
                float k1 = a1 * 0.26f, k2 = a2 * 0.16f;
                r += (gr - r) * k1; g += (gg - g) * k1; b += (gb - b) * k1;
                r += (gb - r) * k2; g += (gr - g) * k2 * 0.5f; b += (255 - b) * k2;
            }
            else
            {
                r = 10 + 5 * v; g = 11 + 3 * v; b = 24 + 12 * v;
                float k1 = a1 * 0.30f, k2 = a2 * 0.17f;
                r += (gr - r) * k1; g += (gg - g) * k1; b += (gb - b) * k1;
                r += ((gr * 0.4f + gb * 0.6f) - r) * k2; g += (gg * 0.35f - g) * k2; b += ((gb * 0.5f + 120) - b) * k2;
            }
            int d = bayer[(y & 3) * 4 + (x & 3)];            // dithering: no stripes in the soft colors
            for (int m = 0; m < M_N; m++)
            {
                const float *p = part[light][m];
                float rr = r + (p[0] - r) * p[3], g2 = g + (p[1] - g) * p[3], bb = b + (p[2] - b) * p[3];
                int ri = (int)(rr * 2 + d) >> 4, gi = (int)(g2 * 4 + d) >> 4, bi = (int)(bb * 2 + d) >> 4;
                if (ri > 31) ri = 31;
                if (gi > 63) gi = 63;
                if (bi > 31) bi = 31;
                mat[set][m][y * w + x] = unswap((uint16_t)(ri << 11 | gi << 5 | bi));
            }
        }
}

static void materials(void)
{
    unsigned glow = glow_rgb ? glow_rgb : (th.accent_rgb ? th.accent_rgb : 0x39D6C2);
    int w = FB_W, h = FB_H;
    if (mat[0][0] && w == mat_w && h == mat_h && glow == made_glow && th.light == made_light) return;
    mat_w = w; mat_h = h; made_glow = glow; made_light = th.light;
    static const uint16_t dark[M_N] = {HEX(TH_BG), HEX(TH_CARD), HEX(TH_CARD2), HEX(TH_BAR)};
    memcpy(key[0], dark, sizeof(dark));
    make_set(0, false, w, h, glow);
    if (th.light)
    {
        uint16_t li[M_N] = {th.bg, th.card, th.card2, th.bar};
        memcpy(key[1], li, sizeof(li));
        make_set(1, true, w, h, glow);
    }
}

// the picture that belongs to this color, or NULL = just a color
static inline const uint16_t *material(uint16_t c)
{
    if (!mat[0][M_N - 1] || mat_w != FB_W) return NULL;
    for (int m = 0; m < M_N; m++) if (key[0][m] == c) return mat[0][m];
    if (made_light && mat[1][M_N - 1]) for (int m = 0; m < M_N; m++) if (key[1][m] == c) return mat[1][m];
    return NULL;
}

// ---------------------------------------------------------------- shapes

typedef struct { uint16_t *fb; const uint16_t *m; uint16_t c; int w, h; } pen_t;

static inline pen_t pen(uint16_t c) { return (pen_t){FB, material(c), c, FB_W, FB_H}; }

static inline void span(const pen_t *p, int x0, int x1, int y)     // x1 included
{
    if ((unsigned)y >= (unsigned)p->h) return;
    if (x0 < 0) x0 = 0;
    if (x1 > p->w - 1) x1 = p->w - 1;
    if (x1 < x0) return;
    uint16_t *d = p->fb + y * p->w;
    if (p->m) memcpy(d + x0, p->m + y * p->w + x0, (x1 - x0 + 1) * 2);
    else for (int x = x0; x <= x1; x++) d[x] = p->c;
}

static inline void dot(const pen_t *p, int x, int y, int k)        // k = 0..32 how much of the pixel is covered
{
    if (k <= 0 || (unsigned)x >= (unsigned)p->w || (unsigned)y >= (unsigned)p->h) return;
    int i = y * p->w + x;
    uint16_t c = p->m ? p->m[i] : p->c;
    p->fb[i] = k >= 32 ? c : blend(c, p->fb[i], k);
}

// one row of a shape, from 4 thin slices (left and right edge of each; empty = right <= left): smooth ends
static void row4(const pen_t *p, int y, const float *l, const float *r)
{
    if ((unsigned)y >= (unsigned)p->h) return;
    float lo = 1e9f, li = -1e9f, ri = 1e9f, ro = -1e9f;
    int full = 0;
    for (int i = 0; i < 4; i++)
    {
        if (r[i] <= l[i]) continue;
        full++;
        if (l[i] < lo) lo = l[i];
        if (l[i] > li) li = l[i];
        if (r[i] < ri) ri = r[i];
        if (r[i] > ro) ro = r[i];
    }
    if (!full) return;
    int a = (int)floorf(lo), b = (int)ceilf(ro) - 1;
    if (a < 0) a = 0;
    if (b > p->w - 1) b = p->w - 1;
    int sa = (int)ceilf(li), sb = (int)floorf(ri) - 1;             // this part is covered completely
    if (full < 4 || sb < sa) { sa = b + 1; sb = b; }
    for (int x = a; x <= b; x++)
    {
        if (x == sa) { span(p, sa, sb, y); x = sb; continue; }
        float s = 0;
        for (int i = 0; i < 4; i++)
        {
            float x0 = l[i] > x ? l[i] : x, x1 = r[i] < x + 1 ? r[i] : x + 1;
            if (x1 > x0) s += x1 - x0;
        }
        dot(p, x, y, (int)(s * 8 + 0.5f));
    }
}

void gfx_clear(uint16_t color)
{
    materials();
    int n = FB_W * FB_H;
    uint16_t *p = FB;
    const uint16_t *m = material(color);
    if (m) memcpy(p, m, n * 2);
    else for (int i = 0; i < n; i++) p[i] = color;
}

void gfx_rect(int x, int y, int w, int h, uint16_t color)
{
    pen_t p = pen(color);
    for (int yy = y; yy < y + h; yy++) span(&p, x, x + w - 1, yy);
}

static void corner_row(const pen_t *p, int x, int y, int w, int h, float r, int yy)
{
    float l[4], rr[4];
    for (int i = 0; i < 4; i++)
    {
        float s = yy + 0.125f + i * 0.25f, d = s < r ? r - s : s > h - r ? s - (h - r) : 0;
        float in = d > 0 ? (d >= r ? r : r - sqrtf(r * r - d * d)) : 0;
        l[i] = x + in; rr[i] = x + w - in;
    }
    row4(p, y + yy, l, rr);
}

void gfx_round_rect(int x, int y, int w, int h, int r, uint16_t color)
{
    if (w <= 0 || h <= 0) return;
    if (r * 2 > h) r = h / 2;
    if (r * 2 > w) r = w / 2;
    pen_t p = pen(color);
    // buttons and cards: a soft light from above
    bool soft = h >= 14 && h <= 50 && w >= 20 && r >= 3, glass = h >= 16 && w >= 20 && r >= 3;
    uint16_t white = 0xFFFF, black = 0;
    for (int yy = 0; yy < h; yy++)
    {
        if (soft && !p.m)
        {
            int k = yy * 8 / h;                                    // 0 (top) .. 7
            p.c = k < 3 ? blend(white, color, 3 - k) : k > 5 ? blend(black, color, k - 4) : color;
        }
        if (yy < r || yy >= h - r) corner_row(&p, x, y, w, h, r, yy);
        else span(&p, x, x + w - 1, y + yy);
    }
    if (glass && p.m)                                              // glass: a thin bright edge on top
    {
        pen_t e = {p.fb, NULL, made_light ? white : white, p.w, p.h};
        int k = made_light ? 12 : 3;
        for (int xx = x + r; xx < x + w - r; xx++) dot(&e, xx, y, k);
    }
}

void gfx_frame(int x, int y, int w, int h, int t, uint16_t color)
{
    if (w <= 0 || h <= 0) return;
    if (t < 2 || w < 14 || h < 14)
    {
        gfx_rect(x, y, w, t, color);
        gfx_rect(x, y + h - t, w, t, color);
        gfx_rect(x, y, t, h, color);
        gfx_rect(x + w - t, y, t, h, color);
        return;
    }
    // a thick frame gets round corners
    pen_t p = pen(color);
    float ro = 5 + t * 0.5f, ri = ro - t;
    for (int yy = 0; yy < h; yy++)
    {
        float l[4], r[4], il[4], ir[4];
        bool hole = false;
        for (int i = 0; i < 4; i++)
        {
            float s = yy + 0.125f + i * 0.25f;
            float d = s < ro ? ro - s : s > h - ro ? s - (h - ro) : 0;
            float in = d > 0 ? ro - sqrtf(ro * ro - d * d) : 0;
            l[i] = x + in; r[i] = x + w - in;
            il[i] = ir[i] = x + w * 0.5f;
            if (s > t && s < h - t)
            {
                float d2 = s < t + ri ? t + ri - s : s > h - t - ri ? s - (h - t - ri) : 0;
                float i2 = d2 > 0 ? ri - sqrtf(ri * ri - d2 * d2) : 0;
                il[i] = x + t + i2; ir[i] = x + w - t - i2;
                hole = true;
            }
        }
        if (!hole) { row4(&p, y + yy, l, r); continue; }
        row4(&p, y + yy, l, il);
        row4(&p, y + yy, ir, r);
    }
}

void gfx_circle(int cx, int cy, int r, uint16_t color)
{
    if (r < 0) return;
    if (r == 0) { gfx_rect(cx, cy, 1, 1, color); return; }
    pen_t p = pen(color);
    float R = r + 0.4f, mx = cx + 0.5f;
    for (int dy = -r; dy <= r; dy++)
    {
        float l[4], rr[4];
        for (int i = 0; i < 4; i++)
        {
            float s = dy - 0.375f + i * 0.25f, q = R * R - s * s, d = q > 0 ? sqrtf(q) : 0;
            l[i] = mx - d; rr[i] = mx + d;
        }
        row4(&p, cy + dy, l, rr);
    }
}

void gfx_ring(int cx, int cy, int r, int t, uint16_t color)
{
    pen_t p = pen(color);
    float R = r + 0.4f, I = R - t, mx = cx + 0.5f;
    for (int dy = -r; dy <= r; dy++)
    {
        float l[4], rr[4], il[4], ir[4];
        for (int i = 0; i < 4; i++)
        {
            float s = dy - 0.375f + i * 0.25f, q = R * R - s * s, d = q > 0 ? sqrtf(q) : 0, q2 = I * I - s * s, e = q2 > 0 ? sqrtf(q2) : 0;
            l[i] = mx - d; rr[i] = mx + d; il[i] = mx - e; ir[i] = mx + e;
        }
        row4(&p, cy + dy, l, il);
        row4(&p, cy + dy, ir, rr);
    }
}

void gfx_arc(int cx, int cy, int r, int t, int a0, int a1, uint16_t color)
{
    if (a1 - a0 >= 360) { gfx_ring(cx, cy, r, t, color); return; }
    if (a1 <= a0) return;
    pen_t p = pen(color);
    float R = r + 0.4f, I = R - t;
    for (int y = -r - 1; y <= r + 1; y++)
        for (int x = -r - 1; x <= r + 1; x++)
        {
            float d = sqrtf(x * x + y * y);
            float k = R - d + 0.5f, k2 = d - I + 0.5f;
            if (k2 < k) k = k2;
            if (k <= 0) continue;
            float a = atan2f(x, -y) * 57.29578f;
            while (a < a0) a += 360;
            while (a >= a0 + 360) a -= 360;
            if (a > a1) continue;
            dot(&p, cx + x, cy + y, k >= 1 ? 32 : (int)(k * 32));
        }
}

void gfx_triangle(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t color)
{
    pen_t p = pen(color);
    // corners in the middle of their pixels, a touch bigger so thin triangles don't get lost
    float px[3] = {x0 + 0.5f, x1 + 0.5f, x2 + 0.5f}, py[3] = {y0 + 0.5f, y1 + 0.5f, y2 + 0.5f};
    float mx = (px[0] + px[1] + px[2]) / 3, my = (py[0] + py[1] + py[2]) / 3;
    for (int i = 0; i < 3; i++)
    {
        float dx = px[i] - mx, dy = py[i] - my, d = sqrtf(dx * dx + dy * dy);
        if (d > 0.01f) { px[i] += dx / d * 0.5f; py[i] += dy / d * 0.5f; }
    }
    float ymin = fminf(py[0], fminf(py[1], py[2])), ymax = fmaxf(py[0], fmaxf(py[1], py[2]));
    int ya = (int)floorf(ymin), yb = (int)ceilf(ymax);
    if (ya < 0) ya = 0;
    if (yb > p.h) yb = p.h;
    for (int y = ya; y < yb; y++)
    {
        float l[4], r[4];
        for (int i = 0; i < 4; i++)
        {
            float s = y + 0.125f + i * 0.25f;
            l[i] = 1e9f; r[i] = -1e9f;
            for (int e = 0; e < 3; e++)
            {
                int f = (e + 1) % 3;
                float ea = py[e], eb = py[f];
                if ((s < ea) == (s < eb)) continue;
                float x = px[e] + (px[f] - px[e]) * (s - ea) / (eb - ea);
                if (x < l[i]) l[i] = x;
                if (x > r[i]) r[i] = x;
            }
        }
        row4(&p, y, l, r);
    }
}

void gfx_line(float x0, float y0, float x1, float y1, float t, uint16_t color)
{
    pen_t p = pen(color);
    float R = t * 0.5f, dx = x1 - x0, dy = y1 - y0, L = dx * dx + dy * dy;
    int ya = (int)floorf(fminf(y0, y1) - R - 1), yb = (int)ceilf(fmaxf(y0, y1) + R + 1);
    int xa = (int)floorf(fminf(x0, x1) - R - 1), xb = (int)ceilf(fmaxf(x0, x1) + R + 1);
    if (ya < 0) ya = 0;
    if (yb > p.h - 1) yb = p.h - 1;
    if (xa < 0) xa = 0;
    if (xb > p.w - 1) xb = p.w - 1;
    for (int y = ya; y <= yb; y++)
    {
        // only the part of this row that is near the line
        int a = xa, b = xb;
        if (fabsf(dy) > 1)
        {
            float q0 = (y - R - 1 - y0) / dy, q1 = (y + R + 1 - y0) / dy;
            float lo = fminf(q0, q1), hi = fmaxf(q0, q1);
            lo = lo < 0 ? 0 : lo > 1 ? 1 : lo; hi = hi < 0 ? 0 : hi > 1 ? 1 : hi;
            float ex0 = x0 + dx * lo, ex1 = x0 + dx * hi;
            int na = (int)(fminf(ex0, ex1) - R - 2), nb = (int)(fmaxf(ex0, ex1) + R + 2);
            if (na > a) a = na;
            if (nb < b) b = nb;
        }
        for (int x = a; x <= b; x++)
        {
            float u = L > 0 ? ((x - x0) * dx + (y - y0) * dy) / L : 0;
            u = u < 0 ? 0 : u > 1 ? 1 : u;
            float ex = x - x0 - dx * u, ey = y - y0 - dy * u, k = R + 0.5f - sqrtf(ex * ex + ey * ey);
            if (k > 0) dot(&p, x, y, k >= 1 ? 32 : (int)(k * 32));
        }
    }
}

// ---------------------------------------------------------------- text (UTF-8, with emoji: see emoji.h)

// characters that take no room at all (invisible marks some texts carry)
#define ZERO_WIDTH(c) ((c) == 0x200B || (c) == 0x200C || (c) == 0x200E || (c) == 0x200F || (c) == 0x2060 || (c) == 0xFEFF)

static const font_glyph_t *walk_to(const font_t *font, uint32_t c, const font_glyph_t **list, int first, int n)
{
    const uint8_t *ptr = font->data;
    const font_glyph_t *g = (const font_glyph_t *)ptr, *hit = NULL;
    while (g->code)
    {
        if (list && g->code >= first && g->code < first + n) list[g->code - first] = g;
        if (g->code == c) { hit = g; if (!list) return hit; }
        ptr += sizeof(font_glyph_t) + (g->width * g->height + 1) / 2;
        g = (const font_glyph_t *)ptr;
    }
    return hit;
}

static const font_glyph_t *find_glyph(const font_t *font, uint32_t c)
{
    // the normal letters (32..383) of the 6 fonts are found right away through a list
    static const font_t *fonts[6];
    static const font_glyph_t *quick[6][352];
    if (c > 0xFFFF || c < 32) return NULL;
    for (int i = 0; i < 6; i++)
    {
        if (!fonts[i]) { walk_to(font, 0, quick[i], 32, 352); fonts[i] = font; }
        if (fonts[i] == font) return c < 384 ? quick[i][c - 32] : walk_to(font, c, NULL, 0, 0);
    }
    return walk_to(font, c, NULL, 0, 0);
}

static int emoji_size(const font_t *font) { return font->height - 2; }

// what to draw for c: a letter of the font, an emoji picture (*emoji = true), or nothing (= a little box)
static const font_glyph_t *look_up(const font_t *font, uint32_t *c, bool *emoji)
{
    *emoji = false;
    const font_glyph_t *g = find_glyph(font, *c);
    if (g) return g;
    uint32_t p = emo_plain(*c);
    if (p && (g = find_glyph(font, p))) { *c = p; return g; }
    if (emo_is(*c)) *emoji = true;
    return NULL;
}

static int glyph_advance(const font_t *font, uint32_t c)
{
    if (ZERO_WIDTH(c)) return 0;
    bool emoji;
    const font_glyph_t *g = look_up(font, &c, &emoji);
    if (emoji) return emoji_size(font) + 2;
    if (!g) return font->height / 2 + 2;
    return g->xDelta;
}

static int shade_at(const font_glyph_t *g, int x, int y)
{
    if ((unsigned)x >= g->width || (unsigned)y >= g->height) return 0;
    int i = y * g->width + x;
    return (i & 1 ? g->data[i >> 1] : g->data[i >> 1] >> 4) & 15;
}

static int draw_glyph(int x, int y, const font_t *font, uint32_t c, uint16_t color, int scale)
{
    if (ZERO_WIDTH(c)) return 0;
    if (font == &font_bold && scale > 1)                           // big titles have real big letters (not blown up)
    {
        const font_t *big = scale == 3 ? &font_bold_x3 : &font_bold_x2;
        if (scale <= 4 && find_glyph(big, c)) return draw_glyph(x, y, big, c, color, scale == 4 ? 2 : 1);
    }
    bool emoji;
    const font_glyph_t *g = look_up(font, &c, &emoji);
    if (emoji)
    {
        int s = emoji_size(font);
        emo_draw(FB, FB_W, FB_H, x + scale, y + scale, c, s * scale);
        return (s + 2) * scale;
    }
    if (!g)   // a character the fonts don't have (Chinese, Arabic...): a little box instead of "?"
    {
        int w = font->height / 2, h = font->height - 6;
        gfx_frame(x + scale, y + 3 * scale, w * scale, h * scale, 1, color);
        return (w + 2) * scale;
    }
    static const uint8_t K[16] = {0, 2, 4, 6, 9, 11, 13, 15, 17, 19, 21, 23, 26, 28, 30, 32};
    pen_t p = {FB, NULL, color, FB_W, FB_H};                       // (text is never glass)
    int gx0 = x + g->xOffset * scale, gy0 = y + g->yOffset * scale;
    if (scale == 1)
    {
        int bit = 0;
        for (int gy = 0; gy < g->height; gy++)
            for (int gx = 0; gx < g->width; gx++, bit++)
            {
                int v = (bit & 1 ? g->data[bit >> 1] : g->data[bit >> 1] >> 4) & 15;
                if (v) dot(&p, gx0 + gx, gy0 + gy, K[v]);
            }
    }
    else   // bigger: smooth between the pixels, then make the edge crisp again
        for (int sy = -scale / 2; sy < g->height * scale + scale / 2; sy++)
            for (int sx = -scale / 2; sx < g->width * scale + scale / 2; sx++)
            {
                float fx = (sx + 0.5f) / scale - 0.5f, fy = (sy + 0.5f) / scale - 0.5f;
                int ix = (int)floorf(fx), iy = (int)floorf(fy);
                float ax = fx - ix, ay = fy - iy;
                float v = (shade_at(g, ix, iy) * (1 - ax) + shade_at(g, ix + 1, iy) * ax) * (1 - ay) +
                          (shade_at(g, ix, iy + 1) * (1 - ax) + shade_at(g, ix + 1, iy + 1) * ax) * ay;
                v = (v - 7.5f) * (scale > 2 ? 0.9f * scale / 2 : 1.35f) + 8.2f;
                if (v > 0.5f) dot(&p, gx0 + sx, gy0 + sy, v >= 15 ? 32 : (int)(v * 32 / 15));
            }
    return g->xDelta * scale;
}

int gfx_text_width(const char *text, const font_t *font)
{
    int w = 0;
    while (*text)
        w += glyph_advance(font, emo_next(&text));
    return w;
}

int gfx_text(int x, int y, const char *text, const font_t *font, uint16_t color, int max_w)
{
    int dots_w = glyph_advance(font, '.') * 3;
    bool cut = max_w > 0 && gfx_text_width(text, font) > max_w;
    int limit = x + max_w - (cut ? dots_w : 0);
    while (*text)
    {
        uint32_t c = emo_next(&text);
        if (cut && x + glyph_advance(font, c) > limit)
            break;
        x += draw_glyph(x, y, font, c, color, 1);
    }
    if (cut)
        for (int i = 0; i < 3; i++)
            x += draw_glyph(x, y, font, '.', color, 1);
    return x;
}

void gfx_text_center(int cx, int y, const char *text, const font_t *font, uint16_t color)
{
    gfx_text(cx - gfx_text_width(text, font) / 2, y, text, font, color, 0);
}

void gfx_text_big(int x, int y, const char *text, const font_t *font, uint16_t color, int scale)
{
    while (*text)
        x += draw_glyph(x, y, font, emo_next(&text), color, scale);
}

// ---------------------------------------------------------------- see-through and pictures

uint16_t gfx_mix(uint16_t a, uint16_t b, int t)
{
    if (t <= 0) return a;
    if (t >= 256) return b;
    uint16_t x = unswap(a), y = unswap(b);
    int r = ((x >> 11) * (256 - t) + (y >> 11) * t) >> 8;
    int g = (((x >> 5) & 63) * (256 - t) + ((y >> 5) & 63) * t) >> 8;
    int bl = ((x & 31) * (256 - t) + (y & 31) * t) >> 8;
    return unswap((uint16_t)((r << 11) | (g << 5) | bl));
}

void gfx_tint(int x, int y, int w, int h, uint16_t color, int t)
{
    int W = FB_W, H = FB_H, k = t >> 3;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x;
    if (y + h > H) h = H - y;
    for (int yy = y; yy < y + h; yy++)
    {
        uint16_t *p = FB + yy * W + x;
        for (int i = 0; i < w; i++) p[i] = blend(color, p[i], k);
    }
}

void gfx_shade(int x, int y, int w, int h, int keep)
{
    int W = FB_W, H = FB_H;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x;
    if (y + h > H) h = H - y;
    if (w <= 0 || h <= 0) return;
    for (int yy = y; yy < y + h; yy++)
    {
        uint16_t *p = FB + yy * W + x;
        for (int i = 0; i < w; i++)
        {
            uint16_t c = unswap(p[i]);
            int r = ((c >> 11) * keep) >> 8, g = (((c >> 5) & 63) * keep) >> 8, b = ((c & 31) * keep) >> 8;
            p[i] = unswap((uint16_t)((r << 11) | (g << 5) | b));
        }
    }
}

void gfx_shade_fade(int x, int y, int w, int h, int keep_top, int keep_bottom)
{
    for (int i = 0; i < h; i++)
        gfx_shade(x, y + i, w, 1, keep_top + (keep_bottom - keep_top) * i / (h > 1 ? h - 1 : 1));
}

void gfx_blit(int x, int y, int w, int h, const uint16_t *src, int corner, uint16_t bg)
{
    int W = FB_W, H = FB_H;
    uint16_t *fb = FB;
    for (int yy = 0; yy < h; yy++)
    {
        int sy = y + yy;
        if ((unsigned)sy >= (unsigned)H) continue;
        for (int xx = 0; xx < w; xx++)
        {
            int sx = x + xx;
            if ((unsigned)sx >= (unsigned)W) continue;
            int k = 32;
            if (corner && (yy < corner || yy >= h - corner) && (xx < corner || xx >= w - corner))   // smooth round corners
            {
                float ex = xx < corner ? corner - xx - 0.5f : xx - (w - corner) + 0.5f, ey = yy < corner ? corner - yy - 0.5f : yy - (h - corner) + 0.5f;
                float q = corner + 0.5f - sqrtf(ex * ex + ey * ey);
                k = q >= 1 ? 32 : q <= 0 ? 0 : (int)(q * 32);
            }
            uint16_t s = src[yy * w + xx], *d = &fb[sy * W + sx];
            *d = k == 32 ? s : blend(s, *d, k);
        }
    }
    (void)bg;
}

// ---------------------------------------------------------------- the Glass look: bars, buttons, windows

void gfx_line_glow(int y, uint16_t color)
{
    int W = FB_W;
    pen_t p = {FB, NULL, color, W, FB_H};
    for (int x = 0; x < W; x++)
    {
        int k = 32 - x * 30 / W;                                   // full on the left, almost gone on the right
        dot(&p, x, y, k);
        dot(&p, x, y + 1, k * 5 / 8);
        dot(&p, x, y + 2, k / 6);
        dot(&p, x, y - 1, k / 8);
    }
}

void gfx_bar(int h, uint16_t color)
{
    gfx_rect(0, 0, FB_W, h, HEX(TH_BAR));
    gfx_line_glow(h, color);
}

void gfx_button(int x, int y, int w, int h, const char *text, bool chosen, uint16_t accent)
{
    int r = h / 2 > 10 ? 10 : h / 2;
    if (chosen)
    {
        gfx_round_rect(x - 2, y - 2, w + 4, h + 4, r + 2, gfx_mix(accent, th.light ? 0xFFFF : 0, 120));   // a soft ring around it
        gfx_round_rect(x, y, w, h, r, accent);
    }
    else gfx_round_rect(x, y, w, h, r, th.card2);
    const font_t *f = h >= 22 ? &font_normal : &font_bold_s;
    gfx_text_center(x + w / 2, y + (h - f->height) / 2, text, f, chosen ? th.on_accent : th.bright);
}

void gfx_popup(int x, int y, int w, int h, uint16_t accent)
{
    for (int i = 4; i > 0; i--)                                    // a soft round shadow, a bit lower than the window
        for (int yy = 0; yy < h + 2 * i; yy++)
        {
            int R = 12 + i, e = yy < R ? R - yy : yy >= h + 2 * i - R ? yy - (h + 2 * i - R - 1) : 0, in = e ? R - (int)sqrtf(R * R + R - e * e > 0 ? R * R + R - e * e : 0) : 0;
            gfx_shade(x - i + in, y - i + 3 + yy, w + 2 * i - 2 * in, 1, 210);
        }
    gfx_round_rect(x - 1, y - 1, w + 2, h + 2, 13, gfx_mix(accent, th.light ? 0xFFFF : 0, 90));
    gfx_round_rect(x, y, w, h, 12, th.light ? HEX(0xFBFCFF) : HEX(0x14172A));
    gfx_round_rect(x + w / 2 - 22, y + 4, 44, 3, 1, accent);
}
