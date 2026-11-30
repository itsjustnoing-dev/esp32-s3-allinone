// Password lock: a number code (4 to 8 digits) asked when the device is switched on.
// Forgot it? Press START on the lock screen and do your SECRET PATTERN (6 moves / buttons you chose when you
// made the password, like  up up A down B START). The right pattern lets you make a new password.
// Switching between apps doesn't ask again (only a real power-on, or "Lock now").
#include "lock.h"
#include "board.h"
#include "gfx.h"
#include "input.h"
#include "touch.h"
#include "devtest.h"
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_attr.h"
#include "nvs.h"

#define C_BG     HEX(0x0B0F17)
#define C_BAR    HEX(0x141B27)
#define C_CARD   HEX(0x1B2433)
#define C_CARD2  HEX(0x24304A)
#define C_TEXT   HEX(0xC9D3E0)
#define C_BRIGHT HEX(0xFFFFFF)
#define C_DIM    HEX(0x6C7A8E)
#define C_GREEN  HEX(0x40D060)
#define C_RED    HEX(0xFF5C5C)
#define C_ORANGE HEX(0xFFB454)
#define F_SMALL  (&font_DejaVu12)
#define F_TEXT   (&font_DejaVu15)
#define F_BOLD   (&font_VeraBold14)
#define F_BOLDS  (&font_VeraBold11)

#define PATTERN_LEN 6
static uint16_t acc;
static RTC_NOINIT_ATTR uint32_t unlocked_magic;   // survives app switches (software restarts), not power-off
#define UNLOCKED 0x0C0FFEE5

static int64_t ms(void) { return esp_timer_get_time() / 1000; }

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
    gfx_circle(cx, cy - 10 - (open ? 5 : 0), 11, c);
    gfx_circle(cx, cy - 10 - (open ? 5 : 0), 7, C_BG);
    gfx_rect(cx - 11, cy - 10 - (open ? 5 : 0), 22, 10 + (open ? 5 : 0), C_BG);
    gfx_rect(cx - 11, cy - 12 - (open ? 5 : 0), 4, 12 + (open ? 5 : 0), c);
    if (!open) gfx_rect(cx + 7, cy - 12, 4, 12, c);
    gfx_round_rect(cx - 15, cy - 2, 30, 22, 5, c);
    gfx_circle(cx, cy + 7, 3, C_BG);
    gfx_rect(cx - 1, cy + 8, 3, 6, C_BG);
}

static void message(const char *a, const char *b, uint16_t col, int wait)
{
    gfx_round_rect(20, 84, SCREEN_W - 40, 70, 14, C_CARD);
    gfx_text_center(SCREEN_W / 2, 98, a, F_BOLD, col);
    if (b) gfx_text_center(SCREEN_W / 2, 124, b, F_SMALL, C_TEXT);
    lcd_flush();
    vTaskDelay(pdMS_TO_TICKS(wait));
}

// ------------------------------------------------------------------ the number pad

static const char *KEYS[12] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "<", "0", "OK"};
#define KX 132
#define KY 34
#define KW 58
#define KH 44

// returns true with the code in out (4..8 digits); false = cancelled (B on an empty code) or START (forgot)
static int pin_pad(const char *title, const char *sub, char *out, bool can_forget, bool is_lock)
{
    int sel = 4, n = 0;
    out[0] = 0;
    wait_release();
    int64_t shake_until = 0;
    while (1)
    {
        gfx_clear(C_BG);
        // left: the padlock, the title and the dots
        padlock(62, 58, acc, false);
        gfx_text_center(62, 92, title, F_BOLD, C_BRIGHT);
        gfx_text_center(62, 112, sub, F_SMALL, C_DIM);
        int shake = ms() < shake_until ? ((ms() / 40) % 2 ? 4 : -4) : 0;
        int dots = n < 4 ? 4 : n;
        for (int i = 0; i < dots; i++)
        {
            int x = 62 - (dots - 1) * 8 + i * 16 + shake;
            if (i < n) gfx_circle(x, 140, 5, acc);
            else gfx_circle(x, 140, 5, C_CARD2);
        }
        if (can_forget)
        {
            gfx_round_rect(8, 168, 108, 34, 10, C_CARD);
            gfx_text_center(62, 172, "Forgot it?", F_BOLDS, C_ORANGE);
            gfx_text_center(62, 186, "press START", F_SMALL, C_DIM);
        }
        else gfx_text_center(62, 178, "B = back", F_SMALL, C_DIM);
        // right: the keys
        for (int i = 0; i < 12; i++)
        {
            int x = KX + (i % 3) * (KW + 4), y = KY + (i / 3) * (KH + 4);
            bool s = i == sel;
            gfx_round_rect(x, y, KW, KH, 12, s ? acc : (i == 11 ? C_CARD2 : C_CARD));
            gfx_text_center(x + KW / 2, y + KH / 2 - 8, KEYS[i], F_BOLD, s ? C_BG : (i == 11 && n >= 4 ? C_GREEN : C_BRIGHT));
        }
        if (is_lock) gfx_text(8, 222, "This device is locked", F_SMALL, C_DIM, 0);
        lcd_flush();

        input_event_t ev = input_poll();
        int press = -1;
        if (ev == EV_LEFT && sel % 3) sel--;
        if (ev == EV_RIGHT && sel % 3 < 2) sel++;
        if (ev == EV_UP && sel >= 3) sel -= 3;
        if (ev == EV_DOWN && sel < 9) sel += 3;
        if (ev == EV_SELECT) press = sel;
        if (ev == EV_SELECT_LONG && can_forget) return 2;   // START = forgot
        if (ev == EV_STOP)
        {
            if (n) out[--n] = 0;
            else if (!is_lock) return 0;
        }
        int tx, ty;
        if (touch_tap(&tx, &ty))
        {
            if (tx >= KX && ty >= KY)
            {
                int c = (tx - KX) / (KW + 4), r = (ty - KY) / (KH + 4);
                if (c < 3 && r < 4) press = sel = r * 3 + c;
            }
            else if (can_forget && tx < 120 && ty > 165 && ty < 205) return 2;
        }
        if (press >= 0)
        {
            if (press == 9) { if (n) out[--n] = 0; }
            else if (press == 11)
            {
                if (n >= 4) return 1;
                shake_until = ms() + 300;   // too short
            }
            else if (n < 8) { out[n++] = KEYS[press][0]; out[n] = 0; }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

// ------------------------------------------------------------------ the secret pattern

static const struct { uint32_t bit; const char *name; } MOVES[] = {
    {TB_UP, "UP"}, {TB_DOWN, "DOWN"}, {TB_LEFT, "LEFT"}, {TB_RIGHT, "RIGHT"}, {TB_A, "A"}, {TB_B, "B"},
    {TB_START, "START"}, {TB_SELECT, "SELECT"}, {TB_CLICK, "CLICK"}, {TB_STOP, "GPIO3"},
};
#define MOVE_N (int)(sizeof(MOVES) / sizeof(MOVES[0]))

static void move_icon(int cx, int cy, int m, uint16_t c)
{
    if (m < 4)
    {
        // an arrow
        if (m == 0) gfx_triangle(cx, cy - 9, cx - 8, cy + 6, cx + 8, cy + 6, c);
        if (m == 1) gfx_triangle(cx, cy + 9, cx - 8, cy - 6, cx + 8, cy - 6, c);
        if (m == 2) gfx_triangle(cx - 9, cy, cx + 6, cy - 8, cx + 6, cy + 8, c);
        if (m == 3) gfx_triangle(cx + 9, cy, cx - 6, cy - 8, cx - 6, cy + 8, c);
    }
    else gfx_text_center(cx, cy - 7, MOVES[m].name[1] ? (m == 6 ? "ST" : m == 7 ? "SE" : m == 8 ? "SW" : "G3") : MOVES[m].name, F_BOLDS, c);
}

// records PATTERN_LEN moves into out (as letters). false = cancelled (nothing pressed for 20 s)
static bool record_pattern(const char *title, const char *sub, char *out)
{
    int n = 0;
    uint32_t prev = 0;
    wait_release();
    prev = input_buttons_raw();
    int64_t last = ms();
    int8_t got[PATTERN_LEN];
    while (n < PATTERN_LEN)
    {
        uint32_t now = input_buttons_raw(), pressed = now & ~prev;
        prev = now;
        for (int m = 0; m < MOVE_N && n < PATTERN_LEN; m++)
            if (pressed & MOVES[m].bit) { got[n] = m; out[n++] = 'a' + m; last = ms(); break; }
        out[n] = 0;
        gfx_clear(C_BG);
        gfx_text_center(SCREEN_W / 2, 14, title, F_BOLD, C_BRIGHT);
        gfx_text_center(SCREEN_W / 2, 38, sub, F_SMALL, C_DIM);
        for (int i = 0; i < PATTERN_LEN; i++)
        {
            int x = 26 + i * 46, y = 84;
            gfx_round_rect(x, y, 38, 38, 10, i < n ? acc : C_CARD);
            if (i < n) move_icon(x + 19, y + 19, got[i], C_BG);
            else gfx_text_center(x + 19, y + 12, "?", F_BOLD, C_DIM);
        }
        gfx_text_center(SCREEN_W / 2, 140, "Use the joystick (up, down, left, right, click)", F_SMALL, C_TEXT);
        gfx_text_center(SCREEN_W / 2, 156, "and the buttons (A, B, START, SELECT, GPIO3)", F_SMALL, C_TEXT);
        gfx_text_center(SCREEN_W / 2, 186, "Tip: remember it like a dance move!", F_SMALL, acc);
        lcd_flush();
        if (ms() - last > 20000) return false;
        vTaskDelay(pdMS_TO_TICKS(15));
    }
    vTaskDelay(pdMS_TO_TICKS(300));
    return true;
}

// ------------------------------------------------------------------ making a password

static bool make_password(void)
{
    char a[12], b[12];
    while (1)
    {
        if (pin_pad("New code", "4 to 8 numbers", a, false, false) != 1) return false;
        if (pin_pad("Again", "type it once more", b, false, false) != 1) return false;
        if (!strcmp(a, b)) break;
        message("Not the same", "Let's try again", C_ORANGE, 1400);
    }
    char p1[PATTERN_LEN + 1], p2[PATTERN_LEN + 1];
    while (1)
    {
        message("Now your SECRET PATTERN", "6 moves to unlock if you forget the code", acc, 2200);
        if (!record_pattern("Make your secret pattern", "6 moves or button presses", p1)) return false;
        if (!record_pattern("Do it again", "the same 6 moves", p2)) return false;
        if (!strcmp(p1, p2)) break;
        message("Not the same pattern", "Let's try again", C_ORANGE, 1400);
    }
    put_u32("pin", hash(a));
    put_u32("pat", hash(p1));
    message("Password saved!", "Asked every time the device starts", C_GREEN, 1800);
    return true;
}

// ------------------------------------------------------------------ the lock screen

static void unlock_screen(void)
{
    int wrong = 0;
    char code[12];
    while (1)
    {
        int r = pin_pad("Locked", "type your code", code, true, true);
        if (r == 1)
        {
            if (hash(code) == get_u32("pin"))
            {
                gfx_clear(C_BG);
                padlock(SCREEN_W / 2, 100, C_GREEN, true);
                gfx_text_center(SCREEN_W / 2, 140, "Welcome back!", F_BOLD, C_GREEN);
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
                    padlock(SCREEN_W / 2, 80, C_RED, false);
                    gfx_text_center(SCREEN_W / 2, 120, "3 wrong codes", F_BOLD, C_RED);
                    gfx_text_center(SCREEN_W / 2, 146, t, F_TEXT, C_TEXT);
                    gfx_text_center(SCREEN_W / 2, 176, "Forgot it? Use your secret pattern (START)", F_SMALL, C_DIM);
                    lcd_flush();
                    vTaskDelay(pdMS_TO_TICKS(1000));
                }
            }
            else message("Wrong code", "try again", C_RED, 1000);
        }
        else if (r == 2)
        {
            char p[PATTERN_LEN + 1];
            if (!record_pattern("Your secret pattern", "do the 6 moves you chose", p)) continue;
            if (hash(p) == get_u32("pat"))
            {
                message("Pattern correct!", "Make a new code now", C_GREEN, 1500);
                if (make_password()) return;
                // cancelled: the old code stays, but this time it's open
                return;
            }
            message("That's not the pattern", "try again, or type the code", C_RED, 1500);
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
        message("No password yet", "Let's make one", acc, 1300);
        if (make_password()) unlocked_magic = UNLOCKED;
        return;
    }
    // ask the code first, so a friend can't just switch it off
    char code[12];
    int r = pin_pad("Password", "type your code first", code, false, false);
    if (r != 1) return;
    if (hash(code) != get_u32("pin")) { message("Wrong code", NULL, C_RED, 1200); return; }
    static const char *items[] = {"Change the code + pattern", "Lock now", "Remove the password", "Back"};
    int sel = 0;
    wait_release();
    while (1)
    {
        gfx_clear(C_BG);
        padlock(SCREEN_W / 2, 40, acc, false);
        gfx_text_center(SCREEN_W / 2, 72, "PASSWORD LOCK", F_BOLD, C_BRIGHT);
        for (int i = 0; i < 4; i++)
        {
            int y = 96 + i * 32;
            gfx_round_rect(40, y, SCREEN_W - 80, 28, 9, i == sel ? acc : C_CARD);
            gfx_text_center(SCREEN_W / 2, y + 7, items[i], F_BOLDS, i == sel ? C_BG : (i == 2 ? C_RED : C_BRIGHT));
        }
        lcd_flush();
        input_event_t ev = input_poll();
        if (ev == EV_UP) sel = (sel + 3) % 4;
        if (ev == EV_DOWN) sel = (sel + 1) % 4;
        if (ev == EV_STOP) return;
        if (ev == EV_SELECT)
        {
            if (sel == 0) { make_password(); return; }
            if (sel == 1) { unlocked_magic = 0; unlock_screen(); unlocked_magic = UNLOCKED; return; }
            if (sel == 2)
            {
                put_u32("pin", 0);
                put_u32("pat", 0);
                message("Password removed", "The device starts without a code", C_ORANGE, 1600);
                return;
            }
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
