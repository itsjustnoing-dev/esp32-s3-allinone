// Small tool apps for the Studio: To-Do, Converter, Flashlight, Morse Code, Metronome.
#include "games.h"
#include "theme.h"
#include "touch.h"
#include "ui.h"
#include "link.h"
#include "syscfg.h"
#if CONFIG_IDF_TARGET_ESP32P4
#include "p4.h"
#endif
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <ctype.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

static input_event_t tool_input(void)
{
    input_event_t ev = input_poll();
    if (ev == EV_EXIT) exit_to_bootmenu();
    return ev;
}

static void header(const char *title, uint16_t col, const char *right)
{
    gfx_rect(0, 0, SCREEN_W, 24, th.bar);
    gfx_line_glow(24, col);
    gfx_text(8, 4, title, F_BOLD, col, 0);
    if (right) gfx_text(SCREEN_W - 8 - gfx_text_width(right, F_SMALL), 6, right, F_SMALL, th.dim, 0);
}

// ================================================================== To-Do

#define TODO_MAX 30
#define TODO_LEN 44
typedef struct { char text[TODO_LEN]; bool done; } todo_t;
static EXT_RAM_BSS_ATTR todo_t todo[TODO_MAX];
static int todo_n;

static void todo_load(void)
{
    todo_n = 0;
    nvs_handle_t h;
    static EXT_RAM_BSS_ATTR char buf[TODO_MAX * (TODO_LEN + 2) + 4];
    size_t len = sizeof(buf);
    if (nvs_open("todo", NVS_READONLY, &h) != ESP_OK) return;
    if (nvs_get_str(h, "list", buf, &len) != ESP_OK) buf[0] = 0;
    nvs_close(h);
    for (char *p = buf; *p && todo_n < TODO_MAX;)
    {
        char *e = strchr(p, '\n');
        if (e) *e = 0;
        if (p[0] == '0' || p[0] == '1')
        {
            todo[todo_n].done = p[0] == '1';
            snprintf(todo[todo_n].text, TODO_LEN, "%s", p + 1);
            todo_n++;
        }
        if (!e) break;
        p = e + 1;
    }
}

static void todo_save(void)
{
    static EXT_RAM_BSS_ATTR char buf[TODO_MAX * (TODO_LEN + 2) + 4];
    buf[0] = 0;
    for (int i = 0; i < todo_n; i++)
    {
        size_t l = strlen(buf);
        snprintf(buf + l, sizeof(buf) - l, "%c%s\n", todo[i].done ? '1' : '0', todo[i].text);
    }
    nvs_handle_t h;
    if (nvs_open("todo", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_str(h, "list", buf);
    nvs_commit(h);
    nvs_close(h);
}

static void todo_add(void)
{
    if (todo_n >= TODO_MAX) { ui_message("The list is full", "Clean up the done ones first", C_ORANGE); vTaskDelay(pdMS_TO_TICKS(1400)); return; }
    char t[TODO_LEN] = "";
    if (!ui_type("Something to do", t, sizeof(t)) || !t[0]) return;
    memmove(&todo[1], &todo[0], todo_n * sizeof(todo_t));   // the newest on top
    snprintf(todo[0].text, TODO_LEN, "%s", t);
    todo[0].done = false;
    todo_n++;
    todo_save();
}

void app_todo(void)
{
    todo_load();
    int sel = 0, top = 0;
    const int ROW = 28, Y0 = 30, ROWS = 6;
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        if (sel >= todo_n) sel = todo_n - 1;
        if (sel < 0) sel = 0;
        if (sel < top) top = sel;
        if (sel >= top + ROWS) top = sel - ROWS + 1;
        int left = 0;
        for (int i = 0; i < todo_n; i++) left += !todo[i].done;
        char r[32];
        snprintf(r, sizeof(r), "%d to do", left);
        gfx_clear(th.bg);
        header("TO-DO", HEX(0x3ACB7A), r);
        if (!todo_n)
        {
            gfx_text_center(SCREEN_W / 2, 90, "Nothing to do!", F_BOLD, th.bright);
            gfx_text_center(SCREEN_W / 2, 114, "Tap + Add (or #) to write something.", F_SMALL, th.muted);
        }
        for (int k = 0; k < ROWS && top + k < todo_n; k++)
        {
            int i = top + k, y = Y0 + k * ROW;
            bool s = i == sel;
            gfx_round_rect(6, y, SCREEN_W - 12, ROW - 3, 8, s ? th.card2 : th.card);
            if (s) gfx_round_rect(6, y, 4, ROW - 3, 2, th.accent);
            gfx_round_rect(16, y + 4, 17, 17, 5, todo[i].done ? HEX(0x3ACB7A) : th.line);
            if (todo[i].done)
            {
                gfx_line(20, y + 12, 23, y + 15, 2, HEX(0xFFFFFF));
                gfx_line(23, y + 15, 29, y + 9, 2, HEX(0xFFFFFF));
            }
            int ex = gfx_text(42, y + 5, todo[i].text, F_NORMAL, todo[i].done ? th.dim : th.bright, SCREEN_W - 60);
            if (todo[i].done) gfx_rect(42, y + 13, ex - 42, 1, th.dim);   // crossed out
        }
        // buttons
        gfx_round_rect(8, 206, 96, 28, 9, th.accent);
        gfx_text_center(56, 212, "+ Add", F_BOLD_S, th.on_accent);
        gfx_round_rect(112, 206, 96, 28, 9, th.card2);
        gfx_text_center(160, 212, "Clean up", F_BOLD_S, th.bright);
        gfx_round_rect(216, 206, 96, 28, 9, th.card2);
        gfx_text_center(264, 212, "Delete", F_BOLD_S, todo_n ? C_RED : th.dim);
        lcd_flush();

        input_event_t ev = tool_input();
        int act = 0;   // 1 toggle, 2 add, 3 clean, 4 delete
        if (ev == EV_UP && sel > 0) { sel--; SFX_MOVE(); }
        if (ev == EV_DOWN && sel < todo_n - 1) { sel++; SFX_MOVE(); }
        if (ev == EV_SELECT) act = 1;
        if (ev == EV_SELECT_LONG) act = 2;
        if (ev == EV_OPTION) act = 4;
        if (ev == EV_STOP) return;
        if (touch_tap(&tx, &ty))
        {
            if (ty >= 204) act = tx < 108 ? 2 : tx < 212 ? 3 : 4;
            else if (ty >= Y0 && ty < Y0 + ROWS * ROW)
            {
                int i = top + (ty - Y0) / ROW;
                if (i < todo_n) { if (tx < 40 || i == sel) act = 1; sel = i; }
            }
        }
        if (act == 1 && todo_n) { todo[sel].done = !todo[sel].done; todo_save(); if (todo[sel].done) sfx_play(SFX_LEVEL); else SFX_MOVE(); }
        if (act == 2) { todo_add(); sel = 0; }
        if (act == 3)
        {
            int m = 0;
            for (int i = 0; i < todo_n; i++) if (!todo[i].done) todo[m++] = todo[i];
            if (m != todo_n) { todo_n = m; todo_save(); SFX_SELECT(); }
        }
        if (act == 4 && todo_n)
        {
            static const char *yn[2] = {"Delete", "Keep"};
            if (ui_ask("Delete this one?", todo[sel].text, yn, 2) == 0)
            {
                memmove(&todo[sel], &todo[sel + 1], (todo_n - sel - 1) * sizeof(todo_t));
                todo_n--;
                todo_save();
            }
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

// ================================================================== Converter

typedef struct { const char *name; double f; } unit_t;   // f = how many base units
typedef struct { const char *name; const unit_t *u; int n; } cat_t;
static const unit_t U_LEN[] = {{"mm", 0.001}, {"cm", 0.01}, {"m", 1}, {"km", 1000}, {"inch", 0.0254}, {"foot", 0.3048}, {"yard", 0.9144}, {"mile", 1609.344}};
static const unit_t U_KG[] = {{"g", 0.001}, {"kg", 1}, {"ton", 1000}, {"ounce", 0.028349523}, {"pound", 0.45359237}, {"stone", 6.35029318}};
static const unit_t U_TEMP[] = {{"C", 0}, {"F", 0}, {"K", 0}};
static const unit_t U_SPEED[] = {{"m/s", 1}, {"km/h", 1 / 3.6}, {"mph", 0.44704}, {"knot", 0.514444}};
static const unit_t U_TIME[] = {{"second", 1}, {"minute", 60}, {"hour", 3600}, {"day", 86400}, {"week", 604800}, {"year", 31557600}};
static const unit_t U_VOL[] = {{"ml", 0.001}, {"liter", 1}, {"cup", 0.24}, {"pint", 0.473176}, {"gallon", 3.785411}};
static const unit_t U_DATA[] = {{"byte", 1}, {"KB", 1024}, {"MB", 1048576}, {"GB", 1073741824.0}, {"TB", 1099511627776.0}};
static const cat_t CATS[] = {
    {"Length", U_LEN, 8}, {"Weight", U_KG, 6}, {"Temp", U_TEMP, 3}, {"Speed", U_SPEED, 4},
    {"Time", U_TIME, 6}, {"Volume", U_VOL, 5}, {"Data", U_DATA, 5},
};
#define CAT_N 7

static double to_unit(int cat, int from, int to, double v)
{
    if (cat == 2)   // temperature: through Celsius
    {
        double c = from == 0 ? v : from == 1 ? (v - 32) * 5 / 9 : v - 273.15;
        return to == 0 ? c : to == 1 ? c * 9 / 5 + 32 : c + 273.15;
    }
    return v * CATS[cat].u[from].f / CATS[cat].u[to].f;
}

static void fmt_num(char *o, int n, double v)
{
    if (v != 0 && (fabs(v) >= 1e9 || fabs(v) < 1e-4)) snprintf(o, n, "%.4g", v);
    else snprintf(o, n, "%.6g", v);
}

void app_convert(void)
{
    static EXT_RAM_BSS_ATTR ui_t u;
    static const char *const keys[16] = {"7", "8", "9", "C", "4", "5", "6", "<", "1", "2", "3", "-", "0", ".", "unit", "kind"};
    int cat = score_load("cv_cat", 0), from = 0;
    if (cat < 0 || cat >= CAT_N) cat = 0;
    char val[16] = "1";
    ui_clear(&u);
    for (int i = 0; i < 16; i++) ui_add(&u, 182 + (i % 4) * 34, 96 + (i / 4) * 35, 32, 32, i);
    ui_focus(&u, 0);
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        const cat_t *c = &CATS[cat];
        if (from >= c->n) from = 0;
        double v = atof(val);
        gfx_clear(th.bg);
        header("CONVERTER", HEX(0x5A9AF0), c->name);
        // the number you type
        gfx_round_rect(182, 32, 134, 56, 10, th.light ? HEX(0xFFFFFF) : HEX(0x0E1A2A));
        gfx_text(SCREEN_W - 12 - gfx_text_width(val, F_BOLD), 38, val, F_BOLD, th.bright, 0);
        gfx_round_rect(190, 62, 118, 20, 8, HEX(0x5A9AF0));
        gfx_text_center(249, 64, c->u[from].name, F_BOLD_S, HEX(0xFFFFFF));
        // all the other units
        int y = 32;
        for (int i = 0; i < c->n; i++)
        {
            if (i == from) continue;
            char num[24];
            fmt_num(num, sizeof(num), to_unit(cat, from, i, v));
            gfx_round_rect(4, y, 172, 22, 6, th.card);
            gfx_text(10, y + 3, num, F_BOLD_S, th.bright, 112);
            gfx_text(172 - gfx_text_width(c->u[i].name, F_SMALL) - 4, y + 4, c->u[i].name, F_SMALL, th.muted, 0);
            y += 25;
        }
        for (int i = 0; i < 16; i++)
        {
            ui_btn_t *b = &u.b[i];
            bool op = i % 4 == 3 || i >= 14;
            gfx_round_rect(b->x, b->y, b->w, b->h, 7, i >= 14 ? HEX(0x5A9AF0) : op ? th.card : th.card2);
            gfx_text_center(b->x + b->w / 2, b->y + (strlen(keys[i]) > 1 ? 9 : 7), keys[i], strlen(keys[i]) > 1 ? F_SMALL : F_BOLD,
                            i >= 14 ? HEX(0xFFFFFF) : th.bright);
        }
        ui_focus_frame(&u, th.accent);
        lcd_flush();
        input_event_t ev = tool_input();
        int act = -1;
        if (ev >= EV_UP && ev <= EV_RIGHT) { if (ui_nav(&u, ev)) SFX_MOVE(); }
        else if (ev == EV_SELECT) act = ui_focus_id(&u);
        else if (ev == EV_SELECT_LONG) act = 15;
        else if (ev == EV_OPTION) act = 14;
        else if (ev == EV_STOP) { score_save("cv_cat", cat); return; }
        if (touch_tap(&tx, &ty))
        {
            act = ui_hit(&u, tx, ty);
            if (act < 0 && tx < 178 && ty > 30)   // tap a result: that unit becomes the one you type
            {
                int k = (ty - 32) / 25, i = 0, seen = 0;
                for (; i < c->n; i++) { if (i == from) continue; if (seen++ == k) break; }
                if (i < c->n) { fmt_num(val, sizeof(val), to_unit(cat, from, i, v)); from = i; SFX_SELECT(); }
            }
        }
        if (act < 0) { vTaskDelay(pdMS_TO_TICKS(15)); continue; }
        SFX_MOVE();
        const char *k = keys[act];
        size_t l = strlen(val);
        if (act == 15) { cat = (cat + 1) % CAT_N; from = 0; }
        else if (act == 14) from = (from + 1) % c->n;
        else if (!strcmp(k, "C")) strcpy(val, "0");
        else if (!strcmp(k, "<")) { if (l > 1) val[l - 1] = 0; else strcpy(val, "0"); }
        else if (!strcmp(k, "-")) { if (val[0] == '-') memmove(val, val + 1, l); else if (l < 14) { memmove(val + 1, val, l + 1); val[0] = '-'; } }
        else if (!strcmp(k, ".")) { if (!strchr(val, '.') && l < 14) strcat(val, "."); }
        else if (l < 14) { if (!strcmp(val, "0")) strcpy(val, k); else strcat(val, k); }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

// ================================================================== Flashlight

void app_light(void)
{
    static const char *const NAMES[] = {"White", "Warm", "Night red", "Rainbow", "Disco", "Strobe", "SOS"};
    const int N = 7;
    int mode = 0, level = 4;   // brightness 1..4
    int64_t t0 = millis();
    int tx, ty;
    // what makes the light: the screen, the white light of the camera board, or both (D, or the buttons at the bottom)
    static const char *const SRC[3] = {"Screen", "Camera light", "Both"};
    bool cam = link_ping(NULL), on = true, lit = false, changed = true;
    int src = cam ? score_load("light_src", 0) : 0;
    if (src < 0 || src > 2) src = 0;
    while (touch_tap(&tx, &ty)) {}
    int64_t hint_until = millis() + 4000;
    while (1)
    {
        if (changed)                                        // a lamp needs the full light of the screen
        {
            changed = false;
#if CONFIG_IDF_TARGET_ESP32P4
            if (src == 1) sys_backlight(); else p4_backlight(100);
#endif
        }
        int64_t t = millis() - t0;
        unsigned rgb = 0xFFFFFF;
        switch (mode)
        {
        case 1: rgb = 0xFFC870; break;
        case 2: rgb = 0xFF1A10; break;
        case 3:
        {
            float h = (t % 6000) / 1000.0f;   // 0..6
            int k = (int)h;
            float f = h - k;
            int up = (int)(255 * f), dn = 255 - up;
            static const int seq[6][3] = {{2, 1, 0}, {3, 2, 0}, {0, 2, 1}, {0, 3, 2}, {1, 0, 2}, {2, 0, 3}};   // 2 = full, 1 = rising, 3 = falling
            int c[3];
            for (int q = 0; q < 3; q++) c[q] = seq[k][q] == 2 ? 255 : seq[k][q] == 1 ? up : seq[k][q] == 3 ? dn : 0;
            rgb = c[0] << 16 | c[1] << 8 | c[2];
            break;
        }
        case 4:
        {
            static const unsigned D[6] = {0xFF2060, 0x20E0FF, 0xFFE020, 0x60FF40, 0xA040FF, 0xFF8020};
            rgb = D[(t / 230) % 6];
            break;
        }
        case 5: rgb = (t / 60) % 2 ? 0xFFFFFF : 0x000000; break;
        case 6:
        {
            // ... --- ...   (dot 200 ms, dash 600 ms, gaps 200 ms, a pause between)
            static const char *p = "1010100011101110111000101010000000";
            int i = (t / 200) % (int)strlen(p);
            rgb = p[i] == '1' ? 0xFFFFFF : 0x000000;
            break;
        }
        }
        int r = (rgb >> 16 & 255) * level / 4, g = (rgb >> 8 & 255) * level / 4, b = (rgb & 255) * level / 4;
        // the camera's light can only be white: on, off, strobe and SOS
        bool want = src > 0 && on && (mode < 5 || rgb);
        if (want != lit && link_cam_set(LKC_FLASH, want ? 2 : 0)) lit = want;
        if (src == 1)
        {
            // the screen stays dark: one big switch
            gfx_clear(HEX(0x0A0C10));
            gfx_circle(160, 92, 62, lit ? HEX(0x6A5A20) : HEX(0x181C24));
            gfx_circle(160, 92, 50, lit ? HEX(0xFFE27A) : HEX(0x2A303A));
            gfx_round_rect(154, 62, 12, 34, 6, lit ? HEX(0x3A3010) : HEX(0x8A93A0));
            gfx_text_center(160, 162, on ? (mode > 4 ? NAMES[mode] : "The light is ON") : "The light is off", F_BOLD, on ? HEX(0xFFE27A) : HEX(0xA0A8B4));
        }
        else gfx_clear(on ? RGB(r, g, b) : 0);
        if (src == 1 || !on || millis() < hint_until)
        {
            gfx_round_rect(6, 184, 308, 52, 12, HEX(0x202020));
            char s[64];
            if (src == 1) snprintf(s, sizeof(s), "A or tap: on / off    < >: lamp, strobe, SOS");
            else snprintf(s, sizeof(s), "%s  (< > or tap)   %d/4  (up / down)", NAMES[mode], level);
            gfx_text_center(SCREEN_W / 2, 187, s, F_SMALL, HEX(0xFFFFFF));
            if (cam) for (int i = 0; i < 3; i++)
            {
                gfx_round_rect(12 + i * 100, 206, 96, 26, 10, i == src ? HEX(0xFFC83D) : HEX(0x3A3F48));
                gfx_text_center(60 + i * 100, 211, SRC[i], F_BOLD_S, i == src ? 0 : HEX(0xFFFFFF));
            }
            else gfx_text_center(SCREEN_W / 2, 211, "(the camera board isn't connected: only the screen)", F_SMALL, HEX(0x909090));
        }
        lcd_flush();
        input_event_t ev = tool_input();
        bool shown = false;
        int pick = ev == EV_OPTION && cam ? (src + 1) % 3 : -1;
        bool tap = touch_tap(&tx, &ty), bar = src == 1 || !on || millis() < hint_until;
        if (tap && cam && bar && ty >= 200) { pick = (tx - 10) / 100; tap = false; if (pick > 2) pick = 2; }
        else if (tap && !bar && ty >= 184) { tap = false; shown = true; }        // (first show the buttons)
        if (pick >= 0) { src = pick; score_save("light_src", src); changed = shown = on = true; if (src == 1 && mode < 5) mode = 0; }
        if (src == 1)
        {
            if (ev == EV_SELECT || tap) { on = !on; ev = EV_NONE; tap = false; }
            if (ev == EV_RIGHT) { mode = mode < 5 ? 5 : mode == 5 ? 6 : 0; t0 = millis(); ev = EV_NONE; }
            if (ev == EV_LEFT) { mode = mode < 5 ? 6 : mode == 6 ? 5 : 0; t0 = millis(); ev = EV_NONE; }
        }
        if (ev == EV_RIGHT || ev == EV_SELECT) { mode = (mode + 1) % N; shown = true; }
        if (ev == EV_LEFT) { mode = (mode + N - 1) % N; shown = true; }
        if (ev == EV_UP && level < 4) { level++; shown = true; }
        if (ev == EV_DOWN && level > 1) { level--; shown = true; }
        if (ev == EV_STOP)
        {
            if (lit) link_cam_set(LKC_FLASH, 0);
            sys_backlight();
            return;
        }
        if (tap) { mode = (mode + 1) % N; shown = true; }
        if (shown) { hint_until = millis() + 2500; t0 = millis(); }
        vTaskDelay(pdMS_TO_TICKS(mode == 5 ? 5 : 20));
    }
}

// ================================================================== Morse Code

static const char *const MORSE[36] = {
    ".-", "-...", "-.-.", "-..", ".", "..-.", "--.", "....", "..", ".---", "-.-", ".-..", "--",   // A..M
    "-.", "---", ".--.", "--.-", ".-.", "...", "-", "..-", "...-", ".--", "-..-", "-.--", "--..", // N..Z
    "-----", ".----", "..---", "...--", "....-", ".....", "-....", "--...", "---..", "----.",       // 0..9
};
#define DOT_MS 90

static const char *morse_of(char c)
{
    c = toupper((unsigned char)c);
    if (c >= 'A' && c <= 'Z') return MORSE[c - 'A'];
    if (c >= '0' && c <= '9') return MORSE[26 + c - '0'];
    return NULL;
}

static char letter_of(const char *code)
{
    for (int i = 0; i < 36; i++) if (!strcmp(MORSE[i], code)) return i < 26 ? 'A' + i : '0' + i - 26;
    return '?';
}

// plays a message: beeps + the screen lights up, the letter shows big
static void morse_send(const char *msg)
{
    int tx, ty;
    for (const char *p = msg; *p; p++)
    {
        const char *code = morse_of(*p);
        if (!code) { vTaskDelay(pdMS_TO_TICKS(DOT_MS * 7)); continue; }   // a space between words
        for (const char *c = code; *c; c++)
        {
            int ms = *c == '.' ? DOT_MS : DOT_MS * 3;
            gfx_clear(HEX(0xFFE680));
            char big[2] = {(char)toupper((unsigned char)*p), 0};
            gfx_text_big(SCREEN_W / 2 - 20, 70, big, F_BOLD, HEX(0x202020), 4);
            gfx_text_center(SCREEN_W / 2, 150, code, F_BOLD, HEX(0x202020));
            lcd_flush();
            sfx_tone(700, ms);
            vTaskDelay(pdMS_TO_TICKS(ms));
            gfx_clear(HEX(0x101418));
            gfx_text_big(SCREEN_W / 2 - 20, 70, big, F_BOLD, HEX(0x606870), 4);
            gfx_text_center(SCREEN_W / 2, 150, code, F_BOLD, HEX(0x606870));
            lcd_flush();
            vTaskDelay(pdMS_TO_TICKS(DOT_MS));
            input_event_t ev = tool_input();
            if (ev == EV_STOP || touch_tap(&tx, &ty)) return;
        }
        vTaskDelay(pdMS_TO_TICKS(DOT_MS * 2));
    }
}

// the beep while you hold the key (a sound engine, so it stops exactly when you let go)
static volatile bool key_on;
static void key_render(int16_t *buf, int frames)
{
    static uint32_t ph;
    for (int i = 0; i < frames; i++)
    {
        int16_t v = 0;
        if (key_on) { ph += 700; v = (ph % SFX_RATE) < SFX_RATE / 2 ? 2500 : -2500; }
        buf[i * 2] = buf[i * 2 + 1] = v;
    }
}

// you key it in: short press = dot, long press = dash. A pause = next letter
static void morse_key(void)
{
    key_on = false;
    sfx_set_render(key_render);
    char text[40] = "", code[8] = "";
    bool down = false;
    int64_t down_at = 0, up_at = millis();
    while (1)
    {
        int x, y;
        bool press = input_click_held() || touch_read(&x, &y);   // click, B or a finger (A and C = back)
        int64_t now = millis();
        if (press && !down) { down = true; down_at = now; key_on = sfx_enabled(); }
        if (!press && down)
        {
            down = false;
            up_at = now;
            key_on = false;
            if (strlen(code) < 6) strcat(code, now - down_at < DOT_MS * 2 ? "." : "-");
        }
        if (!down && code[0] && now - up_at > DOT_MS * 4)
        {
            size_t l = strlen(text);
            if (l >= 38) memmove(text, text + 1, l--);
            text[l] = letter_of(code);
            text[l + 1] = 0;
            code[0] = 0;
        }
        if (!down && text[0] && text[strlen(text) - 1] != ' ' && now - up_at > DOT_MS * 10 && strlen(text) < 38) strcat(text, " ");
        gfx_clear(th.bg);
        header("MORSE: KEY IT IN", HEX(0xFFB454), "B = back");
        gfx_text_center(SCREEN_W / 2, 40, "Hold click, A or the screen: short = dot, long = dash", F_SMALL, th.muted);
        gfx_round_rect(10, 64, SCREEN_W - 20, 50, 10, th.card);
        gfx_text(20, 78, text[0] ? text : "...", F_BOLD, th.bright, SCREEN_W - 40);
        gfx_text_center(SCREEN_W / 2, 126, code, F_BOLD, HEX(0xFFB454));
        gfx_circle(SCREEN_W / 2, 186, 34, down ? HEX(0xFFE680) : th.card2);
        gfx_text_center(SCREEN_W / 2, 179, "PRESS", F_BOLD_S, down ? HEX(0x202020) : th.muted);
        lcd_flush();
        input_event_t ev = tool_input();
        if (ev == EV_STOP) break;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    key_on = false;
    sfx_set_render(NULL);
}

void app_morse(void)
{
    static const char *const items[] = {"Send a message", "Key it in yourself", "The Morse table"};
    int sel = 0;
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        gfx_clear(th.bg);
        header("MORSE CODE", HEX(0xFFB454), NULL);
        gfx_text_center(SCREEN_W / 2, 36, "Letters made of beeps: short (.) and long (-)", F_SMALL, th.muted);
        for (int i = 0; i < 3; i++)
        {
            int y = 64 + i * 46;
            gfx_round_rect(40, y, 240, 38, 12, i == sel ? HEX(0xFFB454) : th.card);
            gfx_text_center(SCREEN_W / 2, y + 10, items[i], F_BOLD, i == sel ? HEX(0x202020) : th.bright);
        }
        gfx_text_center(SCREEN_W / 2, 214, "S O S  =  ... --- ...", F_BOLD_S, th.dim);
        lcd_flush();
        input_event_t ev = tool_input();
        int act = -1;
        if (ev == EV_UP) sel = (sel + 2) % 3;
        if (ev == EV_DOWN) sel = (sel + 1) % 3;
        if (ev == EV_SELECT) act = sel;
        if (ev == EV_STOP) return;
        if (touch_tap(&tx, &ty) && ty >= 64 && ty < 64 + 3 * 46) act = sel = (ty - 64) / 46;
        if (act == 0)
        {
            char msg[32] = "";
            if (ui_type("Your message", msg, sizeof(msg)) && msg[0]) morse_send(msg);
        }
        if (act == 1) morse_key();
        if (act == 2)
        {
            gfx_clear(th.bg);
            header("THE MORSE TABLE", HEX(0xFFB454), "any button = back");
            for (int i = 0; i < 36; i++)
            {
                int col = i / 12, row = i % 12, x = 8 + col * 106, y = 30 + row * 17;
                char s[16];
                snprintf(s, sizeof(s), "%c", i < 26 ? 'A' + i : '0' + i - 26);
                gfx_text(x, y, s, F_BOLD_S, HEX(0xFFB454), 0);
                gfx_text(x + 18, y, MORSE[i], F_BOLD_S, th.bright, 0);
            }
            lcd_flush();
            while (1)
            {
                input_event_t e = tool_input();
                if (e == EV_STOP || e == EV_SELECT || touch_tap(&tx, &ty)) break;
                vTaskDelay(pdMS_TO_TICKS(15));
            }
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

// ================================================================== Metronome

void app_metronome(void)
{
    int bpm = score_load("met_bpm", 100), beats = score_load("met_beats", 4);
    if (bpm < 30 || bpm > 250) bpm = 100;
    if (beats < 1 || beats > 7) beats = 4;
    bool run = true;
    int beat = 0;
    int64_t next = millis() + 300, last_beat = 0;
    int64_t taps[4] = {0};
    int tapn = 0;
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        int64_t now = millis();
        int period = 60000 / bpm;
        if (run && now >= next)
        {
            sfx_tone(beat == 0 ? 1760 : 1046, beat == 0 ? 40 : 25);
            last_beat = now;
            beat = (beat + 1) % beats;
            next += period;
            if (next < now) next = now + period;
        }
        // the arm swings from one side to the other every beat
        float ph = run ? (float)(now - (next - period)) / period : 0.5f;
        if (ph < 0) ph = 0;
        if (ph > 1) ph = 1;
        int side = beat % 2;   // (beat already moved on: the arm goes towards this side)
        float ang = (side ? 1 : -1) * (ph * 2 - 1) * 0.5f;
        gfx_clear(th.bg);
        header("METRONOME", HEX(0xE05A8A), run ? "click = stop" : "click = start");
        // the box
        gfx_triangle(160 - 60, 200, 160 + 60, 200, 160 - 22, 40, HEX(0x8A4A22));
        gfx_triangle(160 + 60, 200, 160 + 22, 40, 160 - 22, 40, HEX(0x8A4A22));
        gfx_rect(110, 170, 100, 6, HEX(0x5A2A10));
        int px = 160 + (int)(sinf(ang) * 120), py = 172 - (int)(cosf(ang) * 120);
        gfx_line(160, 172, px, py, 3, th.bright);
        gfx_round_rect(160 + (px - 160) * 2 / 3 - 7, 172 + (py - 172) * 2 / 3 - 5, 14, 10, 3, HEX(0xFFD040));
        // tempo and beats
        char s[24];
        snprintf(s, sizeof(s), "%d", bpm);
        gfx_text_big(14, 40, s, F_BOLD, th.bright, 2);
        gfx_text(14, 72, "beats a minute", F_SMALL, th.muted, 0);
        gfx_text(14, 92, "up / down", F_SMALL, th.dim, 0);
        for (int i = 0; i < beats; i++)
        {
            bool lit = run && (beat + beats - 1) % beats == i && now - last_beat < 150;
            gfx_circle(250 + (i % 4) * 16, 48 + (i / 4) * 18, 6, lit ? (i == 0 ? HEX(0xFF5C5C) : HEX(0xFFD040)) : th.card2);
        }
        gfx_text(232, 84, "left / right", F_SMALL, th.dim, 0);
        gfx_round_rect(232, 206, 82, 28, 9, th.card2);
        gfx_text_center(273, 212, "Tap tempo", F_BOLD_S, th.bright);
        gfx_text(8, 214, "D = tap tempo", F_SMALL, th.dim, 0);
        lcd_flush();

        input_event_t ev = tool_input();
        bool tap = false;
        if (ev == EV_UP) bpm = bpm + 1 > 250 ? 250 : bpm + 1;
        if (ev == EV_DOWN) bpm = bpm - 1 < 30 ? 30 : bpm - 1;
        if (ev == EV_RIGHT) beats = beats % 7 + 1;
        if (ev == EV_LEFT) beats = (beats + 5) % 7 + 1;
        if (ev == EV_SELECT) { run = !run; beat = 0; next = millis() + 50; }
        if (ev == EV_OPTION) tap = true;
        if (ev == EV_STOP) break;
        if (touch_tap(&tx, &ty))
        {
            if (tx >= 232 && ty >= 200) tap = true;
            else if (ty < 120 && tx < 120) bpm = bpm + 5 > 250 ? 250 : bpm + 5;
            else { run = !run; beat = 0; next = millis() + 50; }
        }
        if (tap)
        {
            // the time between your taps = the tempo
            int64_t t = millis();
            if (tapn && t - taps[(tapn - 1) % 4] > 2000) tapn = 0;
            taps[tapn % 4] = t;
            tapn++;
            if (tapn >= 2)
            {
                int k = tapn < 4 ? tapn : 4;
                int64_t span = taps[(tapn - 1) % 4] - taps[(tapn - k) % 4];
                int nb = (int)(60000 * (k - 1) / (span ? span : 1));
                if (nb >= 30 && nb <= 250) bpm = nb;
            }
            sfx_tone(1320, 15);
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    score_save("met_bpm", bpm);
    score_save("met_beats", beats);
}
