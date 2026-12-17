#include "theme.h"   // the pop-ups follow Dark / Light + accent
#include "pad.h"
#include "esp_timer.h"
#include "ui.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "touch.h"
#include "syscfg.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

void ui_clear(ui_t *u) { u->n = 0; }

void ui_add(ui_t *u, int x, int y, int w, int h, int id)
{
    if (u->n >= UI_MAX) return;
    u->b[u->n++] = (ui_btn_t){x, y, w, h, id};
}

static int index_of(const ui_t *u, int id)
{
    for (int i = 0; i < u->n; i++)
        if (u->b[i].id == id) return i;
    return -1;
}

int ui_focus_id(const ui_t *u)
{
    return u->n ? u->b[u->focus < u->n ? u->focus : 0].id : -1;
}

void ui_focus(ui_t *u, int id)
{
    int i = index_of(u, id);
    if (i >= 0) u->focus = i;
}

bool ui_nav(ui_t *u, input_event_t dir)
{
    if (!u->n) return false;
    if (u->focus >= u->n) u->focus = 0;
    const ui_btn_t *f = &u->b[u->focus];
    int fx = f->x + f->w / 2, fy = f->y + f->h / 2;
    int best = -1, best_score = 1 << 30;
    for (int i = 0; i < u->n; i++)
    {
        if (i == u->focus) continue;
        const ui_btn_t *c = &u->b[i];
        int cx = c->x + c->w / 2, cy = c->y + c->h / 2;
        int along, side;   // distance in the direction we go, and sideways
        switch (dir)
        {
        case EV_LEFT:  if (c->x + c->w > f->x + 1 && cx >= fx) continue; along = fx - cx; side = abs(cy - fy); break;
        case EV_RIGHT: if (c->x < f->x + f->w - 1 && cx <= fx) continue; along = cx - fx; side = abs(cy - fy); break;
        case EV_UP:    if (c->y + c->h > f->y + 1 && cy >= fy) continue; along = fy - cy; side = abs(cx - fx); break;
        case EV_DOWN:  if (c->y < f->y + f->h - 1 && cy <= fy) continue; along = cy - fy; side = abs(cx - fx); break;
        default: return false;
        }
        if (along <= 0) continue;
        int score = along + side * 3;
        if (score < best_score) { best_score = score; best = i; }
    }
    if (best < 0) return false;
    u->focus = best;
    return true;
}

int ui_hit(const ui_t *u, int x, int y)
{
    for (int i = u->n - 1; i >= 0; i--)
    {
        const ui_btn_t *c = &u->b[i];
        if (x >= c->x && x < c->x + c->w && y >= c->y && y < c->y + c->h) return c->id;
    }
    // Settings > "Touch helps you": a tap just next to a button still hits the nearest one (up to 12 pixels away)
    if (!sys_on(SYS_BIGTOUCH)) return -1;
    int best = -1, bestd = 13;
    for (int i = 0; i < u->n; i++)
    {
        const ui_btn_t *c = &u->b[i];
        int dx = x < c->x ? c->x - x : x >= c->x + c->w ? x - (c->x + c->w - 1) : 0;
        int dy = y < c->y ? c->y - y : y >= c->y + c->h ? y - (c->y + c->h - 1) : 0;
        int d = dx > dy ? dx : dy;
        if (d < bestd) { bestd = d; best = c->id; }
    }
    return best;
}

void ui_focus_frame(const ui_t *u, uint16_t color)
{
    if (!u->n) return;
    const ui_btn_t *f = &u->b[u->focus < u->n ? u->focus : 0];
    gfx_frame(f->x - 2, f->y - 2, f->w + 4, f->h + 4, 2, color);
}

static void panel_box(int x, int y, int w, int h) { gfx_popup(x, y, w, h, th.accent); }

int ui_ask(const char *q, const char *q2, const char **answers, int n)
{
    static EXT_RAM_BSS_ATTR ui_t u;
    static uint16_t *back;
    if (!back) back = heap_caps_malloc(SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);
    if (back) memcpy(back, lcd_framebuffer(), SCREEN_W * SCREEN_H * 2);
    ui_clear(&u);
    u.focus = 0;
    int bw = (n == 3) ? 80 : 100, gap = 8, total = n * bw + (n - 1) * gap, x0 = (SCREEN_W - total) / 2;
    for (int i = 0; i < n; i++) ui_add(&u, x0 + i * (bw + gap), 132, bw, 30, i);
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        if (back) memcpy(lcd_framebuffer(), back, SCREEN_W * SCREEN_H * 2);
        panel_box(30, 64, 260, 112);
        gfx_text_center(SCREEN_W / 2, 76, q, F_BOLD, th.bright);
        if (q2) gfx_text_center(SCREEN_W / 2, 100, q2, F_SMALL, th.muted);
        for (int i = 0; i < n; i++)
        {
            bool s = ui_focus_id(&u) == i;
            ui_btn_t *b = &u.b[i];
            gfx_button(b->x, b->y, b->w, b->h, answers[i], s, th.accent);
        }
        lcd_flush();
        input_event_t ev = input_poll();
        if (ev == EV_EXIT) exit_to_bootmenu();
        if (ev == EV_LEFT || ev == EV_RIGHT) { if (ui_nav(&u, ev)) SFX_MOVE(); }
        else if (ev == EV_SELECT) { SFX_SELECT(); return ui_focus_id(&u); }
        else if (ev == EV_STOP) return -1;
        if (touch_tap(&tx, &ty))
        {
            int id = ui_hit(&u, tx, ty);
            if (id >= 0) { SFX_SELECT(); return id; }
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

void ui_message(const char *a, const char *b, uint16_t col)
{
    panel_box(40, 84, 240, 70);
    gfx_text_center(SCREEN_W / 2, 98, a, F_BOLD, col);
    if (b) gfx_text_center(SCREEN_W / 2, 122, b, F_SMALL, th.muted);
    lcd_flush();
}

// ---------------------------------------------------------------- typing one line (questions, names...)

static const char *const KB_ROWS[3][3][10] = {
    {{"q", "w", "e", "r", "t", "y", "u", "i", "o", "p"},
     {"a", "s", "d", "f", "g", "h", "j", "k", "l", "'"},
     {"z", "x", "c", "v", "b", "n", "m", ",", ".", "?"}},
    {{"1", "2", "3", "4", "5", "6", "7", "8", "9", "0"},
     {"-", "/", ":", "(", ")", "&", "@", "\"", "!", "+"},
     {"\xC3\xA9", "\xC3\xA8", "\xC3\xAB", "\xC3\xA0", "\xC3\xA7", "\xC3\xBC", "\xC3\xB6", "#", "%", "="}},
    {{"😀", "😂", "😍", "😎", "🤔", "😭", "😡", "😴", "👍", "❤"},
     {"🍕", "🍔", "🍟", "🌭", "🍝", "🍣", "🌮", "🍦", "🍩", "🍎"},
     {"⚽", "🎮", "🎵", "📚", "🎬", "🏊", "🚲", "🐶", "⭐", "🎉"}},
};
// math keys (ui_type_math): they take the place of the emoji page
static const char *const KB_MATH[3][10] = {
    {"t", "x", "y", "(", ")", "*", "/", "+", "-", "%"},
    {"&", "|", "^", ">>", "<<", "~", "<", ">", "?", ":"},
    {"sin(", "cos(", "0x", "&&", "||", "==", "!=", ".", ",", "!"},
};
bool ui_type_math;
static const char *kb_key(int page, int id)
{
    return ui_type_math && page == 2 ? KB_MATH[id / 10][id % 10] : KB_ROWS[page][id / 10][id % 10];
}
enum { KB_SHIFT = 30, KB_PAGE, KB_EMO, KB_SPACE, KB_DEL, KB_OK };
static const int KB_W[6] = {40, 42, 36, 108, 44, 48};

bool ui_type(const char *title, char *buf, int max)
{
    static EXT_RAM_BSS_ATTR ui_t u;
    const int KY = 98, KH = 28, KP = 31;
    ui_clear(&u);
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 10; c++) ui_add(&u, c * 32, KY + r * KP, 31, KH, r * 10 + c);
    for (int i = 0, x = 0; i < 6; i++) { ui_add(&u, x, KY + 3 * KP, KB_W[i], KH, KB_SHIFT + i); x += KB_W[i] + 1; }
    u.focus = 0;
    int page = 0, len = strlen(buf);
    bool shift = len == 0 && !ui_type_math;   // the first letter is a capital (not in formulas)
    bool focus = !touch_enabled();
    int tx, ty;
    int64_t blink = 0, t9_at = 0;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        gfx_clear(th.bg);
        gfx_rect(0, 0, SCREEN_W, 24, th.bar);
        gfx_text(8, 4, title, F_BOLD, th.accent, 230);
        gfx_round_rect(258, 2, 58, 20, 6, th.card2);
        gfx_text_center(287, 5, "Cancel", F_SMALL, th.text);
        // the line being typed (the end of it when it's long)
        gfx_round_rect(8, 36, SCREEN_W - 16, 40, 10, th.accent);
        gfx_round_rect(10, 38, SCREEN_W - 20, 36, 9, th.light ? HEX(0xFFFFFF) : HEX(0x0E1A2A));
        const char *show = buf;
        while (gfx_text_width(show, F_NORMAL) > SCREEN_W - 44 && *show) { show++; while ((*show & 0xC0) == 0x80) show++; }
        int ex = gfx_text(20, 47, show, F_NORMAL, th.bright, 0);
        if (!len) gfx_text(20, 47, "type here...", F_NORMAL, th.dim, 0);
        if ((++blink / 25) % 2 == 0) gfx_rect(len ? ex + 1 : 19, 46, 2, 18, th.accent);
        char cnt[12];
        snprintf(cnt, sizeof(cnt), "%d/%d", len, max - 1);
        gfx_text(SCREEN_W - 12 - gfx_text_width(cnt, F_SMALL), 80, cnt, F_SMALL, th.dim, 0);
        for (int i = 0; i < u.n; i++)
        {
            ui_btn_t *b = &u.b[i];
            char lab[12];
            uint16_t bg = th.card2, fg = th.bright;
            if (b->id < 30)
            {
                strcpy(lab, kb_key(page, b->id));
                if (shift && page == 0 && lab[0] >= 'a' && lab[0] <= 'z') lab[0] -= 32;
            }
            else
            {
                static const char *const names[6] = {"Shift", "?123", "😀", "space", "Del", "OK"};
                strcpy(lab, names[b->id - KB_SHIFT]);
                if (b->id == KB_PAGE && page == 1) strcpy(lab, "ABC");
                if (b->id == KB_EMO && ui_type_math) strcpy(lab, "f(t)");
                if (b->id == KB_EMO && page == 2) strcpy(lab, "ABC");
                bg = th.card;
                if (b->id == KB_SHIFT && shift) { bg = th.bright; fg = th.bg; }
                if (b->id == KB_OK) { bg = th.accent; fg = th.on_accent; }
                if (b->id == KB_DEL) bg = HEX(0x8A3434), fg = HEX(0xFFFFFF);
            }
            gfx_round_rect(b->x, b->y, b->w, b->h, 5, bg);
            gfx_text_center(b->x + b->w / 2, b->y + (b->h - 15) / 2, lab, b->id < 30 && !(ui_type_math && page == 2 && strlen(lab) > 2) ? F_NORMAL : F_SMALL, fg);
        }
        if (focus) ui_focus_frame(&u, th.accent);
        lcd_flush();

        int act = -1;
        pad_typing();                                       // the keypad: like an old phone (2 2 = b), * = capitals, # = OK
        input_event_t ev = input_poll();
        int pk = pad_char();
        if (ev == EV_SELECT && !focus) ev = EV_SELECT_LONG; // no key marked: A = OK
        if (pk == '*') act = KB_SHIFT;
        if (pk >= '0' && pk <= '9')
        {
            bool again;
            char c = pad_t9(pk, shift && page != 1, &again);
            if (page == 1) { c = pk; again = false; }
            if (again && len) buf[--len] = 0;
            if (len + 1 < max && (len || c != ' ')) { buf[len++] = c; buf[len] = 0; t9_at = esp_timer_get_time(); }
            SFX_MOVE();
            focus = false;
        }
        if (t9_at && esp_timer_get_time() - t9_at > 1000000) { t9_at = 0; shift = false; }   // (the same key can still change the letter until then)
        if (ev == EV_EXIT) exit_to_bootmenu();
        if (ev >= EV_UP && ev <= EV_RIGHT) { if (ui_nav(&u, ev)) SFX_MOVE(); focus = true; }
        else if (ev == EV_SELECT) { act = ui_focus_id(&u); focus = true; }
        else if (ev == EV_STOP) { if (len) act = KB_DEL; else return false; }
        else if (ev == EV_OPTION) act = KB_SHIFT;
        else if (ev == EV_SELECT_LONG) act = KB_OK;   // MENU = done
        if (touch_tap(&tx, &ty))
        {
            focus = false;
            if (ty < 24 && tx > 250) return false;
            act = ui_hit(&u, tx, ty);
        }
        if (act < 0) { vTaskDelay(pdMS_TO_TICKS(12)); continue; }
        SFX_MOVE();
        if (act < 30)
        {
            char lab[12];
            strcpy(lab, kb_key(page, act));
            if (shift && page == 0 && lab[0] >= 'a' && lab[0] <= 'z') lab[0] -= 32;
            int n = strlen(lab);
            if (len + n < max) { memcpy(buf + len, lab, n + 1); len += n; }
            else SFX_HIT();
            shift = false;
        }
        else switch (act)
        {
        case KB_SHIFT: shift = !shift; break;
        case KB_PAGE: page = page == 1 ? 0 : 1; break;
        case KB_EMO: page = page == 2 ? 0 : 2; break;
        case KB_SPACE: if (len + 1 < max && len) { buf[len++] = ' '; buf[len] = 0; } break;
        case KB_DEL:
            if (len) { len--; while (len > 0 && (buf[len] & 0xC0) == 0x80) len--; buf[len] = 0; }
            if (!len && !ui_type_math) shift = true;
            break;
        case KB_OK:
            while (len && buf[len - 1] == ' ') buf[--len] = 0;
            SFX_SELECT();
            return true;
        }
    }
}
