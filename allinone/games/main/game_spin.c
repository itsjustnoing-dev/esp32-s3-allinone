// Spin It!: a lucky wheel that answers your questions. Just random, like flipping a coin.
//   "Yes or No?": type your question ("Will I get it?"), spin, the wheel says YES or NO.
//   Make your own wheels: "What will I eat?" with Pizza, Fries, Sushi... (saved in /sd/spin/wheels.txt)
// List:  up / down = choose, click = open, MODE = change it, C = back
// Wheel: click / B / tap / shake = spin, up = type a new question, left / right = other wheel,
//        MODE = change the answers, C = back to the list
#include "games.h"
#include "ui.h"
#include "touch.h"
#include "mpu.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <sys/stat.h>
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define MAX_WHEELS 16
#define MAX_ANS 12
#define QLEN 48
#define ALEN 28
#define FILE_DIR "/sd/spin"
#define FILE_PATH "/sd/spin/wheels.txt"

typedef struct { char q[QLEN]; char a[MAX_ANS][ALEN]; int n; } wheel_t;
static wheel_t *W;
static int wn;

static const unsigned PAL[12] = {0xFF5A5F, 0xFFB400, 0x3DC46B, 0x2E9BFF, 0xA66BFF, 0xFF7EB6,
                                 0x00C2B8, 0xFF8A3D, 0x8BC34A, 0x5C6BC0, 0xE040FB, 0x26A69A};

// ---------------------------------------------------------------- the wheels on the SD card

static void add_wheel(const char *q, const char *const *ans, int n)
{
    if (wn >= MAX_WHEELS) return;
    wheel_t *w = &W[wn++];
    memset(w, 0, sizeof(*w));
    strlcpy(w->q, q, QLEN);
    for (int i = 0; i < n && i < MAX_ANS; i++) strlcpy(w->a[w->n++], ans[i], ALEN);
}

static void defaults(void)
{
    static const char *const yn[] = {"Yes", "No"};
    static const char *const food[] = {"Pizza", "Pasta", "Fries", "Burger", "Sushi", "Tacos", "Soup", "Pancakes"};
    static const char *const play[] = {"Video games", "Football", "Drawing", "Hide and seek", "Board game", "Lego"};
    static const char *const num[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "10"};
    wn = 0;
    add_wheel("Will I get it?", yn, 2);
    add_wheel("What will I eat?", food, 8);
    add_wheel("What do we play?", play, 6);
    add_wheel("Pick a number", num, 10);
}

static void wheels_load(void)
{
    wn = 0;
    FILE *f = sd_mount() ? fopen(FILE_PATH, "r") : NULL;
    if (!f) { defaults(); return; }
    char line[96];
    while (fgets(line, sizeof(line), f))
    {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] == '?' && wn < MAX_WHEELS)
        {
            wheel_t *w = &W[wn++];
            memset(w, 0, sizeof(*w));
            strlcpy(w->q, line[1] == ' ' ? line + 2 : line + 1, QLEN);
        }
        else if (line[0] && wn && W[wn - 1].n < MAX_ANS) strlcpy(W[wn - 1].a[W[wn - 1].n++], line, ALEN);
    }
    fclose(f);
    if (!wn) defaults();
}

static void wheels_save(void)
{
    if (!sd_mount()) return;
    mkdir(FILE_DIR, 0775);
    FILE *f = fopen(FILE_PATH, "w");
    if (!f) return;
    fprintf(f, "# Spin It! wheels: \"? question\", then one answer per line\n");
    for (int i = 0; i < wn; i++)
    {
        fprintf(f, "? %s\n", W[i].q);
        for (int k = 0; k < W[i].n; k++) fprintf(f, "%s\n", W[i].a[k]);
    }
    fclose(f);
}

// ---------------------------------------------------------------- drawing the wheel

#define CX 160
#define CY 138
#define R 80

static unsigned ans_color(const wheel_t *w, int k)
{
    const char *a = w->a[k];
    if (!strcasecmp(a, "yes")) return 0x2FC45E;
    if (!strcasecmp(a, "no")) return 0xF0414B;
    if (!strcasecmp(a, "maybe")) return 0xFFB400;
    return PAL[k % 12];
}

static uint16_t col16(unsigned c) { return RGB((c >> 16) & 255, (c >> 8) & 255, c & 255); }
static unsigned lighter(unsigned c)
{
    int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
    r += (255 - r) / 2; g += (255 - g) / 2; b += (255 - b) / 2;
    return r << 16 | g << 8 | b;
}

// with 2 answers the wheel still gets 6+ slices (Yes No Yes No...): same chance, more fun to watch
static int slices_of(const wheel_t *w)
{
    if (w->n <= 0) return 0;
    int m = w->n;
    while (m < 6) m += w->n;
    return m;
}

static void slice_fill(float a0, float a1, int r, uint16_t c)
{
    int steps = (int)((a1 - a0) / 0.08f) + 1;
    for (int i = 0; i < steps; i++)
    {
        float b0 = a0 + (a1 - a0) * i / steps, b1 = a0 + (a1 - a0) * (i + 1) / steps;
        gfx_triangle(CX, CY, CX + (int)lroundf(cosf(b0) * r), CY + (int)lroundf(sinf(b0) * r),
                     CX + (int)lroundf(cosf(b1) * r), CY + (int)lroundf(sinf(b1) * r), c);
    }
}

static void text_shadow(int cx, int y, const char *t, const font_t *f, int max_w)
{
    char cut[ALEN + 4];
    strlcpy(cut, t, sizeof(cut));
    while (gfx_text_width(cut, f) > max_w && strlen(cut) > 1)
    {
        int l = strlen(cut) - 1;
        while (l > 0 && (cut[l] & 0xC0) == 0x80) l--;
        cut[l] = 0;
    }
    int w = gfx_text_width(cut, f);
    gfx_text(cx - w / 2 + 1, y + 1, cut, f, HEX(0x1A1020), 0);
    gfx_text(cx - w / 2, y, cut, f, C_WHITE, 0);
}

static void draw_wheel(const wheel_t *w, float ang, int win_slice, bool flash, float flap)
{
    int m = slices_of(w);
    float sa = 2 * (float)M_PI / m;
    gfx_circle(CX + 3, CY + 4, R + 8, HEX(0x050A12));     // shadow
    gfx_circle(CX, CY, R + 8, HEX(0xE8B030));             // golden rim
    gfx_circle(CX, CY, R + 5, HEX(0xB07818));
    for (int s = 0; s < m; s++)
    {
        unsigned c = ans_color(w, s % w->n);
        if (s == win_slice && flash) c = lighter(c);
        slice_fill(ang + s * sa, ang + (s + 1) * sa, R, col16(c));
    }
    for (int s = 0; s < m; s++)   // lines between the slices + the pegs on the rim
    {
        float a = ang + s * sa;
        for (int r = 18; r < R; r += 2) gfx_rect(CX + (int)(cosf(a) * r), CY + (int)(sinf(a) * r), 2, 2, HEX(0xFFFFFF));
        gfx_circle(CX + (int)(cosf(a) * (R + 3)), CY + (int)(sinf(a) * (R + 3)), 3, HEX(0xFFF3C4));
    }
    const font_t *f = m > 10 ? F_SMALL : F_BOLD_S;
    int max_w = m > 10 ? 44 : m > 7 ? 56 : 64;
    for (int s = 0; s < m; s++)
    {
        float a = ang + (s + 0.5f) * sa;
        int tx = CX + (int)(cosf(a) * R * 0.6f), ty = CY + (int)(sinf(a) * R * 0.6f);
        text_shadow(tx, ty - 6, w->a[s % w->n], f, max_w);
    }
    gfx_circle(CX, CY, 16, HEX(0xE8B030));                // the middle
    gfx_circle(CX, CY, 12, HEX(0xFFF3C4));
    gfx_circle(CX - 3, CY - 3, 4, HEX(0xFFFFFF));
    // the pointer at the top: it flaps when a peg hits it
    int px = CX, py = CY - R - 12;
    int dx = (int)(flap * 6);
    gfx_triangle(px - 10, py - 4, px + 10, py - 4, px + dx, py + 18, HEX(0x5A0A14));
    gfx_triangle(px - 8, py - 6, px + 8, py - 6, px + dx, py + 14, HEX(0xFF3048));
    gfx_circle(px, py - 5, 5, HEX(0xFFF3C4));
}

// which slice is under the pointer (at the top: angle -90 degrees)
static int slice_at_top(int m, float ang)
{
    float sa = 2 * (float)M_PI / m;
    float a = -(float)M_PI / 2 - ang;
    a = fmodf(a, 2 * (float)M_PI);
    if (a < 0) a += 2 * (float)M_PI;
    int s = (int)(a / sa);
    return s >= m ? m - 1 : s;
}

typedef struct { float x, y, vx, vy; uint16_t c; } bit_t;
#define BITS 48

static void question_bubble(const char *q)
{
    gfx_round_rect(8, 4, SCREEN_W - 16, 30, 12, HEX(0xFFFFFF));
    gfx_triangle(CX - 8, 33, CX + 8, 33, CX, 40, HEX(0xFFFFFF));
    int w = gfx_text_width(q, F_BOLD);
    if (w > SCREEN_W - 40) w = SCREEN_W - 40;
    gfx_text(CX - w / 2, 11, q, F_BOLD, HEX(0x22283A), SCREEN_W - 40);
}

// ---------------------------------------------------------------- spinning

static void edit_wheel(int k);

// returns: 0 = back to the list, or -1 / +1 = the wheel before / after
static int spin_screen(int k)
{
    wheel_t *w = &W[k];
    float ang = -(float)M_PI / 2 - (float)M_PI / slices_of(w), vel = 0, flap = 0;
    int last_tick = 0, result = -1, win_slice = -1;
    int64_t result_at = 0, last = millis();
    static bit_t bits[BITS];
    int nbits = 0;
    char history[3][ALEN] = {"", "", ""};
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        int m = slices_of(w);
        int64_t now = millis();
        float dt = (now - last) / 1000.0f;
        if (dt > 0.05f) dt = 0.05f;
        last = now;
        input_event_t ev = game_input();
        bool spin = ev == EV_SELECT || (touch_tap(&tx, &ty) && ty > 40);
        if (mpu_ready() && mpu_shaken()) spin = true;
        if (vel == 0)
        {
            if (ev == EV_STOP) { SFX_HIT(); return 0; }
            if (ev == EV_LEFT) { SFX_MOVE(); return -1; }
            if (ev == EV_RIGHT) { SFX_MOVE(); return 1; }
            if (ev == EV_UP)
            {
                char q[QLEN] = "";   // a new question: start empty
                if (ui_type("YOUR QUESTION", q, QLEN) && q[0]) { strlcpy(w->q, q, QLEN); wheels_save(); }
                result = -1;
                last = millis();
                continue;
            }
            if (ev == EV_OPTION || ev == EV_SELECT_LONG)
            {
                edit_wheel(k);
                if (k >= wn) return 0;   // it was deleted
                w = &W[k];
                if (w->n < 2) return 0;
                result = -1;
                ang = -(float)M_PI / 2 - (float)M_PI / slices_of(w);
                last = millis();
                continue;
            }
            if (spin && m >= 2)
            {
                vel = 9.0f + rnd(900) / 100.0f;   // random strength: nobody knows where it stops
                result = -1;
                win_slice = -1;
                nbits = 0;
                last_tick = (int)floorf(ang / (2 * (float)M_PI / m));
                sfx_tone(500, 40);
            }
        }
        // the wheel turns and slows down
        if (vel > 0)
        {
            ang += vel * dt;
            vel -= (0.9f + 0.28f * vel) * dt;
            int tick = (int)floorf(ang / (2 * (float)M_PI / m));
            if (tick != last_tick)
            {
                last_tick = tick;
                flap = 1;
                sfx_tone(1500 + rnd(300), 6);
            }
            if (vel <= 0.04f)
            {
                vel = 0;
                win_slice = slice_at_top(m, ang);
                result = win_slice % w->n;
                result_at = now;
                memmove(history[1], history[0], sizeof(history[0]) * 2);
                strlcpy(history[0], w->a[result], ALEN);
                sfx_play(SFX_WIN);
                for (nbits = 0; nbits < BITS; nbits++)
                {
                    float a = rnd(628) / 100.0f, sp = 60 + rnd(160);
                    bits[nbits] = (bit_t){CX, 150, cosf(a) * sp, sinf(a) * sp - 120, col16(PAL[rnd(12)])};
                }
            }
        }
        flap -= dt * 6;
        if (flap < 0) flap = 0;

        // ---- draw
        gfx_clear(HEX(0x2A1A4A));
        for (int y = 40; y < SCREEN_H; y += 8) gfx_rect(0, y, SCREEN_W, 4, HEX(0x301E54));   // stripes
        question_bubble(w->q);
        bool flash = result >= 0 && ((now - result_at) / 150) % 2 == 0 && now - result_at < 1800;
        draw_wheel(w, ang, win_slice, flash, flap);
        // the last answers (left) and the wheel number (right)
        if (history[1][0])
        {
            gfx_text(6, 200, "Before:", F_SMALL, HEX(0x9A88C8), 0);
            for (int i = 1; i < 3 && history[i][0]; i++) gfx_text(6, 200 + i * 13, history[i], F_SMALL, HEX(0xD8CCF0), 64);
        }
        char nb[12];
        snprintf(nb, sizeof(nb), "%d / %d", k + 1, wn);
        gfx_text(SCREEN_W - 6 - gfx_text_width(nb, F_SMALL), 46, nb, F_SMALL, HEX(0x9A88C8), 0);
        if (result >= 0)
        {
            // the answer, big
            int64_t t = now - result_at;
            int s = t < 300 ? 1 : 2;
            const char *a = w->a[result];
            int tw = gfx_text_width(a, F_BOLD) * s;
            if (tw > 280) { s = 1; tw = gfx_text_width(a, F_BOLD); }
            if (tw > 290) tw = 290;
            int bw = tw + 28, bh = s == 2 ? 44 : 28;
            unsigned c = ans_color(w, result);
            gfx_round_rect(CX - bw / 2 - 3, CY - bh / 2 - 3, bw + 6, bh + 6, 14, HEX(0xFFFFFF));
            gfx_round_rect(CX - bw / 2, CY - bh / 2, bw, bh, 12, col16(c));
            if (s == 2) gfx_text_big(CX - tw / 2, CY - 14, a, F_BOLD, C_WHITE, 2);
            else gfx_text(CX - tw / 2, CY - 7, a, F_BOLD, C_WHITE, 290);
            // confetti
            for (int i = 0; i < nbits; i++)
            {
                bit_t *b = &bits[i];
                b->vy += 260 * dt;
                b->x += b->vx * dt;
                b->y += b->vy * dt;
                if (b->y < SCREEN_H && b->x > 0 && b->x < SCREEN_W) gfx_rect((int)b->x, (int)b->y, 4, 3, b->c);
            }
        }
        gfx_rect(0, SCREEN_H - 14, SCREEN_W, 14, HEX(0x1A1030));
        gfx_text_center(CX, SCREEN_H - 14, vel > 0 ? "spinning..." : "click: SPIN   up: ask   </>: wheels   MODE: change   C: back",
                        F_SMALL, HEX(0xB8A8E0));
        game_frame();
        vTaskDelay(pdMS_TO_TICKS(vel > 0 ? 5 : 12));
    }
}

// ---------------------------------------------------------------- changing a wheel

static void edit_wheel(int k)
{
    int sel = 0, top = 0;
    while (1)
    {
        wheel_t *w = &W[k];
        // rows: 0 question, 1..n answers, then "add", "delete", "done"
        int r_add = w->n < MAX_ANS ? w->n + 1 : -1;
        int r_del = w->n + 1 + (r_add >= 0), r_done = r_del + 1, rows = r_done + 1;
        if (sel >= rows) sel = rows - 1;
        const int VIS = 8, RH = 23;
        if (sel < top) top = sel;
        if (sel >= top + VIS) top = sel - VIS + 1;
        gfx_clear(HEX(0x1E1436));
        gfx_rect(0, 0, SCREEN_W, 24, HEX(0x2E1F52));
        gfx_text(8, 4, "CHANGE THE WHEEL", F_BOLD, HEX(0xFFD45A), 0);
        for (int i = 0; i < VIS && top + i < rows; i++)
        {
            int r = top + i, y = 30 + i * RH;
            bool s = r == sel;
            gfx_round_rect(6, y, SCREEN_W - 12, RH - 3, 7, s ? HEX(0xFFD45A) : HEX(0x2E1F52));
            uint16_t fg = s ? HEX(0x1E1436) : C_WHITE;
            char t[80];
            if (r == 0) { snprintf(t, sizeof(t), "Question: %s", w->q); gfx_text(14, y + 2, t, F_BOLD_S, fg, SCREEN_W - 30); }
            else if (r <= w->n)
            {
                gfx_circle(20, y + 10, 6, col16(ans_color(w, r - 1)));
                gfx_text(32, y + 2, w->a[r - 1], F_NORMAL, fg, SCREEN_W - 50);
            }
            else if (r == r_add) gfx_text(14, y + 2, "+ Add an answer", F_BOLD_S, s ? fg : HEX(0x7CE0A0), 0);
            else if (r == r_del) gfx_text(14, y + 2, "Delete this wheel", F_BOLD_S, s ? fg : HEX(0xFF7A7A), 0);
            else gfx_text(14, y + 2, "Done", F_BOLD_S, s ? fg : HEX(0xFFD45A), 0);
        }
        gfx_rect(0, SCREEN_H - 14, SCREEN_W, 14, HEX(0x140C26));
        gfx_text_center(CX, SCREEN_H - 14, sel >= 1 && sel <= w->n ? "click: change   MODE: remove it   C: done" : "click: choose   C: done",
                        F_SMALL, HEX(0xB8A8E0));
        game_frame();

        input_event_t ev = game_input();
        int tx, ty;
        if (touch_tap(&tx, &ty) && ty >= 30 && ty < 30 + VIS * RH)
        {
            int r = top + (ty - 30) / RH;
            if (r < rows) { sel = r; ev = EV_SELECT; }
        }
        if (ev == EV_UP && sel > 0) { sel--; SFX_MOVE(); }
        if (ev == EV_DOWN && sel < rows - 1) { sel++; SFX_MOVE(); }
        if (ev == EV_OPTION && sel >= 1 && sel <= w->n)
        {
            memmove(w->a[sel - 1], w->a[sel], (w->n - sel) * ALEN);
            w->n--;
            SFX_HIT();
            wheels_save();
        }
        bool done = ev == EV_STOP;
        if (ev == EV_SELECT)
        {
            SFX_SELECT();
            if (sel == 0)
            {
                char q[QLEN];
                strlcpy(q, w->q, sizeof(q));
                if (ui_type("THE QUESTION", q, QLEN) && q[0]) strlcpy(w->q, q, QLEN);
            }
            else if (sel <= w->n)
            {
                char a[ALEN];
                strlcpy(a, w->a[sel - 1], sizeof(a));
                if (ui_type("CHANGE THE ANSWER", a, ALEN))
                {
                    if (a[0]) strlcpy(w->a[sel - 1], a, ALEN);
                    else { memmove(w->a[sel - 1], w->a[sel], (w->n - sel) * ALEN); w->n--; }
                }
            }
            else if (sel == r_add)
            {
                // keep typing answers one after the other (Cancel = stop)
                while (w->n < MAX_ANS)
                {
                    char a[ALEN] = "", title[24];
                    snprintf(title, sizeof(title), "ANSWER %d", w->n + 1);
                    if (!ui_type(title, a, ALEN) || !a[0]) break;
                    strlcpy(w->a[w->n++], a, ALEN);
                }
                sel = w->n < MAX_ANS ? w->n + 1 : w->n;
            }
            else if (sel == r_del)
            {
                static const char *yn[] = {"Delete", "Keep"};
                if (ui_ask("Delete this wheel?", w->q, yn, 2) == 0)
                {
                    memmove(&W[k], &W[k + 1], (wn - k - 1) * sizeof(wheel_t));
                    wn--;
                    wheels_save();
                    return;
                }
            }
            else done = true;
            wheels_save();
        }
        if (done)
        {
            if (w->n >= 2) return;
            static const char *ok[] = {"Add answers", "Leave"};
            if (ui_ask("A wheel needs 2 answers", "Add some more?", ok, 2) != 0) return;
            sel = r_add >= 0 ? r_add : 0;
        }
        vTaskDelay(pdMS_TO_TICKS(12));
    }
}

static void new_wheel(void)
{
    if (wn >= MAX_WHEELS) { ui_message("That's 16 wheels!", "Delete one first", C_ORANGE); vTaskDelay(pdMS_TO_TICKS(1500)); return; }
    char q[QLEN] = "";
    if (!ui_type("NEW WHEEL: THE QUESTION", q, QLEN) || !q[0]) return;
    wheel_t *w = &W[wn++];
    memset(w, 0, sizeof(*w));
    strlcpy(w->q, q, QLEN);
    while (w->n < MAX_ANS)
    {
        char a[ALEN] = "", title[40];
        snprintf(title, sizeof(title), w->n < 2 ? "ANSWER %d (C: stop)" : "ANSWER %d (empty: done)", w->n + 1);
        if (!ui_type(title, a, ALEN) || !a[0]) break;
        strlcpy(w->a[w->n++], a, ALEN);
    }
    if (w->n < 2) edit_wheel(wn - 1);
    wheels_save();
}

// ---------------------------------------------------------------- the list

void game_spin(void)
{
    if (!W) W = heap_caps_malloc(MAX_WHEELS * sizeof(wheel_t), MALLOC_CAP_SPIRAM);
    if (!W) return;
    wheels_load();
    int sel = 0, top = 0;
    while (1)
    {
        int rows = wn + 1;   // + "make a new wheel"
        if (sel >= rows) sel = rows - 1;
        const int VIS = 5, RH = 38;
        if (sel < top) top = sel;
        if (sel >= top + VIS) top = sel - VIS + 1;
        gfx_clear(HEX(0x2A1A4A));
        gfx_rect(0, 0, SCREEN_W, 26, HEX(0x1A1030));
        // a tiny wheel next to the title
        gfx_circle(16, 13, 10, HEX(0xE8B030));
        for (int s = 0; s < 6; s++)
        {
            float a0 = s * (float)M_PI / 3, a1 = a0 + (float)M_PI / 3;
            gfx_triangle(16, 13, 16 + (int)(cosf(a0) * 8), 13 + (int)(sinf(a0) * 8), 16 + (int)(cosf(a1) * 8), 13 + (int)(sinf(a1) * 8), col16(PAL[s]));
        }
        gfx_text(32, 5, "SPIN IT!", F_BOLD, HEX(0xFFD45A), 0);
        gfx_text(120, 7, "the wheel decides", F_SMALL, HEX(0xB8A8E0), 0);
        for (int i = 0; i < VIS && top + i < rows; i++)
        {
            int r = top + i, y = 32 + i * RH;
            bool s = r == sel;
            gfx_round_rect(6, y, SCREEN_W - 12, RH - 5, 10, s ? HEX(0xFFD45A) : HEX(0x3A2766));
            uint16_t fg = s ? HEX(0x1E1436) : C_WHITE;
            if (r < wn)
            {
                gfx_text(14, y + 2, W[r].q, F_BOLD, fg, SCREEN_W - 40);
                // the answers as little colored dots + the first ones
                char t[80] = "";
                for (int k = 0; k < W[r].n && strlen(t) < 60; k++) { if (k) strlcat(t, ", ", sizeof(t)); strlcat(t, W[r].a[k], sizeof(t)); }
                gfx_text(14, y + 18, t, F_SMALL, s ? HEX(0x4A3A6A) : HEX(0xB8A8E0), SCREEN_W - 40);
            }
            else
            {
                gfx_text(14, y + 9, "+ Make a new wheel", F_BOLD, s ? fg : HEX(0x7CE0A0), 0);
            }
        }
        gfx_rect(0, SCREEN_H - 14, SCREEN_W, 14, HEX(0x1A1030));
        gfx_text_center(CX, SCREEN_H - 14, "click: open   MODE: change   C: back", F_SMALL, HEX(0xB8A8E0));
        game_frame();

        input_event_t ev = game_input();
        int tx, ty;
        if (touch_tap(&tx, &ty) && ty >= 32 && ty < 32 + VIS * RH)
        {
            int r = top + (ty - 32) / RH;
            if (r < rows) { sel = r; ev = EV_SELECT; }
        }
        if (ev == EV_UP && sel > 0) { sel--; SFX_MOVE(); }
        if (ev == EV_DOWN && sel < rows - 1) { sel++; SFX_MOVE(); }
        if (ev == EV_STOP) return;
        if (ev == EV_OPTION && sel < wn) { SFX_SELECT(); edit_wheel(sel); }
        if (ev == EV_SELECT)
        {
            SFX_SELECT();
            if (sel == wn) { new_wheel(); if (wn && W[wn - 1].n >= 2) sel = wn - 1; else continue; }
            if (W[sel].n < 2) { edit_wheel(sel); continue; }
            // spin; left / right go to the other wheels
            while (sel < wn)
            {
                int d = spin_screen(sel);
                if (!d) break;
                int nx = sel;
                do nx = (nx + d + wn) % wn; while (W[nx].n < 2 && nx != sel);
                sel = nx;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(12));
    }
}
