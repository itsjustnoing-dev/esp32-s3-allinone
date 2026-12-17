// Pixel Art: draw 16 x 16 pixel pictures (like the characters in old games).
// Stick = move, click / A = paint (hold + move = keep painting), B = pick the color under the cursor,
// START = menu: tools (pen, eraser, fill), mirror drawing, undo, new, save / open (8 slots),
// export as PNG (to /pictures/pixelart, the Media Player shows it) and "Use as Runner hero".
// Touch: draw on the grid, tap a color.
#include "games.h"
#include "png_out.h"
#include "touch.h"
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define N 16
#define CELL 12
#define GX 8
#define GY 26
#define NCOL 32
#define UNDO 10

static const unsigned PAL[NCOL] = {
    0x101018, 0x4A4A58, 0x9A9AA8, 0xFFFFFF, 0x8A1A2A, 0xFF3B3B, 0xFF8A2A, 0xFFE040,
    0xFFF0C0, 0xF2C49A, 0xC8865A, 0x7A4A2A, 0x1E6A3A, 0x3AC060, 0xA8E84A, 0x2AB0A0,
    0x1A2A6A, 0x2A6AE0, 0x5AC8FF, 0xBFF0FF, 0x6A3AB0, 0xA86AF0, 0xFF7EB6, 0xFF3A8A,
    0xFFB0A0, 0xD8A020, 0x6A7A2A, 0x0A1430, 0x5A1A2A, 0x9AF0C8, 0xD8C0FF, 0xFF6A5A,
};

static uint8_t art[N * N];          // 0 = see-through, 1..32 = color
static EXT_RAM_BSS_ATTR uint8_t undo_buf[UNDO][N * N];
static int undo_n;
static int cx = 8, cy = 8, color = 6, tool, slot = 1;
static bool mirror, dirty_file;
enum { T_PEN, T_ERASE, T_FILL };

// ---------------------------------------------------------------- files

static bool pix_save(const char *path)
{
    mkdir("/sd/pixelart", 0775);
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    fwrite("PIX1", 1, 4, f);
    fwrite(art, 1, N * N, f);
    return fclose(f) == 0;
}

static bool pix_load(const char *path, uint8_t *out)
{
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    char m[4];
    bool ok = fread(m, 1, 4, f) == 4 && !memcmp(m, "PIX1", 4) && fread(out, 1, N * N, f) == N * N;
    fclose(f);
    if (ok) for (int i = 0; i < N * N; i++) if (out[i] > NCOL) out[i] = 0;
    return ok;
}

bool hero_load(uint16_t *px, uint8_t *alpha)
{
    uint8_t a[N * N];
    if (!pix_load("/sd/pixelart/hero.pix", a)) return false;
    int used = 0;
    for (int i = 0; i < N * N; i++)
    {
        alpha[i] = a[i] != 0;
        px[i] = a[i] ? HEX(PAL[a[i] - 1]) : 0;
        used += alpha[i];
    }
    return used > 0;
}

static void slot_path(int s, char *out, int len) { snprintf(out, len, "/sd/pixelart/art%d.pix", s); }

// ---------------------------------------------------------------- editing

static void push_undo(void)
{
    if (undo_n == UNDO) { memmove(undo_buf[0], undo_buf[1], (UNDO - 1) * N * N); undo_n--; }
    memcpy(undo_buf[undo_n++], art, N * N);
}

static void put(int x, int y, int v)
{
    if (x < 0 || y < 0 || x >= N || y >= N) return;
    art[y * N + x] = v;
    if (mirror) art[y * N + (N - 1 - x)] = v;
    dirty_file = true;
}

static void fill(int x, int y, int v)
{
    int from = art[y * N + x];
    if (from == v) return;
    static EXT_RAM_BSS_ATTR int16_t st[N * N * 2];
    int sp = 0;
    st[sp++] = x; st[sp++] = y;
    while (sp)
    {
        int py = st[--sp], px = st[--sp];
        if (px < 0 || py < 0 || px >= N || py >= N || art[py * N + px] != from) continue;
        art[py * N + px] = v;
        if (sp < N * N * 2 - 8) { st[sp++] = px + 1; st[sp++] = py; st[sp++] = px - 1; st[sp++] = py; st[sp++] = px; st[sp++] = py + 1; st[sp++] = px; st[sp++] = py - 1; }
    }
    dirty_file = true;
}

static void use_tool(bool first)
{
    if (first) push_undo();
    if (tool == T_FILL) { if (first) fill(cx, cy, color); }
    else put(cx, cy, tool == T_ERASE ? 0 : color);
}

// ---------------------------------------------------------------- drawing

static void draw(const char *msg)
{
    gfx_clear(C_BG);
    gfx_rect(0, 0, SCREEN_W, 22, C_HEADER);
    gfx_line_glow(22, HEX(0xE0457B));
    gfx_text(8, 3, "PIXEL ART", F_BOLD, HEX(0xFF7EA6), 0);
    static const char *const TN[3] = {"Pen", "Eraser", "Fill"};
    char t[48];
    snprintf(t, sizeof(t), "%s%s   slot %d", TN[tool], mirror ? " + mirror" : "", slot);
    gfx_text(104, 6, t, F_SMALL, C_MUTED, 0);
    gfx_text(SCREEN_W - 8 - gfx_text_width("#: menu", F_SMALL), 6, "#: menu", F_SMALL, C_DIM, 0);
    // the grid (checkers = see-through)
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++)
        {
            int v = art[y * N + x];
            uint16_t c = v ? HEX(PAL[v - 1]) : (((x + y) & 1) ? HEX(0x2A3446) : HEX(0x222A3A));
            gfx_rect(GX + x * CELL, GY + y * CELL, CELL, CELL, c);
        }
    if (mirror) gfx_rect(GX + N * CELL / 2 - 1, GY, 1, N * CELL, HEX(0xFF7EA6));
    // the cursor
    int px = GX + cx * CELL, py = GY + cy * CELL;
    gfx_frame(px - 1, py - 1, CELL + 2, CELL + 2, 1, C_WHITE);
    gfx_frame(px - 2, py - 2, CELL + 4, CELL + 4, 1, HEX(0x000000));
    // the palette
    for (int i = 0; i < NCOL; i++)
    {
        int x = 210 + (i % 4) * 26, y = 28 + (i / 4) * 17;
        if (i + 1 == color) gfx_round_rect(x - 2, y - 2, 26, 17, 4, C_WHITE);
        gfx_round_rect(x, y, 22, 13, 3, HEX(PAL[i]));
    }
    // preview, real size and 2x
    gfx_rect(210, 170, 102, 38, HEX(0x0A101A));
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++)
        {
            int v = art[y * N + x];
            if (!v) continue;
            gfx_rect(216 + x, 181 + y, 1, 1, HEX(PAL[v - 1]));
            gfx_rect(244 + x * 2, 173 + y * 2, 2, 2, HEX(PAL[v - 1]));
        }
    gfx_text(282, 190, "1x 2x", F_SMALL, C_DIM, 0);
    gfx_rect(0, 222, SCREEN_W, 18, C_HEADER);
    gfx_text_center(SCREEN_W / 2, 224, msg ? msg : "Click: paint   B: pick color   #: menu", F_SMALL, msg ? C_YELLOW : C_MUTED);
    lcd_flush();
}

static int menu(void)
{
    static const char *const items[] = {"Pen", "Eraser", "Fill bucket", "Mirror on / off", "Undo", "Clear everything",
                                        "Save", "Open other slot", "New picture", "Use as Runner hero", "Export as PNG", "Back to drawing", "Quit (it saves)"};
    int n = 13, sel = 0;
    while (1)
    {
        draw(NULL);
        gfx_round_rect(60, 18, 200, 206, 12, HEX(0xE0457B));
        gfx_round_rect(62, 20, 196, 202, 11, C_HEADER);
        for (int i = 0; i < n; i++)
        {
            int y = 24 + i * 15;
            if (i == sel) gfx_round_rect(68, y, 184, 15, 6, C_WHITE);
            char t[40];
            if (i == 7) snprintf(t, sizeof(t), "Open slot %d", slot % 8 + 1);
            else strlcpy(t, items[i], sizeof(t));
            gfx_text(76, y + 1, t, F_SMALL, i == sel ? C_SEL_TEXT : (i >= 9 && i <= 10 ? HEX(0xFF7EA6) : C_WHITE), 0);
        }
        lcd_flush();
        input_event_t ev = game_input();
        int tx, ty;
        if (touch_tap(&tx, &ty) && tx > 62 && tx < 258 && ty >= 24 && ty < 24 + n * 15) { sel = (ty - 24) / 15; ev = EV_SELECT; }
        if (ev == EV_UP) { sel = (sel + n - 1) % n; SFX_MOVE(); }
        if (ev == EV_DOWN) { sel = (sel + 1) % n; SFX_MOVE(); }
        if (ev == EV_SELECT) { SFX_SELECT(); return sel; }
        if (ev == EV_STOP || ev == EV_SELECT_LONG) return 11;
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

void app_pixel(void)
{
    bool sd = sd_mount();
    char path[48];
    slot = score_load("px_slot", 1);
    if (slot < 1 || slot > 8) slot = 1;
    slot_path(slot, path, sizeof(path));
    memset(art, 0, sizeof(art));
    if (sd) pix_load(path, art);
    undo_n = 0;
    dirty_file = false;
    const char *msg = sd ? NULL : "No SD card: you can draw, but not save";
    int64_t msg_until = millis() + 3000;
    bool was_down = false;
    int last_x = -1, last_y = -1;
    bool dirty = true;
    while (1)
    {
        input_event_t ev = game_input();
        int ox = cx, oy = cy;
        if (ev == EV_LEFT && cx > 0) cx--;
        if (ev == EV_RIGHT && cx < N - 1) cx++;
        if (ev == EV_UP && cy > 0) cy--;
        if (ev == EV_DOWN && cy < N - 1) cy++;
        if (cx != ox || cy != oy) dirty = true;
        // paint: press = paint here, hold + move = a line of paint
        bool down = input_click_held();
        if (down && (!was_down || cx != last_x || cy != last_y)) { use_tool(!was_down); last_x = cx; last_y = cy; dirty = true; }
        was_down = down;
        if (ev == EV_STOP)
        {
            int v = art[cy * N + cx];
            if (v) { color = v; tool = T_PEN; msg = "Picked that color"; msg_until = millis() + 1200; SFX_SELECT(); }
            dirty = true;
        }
        // touch
        int tx, ty;
        static bool touching;
        if (touch_read(&tx, &ty))
        {
            if (tx >= GX && tx < GX + N * CELL && ty >= GY && ty < GY + N * CELL)
            {
                cx = (tx - GX) / CELL; cy = (ty - GY) / CELL;
                if (!touching || cx != last_x || cy != last_y) { use_tool(!touching); last_x = cx; last_y = cy; }
                touching = true;
                dirty = true;
            }
            else if (!touching && tx >= 208 && ty >= 26 && ty < 26 + 8 * 17)
            {
                int c = (tx - 208) / 26 + (ty - 26) / 17 * 4;
                if (c >= 0 && c < NCOL) { color = c + 1; if (tool == T_ERASE) tool = T_PEN; dirty = true; }
                touching = true;
            }
        }
        else touching = false;

        if (ev == EV_SELECT_LONG)
        {
            int m = menu();
            char p[64];
            msg_until = millis() + 1800;
            switch (m)
            {
            case 0: tool = T_PEN; msg = "Pen"; break;
            case 1: tool = T_ERASE; msg = "Eraser"; break;
            case 2: tool = T_FILL; msg = "Fill: click an area"; break;
            case 3: mirror = !mirror; msg = mirror ? "Mirror ON: both halves at once" : "Mirror off"; break;
            case 4: if (undo_n) { memcpy(art, undo_buf[--undo_n], N * N); msg = "Undone"; } else msg = "Nothing to undo"; break;
            case 5: push_undo(); memset(art, 0, sizeof(art)); msg = "Cleared (Undo brings it back)"; break;
            case 6: slot_path(slot, p, sizeof(p)); msg = sd && pix_save(p) ? "Saved!" : "Couldn't save"; dirty_file = false; break;
            case 7:
                if (dirty_file && sd) { slot_path(slot, p, sizeof(p)); pix_save(p); }
                slot = slot % 8 + 1;
                score_save("px_slot", slot);
                slot_path(slot, p, sizeof(p));
                memset(art, 0, sizeof(art));
                undo_n = 0;
                msg = pix_load(p, art) ? "Opened" : "Empty slot: draw something new!";
                dirty_file = false;
                break;
            case 8: push_undo(); memset(art, 0, sizeof(art)); msg = "New picture"; break;
            case 9:
                msg = sd && pix_save("/sd/pixelart/hero.pix") ? "Now play Runner: it's your hero!" : "Couldn't save";
                if (sd) sfx_play(SFX_LEVEL);
                break;
            case 10:
            {
                uint16_t img[N * N];
                for (int i = 0; i < N * N; i++) img[i] = art[i] ? HEX(PAL[art[i] - 1]) : HEX(0xFFFFFF);
                mkdir("/sd/pictures", 0775);
                mkdir("/sd/pictures/pixelart", 0775);
                static char name[64];
                if (sd && png_next_name("/sd/pictures/pixelart", "pixel", name, sizeof(name)) && png_write565(name, img, N, N, N, 8))
                {
                    snprintf(p, sizeof(p), "Saved %s", strrchr(name, '/') + 1);
                    static char m2[64];
                    strlcpy(m2, p, sizeof(m2));
                    msg = m2;
                }
                else msg = "Couldn't save the PNG";
                break;
            }
            }
            dirty = true;
            if (m == 12)
            {
                if (dirty_file && sd) { slot_path(slot, p, sizeof(p)); pix_save(p); }
                break;
            }
        }
        if (ev == EV_EXIT) break;
        if (msg && millis() > msg_until) { msg = NULL; dirty = true; }
        if (dirty) { draw(msg); dirty = false; }
        // leave with GPIO3 held? B picks a color; leaving = hold B (1 s)
        static int64_t b_since;
        if (input_btn(BTN_B) || input_btn(BTN_GPIO3)) { if (!b_since) b_since = millis(); }
        else b_since = 0;
        if (b_since && millis() - b_since > 900)
        {
            b_since = 0;
            if (dirty_file && sd) { char p[48]; slot_path(slot, p, sizeof(p)); pix_save(p); }
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
