// Calculator: tap the buttons, or move with the joystick and click.
#include "games.h"
#include "touch.h"
#include "ui.h"
#include "pad.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *keys[5][4] = {
    {"C", "+/-", "%", "/"},
    {"7", "8", "9", "x"},
    {"4", "5", "6", "-"},
    {"1", "2", "3", "+"},
    {"0", ".", "<", "="},
};

static char entry[24] = "0";      // what you are typing
static double acc;                // the number before the operator
static char op;                   // + - x / or 0
static bool fresh = true;         // the next digit starts a new number
static char line2[48];            // the sum so far, shown small
static bool error;

static void show_number(double v)
{
    if (!isfinite(v) || fabs(v) > 1e15) { strcpy(entry, "Too big!"); error = true; return; }
    snprintf(entry, sizeof(entry), "%.10g", v);
    if (!strcmp(entry, "-0")) strcpy(entry, "0");
}

static double calc(double a, char o, double b)
{
    switch (o)
    {
    case '+': return a + b;
    case '-': return a - b;
    case 'x': return a * b;
    case '/': if (b == 0) { error = true; return NAN; } return a / b;
    }
    return b;
}

static void press(const char *k)
{
    if (error && strcmp(k, "C")) return;
    char c = k[0];
    if (!strcmp(k, "C")) { strcpy(entry, "0"); acc = 0; op = 0; fresh = true; line2[0] = 0; error = false; return; }
    if (!strcmp(k, "+/-")) { if (strcmp(entry, "0")) { if (entry[0] == '-') memmove(entry, entry + 1, strlen(entry)); else if (strlen(entry) < 20) { memmove(entry + 1, entry, strlen(entry) + 1); entry[0] = '-'; } } return; }
    if (!strcmp(k, "<")) { if (fresh) return; size_t l = strlen(entry); if (l > 1 && !(l == 2 && entry[0] == '-')) entry[l - 1] = 0; else strcpy(entry, "0"); return; }
    if (c >= '0' && c <= '9')
    {
        if (fresh || !strcmp(entry, "0")) { entry[0] = c; entry[1] = 0; fresh = false; return; }
        if (strlen(entry) < 15) { size_t l = strlen(entry); entry[l] = c; entry[l + 1] = 0; }
        return;
    }
    if (c == '.')
    {
        if (fresh) { strcpy(entry, "0."); fresh = false; return; }
        if (!strchr(entry, '.') && strlen(entry) < 15) strcat(entry, ".");
        return;
    }
    double v = atof(entry);
    if (c == '%') { show_number(op ? acc * v / 100 : v / 100); fresh = true; return; }
    if (c == '=')
    {
        if (!op) return;
        snprintf(line2, sizeof(line2), "%.8g %c %.8g =", acc, op, v);
        double r = calc(acc, op, v);
        if (error) { strcpy(entry, "Oops: / by 0"); op = 0; return; }
        show_number(r);
        op = 0;
        fresh = true;
        return;
    }
    // + - x /
    if (op && !fresh) { acc = calc(acc, op, v); if (error) { strcpy(entry, "Oops: / by 0"); return; } show_number(acc); }
    else acc = v;
    op = c;
    fresh = true;
    snprintf(line2, sizeof(line2), "%.8g %c", acc, op);
}

void app_calc(void)
{
    static EXT_RAM_BSS_ATTR ui_t u;
    ui_clear(&u);
    for (int r = 0; r < 5; r++)
        for (int c = 0; c < 4; c++) ui_add(&u, 8 + c * 77, 74 + r * 33, 72, 29, r * 4 + c);
    ui_focus(&u, 12);
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        gfx_clear(C_BG);
        gfx_round_rect(8, 6, SCREEN_W - 16, 60, 10, HEX(0x0D1B2A));
        gfx_text(16, 10, "CALCULATOR", F_BOLD_S, C_DIM, 0);
        if (HAVE_PAD && !line2[0]) { const char *h = "C: + - x /   D: clear"; gfx_text(SCREEN_W - 18 - gfx_text_width(h, F_SMALL), 10, h, F_SMALL, C_DIM, 0); }
        gfx_text(SCREEN_W - 18 - gfx_text_width(line2, F_SMALL), 10, line2, F_SMALL, C_MUTED, 0);
        int w = gfx_text_width(entry, F_BOLD);
        if (w * 2 < SCREEN_W - 40) gfx_text_big(SCREEN_W - 18 - w * 2, 26, entry, F_BOLD, error ? C_RED : C_WHITE, 2);
        else gfx_text(SCREEN_W - 18 - w, 34, entry, F_BOLD, error ? C_RED : C_WHITE, 0);
        for (int i = 0; i < 20; i++)
        {
            ui_btn_t *b = &u.b[i];
            const char *k = keys[i / 4][i % 4];
            bool opk = i % 4 == 3, top = i < 3;
            uint16_t bg = opk ? (op == k[0] && fresh ? C_WHITE : C_ORANGE) : top ? C_DIM : C_CARD2;
            if (!strcmp(k, "=")) bg = C_GREEN;
            gfx_round_rect(b->x, b->y, b->w, b->h, 8, bg);
            gfx_text_center(b->x + b->w / 2, b->y + 6, k, F_BOLD, opk || !strcmp(k, "=") ? C_SEL_TEXT : C_WHITE);
        }
        ui_focus_frame(&u, C_YELLOW);
        lcd_flush();
        pad_typing();                              // the keypad: digits, * = dot, C = + - x /, A or # = equals, D = clear
        input_event_t ev = input_poll();
        int act = -1, pk = pad_char();
        static int64_t a_at, c_at;
        if (pad_keys() & PAD_KEY_C) c_at = millis();
        if (pk == 'A') { a_at = millis(); SFX_MOVE(); press("="); }
        if (ev == EV_SELECT && millis() - a_at < 300) ev = EV_NONE;       // (A also says "select")
        if (pk >= '0' && pk <= '9') { char d[2] = {pk, 0}; SFX_MOVE(); press(d); }
        if (pk == '*') { SFX_MOVE(); press("."); }
        if (pk == 'C' && !error)
        {
            static const char OPS[] = "+-x/+";
            SFX_MOVE();
            if (op && fresh) { op = strchr(OPS, op)[1]; snprintf(line2, sizeof(line2), "%.8g %c", acc, op); }   // again: the next one
            else press("+");
        }
        if (HAVE_PAD && ev == EV_OPTION) { ev = EV_NONE; press("C"); }
        if (HAVE_PAD && ev == EV_SELECT_LONG) ev = EV_OPTION;
        if (HAVE_PAD && ev == EV_STOP && millis() - c_at < 250) ev = EV_NONE;
        if (ev == EV_EXIT) exit_to_bootmenu();
        if (ev >= EV_UP && ev <= EV_RIGHT) { if (ui_nav(&u, ev)) SFX_MOVE(); }
        else if (ev == EV_SELECT) act = ui_focus_id(&u);
        else if (ev == EV_STOP) return;
        else if (ev == EV_SELECT_LONG) act = 0;    // START = clear
        else if (ev == EV_OPTION) act = 19;        // SELECT = "="
        if (touch_tap(&tx, &ty)) { act = ui_hit(&u, tx, ty); if (act >= 0) ui_focus(&u, act); }
        if (act >= 0) { SFX_MOVE(); press(keys[act / 4][act % 4]); }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}
