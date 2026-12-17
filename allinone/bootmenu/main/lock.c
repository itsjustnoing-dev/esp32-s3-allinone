// Password lock, asked when the device is switched on. 3 kinds:
//   PIN      : 4 to 8 numbers
//   Password : letters, numbers and symbols (an on-screen keyboard)
//   Pattern  : connect 4 or more of the 3x3 dots (joystick + click, or drag with a finger)
// Forgot it? Press SELECT on the lock screen and do your SECRET MOVES (6 joystick moves / buttons you chose when
// you made the lock). The right moves let you make a new lock. Switching between apps doesn't ask again.
// Works on the wide screen and on the tall one (Phone look).
#include "lock.h"
#include "pad.h"
#include "board.h"
#include "gfx.h"
#include "lcd.h"
#include "input.h"
#include "touch.h"
#include "devtest.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_attr.h"
#include "nvs.h"

#include "theme.h"
#define C_BG     th.bg       // Dark / Light: see theme.h
#define C_CARD   th.card
#define C_CARD2  th.card2
#define C_TEXT   th.text
#define C_BRIGHT th.bright
#define C_DIM    th.dim
#define C_GREEN  HEX(0x40D060)
#define C_RED    HEX(0xFF5C5C)
#define C_ORANGE HEX(0xFFB454)
#define F_SMALL  (&font_small)
#define F_TEXT   (&font_normal)
#define F_BOLD   (&font_bold)
#define F_BOLDS  (&font_bold_s)

enum { LT_PIN = 0, LT_PASS, LT_PATTERN };
enum { R_CANCEL = 0, R_OK, R_FORGOT };
#define PATTERN_LEN 6
static uint16_t acc;
static RTC_NOINIT_ATTR uint32_t unlocked_magic;   // survives app switches (software restarts), not power-off
#define UNLOCKED 0x0C0FFEE5

static int64_t ms(void) { return esp_timer_get_time() / 1000; }
static int W(void) { return lcd_width(); }
static int H(void) { return lcd_height(); }
static bool tall(void) { return lcd_height() > lcd_width(); }

static uint32_t hash(const char *s)
{
    uint32_t h = 2166136261u;
    for (const char *p = "allinone-lock:"; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return h ? h : 1;
}

static uint32_t get_u32(const char *key)
{
    nvs_handle_t h;
    uint32_t v = 0;
    if (nvs_open("lock", NVS_READONLY, &h) == ESP_OK) { nvs_get_u32(h, key, &v); nvs_close(h); }
    return v;
}

static void put_u32(const char *key, uint32_t v)
{
    nvs_handle_t h;
    if (nvs_open("lock", NVS_READWRITE, &h) != ESP_OK) return;
    if (v) nvs_set_u32(h, key, v);
    else nvs_erase_key(h, key);
    nvs_commit(h);
    nvs_close(h);
}

bool lock_enabled(void) { return get_u32("pin") != 0; }
static int lock_type(void) { uint32_t t = get_u32("type"); return t ? (int)t - 1 : LT_PIN; }   // stored +1 (0 = old PIN locks)

static void wait_release(void)
{
    int64_t until = ms() + 2000;
    while (input_buttons_raw() && ms() < until) vTaskDelay(pdMS_TO_TICKS(10));
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (input_poll() != EV_NONE) {}
}

static void padlock(int cx, int cy, uint16_t c, bool open)
{
    int o = open ? 5 : 0;
    gfx_circle(cx, cy - 10 - o, 11, c);
    gfx_circle(cx, cy - 10 - o, 7, C_BG);
    gfx_rect(cx - 11, cy - 10 - o, 22, 10 + o, C_BG);
    gfx_rect(cx - 11, cy - 12 - o, 4, 12 + o, c);
    if (!open) gfx_rect(cx + 7, cy - 12, 4, 12, c);
    gfx_round_rect(cx - 15, cy - 2, 30, 22, 5, c);
    gfx_circle(cx, cy + 7, 3, C_BG);
    gfx_rect(cx - 1, cy + 8, 3, 6, C_BG);
}

static void message(const char *a, const char *b, uint16_t col, int wait)
{
    int w = W() - 30;
    gfx_round_rect(15, H() / 2 - 36, w, 72, 14, C_CARD);
    gfx_text_center(W() / 2, H() / 2 - 22, a, F_BOLD, col);
    if (b) gfx_text(26, H() / 2 + 2, b, F_SMALL, C_TEXT, w - 22);
    lcd_flush();
    vTaskDelay(pdMS_TO_TICKS(wait));
}

// the title area: a padlock, the title, a hint (left side when wide, top when tall)
static void title_area(const char *title, const char *sub, bool can_forget, int *area_x, int *area_y)
{
    gfx_clear(C_BG);
    if (tall())
    {
        padlock(W() / 2, 30, acc, false);
        gfx_text_center(W() / 2, 58, title, F_BOLD, C_BRIGHT);
        gfx_text_center(W() / 2, 76, sub, F_SMALL, C_DIM);
        if (can_forget) gfx_text_center(W() / 2, H() - 16, "Forgot it? Press D", F_SMALL, C_ORANGE);
        *area_x = 0;
        *area_y = 92;
    }
    else
    {
        padlock(62, 50, acc, false);
        gfx_text_center(62, 84, title, F_BOLD, C_BRIGHT);
        gfx_text_center(62, 104, sub, F_SMALL, C_DIM);
        if (can_forget)
        {
            gfx_round_rect(8, 176, 108, 34, 10, C_CARD);
            gfx_text_center(62, 180, "Forgot it?", F_BOLDS, C_ORANGE);
            gfx_text_center(62, 194, "press D", F_SMALL, C_DIM);
        }
        *area_x = 124;
        *area_y = 0;
    }
}

static void dots(int cx, int y, int n, int shake)
{
    int d = n < 4 ? 4 : n;
    for (int i = 0; i < d; i++) gfx_circle(cx - (d - 1) * 8 + i * 16 + shake, y, 5, i < n ? acc : C_CARD2);
}

// ------------------------------------------------------------------ 1) PIN: the number pad

static const char *KEYS[12] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "<", "0", "OK"};

static int pin_pad(const char *title, const char *sub, char *out, bool can_forget, bool is_lock)
{
    int sel = 4, n = 0;
    out[0] = 0;
    wait_release();
    int64_t shake_until = 0;
    while (1)
    {
        int ax, ay;
        title_area(title, sub, can_forget, &ax, &ay);
        int shake = ms() < shake_until ? ((ms() / 40) % 2 ? 4 : -4) : 0;
        int kw = tall() ? 62 : 58, kh = tall() ? 42 : 44;
        int kx = tall() ? (W() - 3 * (kw + 4)) / 2 : ax + 8, ky = tall() ? ay + 30 : 34;
        if (tall()) dots(W() / 2, ay + 10, n, shake);
        else dots(62, 140, n, shake);
        for (int i = 0; i < 12; i++)
        {
            int x = kx + (i % 3) * (kw + 4), y = ky + (i / 3) * (kh + 4);
            bool s = i == sel;
            gfx_round_rect(x, y, kw, kh, 12, s ? acc : (i == 11 ? C_CARD2 : C_CARD));
            gfx_text_center(x + kw / 2, y + kh / 2 - 8, KEYS[i], F_BOLD, s ? C_BG : (i == 11 && n >= 4 ? C_GREEN : C_BRIGHT));
        }
        lcd_flush();

        pad_typing();                                  // (the keypad: just type the code, A or # = OK)
        input_event_t ev = input_poll();
        int press = -1, pk = pad_char();
        if (pk >= '0' && pk <= '9') press = pk == '0' ? 10 : pk - '1';
        static int64_t a_at;
        if (pk == 'A') { press = 11; a_at = ms(); }
        if (ev == EV_SELECT && ms() - a_at < 300) { ev = EV_NONE; if (press != 11) press = -1; }   // (A also says "select")
        if (ev == EV_LEFT && sel % 3) sel--;
        if (ev == EV_RIGHT && sel % 3 < 2) sel++;
        if (ev == EV_UP && sel >= 3) sel -= 3;
        if (ev == EV_DOWN && sel < 9) sel += 3;
        if (ev == EV_SELECT) press = sel;
        if (ev == EV_SELECT_LONG) press = 11;   // START = OK
        if (ev == EV_OPTION && can_forget) return R_FORGOT;
        if (ev == EV_STOP)
        {
            if (n) out[--n] = 0;
            else if (!is_lock) return R_CANCEL;
        }
        int tx, ty;
        if (touch_tap(&tx, &ty))
        {
            int c = (tx - kx) / (kw + 4), r = (ty - ky) / (kh + 4);
            if (tx >= kx && ty >= ky && c < 3 && r < 4) press = sel = r * 3 + c;
        }
        if (press >= 0)
        {
            if (press == 9) { if (n) out[--n] = 0; }
            else if (press == 11)
            {
                if (n >= 4) return R_OK;
                shake_until = ms() + 300;   // too short
            }
            else if (n < 8) { out[n++] = KEYS[press][0]; out[n] = 0; }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

// ------------------------------------------------------------------ 2) Password: a little keyboard

static const char *ROWS[3][4] = {
    {"1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm.-"},
    {"1234567890", "QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM,_"},
    {"!@#$%^&*()", "+=/\\|~`<>?", "[]{};:'\"", ",._-0123"},
};
static const char *SPECIAL[4] = {"Aa", "#+=", "space", "OK"};

static int text_pad(const char *title, const char *sub, char *out, int max, bool can_forget, bool is_lock)
{
    int n = 0, row = 1, col = 0, layer = 0;
    out[0] = 0;
    int64_t show_until = 0, shake_until = 0;
    wait_release();
    while (1)
    {
        gfx_clear(C_BG);
        int w = W(), h = H(), top = tall() ? 70 : 8;
        if (tall())
        {
            padlock(w / 2, 26, acc, false);
            gfx_text_center(w / 2, 46, title, F_BOLD, C_BRIGHT);
        }
        else gfx_text(10, 8, title, F_BOLD, C_BRIGHT, 0);
        // the field: dots, the last letter shows for a moment
        int fy = tall() ? top : 30, shake = ms() < shake_until ? ((ms() / 40) % 2 ? 4 : -4) : 0;
        gfx_round_rect(8 + shake, fy, w - 16, 26, 10, C_CARD);
        char shown[40] = "";
        for (int i = 0; i < n && i < 30; i++) shown[i] = (i == n - 1 && ms() < show_until) ? out[i] : '*';
        shown[n < 30 ? n : 30] = 0;
        gfx_text(18 + shake, fy + 5, n ? shown : sub, F_TEXT, n ? C_BRIGHT : C_DIM, w - 36);
        // the keys
        int ky = fy + 34, kh = tall() ? 34 : 30, gap = 3;
        for (int r = 0; r < 5; r++)
        {
            int cnt = r < 4 ? (int)strlen(ROWS[layer][r]) : 4;
            int kw = r < 4 ? (w - 8 - gap * 9) / 10 : (w - 8 - gap * 3) / 4;
            int x0 = r < 4 ? (w - (cnt * kw + (cnt - 1) * gap)) / 2 : 4;
            for (int c = 0; c < cnt; c++)
            {
                int x = x0 + c * (kw + gap), y = ky + r * (kh + gap);
                bool s = r == row && c == col;
                gfx_round_rect(x, y, kw, kh, 6, s ? acc : r == 4 ? C_CARD2 : C_CARD);
                char t[8];
                if (r < 4) { t[0] = ROWS[layer][r][c]; t[1] = 0; }
                else snprintf(t, sizeof(t), "%s", SPECIAL[c]);
                gfx_text_center(x + kw / 2, y + kh / 2 - 7, t, r < 4 ? F_TEXT : F_BOLDS, s ? C_BG : (r == 4 && c == 3 && n >= 4 ? C_GREEN : C_BRIGHT));
            }
        }
        const char *hint = can_forget ? "B: delete   #: OK   D: forgot" : "B: delete   #: OK";
        gfx_text_center(w / 2, h - 14, hint, F_SMALL, can_forget ? C_ORANGE : C_DIM);
        lcd_flush();

        input_event_t ev = input_poll();
        int cnt = row < 4 ? (int)strlen(ROWS[layer][row]) : 4;
        if (ev == EV_LEFT) col = (col + cnt - 1) % cnt;
        if (ev == EV_RIGHT) col = (col + 1) % cnt;
        if (ev == EV_UP || ev == EV_DOWN)
        {
            row = (row + (ev == EV_DOWN ? 1 : 4)) % 5;
            int c2 = row < 4 ? (int)strlen(ROWS[layer][row]) : 4;
            if (col >= c2) col = c2 - 1;
        }
        bool press = ev == EV_SELECT;
        int tx, ty;
        if (touch_tap(&tx, &ty) && ty >= ky)
        {
            int r = (ty - ky) / (kh + gap);
            if (r >= 0 && r < 5)
            {
                int c2 = r < 4 ? (int)strlen(ROWS[layer][r]) : 4;
                int kw = r < 4 ? (w - 8 - gap * 9) / 10 : (w - 8 - gap * 3) / 4;
                int x0 = r < 4 ? (w - (c2 * kw + (c2 - 1) * gap)) / 2 : 4;
                int c = (tx - x0) / (kw + gap);
                if (tx >= x0 && c >= 0 && c < c2) { row = r; col = c; press = true; }
            }
        }
        if (ev == EV_OPTION && can_forget) return R_FORGOT;
        if (ev == EV_STOP)
        {
            if (n) out[--n] = 0;
            else if (!is_lock) return R_CANCEL;
        }
        bool ok = ev == EV_SELECT_LONG;
        if (press)
        {
            if (row < 4) { if (n < max - 1) { out[n++] = ROWS[layer][row][col]; out[n] = 0; show_until = ms() + 900; } }
            else if (col == 0) layer = layer == 1 ? 0 : 1;
            else if (col == 1) layer = layer == 2 ? 0 : 2;
            else if (col == 2) { if (n < max - 1) { out[n++] = ' '; out[n] = 0; } }
            else ok = true;
        }
        if (ok)
        {
            if (n >= 4) return R_OK;
            shake_until = ms() + 300;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

// ------------------------------------------------------------------ 3) Pattern: 3x3 dots

static void pattern_geom(int ax, int ay, int *gx, int *gy, int *step)
{
    int size = tall() ? W() - 50 : H() - 40;
    *step = size / 2;
    *gx = tall() ? (W() - size) / 2 : ax + (W() - ax - size) / 2;
    *gy = tall() ? ay + 20 : (H() - size) / 2;
}

// unlock = true: it checks the pattern after every dot (wanted = its hash) and opens right away
static int pattern_pad(const char *title, const char *sub, char *out, bool can_forget, bool is_lock, uint32_t wanted)
{
    int path[9], n = 0, cur = 4;
    bool dragging = false;
    int64_t wrong_until = 0;
    wait_release();
    while (1)
    {
        int ax, ay, gx, gy, st;
        title_area(title, sub, can_forget, &ax, &ay);
        pattern_geom(ax, ay, &gx, &gy, &st);
        bool wrong = ms() < wrong_until;
        uint16_t lc = wrong ? C_RED : acc;
        for (int i = 1; i < n; i++)
        {
            int x0 = gx + path[i - 1] % 3 * st, y0 = gy + path[i - 1] / 3 * st, x1 = gx + path[i] % 3 * st, y1 = gy + path[i] / 3 * st;
            for (int t = -2; t <= 2; t++)   // a thick line
            {
                gfx_triangle(x0 + t, y0, x1 + t, y1, x1 + t, y1 + 1, lc);
                gfx_triangle(x0, y0 + t, x1, y1 + t, x1 + 1, y1 + t, lc);
            }
        }
        for (int i = 0; i < 9; i++)
        {
            int x = gx + i % 3 * st, y = gy + i / 3 * st;
            bool used = false;
            for (int k = 0; k < n; k++) if (path[k] == i) used = true;
            if (i == cur && !dragging) gfx_circle(x, y, 15, C_CARD2);
            gfx_circle(x, y, used ? 9 : 6, used ? lc : C_DIM);
            if (i == cur && !dragging) gfx_circle(x, y, 3, C_BRIGHT);
        }
        if (!tall()) gfx_text_center(62, 140, n ? "#: done" : "click the dots", F_SMALL, C_DIM);
        else gfx_text_center(W() / 2, H() - 32, n ? "#: done   B: undo" : "click or drag the dots", F_SMALL, C_DIM);
        lcd_flush();

        // touch: drag across the dots
        int tx, ty;
        bool down = touch_read(&tx, &ty);
        if (down)
        {
            dragging = true;
            for (int i = 0; i < 9; i++)
            {
                int dx = tx - (gx + i % 3 * st), dy = ty - (gy + i / 3 * st);
                bool used = false;
                for (int k = 0; k < n; k++) if (path[k] == i) used = true;
                if (!used && dx * dx + dy * dy < 22 * 22 && n < 9) path[n++] = i;
            }
        }
        bool finish = false;
        if (!down && dragging) { dragging = false; finish = n >= 4; if (n < 4) n = 0; }
        input_event_t ev = input_poll();
        if (ev == EV_LEFT && cur % 3) cur--;
        if (ev == EV_RIGHT && cur % 3 < 2) cur++;
        if (ev == EV_UP && cur >= 3) cur -= 3;
        if (ev == EV_DOWN && cur < 6) cur += 3;
        if (ev == EV_SELECT)
        {
            bool used = false;
            for (int k = 0; k < n; k++) if (path[k] == cur) used = true;
            if (!used && n < 9) path[n++] = cur;
        }
        if (ev == EV_STOP)
        {
            if (n) n--;
            else if (!is_lock) return R_CANCEL;
        }
        if (ev == EV_OPTION && can_forget) return R_FORGOT;
        if (ev == EV_SELECT_LONG) finish = true;
        for (int k = 0; k < n; k++) out[k] = '1' + path[k];
        out[n] = 0;
        if (wanted && n >= 4 && hash(out) == wanted) return R_OK;   // opens as soon as it's right
        if (finish)
        {
            if (n >= 4 && !wanted) return R_OK;
            wrong_until = ms() + 600;
            if (wanted && n >= 4) return R_OK;   // (wrong: the caller says so)
            n = 0;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

static int ask(int type, const char *title, const char *sub, char *out, bool can_forget, bool is_lock, uint32_t wanted)
{
    if (type == LT_PASS) return text_pad(title, sub, out, 24, can_forget, is_lock);
    if (type == LT_PATTERN) return pattern_pad(title, sub, out, can_forget, is_lock, wanted);
    return pin_pad(title, sub, out, can_forget, is_lock);
}

// ------------------------------------------------------------------ the secret moves (to get back in)

static const struct { uint32_t bit; const char *name; } MOVES[] = {
    {TB_UP, "UP"}, {TB_DOWN, "DOWN"}, {TB_LEFT, "LEFT"}, {TB_RIGHT, "RIGHT"}, {TB_A, "A"}, {TB_B, "B"},
    {TB_START, "#"}, {TB_SELECT, "D"}, {TB_CLICK, "CLICK"}, {TB_STOP, "C"},
};
#define MOVE_N (int)(sizeof(MOVES) / sizeof(MOVES[0]))

static void move_icon(int cx, int cy, int m, uint16_t c)
{
    if (m == 0) gfx_triangle(cx, cy - 9, cx - 8, cy + 6, cx + 8, cy + 6, c);
    else if (m == 1) gfx_triangle(cx, cy + 9, cx - 8, cy - 6, cx + 8, cy - 6, c);
    else if (m == 2) gfx_triangle(cx - 9, cy, cx + 6, cy - 8, cx + 6, cy + 8, c);
    else if (m == 3) gfx_triangle(cx + 9, cy, cx - 6, cy - 8, cx - 6, cy + 8, c);
    else gfx_text_center(cx, cy - 7, MOVES[m].name[1] ? "OK" : MOVES[m].name, F_BOLDS, c);
}

static bool record_moves(const char *title, const char *sub, char *out)
{
    int n = 0;
    int8_t got[PATTERN_LEN];
    wait_release();
    uint32_t prev = input_buttons_raw();
    int64_t last = ms();
    while (n < PATTERN_LEN)
    {
        uint32_t now = input_buttons_raw(), pressed = now & ~prev;
        prev = now;
        for (int m = 0; m < MOVE_N && n < PATTERN_LEN; m++)
            if (pressed & MOVES[m].bit) { got[n] = m; out[n++] = 'a' + m; last = ms(); break; }
        out[n] = 0;
        gfx_clear(C_BG);
        gfx_text_center(W() / 2, 14, title, F_BOLD, C_BRIGHT);
        gfx_text_center(W() / 2, 38, sub, F_SMALL, C_DIM);
        int bw = tall() ? 34 : 38, gap = tall() ? 4 : 8, x0 = (W() - PATTERN_LEN * bw - (PATTERN_LEN - 1) * gap) / 2;
        for (int i = 0; i < PATTERN_LEN; i++)
        {
            int x = x0 + i * (bw + gap), y = 80;
            gfx_round_rect(x, y, bw, bw, 10, i < n ? acc : C_CARD);
            if (i < n) move_icon(x + bw / 2, y + bw / 2, got[i], C_BG);
            else gfx_text_center(x + bw / 2, y + bw / 2 - 7, "?", F_BOLD, C_DIM);
        }
        gfx_text_center(W() / 2, 140, "joystick: up down left right click", F_SMALL, C_TEXT);
        gfx_text_center(W() / 2, 156, "keys: A B C D #", F_SMALL, C_TEXT);
        gfx_text_center(W() / 2, 186, "Remember it like a dance move!", F_SMALL, acc);
        lcd_flush();
        if (ms() - last > 20000) return false;
        vTaskDelay(pdMS_TO_TICKS(15));
    }
    vTaskDelay(pdMS_TO_TICKS(300));
    return true;
}

// ------------------------------------------------------------------ making a lock

static void type_icon(int cx, int cy, int t, uint16_t c)
{
    if (t == LT_PIN) { for (int i = 0; i < 9; i++) gfx_circle(cx - 8 + i % 3 * 8, cy - 8 + i / 3 * 8, 2, c); }
    else if (t == LT_PASS) { gfx_round_rect(cx - 13, cy - 6, 26, 12, 4, c); for (int i = 0; i < 4; i++) gfx_circle(cx - 8 + i * 5, cy, 1, C_BG); }
    else
    {
        for (int i = 0; i < 9; i++) gfx_circle(cx - 9 + i % 3 * 9, cy - 9 + i / 3 * 9, 2, c);
        for (int k = 0; k < 9; k++) { gfx_rect(cx - 9 + k, cy - 9, 1, 2, c); gfx_rect(cx, cy - 9 + k * 2, 2, 1, c); }
    }
}

static int choose_type(void)
{
    static const char *name[3] = {"PIN", "Password", "Pattern"};
    static const char *info[3] = {"4-8 numbers", "letters, numbers, symbols", "connect the dots"};
    int sel = 0;
    wait_release();
    while (1)
    {
        gfx_clear(C_BG);
        gfx_text_center(W() / 2, 12, "What kind of lock?", F_BOLD, C_BRIGHT);
        for (int i = 0; i < 3; i++)
        {
            int y = 44 + i * (tall() ? 70 : 58), h = tall() ? 62 : 52;
            bool s = i == sel;
            if (s) gfx_round_rect(10, y - 2, W() - 20, h + 4, 14, acc);
            gfx_round_rect(12, y, W() - 24, h, 12, s ? C_CARD2 : C_CARD);
            gfx_circle(40, y + h / 2, 18, s ? acc : C_CARD2);
            type_icon(40, y + h / 2, i, s ? C_BG : C_BRIGHT);
            gfx_text(68, y + h / 2 - 16, name[i], F_BOLD, C_BRIGHT, 0);
            gfx_text(68, y + h / 2 + 2, info[i], F_SMALL, C_DIM, W() - 80);
        }
        gfx_text_center(W() / 2, H() - 16, "click: choose   B: back", F_SMALL, C_DIM);
        lcd_flush();
        input_event_t ev = input_poll();
        if (ev == EV_UP) sel = (sel + 2) % 3;
        if (ev == EV_DOWN) sel = (sel + 1) % 3;
        if (ev == EV_SELECT) return sel;
        if (ev == EV_STOP) return -1;
        int tx, ty;
        if (touch_tap(&tx, &ty))
            for (int i = 0; i < 3; i++)
            {
                int y = 44 + i * (tall() ? 70 : 58), h = tall() ? 62 : 52;
                if (ty >= y && ty < y + h) return i;
            }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

static bool make_lock(void)
{
    int type = choose_type();
    if (type < 0) return false;
    static const char *sub[3] = {"4 to 8 numbers", "at least 4 characters", "connect 4 or more dots"};
    char a[32], b[32];
    while (1)
    {
        if (ask(type, "New lock", sub[type], a, false, false, 0) != R_OK) return false;
        if (ask(type, "Again", "the same once more", b, false, false, 0) != R_OK) return false;
        if (!strcmp(a, b)) break;
        message("Not the same", "Let's try again", C_ORANGE, 1400);
    }
    char p1[PATTERN_LEN + 1], p2[PATTERN_LEN + 1];
    while (1)
    {
        message("Now your SECRET MOVES", "6 moves to get back in if you forget the lock", acc, 2400);
        if (!record_moves("Make your secret moves", "6 moves or button presses", p1)) return false;
        if (!record_moves("Do them again", "the same 6 moves", p2)) return false;
        if (!strcmp(p1, p2)) break;
        message("Not the same moves", "Let's try again", C_ORANGE, 1400);
    }
    put_u32("pin", hash(a));
    put_u32("type", type + 1);
    put_u32("pat", hash(p1));
    message("Lock saved!", "Asked every time the device starts", C_GREEN, 1800);
    return true;
}

// ------------------------------------------------------------------ the lock screen

static void unlock_screen(void)
{
    int wrong = 0, type = lock_type();
    char code[32];
    static const char *sub[3] = {"type your PIN", "type your password", "draw your pattern"};
    while (1)
    {
        int r = ask(type, "Locked", sub[type], code, true, true, type == LT_PATTERN ? get_u32("pin") : 0);
        if (r == R_OK)
        {
            if (hash(code) == get_u32("pin"))
            {
                gfx_clear(C_BG);
                padlock(W() / 2, H() / 2 - 20, C_GREEN, true);
                gfx_text_center(W() / 2, H() / 2 + 20, "Welcome back!", F_BOLD, C_GREEN);
                lcd_flush();
                vTaskDelay(pdMS_TO_TICKS(700));
                return;
            }
            wrong++;
            if (wrong % 3 == 0)
            {
                for (int s = 15; s > 0; s--)
                {
                    char t[40];
                    snprintf(t, sizeof(t), "Wait %d seconds...", s);
                    gfx_clear(C_BG);
                    padlock(W() / 2, 70, C_RED, false);
                    gfx_text_center(W() / 2, 110, "3 wrong tries", F_BOLD, C_RED);
                    gfx_text_center(W() / 2, 136, t, F_TEXT, C_TEXT);
                    gfx_text_center(W() / 2, 166, "Forgot? D = secret moves", F_SMALL, C_DIM);
                    lcd_flush();
                    vTaskDelay(pdMS_TO_TICKS(1000));
                }
            }
            else message("Wrong", "try again", C_RED, 900);
        }
        else if (r == R_FORGOT)
        {
            char p[PATTERN_LEN + 1];
            if (!record_moves("Your secret moves", "do the 6 moves you chose", p)) continue;
            if (hash(p) == get_u32("pat"))
            {
                message("Secret moves correct!", "Make a new lock now", C_GREEN, 1500);
                make_lock();   // (cancelled: the old lock stays, but this time it's open)
                return;
            }
            message("Those aren't the moves", "try again, or unlock normally", C_RED, 1500);
        }
    }
}

void lock_at_start(uint16_t accent)
{
    acc = accent;
    if (!lock_enabled()) return;
    if (unlocked_magic == UNLOCKED) return;   // already unlocked since the power was switched on
    unlock_screen();
    unlocked_magic = UNLOCKED;
}

// ------------------------------------------------------------------ Settings > Password lock

void lock_settings(uint16_t accent)
{
    acc = accent;
    wait_release();
    if (!lock_enabled())
    {
        if (make_lock()) unlocked_magic = UNLOCKED;
        return;
    }
    // ask the lock first, so a friend can't just switch it off
    char code[32];
    int type = lock_type();
    if (ask(type, "Lock", "unlock it first", code, false, false, 0) != R_OK) return;
    if (hash(code) != get_u32("pin")) { message("Wrong", NULL, C_RED, 1200); return; }
    static const char *items[] = {"Change the lock", "Lock now", "Remove the lock", "Back"};
    int sel = 0;
    wait_release();
    while (1)
    {
        gfx_clear(C_BG);
        padlock(W() / 2, 40, acc, false);
        static const char *tn[3] = {"PIN", "Password", "Pattern"};
        char t[48];
        snprintf(t, sizeof(t), "LOCK: %s", tn[type]);
        gfx_text_center(W() / 2, 72, t, F_BOLD, C_BRIGHT);
        for (int i = 0; i < 4; i++)
        {
            int y = 96 + i * 32;
            gfx_round_rect(30, y, W() - 60, 28, 9, i == sel ? acc : C_CARD);
            gfx_text_center(W() / 2, y + 7, items[i], F_BOLDS, i == sel ? C_BG : (i == 2 ? C_RED : C_BRIGHT));
        }
        lcd_flush();
        input_event_t ev = input_poll();
        if (ev == EV_UP) sel = (sel + 3) % 4;
        if (ev == EV_DOWN) sel = (sel + 1) % 4;
        if (ev == EV_STOP) return;
        if (ev == EV_SELECT)
        {
            if (sel == 0) { make_lock(); return; }
            if (sel == 1) { unlocked_magic = 0; unlock_screen(); unlocked_magic = UNLOCKED; return; }
            if (sel == 2)
            {
                put_u32("pin", 0);
                put_u32("type", 0);
                put_u32("pat", 0);
                message("Lock removed", "The device starts without a lock", C_ORANGE, 1600);
                return;
            }
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
