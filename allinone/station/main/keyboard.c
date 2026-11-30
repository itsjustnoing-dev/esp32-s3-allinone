// On-screen keyboard for the joystick: move to a key, click to type it.
// B / GPIO3 = delete, START = OK (connect), SELECT = show / hide the password, hold click = cancel.
#include "station.h"
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sfx.h"

enum { K_CHAR, K_SHIFT, K_SYM, K_SPACE, K_DEL, K_CANCEL, K_OK };

typedef struct { int x, y, w, h; char ch; int kind; const char *label; } key_t_;

static const char *LAYOUT[3][4] = {
    {"1234567890", "qwertyuiop", "asdfghjkl-", "zxcvbnm,.?"},
    {"1234567890", "QWERTYUIOP", "ASDFGHJKL'", "ZXCVBNM!.?"},
    {"!@#$%^&*()", "-_=+[]{}\\|", ";:'\",.<>/?", "`~@_&*+=?!"},
};

#define KB_Y 92
#define KEY_H 26
#define ROW_STEP 29

static int build_keys(key_t_ *keys, int page, int rows_of[])
{
    int n = 0;
    for (int r = 0; r < 4; r++)
    {
        const char *row = LAYOUT[page][r];
        int cnt = strlen(row);
        for (int c = 0; c < cnt; c++)
        {
            keys[n] = (key_t_){1 + c * 32, KB_Y + r * ROW_STEP, 30, KEY_H, row[c], K_CHAR, NULL};
            rows_of[n++] = r;
        }
    }
    static const struct { int w, kind; const char *label; } bottom[6] = {
        {44, K_SHIFT, NULL}, {44, K_SYM, NULL}, {80, K_SPACE, "space"}, {44, K_DEL, "DEL"}, {44, K_CANCEL, "EXIT"}, {48, K_OK, "OK"},
    };
    int x = 3;
    for (int i = 0; i < 6; i++)
    {
        const char *label = bottom[i].label;
        if (bottom[i].kind == K_SHIFT) label = page == 1 ? "abc" : "ABC";
        if (bottom[i].kind == K_SYM) label = page == 2 ? "abc" : "#+=";
        keys[n] = (key_t_){x, KB_Y + 4 * ROW_STEP, bottom[i].w, KEY_H, 0, bottom[i].kind, label};
        rows_of[n++] = 4;
        x += bottom[i].w + 2;
    }
    return n;
}

// the key in row `row` whose middle is closest to x
static int key_in_row(const key_t_ *keys, const int *rows_of, int n, int row, int x)
{
    int best = -1, bd = 1 << 30;
    for (int i = 0; i < n; i++)
    {
        if (rows_of[i] != row) continue;
        int d = keys[i].x + keys[i].w / 2 - x;
        if (d < 0) d = -d;
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

bool keyboard_input(const char *title, const char *subtitle, char *buf, int maxlen, const char *placeholder, bool password)
{
    key_t_ keys[48];
    int rows_of[48];
    int page = 0, sel = 11;   // start on "q"
    bool hidden = false, redraw = true;
    int last_blink = -1;
    int len = strlen(buf);
    int64_t flash_until = 0;
    int flash_key = -1;
    while (1)
    {
        int n = build_keys(keys, page, rows_of);
        if (sel >= n) sel = n - 1;
        int blink = (int)(now_ms() / 500) % 2 + (now_ms() < flash_until ? 2 : 0);
        if (blink != last_blink) { redraw = true; last_blink = blink; }
        if (redraw) {
        redraw = false;

        gfx_clear(C_BG);
        draw_header(title, C_ACCENT);
        char sub[48];
        snprintf(sub, sizeof(sub), "%s", subtitle);
        gfx_text(10, 27, sub, F_SMALL, C_MUTED, 300);
        // text field
        gfx_round_rect(6, 44, SCREEN_W - 12, 30, 8, C_ACCENT);
        gfx_round_rect(8, 46, SCREEN_W - 16, 26, 7, C_CARD);
        char shown[260];
        for (int i = 0; i <= len; i++) shown[i] = hidden && i < len ? '*' : buf[i];
        const char *vis = shown;
        while (gfx_text_width(vis, F_NORMAL) > SCREEN_W - 40) vis++;   // long text: show the end
        int cx = gfx_text(16, 50, vis, F_NORMAL, C_WHITE, 0);
        if (blink & 1) gfx_rect(cx + 1, 50, 2, 17, C_ACCENT);   // blinking cursor
        if (!len) gfx_text(24, 50, placeholder, F_NORMAL, C_DIM, 0);
        char cnt[40];
        if (password) snprintf(cnt, sizeof(cnt), "%d letters   SELECT: %s", len, hidden ? "show" : "hide");
        else snprintf(cnt, sizeof(cnt), "%d / %d letters", len, maxlen);
        gfx_text(10, 76, cnt, F_SMALL, C_DIM, 0);
        gfx_text(SCREEN_W - 10 - gfx_text_width("START: OK", F_SMALL), 76, "START: OK", F_SMALL, C_DIM, 0);

        for (int i = 0; i < n; i++)
        {
            key_t_ *k = &keys[i];
            bool hl = i == sel, pressed = i == flash_key && now_ms() < flash_until;
            uint16_t bg = pressed ? C_WHITE : hl ? C_ACCENT : (k->kind == K_CHAR ? C_CARD : C_CARD2);
            if (k->kind == K_OK && !hl) bg = HEX(0x1E5E57);
            gfx_round_rect(k->x, k->y, k->w, k->h, 6, bg);
            uint16_t fg = hl || pressed ? C_SEL_TEXT : C_TEXT;
            if (k->kind == K_CHAR)
            {
                char s[2] = {k->ch, 0};
                gfx_text_center(k->x + k->w / 2, k->y + 4, s, F_NORMAL, fg);
            }
            else
                gfx_text_center(k->x + k->w / 2, k->y + 6, k->label, F_BOLD_S, fg);
        }
        lcd_flush();
        }

        input_event_t ev = get_input();
        if (ev != EV_NONE) redraw = true;
        int x = keys[sel].x + keys[sel].w / 2;
        if (ev == EV_LEFT || ev == EV_RIGHT)
        {
            int row = rows_of[sel];
            int first = sel, last = sel;
            while (first > 0 && rows_of[first - 1] == row) first--;
            while (last < n - 1 && rows_of[last + 1] == row) last++;
            if (ev == EV_RIGHT) sel = sel == last ? first : sel + 1;
            else sel = sel == first ? last : sel - 1;
            snd_move();
        }
        else if (ev == EV_UP) { sel = key_in_row(keys, rows_of, n, (rows_of[sel] + 4) % 5, x); snd_move(); }
        else if (ev == EV_DOWN) { sel = key_in_row(keys, rows_of, n, (rows_of[sel] + 1) % 5, x); snd_move(); }
        else if (ev == EV_STOP)   // B / GPIO3: delete (or leave when there's nothing to delete)
        {
            if (len) { buf[--len] = 0; snd_delete(); }
            else { snd_back(); return false; }
        }
        else if (ev == EV_SELECT_LONG) { snd_back(); return false; }
        else if (ev == EV_OPTION && password) { hidden = !hidden; snd_select(); }
        else if (ev == EV_START) { snd_select(); return true; }
        else if (ev == EV_SELECT)
        {
            key_t_ *k = &keys[sel];
            flash_key = sel;
            flash_until = now_ms() + 120;
            if (k->kind == K_DEL) snd_delete();
            else if (k->kind == K_CANCEL) snd_back();
            else if (k->kind == K_OK) snd_select();
            else snd_key();
            switch (k->kind)
            {
            case K_CHAR:
                if (len < maxlen) { buf[len++] = k->ch; buf[len] = 0; }
                break;
            case K_SPACE:
                if (len < maxlen) { buf[len++] = ' '; buf[len] = 0; }
                break;
            case K_DEL:
                if (len) buf[--len] = 0;
                break;
            case K_SHIFT: page = page == 1 ? 0 : 1; break;
            case K_SYM: page = page == 2 ? 0 : 2; break;
            case K_CANCEL: return false;
            case K_OK: return true;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
