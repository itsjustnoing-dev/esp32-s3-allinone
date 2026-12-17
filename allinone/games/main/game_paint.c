// Paint: draw with your finger (touch screen) or with the joystick cursor.
// Pictures are saved on the SD card as real PNG files in /sd/pictures/paint (paint001.png, paint002.png...).
//
// Joystick: move = cursor, hold click or A = draw, START = tools & colors, B = undo, SELECT = eraser on/off.
// Touch: draw on the picture, tap the buttons at the top.
#include "games.h"
#include "touch.h"
#include "ui.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "miniz.h"

#define TB 24                       // toolbar height; the picture is rows TB..239
#define PIC_W SCREEN_W
#define PIC_H (SCREEN_H - TB)
#define UNDO_N 10
#define PAINT_DIR SD_MOUNT "/pictures/paint"   // inside "pictures", so the Media Player shows them
#define OLD_DIR SD_MOUNT "/paint"              // where older versions saved them
#define WHITE_PX HEX(0xFFFFFF)

enum { T_PEN, T_ERASER, T_SPRAY, T_FILL, T_LINE, T_RECT, T_BOX, T_CIRCLE, T_BALL, T_RAINBOW, T_MIRROR, T_STAMP, TOOL_COUNT };
static const char *tool_names[TOOL_COUNT] = {
    "Pen", "Eraser", "Spray can", "Fill bucket", "Line", "Rectangle", "Filled box",
    "Circle", "Filled ball", "Rainbow pen", "Mirror pen", "Star stamp",
};
static const int sizes[5] = {0, 1, 2, 4, 7};   // brush radius

static const uint32_t palette[24] = {
    0x000000, 0x5A5A5A, 0xA8A8A8, 0xFFFFFF, 0xE02424, 0xFF7A1A, 0xFFD60A, 0x9BE22D, 0x2DB84B, 0x16A394, 0x2EC9F0, 0x3B7BFF,
    0x1C2F9E, 0x7B3FE4, 0xD63AF0, 0xFF6FB5, 0xFFC8A2, 0x8A5426, 0xD2A86E, 0x7A1010, 0x145A2A, 0xC9A227, 0xF5E6C8, 0x0B2545,
};

static uint16_t *cv;                // the picture (a full 320x240 buffer, rows < TB unused)
static uint16_t *undo_buf[UNDO_N];
static int undo_head, undo_count;
static int tool = T_PEN, size_i = 1, color_i = 0, prev_tool = T_PEN;
static bool changed;
static float hue;                   // rainbow pen
static char status[48];
static int64_t status_until;

// ------------------------------------------------------------------ colors

static uint16_t cur_color(void) { return HEX(palette[color_i]); }

static uint16_t hsv(float h)
{
    h = fmodf(h, 360.0f) / 60.0f;
    int i = (int)h;
    float f = h - i;
    int q = (int)(255 * (1 - f)), t = (int)(255 * f);
    switch (i)
    {
    case 0: return RGB(255, t, 0);
    case 1: return RGB(q, 255, 0);
    case 2: return RGB(0, 255, t);
    case 3: return RGB(0, q, 255);
    case 4: return RGB(t, 0, 255);
    default: return RGB(255, 0, q);
    }
}

static void say(const char *s)
{
    snprintf(status, sizeof(status), "%s", s);
    status_until = millis() + 2500;
}

// ------------------------------------------------------------------ undo

static void undo_push(void)
{
    memcpy(undo_buf[undo_head], cv, SCREEN_W * SCREEN_H * 2);
    undo_head = (undo_head + 1) % UNDO_N;
    if (undo_count < UNDO_N) undo_count++;
}

static void undo_pop(void)
{
    if (!undo_count) { say("Nothing to undo"); SFX_HIT(); return; }
    undo_head = (undo_head + UNDO_N - 1) % UNDO_N;
    undo_count--;
    memcpy(cv, undo_buf[undo_head], SCREEN_W * SCREEN_H * 2);
    changed = true;
    sfx_tone(500, 30);
}

static void clear_picture(void)
{
    uint16_t w = WHITE_PX;
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) cv[i] = w;
}

// ------------------------------------------------------------------ drawing (into the current gfx target)

static void dot(int x, int y, int r, uint16_t c)
{
    if (r == 0) gfx_rect(x, y, 1, 1, c);
    else gfx_circle(x, y, r, c);
}

static void line(int x0, int y0, int x1, int y1, int r, uint16_t c)
{
    int dx = abs(x1 - x0), dy = abs(y1 - y0), n = dx > dy ? dx : dy;
    if (n == 0) { dot(x0, y0, r, c); return; }
    int step = r > 2 ? r / 2 : 1;    // big brushes don't need every pixel
    for (int i = 0; i <= n; i += step)
        dot(x0 + (x1 - x0) * i / n, y0 + (y1 - y0) * i / n, r, c);
    dot(x1, y1, r, c);
}

static void ring(int cx, int cy, int rad, int r, uint16_t c)
{
    int steps = (int)(rad * 6.3f) + 8;
    int px0 = cx + rad, py0 = cy;
    for (int i = 1; i <= steps; i++)
    {
        float a = i * 6.2832f / steps;
        int px1 = cx + (int)lroundf(rad * cosf(a)), py1 = cy + (int)lroundf(rad * sinf(a));
        line(px0, py0, px1, py1, r, c);
        px0 = px1; py0 = py1;
    }
}

static void star(int cx, int cy, int s, uint16_t c)
{
    int ox[5], oy[5], ix[5], iy[5];
    for (int k = 0; k < 5; k++)
    {
        float a = -1.5708f + k * 1.2566f, b = a + 0.6283f;
        ox[k] = cx + (int)(s * cosf(a)); oy[k] = cy + (int)(s * sinf(a));
        ix[k] = cx + (int)(s * 0.42f * cosf(b)); iy[k] = cy + (int)(s * 0.42f * sinf(b));
    }
    for (int k = 0; k < 5; k++)
    {
        int p = (k + 4) % 5;
        gfx_triangle(ox[k], oy[k], ix[p], iy[p], ix[k], iy[k], c);
        gfx_triangle(cx, cy, ix[p], iy[p], ix[k], iy[k], c);
    }
}

static int dist(int x0, int y0, int x1, int y1) { return (int)sqrtf((float)((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0))); }

static void shape(int t, int x0, int y0, int x1, int y1)
{
    int r = sizes[size_i];
    uint16_t c = cur_color();
    int lx = x0 < x1 ? x0 : x1, rx = x0 < x1 ? x1 : x0, ty = y0 < y1 ? y0 : y1, by = y0 < y1 ? y1 : y0;
    switch (t)
    {
    case T_LINE: line(x0, y0, x1, y1, r, c); break;
    case T_RECT:
        line(lx, ty, rx, ty, r, c); line(rx, ty, rx, by, r, c);
        line(rx, by, lx, by, r, c); line(lx, by, lx, ty, r, c);
        break;
    case T_BOX: gfx_rect(lx, ty, rx - lx + 1, by - ty + 1, c); break;
    case T_CIRCLE: ring(x0, y0, dist(x0, y0, x1, y1), r, c); break;
    case T_BALL: gfx_circle(x0, y0, dist(x0, y0, x1, y1), c); break;
    }
}

static bool is_shape(int t) { return t == T_LINE || t == T_RECT || t == T_BOX || t == T_CIRCLE || t == T_BALL; }

// flood fill on the picture (scanlines, so it is quick)
static void fill(int x, int y, uint16_t nc)
{
    uint16_t oc = cv[y * SCREEN_W + x];
    if (oc == nc) return;
    int cap = 30000;
    int16_t *st = heap_caps_malloc(cap * 4, MALLOC_CAP_SPIRAM);
    if (!st) return;
    int sp = 0;
    st[sp * 2] = x; st[sp * 2 + 1] = y; sp++;
    while (sp)
    {
        sp--;
        int sx = st[sp * 2], sy = st[sp * 2 + 1];
        uint16_t *row = cv + sy * SCREEN_W;
        if (row[sx] != oc) continue;
        int l = sx, r = sx;
        while (l > 0 && row[l - 1] == oc) l--;
        while (r < SCREEN_W - 1 && row[r + 1] == oc) r++;
        for (int i = l; i <= r; i++) row[i] = nc;
        for (int d = -1; d <= 1; d += 2)
        {
            int ny = sy + d;
            if (ny < TB || ny >= SCREEN_H) continue;
            uint16_t *nr = cv + ny * SCREEN_W;
            for (int i = l; i <= r; i++)
            {
                if (nr[i] == oc && (i == l || nr[i - 1] != oc) && sp < cap)
                {
                    st[sp * 2] = i; st[sp * 2 + 1] = ny; sp++;
                }
            }
        }
    }
    free(st);
}

// ------------------------------------------------------------------ PNG files

static EXT_RAM_BSS_ATTR uint32_t crc_table[256];

static uint32_t crc32_png(uint32_t crc, const uint8_t *p, size_t n)
{
    if (!crc_table[1])
        for (uint32_t i = 0; i < 256; i++)
        {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            crc_table[i] = c;
        }
    crc = ~crc;
    while (n--) crc = crc_table[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

static void put32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

static void chunk(FILE *f, const char *type, const uint8_t *data, uint32_t len)
{
    uint8_t h[8];
    put32(h, len);
    memcpy(h + 4, type, 4);
    fwrite(h, 1, 8, f);
    if (len) fwrite(data, 1, len, f);
    uint32_t crc = crc32_png(0, (const uint8_t *)type, 4);
    crc = crc32_png(crc, data, len);
    put32(h, crc);
    fwrite(h, 1, 4, f);
}

static void px_rgb(uint16_t p, uint8_t *o)
{
    uint16_t v = (uint16_t)(p >> 8 | p << 8);   // undo the byte swap of the screen format
    int r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
    o[0] = r << 3 | r >> 2;
    o[1] = g << 2 | g >> 4;
    o[2] = b << 3 | b >> 2;
}

static bool png_save(const char *path)
{
    size_t row = 1 + PIC_W * 3, raw_len = row * PIC_H, cap = raw_len + raw_len / 8 + 1024;
    uint8_t *raw = heap_caps_malloc(raw_len, MALLOC_CAP_SPIRAM);
    uint8_t *out = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
    tdefl_compressor *comp = heap_caps_malloc(sizeof(tdefl_compressor), MALLOC_CAP_SPIRAM);
    bool ok = false;
    if (raw && out && comp)
    {
        for (int y = 0; y < PIC_H; y++)
        {
            uint8_t *o = raw + y * row;
            *o++ = 0;   // filter: none
            const uint16_t *src = cv + (y + TB) * SCREEN_W;
            for (int x = 0; x < PIC_W; x++, o += 3) px_rgb(src[x], o);
        }
        size_t in_len = raw_len, out_len = cap;
        tdefl_init(comp, NULL, NULL, TDEFL_WRITE_ZLIB_HEADER | 128);
        if (tdefl_compress(comp, raw, &in_len, out, &out_len, TDEFL_FINISH) == TDEFL_STATUS_DONE)
        {
            FILE *f = fopen(path, "wb");
            if (f)
            {
                static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
                fwrite(sig, 1, 8, f);
                uint8_t ihdr[13];
                put32(ihdr, PIC_W);
                put32(ihdr + 4, PIC_H);
                ihdr[8] = 8;    // 8 bits per color
                ihdr[9] = 2;    // RGB
                ihdr[10] = ihdr[11] = ihdr[12] = 0;
                chunk(f, "IHDR", ihdr, 13);
                chunk(f, "IDAT", out, out_len);
                chunk(f, "IEND", NULL, 0);
                ok = fclose(f) == 0;
            }
        }
    }
    free(raw); free(out); free(comp);
    return ok;
}

static int paeth(int a, int b, int c)
{
    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    return (pa <= pb && pa <= pc) ? a : (pb <= pc) ? b : c;
}

// Opens a PNG (8-bit gray / RGB / with alpha) and fits it on the picture.
static const char *png_load(const char *path)
{
    const char *err = "Can't read this file";
    FILE *f = fopen(path, "rb");
    if (!f) return err;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len < 60 || len > 4 * 1024 * 1024) { fclose(f); return "File too big"; }
    uint8_t *file = heap_caps_malloc(len, MALLOC_CAP_SPIRAM);
    uint8_t *idat = heap_caps_malloc(len, MALLOC_CAP_SPIRAM);
    uint8_t *raw = NULL;
    tinfl_decompressor *inf = NULL;
    if (!file || !idat || fread(file, 1, len, f) != (size_t)len) goto done;
    if (memcmp(file, "\x89PNG", 4)) { err = "Not a PNG picture"; goto done; }
    uint32_t w = 0, h = 0, idat_len = 0;
    int depth = 0, ctype = 0, inter = 0;
    for (long p = 8; p + 12 <= len;)
    {
        uint32_t cl = get32(file + p);
        const uint8_t *type = file + p + 4, *data = file + p + 8;
        if (p + 12 + (long)cl > len) break;
        if (!memcmp(type, "IHDR", 4)) { w = get32(data); h = get32(data + 4); depth = data[8]; ctype = data[9]; inter = data[12]; }
        else if (!memcmp(type, "IDAT", 4)) { memcpy(idat + idat_len, data, cl); idat_len += cl; }
        else if (!memcmp(type, "IEND", 4)) break;
        p += 12 + cl;
    }
    int bpp = ctype == 0 ? 1 : ctype == 2 ? 3 : ctype == 4 ? 2 : ctype == 6 ? 4 : 0;
    if (!w || !h || depth != 8 || !bpp || inter) { err = "This PNG type isn't supported"; goto done; }
    size_t row = 1 + (size_t)w * bpp, raw_len = row * h;
    if (raw_len > 12 * 1024 * 1024) { err = "Picture too big"; goto done; }
    raw = heap_caps_malloc(raw_len, MALLOC_CAP_SPIRAM);
    inf = heap_caps_malloc(sizeof(tinfl_decompressor), MALLOC_CAP_SPIRAM);
    if (!raw || !inf) { err = "Not enough memory"; goto done; }
    tinfl_init(inf);
    size_t in_len = idat_len, out_len = raw_len;
    tinfl_status st = tinfl_decompress(inf, idat, &in_len, raw, raw, &out_len,
                                       TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    if (st < 0 || out_len < raw_len) { err = "Broken PNG file"; goto done; }
    // undo the PNG filters, row by row
    for (uint32_t y = 0; y < h; y++)
    {
        uint8_t *r = raw + y * row, *cur = r + 1, *up = y ? raw + (y - 1) * row + 1 : NULL;
        int ft = r[0];
        for (size_t i = 0; i < row - 1; i++)
        {
            int a = i >= (size_t)bpp ? cur[i - bpp] : 0, b = up ? up[i] : 0, c = (up && i >= (size_t)bpp) ? up[i - bpp] : 0;
            switch (ft)
            {
            case 1: cur[i] += a; break;
            case 2: cur[i] += b; break;
            case 3: cur[i] += (a + b) / 2; break;
            case 4: cur[i] += paeth(a, b, c); break;
            }
        }
    }
    // fit it on the picture (smaller pictures are not blown up), centered on white
    float sc = 1.0f;
    if (w > PIC_W || h > PIC_H) sc = fminf((float)PIC_W / w, (float)PIC_H / h);
    int dw = (int)(w * sc), dh = (int)(h * sc), ox = (PIC_W - dw) / 2, oy = TB + (PIC_H - dh) / 2;
    clear_picture();
    for (int y = 0; y < dh; y++)
    {
        const uint8_t *src = raw + (size_t)((int)(y / sc)) * row + 1;
        uint16_t *dst = cv + (oy + y) * SCREEN_W + ox;
        for (int x = 0; x < dw; x++)
        {
            const uint8_t *p = src + (size_t)((int)(x / sc)) * bpp;
            int R, G, B, A = 255;
            if (bpp <= 2) { R = G = B = p[0]; if (bpp == 2) A = p[1]; }
            else { R = p[0]; G = p[1]; B = p[2]; if (bpp == 4) A = p[3]; }
            if (A < 255) { R = (R * A + 255 * (255 - A)) / 255; G = (G * A + 255 * (255 - A)) / 255; B = (B * A + 255 * (255 - A)) / 255; }
            dst[x] = RGB(R, G, B);
        }
    }
    err = NULL;
done:
    fclose(f);
    free(file); free(idat); free(raw); free(inf);
    return err;
}

// ------------------------------------------------------------------ little dialogs

static int ask(const char *q, const char *q2, const char **answers, int n)
{
    memcpy(lcd_framebuffer(), cv, SCREEN_W * SCREEN_H * 2);
    return ui_ask(q, q2, answers, n);
}

static void message(const char *a, const char *b, uint16_t col) { ui_message(a, b, col); }

// ------------------------------------------------------------------ save / open

// make the folder, and move pictures from the old /paint folder over (once)
static void paint_dir_ready(void)
{
    mkdir(SD_MOUNT "/pictures", 0775);
    mkdir(PAINT_DIR, 0775);
    DIR *d = opendir(OLD_DIR);
    if (!d) return;
    struct dirent *e;
    static char a[300], b[300];
    while ((e = readdir(d)))
    {
        size_t l = strlen(e->d_name);
        if (l < 5 || l > 60 || strcasecmp(e->d_name + l - 4, ".png")) continue;
        snprintf(a, sizeof(a), OLD_DIR "/%s", e->d_name);
        snprintf(b, sizeof(b), PAINT_DIR "/%s", e->d_name);
        struct stat st;
        if (stat(b, &st) != 0) rename(a, b);
    }
    closedir(d);
    rmdir(OLD_DIR);   // only works when it is empty
}

static void do_save(void)
{
    if (!sd_mount()) { message("No SD card", "Put a card in and try again.", C_RED); SFX_HIT(); vTaskDelay(pdMS_TO_TICKS(1800)); return; }
    paint_dir_ready();
    static char path[64];
    struct stat st;
    int n;
    for (n = 1; n < 1000; n++)
    {
        snprintf(path, sizeof(path), PAINT_DIR "/paint%03d.png", n);
        if (stat(path, &st) != 0) break;
    }
    memcpy(lcd_framebuffer(), cv, SCREEN_W * SCREEN_H * 2);
    message("Saving...", path + strlen(SD_MOUNT) + 1, C_WHITE);
    if (png_save(path))
    {
        changed = false;
        sfx_play(SFX_LEVEL);
        char line[48];
        snprintf(line, sizeof(line), "Saved as paint%03d.png", n);
        say(line);
    }
    else
    {
        message("Saving failed", "Is the SD card full or locked?", C_RED);
        SFX_HIT();
        vTaskDelay(pdMS_TO_TICKS(1800));
    }
}

static int cmp_name(const void *a, const void *b) { return strcmp((const char *)a, (const char *)b); }

static void do_open(void)
{
    if (!sd_mount()) { message("No SD card", NULL, C_RED); SFX_HIT(); vTaskDelay(pdMS_TO_TICKS(1500)); return; }
    typedef char name_t[64];
    name_t *names = heap_caps_malloc(200 * sizeof(name_t), MALLOC_CAP_SPIRAM);
    if (!names) return;
    int count = 0;
    paint_dir_ready();
    DIR *d = opendir(PAINT_DIR);
    if (d)
    {
        struct dirent *e;
        while ((e = readdir(d)) && count < 200)
        {
            size_t l = strlen(e->d_name);
            if (l > 4 && l < 60 && !strcasecmp(e->d_name + l - 4, ".png")) strcpy(names[count++], e->d_name);
        }
        closedir(d);
    }
    qsort(names, count, sizeof(name_t), cmp_name);
    if (!count)
    {
        message("No pictures yet", "Save one, or put PNGs in /pictures/paint", C_YELLOW);
        vTaskDelay(pdMS_TO_TICKS(2000));
        free(names);
        return;
    }
    int sel = count - 1, top = 0;   // start at the newest one
    const int ROWS = 8;
    while (1)
    {
        if (sel < top) top = sel;
        if (sel >= top + ROWS) top = sel - ROWS + 1;
        gfx_clear(C_BG);
        gfx_rect(0, 0, SCREEN_W, 26, C_HEADER);
        gfx_text(10, 5, "OPEN A PICTURE", F_BOLD, C_ACCENT, 0);
        gfx_text(SCREEN_W - 10 - gfx_text_width("/pictures/paint", F_SMALL), 7, "/pictures/paint", F_SMALL, C_DIM, 0);
        for (int i = 0; i < ROWS && top + i < count; i++)
        {
            int y = 32 + i * 23;
            bool s = top + i == sel;
            gfx_round_rect(8, y, SCREEN_W - 16, 21, 6, s ? C_WHITE : C_CARD);
            gfx_text(18, y + 3, names[top + i], F_NORMAL, s ? C_SEL_TEXT : C_WHITE, SCREEN_W - 40);
        }
        gfx_text_center(SCREEN_W / 2, 222, "Click / tap: open      B: back", F_SMALL, C_DIM);
        lcd_flush();
        int pick = -1;
        input_event_t ev = input_poll();
        if (ev == EV_EXIT) exit_to_bootmenu();
        if (ev == EV_UP && sel > 0) { sel--; SFX_MOVE(); }
        else if (ev == EV_DOWN && sel < count - 1) { sel++; SFX_MOVE(); }
        else if (ev == EV_SELECT) pick = sel;
        else if (ev == EV_STOP) break;
        int tx, ty;
        if (touch_tap(&tx, &ty) && ty >= 32 && ty < 32 + ROWS * 23)
        {
            int i = top + (ty - 32) / 23;
            if (i < count) pick = i;
        }
        if (pick >= 0)
        {
            SFX_SELECT();
            char path[96];
            snprintf(path, sizeof(path), PAINT_DIR "/%s", names[pick]);
            gfx_clear(C_BG);
            gfx_text_center(SCREEN_W / 2, 110, "Opening...", F_BOLD, C_WHITE);
            lcd_flush();
            undo_push();
            const char *err = png_load(path);
            if (err)
            {
                undo_pop();
                gfx_clear(C_BG);
                gfx_text_center(SCREEN_W / 2, 100, err, F_BOLD, C_RED);
                gfx_text_center(SCREEN_W / 2, 124, "(Paint can open 8-bit PNGs)", F_SMALL, C_MUTED);
                lcd_flush();
                SFX_HIT();
                vTaskDelay(pdMS_TO_TICKS(2000));
                continue;
            }
            changed = false;
            say(names[pick]);
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
    free(names);
}

// ------------------------------------------------------------------ tools & colors panel

static void tool_icon(int t, int cx, int cy, uint16_t fg, uint16_t bg)
{
    switch (t)
    {
    case T_PEN:
        for (int i = 0; i < 9; i++) gfx_rect(cx - 9 + i * 2, cy + 7 - i * 2, 4, 4, fg);
        gfx_triangle(cx - 12, cy + 12, cx - 9, cy + 5, cx - 5, cy + 9, C_ORANGE);
        break;
    case T_ERASER:
        gfx_round_rect(cx - 11, cy - 6, 22, 12, 3, C_PINK);
        gfx_rect(cx - 11, cy - 6, 8, 12, fg);
        break;
    case T_SPRAY:
        gfx_round_rect(cx - 2, cy - 4, 10, 16, 3, fg);
        gfx_rect(cx, cy - 8, 5, 4, fg);
        for (int i = 0; i < 7; i++) gfx_rect(cx - 12 + (i * 5) % 9, cy - 11 + (i * 7) % 12, 2, 2, C_BLUE);
        break;
    case T_FILL:
        gfx_triangle(cx - 10, cy - 4, cx + 6, cy - 4, cx - 2, cy + 10, fg);
        gfx_rect(cx - 10, cy - 7, 16, 3, fg);
        gfx_circle(cx + 9, cy + 6, 3, C_BLUE);
        break;
    case T_LINE: line(cx - 10, cy + 9, cx + 10, cy - 9, 1, fg); break;
    case T_RECT: gfx_frame(cx - 11, cy - 8, 22, 16, 2, fg); break;
    case T_BOX: gfx_rect(cx - 11, cy - 8, 22, 16, fg); break;
    case T_CIRCLE: gfx_circle(cx, cy, 10, fg); gfx_circle(cx, cy, 8, bg); break;
    case T_BALL: gfx_circle(cx, cy, 10, fg); break;
    case T_RAINBOW:
        gfx_circle(cx, cy + 6, 13, C_RED); gfx_circle(cx, cy + 6, 10, C_YELLOW);
        gfx_circle(cx, cy + 6, 7, C_BLUE); gfx_circle(cx, cy + 6, 4, bg);
        gfx_rect(cx - 14, cy + 7, 28, 8, bg);
        break;
    case T_MIRROR:
        for (int y = -11; y < 11; y += 4) gfx_rect(cx, cy + y, 1, 2, C_DIM);
        gfx_circle(cx - 7, cy - 2, 4, fg); gfx_circle(cx + 7, cy - 2, 4, fg);
        gfx_rect(cx - 10, cy + 5, 7, 2, fg); gfx_rect(cx + 4, cy + 5, 7, 2, fg);
        break;
    case T_STAMP: star(cx, cy + 1, 12, C_YELLOW); break;
    }
}

enum { P_TOOL = 0, P_SIZE = 100, P_COLOR = 200, P_UNDO = 300, P_CLEAR, P_SAVE, P_OPEN, P_TOUCH, P_EXIT, P_DRAW };

// returns P_EXIT when the user wants to leave Paint, else 0
static int tools_panel(void)
{
    static EXT_RAM_BSS_ATTR ui_t u;
    ui_clear(&u);
    for (int i = 0; i < TOOL_COUNT; i++) ui_add(&u, 8 + (i % 6) * 51, 24 + (i / 6) * 38, 48, 34, P_TOOL + i);
    for (int i = 0; i < 5; i++) ui_add(&u, 8 + i * 42, 104, 38, 24, P_SIZE + i);
    for (int i = 0; i < 24; i++) ui_add(&u, 8 + (i % 12) * 25, 136 + (i / 12) * 24, 23, 21, P_COLOR + i);
    static const char *acts[] = {"Undo", "Clear", "Save", "Open", "Touch", "Exit", "Draw!"};
    for (int i = 0; i < 7; i++) ui_add(&u, 6 + i * 44, 190, 41, 26, P_UNDO + i);
    ui_focus(&u, P_TOOL + tool);
    SFX_SELECT();
    while (1)
    {
        gfx_clear(C_BG);
        gfx_text(8, 5, "TOOLS & COLORS", F_BOLD_S, C_ACCENT, 0);
        int fid = ui_focus_id(&u);
        const char *hint = fid < P_SIZE ? tool_names[fid - P_TOOL] : fid < P_COLOR ? "Brush size" : fid < P_UNDO ? "Color" : "";
        gfx_text(SCREEN_W - 8 - gfx_text_width(hint, F_SMALL), 5, hint, F_SMALL, C_MUTED, 0);
        for (int i = 0; i < u.n; i++)
        {
            ui_btn_t *b = &u.b[i];
            int id = b->id;
            if (id < P_SIZE)
            {
                bool on = id - P_TOOL == tool;
                uint16_t bg = on ? C_WHITE : C_CARD2;
                gfx_round_rect(b->x, b->y, b->w, b->h, 6, bg);
                tool_icon(id - P_TOOL, b->x + b->w / 2, b->y + b->h / 2, on ? C_SEL_TEXT : C_WHITE, bg);
            }
            else if (id < P_COLOR)
            {
                bool on = id - P_SIZE == size_i;
                gfx_round_rect(b->x, b->y, b->w, b->h, 6, on ? C_WHITE : C_CARD2);
                dot(b->x + b->w / 2, b->y + b->h / 2, sizes[id - P_SIZE] + (id == P_SIZE), on ? C_SEL_TEXT : C_WHITE);
            }
            else if (id < P_UNDO)
            {
                gfx_rect(b->x, b->y, b->w, b->h, HEX(palette[id - P_COLOR]));
                if (id - P_COLOR == color_i) { gfx_frame(b->x, b->y, b->w, b->h, 2, C_WHITE); gfx_frame(b->x + 2, b->y + 2, b->w - 4, b->h - 4, 1, C_SEL_TEXT); }
            }
            else
            {
                uint16_t bg = id == P_DRAW ? C_GREEN : id == P_EXIT ? HEX(0x8A3434) : C_CARD2;
                gfx_round_rect(b->x, b->y, b->w, b->h, 6, bg);
                gfx_text_center(b->x + b->w / 2, b->y + 6, acts[id - P_UNDO], F_SMALL, id == P_DRAW ? C_SEL_TEXT : C_WHITE);
            }
        }
        ui_focus_frame(&u, C_YELLOW);
        gfx_text_center(SCREEN_W / 2, 224, "Click/tap: choose    # or B: back to drawing", F_SMALL, C_DIM);
        lcd_flush();

        int act = -1;
        input_event_t ev = input_poll();
        if (ev == EV_EXIT) exit_to_bootmenu();
        if (ev >= EV_UP && ev <= EV_RIGHT) { if (ui_nav(&u, ev)) SFX_MOVE(); }
        else if (ev == EV_SELECT) act = ui_focus_id(&u);
        else if (ev == EV_STOP || ev == EV_SELECT_LONG) return 0;
        int tx, ty;
        if (touch_tap(&tx, &ty)) { act = ui_hit(&u, tx, ty); if (act >= 0) ui_focus(&u, act); }
        if (act >= 0)
        {
            SFX_SELECT();
            if (act < P_SIZE) { tool = act - P_TOOL; if (tool != T_ERASER) prev_tool = tool; }
            else if (act < P_COLOR) size_i = act - P_SIZE;
            else if (act < P_UNDO) { color_i = act - P_COLOR; if (tool == T_ERASER) tool = prev_tool; }
            else if (act == P_UNDO) undo_pop();
            else if (act == P_CLEAR) { undo_push(); clear_picture(); changed = true; say("New page (Undo brings it back)"); return 0; }
            else if (act == P_SAVE) { do_save(); return 0; }
            else if (act == P_OPEN) { do_open(); return 0; }
            else if (act == P_TOUCH) touch_setup();
            else if (act == P_EXIT) return P_EXIT;
            else if (act == P_DRAW) return 0;
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

// ------------------------------------------------------------------ the main screen

enum { B_TOOLS = 1, B_COLOR, B_TOOL, B_UNDO, B_SAVE };

static void toolbar(ui_t *u)
{
    ui_clear(u);
    ui_add(u, 2, 2, 52, 20, B_TOOLS);
    ui_add(u, 58, 2, 24, 20, B_COLOR);
    ui_add(u, 86, 2, 26, 20, B_TOOL);
    ui_add(u, 216, 2, 48, 20, B_UNDO);
    ui_add(u, 268, 2, 50, 20, B_SAVE);

    gfx_rect(0, 0, SCREEN_W, TB, C_HEADER);
    gfx_round_rect(2, 2, 52, 20, 6, C_ACCENT);
    gfx_text_center(28, 5, "Tools", F_BOLD_S, C_SEL_TEXT);
    gfx_rect(58, 2, 24, 20, C_WHITE);
    gfx_rect(60, 4, 20, 16, tool == T_ERASER ? WHITE_PX : tool == T_RAINBOW ? hsv(hue) : cur_color());
    gfx_round_rect(86, 2, 26, 20, 5, C_CARD2);
    // a mini tool icon (drawn smaller by clipping into the box is too fiddly: use the name instead)
    char lbl[4] = {tool_names[tool][0], 0};
    gfx_text_center(99, 5, lbl, F_BOLD_S, C_WHITE);
    dot(124, 12, sizes[size_i] > 6 ? 6 : sizes[size_i] + (size_i == 0), C_WHITE);
    if (millis() < status_until) gfx_text(136, 6, status, F_SMALL, C_YELLOW, 78);
    else gfx_text(136, 6, tool_names[tool], F_SMALL, C_MUTED, 78);
    gfx_round_rect(216, 2, 48, 20, 6, C_CARD2);
    gfx_text_center(240, 5, "Undo", F_BOLD_S, C_WHITE);
    gfx_round_rect(268, 2, 50, 20, 6, C_GREEN);
    gfx_text_center(293, 5, "Save", F_BOLD_S, C_SEL_TEXT);
}

static void cursor(int x, int y)
{
    int r = sizes[size_i] + 3;
    uint16_t a = C_SEL_TEXT, b = C_WHITE;
    gfx_rect(x - r - 5, y, 5, 1, a); gfx_rect(x + r + 1, y, 5, 1, a);
    gfx_rect(x, y - r - 5, 1, 5, a); gfx_rect(x, y + r + 1, 1, 5, a);
    gfx_rect(x - r - 5, y + 1, 5, 1, b); gfx_rect(x + r + 1, y + 1, 5, 1, b);
    gfx_rect(x + 1, y - r - 5, 1, 5, b); gfx_rect(x + 1, y + r + 1, 1, 5, b);
    gfx_rect(x, y, 1, 1, C_RED);
}

// the first time: ask about the touch screen
static void touch_first_time(void)
{
    if (touch_calibrated() || touch_is_off()) return;
    static const char *ans[] = {"Set it up", "No touch"};
    gfx_clear(C_BG);
    memcpy(cv, lcd_framebuffer(), SCREEN_W * SCREEN_H * 2);
    int a = ask("Use the touch screen?", "Tap 3 crosses once to set it up.", ans, 2);
    if (a == 0) { if (!touch_setup()) touch_set_off(true); }
    else touch_set_off(true);   // can be turned on later: Tools > Touch
}

void app_paint(void)
{
    if (!cv) cv = heap_caps_malloc(SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);
    for (int i = 0; i < UNDO_N; i++)
        if (!undo_buf[i]) undo_buf[i] = heap_caps_malloc(SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);
    if (!cv || !undo_buf[UNDO_N - 1]) return;
    touch_first_time();
    clear_picture();
    undo_count = 0;
    changed = false;
    say(touch_enabled() ? "Draw with your finger!" : "Hold click / A to draw");

    static EXT_RAM_BSS_ATTR ui_t bar;
    float cx = SCREEN_W / 2, cy = TB + PIC_H / 2;
    bool down = false, touch_mode = false, touch_in_bar = false, touch_was = false;
    int lx = 0, ly = 0, sx = 0, sy = 0;   // last point, shape start
    int64_t last_touch = 0;
    while (1)
    {
        // ---- buttons
        input_event_t ev = input_poll();
        if (ev == EV_EXIT) exit_to_bootmenu();
        int open_panel = 0;
        if (ev == EV_SELECT_LONG && !input_click_held()) open_panel = 1;   // START (a long click is just drawing)
        else if (ev == EV_STOP && !down) undo_pop();
        else if (ev == EV_OPTION && !down)
        {
            if (tool == T_ERASER) { tool = prev_tool; say("Eraser off"); }
            else { prev_tool = tool; tool = T_ERASER; say("Eraser on"); }
            SFX_SELECT();
        }

        // ---- where is the pen?
        int tx, ty;
        bool t_down = touch_read(&tx, &ty);
        if (t_down && !touch_was) touch_in_bar = ty < TB;   // where the finger landed decides
        if (!t_down && touch_was && touch_in_bar && millis() - last_touch < 400)
        {
            int id = ui_hit(&bar, lx, ly);
            if (id == B_TOOLS || id == B_COLOR || id == B_TOOL) open_panel = 1;
            else if (id == B_UNDO) undo_pop();
            else if (id == B_SAVE) open_panel = 2;
        }
        touch_was = t_down;
        if (t_down) { last_touch = millis(); touch_mode = true; if (touch_in_bar) { lx = tx; ly = ty; } }

        int jx = input_joy_x(), jy = input_stick_y();
        if (jx || jy) touch_mode = false;
        cx += jx / 100.0f * (0.4f + 5.0f * abs(jx) / 100.0f);
        cy += jy / 100.0f * (0.4f + 5.0f * abs(jy) / 100.0f);
        if (cx < 0) cx = 0;
        if (cx > SCREEN_W - 1) cx = SCREEN_W - 1;
        if (cy < TB) cy = TB;
        if (cy > SCREEN_H - 1) cy = SCREEN_H - 1;

        bool pen = false;
        int px = (int)cx, py = (int)cy;
        if (t_down && !touch_in_bar) { pen = true; px = tx; py = ty < TB ? TB : ty; cx = px; cy = py; }
        else if (!t_down && input_click_held() && !open_panel) pen = true;

        // ---- drawing
        if (pen && !down)   // pen goes down
        {
            undo_push();
            changed = true;
            sx = lx = px; sy = ly = py;
            lcd_set_target(cv);
            if (tool == T_FILL) { fill(px, py, cur_color()); sfx_tone(300, 60); }
            else if (tool == T_STAMP) { star(px, py, sizes[size_i] * 3 + 8, cur_color()); sfx_tone(1200, 25); }
            else if (!is_shape(tool) && tool != T_SPRAY)
            {
                uint16_t c = tool == T_ERASER ? WHITE_PX : tool == T_RAINBOW ? hsv(hue) : cur_color();
                dot(px, py, sizes[size_i], c);
                if (tool == T_MIRROR) dot(SCREEN_W - 1 - px, py, sizes[size_i], c);
            }
            lcd_set_target(NULL);
            down = true;
        }
        else if (pen && down)   // pen moves
        {
            lcd_set_target(cv);
            int r = sizes[size_i];
            if (tool == T_SPRAY)
            {
                int rad = r * 2 + 6;
                for (int i = 0; i < 6 + r * 3; i++)
                {
                    int ox = rnd(rad * 2 + 1) - rad, oy = rnd(rad * 2 + 1) - rad;
                    if (ox * ox + oy * oy <= rad * rad && py + oy >= TB) gfx_rect(px + ox, py + oy, 1, 1, cur_color());
                }
            }
            else if (!is_shape(tool) && tool != T_FILL && tool != T_STAMP && (px != lx || py != ly))
            {
                uint16_t c = tool == T_ERASER ? WHITE_PX : cur_color();
                if (tool == T_RAINBOW) { hue += dist(lx, ly, px, py) * 2.0f; c = hsv(hue); }
                line(lx, ly, px, py, r, c);
                if (tool == T_MIRROR) line(SCREEN_W - 1 - lx, ly, SCREEN_W - 1 - px, py, r, c);
            }
            lcd_set_target(NULL);
            lx = px; ly = py;
        }
        else if (!pen && down)   // pen goes up
        {
            if (is_shape(tool))
            {
                lcd_set_target(cv);
                shape(tool, sx, sy, lx, ly);
                lcd_set_target(NULL);
                sfx_tone(900, 20);
            }
            down = false;
        }

        // ---- panels
        if (open_panel == 1 && !down)
        {
            if (tools_panel() == P_EXIT)
            {
                if (changed)
                {
                    static const char *ans[] = {"Save", "Don't save", "Cancel"};
                    int a = ask("Save your picture?", "Otherwise it's gone.", ans, 3);
                    if (a == 0) do_save();
                    if (a == 0 || a == 1) return;
                }
                else return;
            }
            for (int i = 0; i < 10; i++) { input_poll(); touch_tap(&tx, &ty); vTaskDelay(pdMS_TO_TICKS(5)); }
            touch_was = false;
        }
        else if (open_panel == 2 && !down) do_save();

        // ---- show it
        uint16_t *fb = lcd_framebuffer();
        memcpy(fb + TB * SCREEN_W, cv + TB * SCREEN_W, SCREEN_W * PIC_H * 2);
        if (down && is_shape(tool)) shape(tool, sx, sy, lx, ly);   // preview while dragging
        toolbar(&bar);
        if (!touch_mode || millis() - last_touch > 3000) cursor((int)cx, (int)cy);
        lcd_flush();
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}
