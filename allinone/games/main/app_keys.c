// Games and instruments for the 4x4 keypad (they work with the joystick and touch too):
// Quick Math, Code Breaker, Lights Out and the Drum Pad. New on 2026-12-17.
#include "games.h"
#include "pad.h"
#include "synth.h"
#include "touch.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static void header(const char *title, uint16_t col, const char *right)
{
    gfx_rect(0, 0, SCREEN_W, 24, th.bar);
    gfx_line_glow(24, col);
    gfx_text(8, 4, title, F_BOLD, col, 0);
    if (right) gfx_text(SCREEN_W - 8 - gfx_text_width(right, F_SMALL), 6, right, F_SMALL, th.text, 0);
}
static void drop_taps(void) { int x, y; while (touch_tap(&x, &y)) {} }

// The key typed on the keypad, or the number pad on the screen: 12 keys, 3 wide. '0'..'9', '<' = delete, '=' = OK, 0 = none
static const char PADK[13] = "123456789<0=";
#define PX 206
#define PY 34
static int pad_sel = 4;
static void draw_pad(uint16_t col)
{
    for (int i = 0; i < 12; i++)
    {
        int x = PX + (i % 3) * 37, y = PY + (i / 3) * 45;
        bool s = i == pad_sel;
        gfx_round_rect(x, y, 34, 41, 9, s ? col : i == 11 ? HEX(0x1E6A3C) : th.card);
        char t[3] = {PADK[i], 0};
        if (i == 11) strcpy(t, "OK");
        gfx_text_center(x + 17, y + 12, t, F_BOLD, s ? th.on_accent : th.bright);
    }
}
static int number_key(input_event_t *ev)
{
    static int64_t a_at, c_at;
    pad_typing();
    if (pad_keys() & PAD_KEY_C) c_at = millis();
    *ev = game_input();
    if (*ev == EV_STOP && millis() - c_at < 250) *ev = EV_NONE;        // (C = delete here, not back)
    int k = pad_char(), out = 0, tx, ty;
    if (k >= '0' && k <= '9') return k;
    if (k == 'C' || k == '*') out = '<';
    if (k == 'A') { a_at = millis(); out = '='; }
    if (*ev == EV_SELECT && millis() - a_at < 300) *ev = EV_NONE;      // (the A key also says "select")
    if (*ev == EV_LEFT && pad_sel % 3) pad_sel--;
    if (*ev == EV_RIGHT && pad_sel % 3 < 2) pad_sel++;
    if (*ev == EV_UP && pad_sel > 2) pad_sel -= 3;
    if (*ev == EV_DOWN && pad_sel < 9) pad_sel += 3;
    if (*ev == EV_SELECT) out = PADK[pad_sel];
    if (touch_tap(&tx, &ty) && tx >= PX && ty >= PY && ty < PY + 4 * 45)
    {
        int c = (tx - PX) / 37, r = (ty - PY) / 45;
        if (c < 3) out = PADK[r * 3 + c];
    }
    return out;
}

// ================================================================== Quick Math

void game_quickmath(void)
{
    static const char *const LV[4] = {"Plus and minus", "Times tables", "Everything", "Hard: big numbers"};
    uint16_t col = HEX(0xFFB23E);
again:;
    int lv = choose_level("QUICK MATH", col, LV, 4, score_load("qm_lv", 0));
    if (lv < 0) return;
    score_save("qm_lv", lv);
    char key[12];
    snprintf(key, sizeof(key), lv ? "qmath%d" : "qmath", lv);
    int best = score_load(key, 0), score = 0, right = 0, streak = 0;
    int64_t end = millis() + 60000, flash = 0;
    bool good = false;
    drop_taps();
    while (1)
    {
        // a new sum
        int op = lv == 0 ? rnd(2) : lv == 1 ? 2 + (rnd(4) == 0) : rnd(4), a, b, want, hi = lv == 3 ? 90 : 10 + right;
        if (hi > 90) hi = 90;
        if (op == 0) { a = 1 + rnd(hi); b = 1 + rnd(hi); want = a + b; }
        else if (op == 1) { a = 2 + rnd(hi); b = 1 + rnd(a - 1); want = a - b; }
        else { a = 2 + rnd(lv == 3 ? 14 : 9); b = 2 + rnd(lv == 3 ? 14 : 9); want = a * b; if (op == 3) { int p = want; want = a; a = p; } }
        char sum[24], typed[6] = "", t[40];
        snprintf(sum, sizeof(sum), "%d %c %d", a, "+-x:"[op], b);
        int wlen = snprintf(t, sizeof(t), "%d", want);
        while (1)
        {
            int64_t now = millis();
            int left = (int)(end - now);
            if (left <= 0) goto over;
            gfx_clear(th.bg);
            snprintf(t, sizeof(t), "Best %d", best);
            header("QUICK MATH", col, t);
            gfx_round_rect(8, 34, 190, 7, 3, th.line);
            gfx_round_rect(8, 34, 4 + 186 * left / 60000, 7, 3, left < 10000 ? C_RED : col);
            snprintf(t, sizeof(t), "%d s", (left + 999) / 1000);
            gfx_text(8, 46, t, F_BOLD_S, th.text, 0);
            snprintf(t, sizeof(t), "%d points", score);
            gfx_text(198 - gfx_text_width(t, F_BOLD_S), 46, t, F_BOLD_S, th.bright, 0);
            gfx_text_big(103 - gfx_text_width(sum, F_BOLD), 78, sum, F_BOLD, th.bright, 2);
            uint16_t edge = now < flash ? (good ? C_GREEN : C_RED) : th.line;
            gfx_round_rect(48, 122, 110, 46, 11, edge);
            gfx_round_rect(50, 124, 106, 42, 10, th.card);
            if (typed[0]) gfx_text_big(103 - gfx_text_width(typed, F_BOLD), 130, typed, F_BOLD, col, 2);
            else gfx_text_center(103, 134, "= ?", F_BOLD, th.dim);
            if (streak >= 3) { snprintf(t, sizeof(t), "%d in a row! +%d", streak, streak / 3); gfx_text_center(103, 180, t, F_BOLD_S, C_GREEN); }
            gfx_text_center(103, 204, HAVE_PAD ? "Type the answer" : "Choose the digits", F_SMALL, th.muted);
            draw_pad(col);
            game_frame();
            input_event_t ev;
            int k = number_key(&ev), n = strlen(typed);
            if (ev == EV_STOP || ev == EV_SELECT_LONG)
            {
                int64_t at = millis();
                pause_result_t r = game_pause_menu("QUICK MATH");
                end += millis() - at;
                if (r == PAUSE_QUIT) return;
                if (r == PAUSE_RESTART) goto again;
            }
            if (k >= '0' && k <= '9' && n < 5) { typed[n++] = k; typed[n] = 0; sfx_tone(500 + (k - '0') * 40, 20); }
            if (k == '<' && n) typed[--n] = 0;
            if (n && (n >= wlen || k == '='))                   // enough digits: no need to press OK
            {
                good = atoi(typed) == want;
                flash = millis() + 350;
                if (good) { right++; streak++; score += 1 + streak / 3; SFX_POINT(); break; }
                streak = 0;
                typed[0] = 0;
                end -= 2000;                                   // a wrong answer costs 2 seconds
                sfx_tone(160, 120);
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
over:;
    bool nb = score > best;
    if (nb) { score_save(key, score); if (score > score_load("qmathtop", 0)) score_save("qmathtop", score); }
    char l1[40], l2[40];
    snprintf(l1, sizeof(l1), "%d points, %d sums", score, right);
    snprintf(l2, sizeof(l2), nb ? "NEW BEST!" : "Best %d", best);
    sfx_play(nb ? SFX_WIN : SFX_LOSE);
    if (game_over_panel("TIME'S UP", l1, l2, nb)) goto again;
}

// ================================================================== Code Breaker

void game_codebreak(void)
{
    uint16_t col = HEX(0x5AD1FF);
    static const char *const LV[3] = {"4 digits", "4 digits, can repeat", "5 digits"};
again:;
    int lv = choose_level("CODE BREAKER", col, LV, 3, score_load("cb_lv", 0));
    if (lv < 0) return;
    score_save("cb_lv", lv);
    int N = lv == 2 ? 5 : 4, tries = 0, n = 0;
    char code[6] = "", typed[6] = "", log[10][6];
    uint8_t spot[10], near[10];
    for (int i = 0; i < N;)
    {
        char d = '0' + rnd(10);
        if (lv != 1 && strchr(code, d)) continue;
        code[i++] = d;
        code[i] = 0;
    }
    drop_taps();
    while (1)
    {
        char t[48];
        gfx_clear(th.bg);
        snprintf(t, sizeof(t), "try %d of 10", tries + 1);
        header("CODE BREAKER", col, t);
        for (int r = 0; r < 10; r++)
        {
            int y = 29 + r * 17;
            snprintf(t, sizeof(t), "%d", r + 1);
            gfx_text(18 - gfx_text_width(t, F_SMALL), y, t, F_SMALL, th.dim, 0);
            for (int i = 0; i < N; i++)
            {
                char d[2] = {r < tries ? log[r][i] : r == tries && i < n ? typed[i] : 0, 0};
                int x = 26 + i * 20;
                gfx_round_rect(x, y - 1, 17, 16, 4, r == tries ? (i == n ? col : th.card2) : th.card);
                if (d[0]) gfx_text_center(x + 8, y - 1, d, F_BOLD_S, r == tries ? (i == n ? th.on_accent : th.bright) : th.bright);
            }
            if (r < tries)
                for (int i = 0; i < N; i++)
                {
                    int x = 134 + i * 13;
                    if (i < spot[r]) gfx_circle(x, y + 7, 5, C_GREEN);
                    else if (i < spot[r] + near[r]) gfx_ring(x, y + 7, 5, 2, C_YELLOW);
                    else gfx_circle(x, y + 7, 1, th.dim);
                }
        }
        gfx_circle(12, 209, 4, C_GREEN); gfx_text(20, 202, "right place", F_SMALL, th.text, 0);
        gfx_ring(92, 209, 4, 2, C_YELLOW); gfx_text(100, 202, "other place", F_SMALL, th.text, 0);
        gfx_text(8, 222, HAVE_PAD ? "0-9 type   C delete   A = try it" : "type the digits, then OK", F_SMALL, th.muted, 0);
        draw_pad(col);
        game_frame();
        input_event_t ev;
        int k = number_key(&ev);
        if (ev == EV_STOP || ev == EV_SELECT_LONG)
        {
            pause_result_t r = game_pause_menu("CODE BREAKER");
            if (r == PAUSE_QUIT) return;
            if (r == PAUSE_RESTART) goto again;
        }
        if (k >= '0' && k <= '9' && n < N) { typed[n++] = k; typed[n] = 0; SFX_MOVE(); }
        if (k == '<' && n) typed[--n] = 0;
        if (k == '=' && n == N)
        {
            int s = 0, both = 0;
            for (int i = 0; i < N; i++) s += typed[i] == code[i];
            for (char d = '0'; d <= '9'; d++)
            {
                int a = 0, b = 0;
                for (int i = 0; i < N; i++) { a += typed[i] == d; b += code[i] == d; }
                both += a < b ? a : b;
            }
            strcpy(log[tries], typed);
            spot[tries] = s;
            near[tries++] = both - s;
            n = 0;
            typed[0] = 0;
            if (s == N || tries == 10)
            {
                bool won = s == N, nb = false;
                char l1[40], l2[40];
                int best = score_load("codebrk", 0);
                if (won && (!best || tries < best)) { nb = true; best = tries; score_save("codebrk", tries); }
                snprintf(l1, sizeof(l1), won ? "The code was %s" : "The code was %s", code);
                if (won) snprintf(l2, sizeof(l2), nb ? "%d tries: your best!" : "%d tries", tries);
                else snprintf(l2, sizeof(l2), "So close... try again!");
                sfx_play(won ? SFX_WIN : SFX_LOSE);
                if (game_over_panel(won ? "CRACKED!" : "NO MORE TRIES", l1, l2, nb)) goto again;
                return;
            }
            if (s) SFX_POINT(); else sfx_tone(260, 90);
        }
        else if (k == '=') sfx_tone(160, 80);
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

// ================================================================== the 16 keys on the screen (Lights Out, Drum Pad)

#define GX 12
#define GY 32
#define GS 50
static int grid_sel;
// which of the 16 squares is pressed: a key of the keypad, a finger, or the stick + click. -1 = none
static int grid_press(input_event_t *ev, uint32_t *held)
{
    static uint32_t before;
    static int64_t key_at;
    pad_typing();
    *ev = game_input();
    uint32_t k = pad_keys(), down = k & ~before;
    before = k;
    if (k) key_at = millis();
    int out = -1, tx, ty;
    for (int i = 0; i < 16; i++) if (down >> i & 1) out = i;
    if (millis() - key_at < 400 && *ev >= EV_SELECT && *ev != EV_EXIT) *ev = EV_NONE;   // A, B, C, D and # are squares here
    if (*ev == EV_LEFT && grid_sel % 4) grid_sel--;
    if (*ev == EV_RIGHT && grid_sel % 4 < 3) grid_sel++;
    if (*ev == EV_UP && grid_sel > 3) grid_sel -= 4;
    if (*ev == EV_DOWN && grid_sel < 12) grid_sel += 4;
    if (*ev == EV_SELECT) out = grid_sel;
    static bool touching;
    bool t = touch_read(&tx, &ty);
    if (t && !touching && tx >= GX && ty >= GY && tx < GX + 4 * GS && ty < GY + 4 * GS) out = (ty - GY) / GS * 4 + (tx - GX) / GS;
    if (t && !touching && ty < 24 && tx < 100) *ev = EV_STOP;
    if (t && !touching && tx > GX + 4 * GS + 4 && ty > 190) *ev = EV_SELECT_LONG;
    touching = t;
    if (held) *held = k;
    return out;
}

static void toggle(uint32_t *m, int i)
{
    *m ^= 1u << i;
    if (i % 4) *m ^= 1u << (i - 1);
    if (i % 4 < 3) *m ^= 1u << (i + 1);
    if (i > 3) *m ^= 1u << (i - 4);
    if (i < 12) *m ^= 1u << (i + 4);
}

void game_lightsout(void)
{
    uint16_t col = HEX(0xFFE066);
    int level = score_load("lo_level", 1);
    if (level < 1) level = 1;
    drop_taps();
    while (1)
    {
        uint32_t m = 0;
        int mix = level + 1 > 12 ? 12 : level + 1, moves = 0;
        uint32_t used = 0;
        while (mix) { int i = rnd(16); if (used >> i & 1) continue; used |= 1u << i; toggle(&m, i); mix--; }
        if (!m) continue;
        uint32_t start = m;
        int64_t done_at = 0;
        while (1)
        {
            char t[40];
            gfx_clear(th.bg);
            snprintf(t, sizeof(t), "Level %d", level);
            header("LIGHTS OUT", col, t);
            for (int i = 0; i < 16; i++)
            {
                int x = GX + i % 4 * GS, y = GY + i / 4 * GS;
                bool on = m >> i & 1;
                if (i == grid_sel) gfx_round_rect(x - 1, y - 1, 48, 48, 12, th.accent);
                gfx_round_rect(x + 1, y + 1, 44, 44, 10, done_at ? C_GREEN : on ? col : th.card);
                if (on) gfx_round_rect(x + 8, y + 8, 30, 12, 6, HEX(0xFFF7CC));
                char k[2] = {PAD_CHARS[i], 0};
                gfx_text(x + 5, y + 30, k, F_SMALL, on || done_at ? HEX(0x40380A) : th.dim, 0);
            }
            int x = 224;
            gfx_text(x, 36, "Switch every", F_SMALL, th.text, 0);
            gfx_text(x, 50, "light off.", F_SMALL, th.text, 0);
            gfx_text(x, 70, "A key flips its", F_SMALL, th.text, 0);
            gfx_text(x, 84, "light and the", F_SMALL, th.text, 0);
            gfx_text(x, 98, "ones next to it.", F_SMALL, th.text, 0);
            snprintf(t, sizeof(t), "%d", moves);
            gfx_text(x, 124, "Moves", F_SMALL, th.dim, 0);
            gfx_text(x + 42, 120, t, F_BOLD, th.bright, 0);
            if (done_at) gfx_text(x, 150, "Dark! Bravo", F_BOLD_S, C_GREEN, 0);
            gfx_round_rect(x - 4, 200, 92, 26, 9, th.card);
            gfx_text_center(x + 42, 206, "click long: menu", F_SMALL, th.text);
            game_frame();
            if (done_at && millis() - done_at > 1300) { level++; score_save("lo_level", level); if (level - 1 > score_load("lightsout", 0)) score_save("lightsout", level - 1); break; }
            input_event_t ev;
            int p = grid_press(&ev, NULL);
            if (p >= 0 && !done_at)
            {
                toggle(&m, p);
                grid_sel = p;
                moves++;
                sfx_tone(400 + p * 30, 30);
                if (!m) { done_at = millis(); sfx_play(SFX_LEVEL); }
            }
            if (ev == EV_STOP || ev == EV_SELECT_LONG)
            {
                pause_result_t r = game_pause_menu("LIGHTS OUT");
                if (r == PAUSE_QUIT) return;
                if (r == PAUSE_RESTART) { m = start; moves = 0; }
                drop_taps();
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
}

// ================================================================== Drum Pad

#define VOICES 10
static EXT_RAM_BSS_ATTR svoice_t dv[VOICES];
static volatile uint32_t d_hit;                      // pads to start (bit 0..15), set by the screen, played by the sound task
static const uint8_t *volatile d_kit;
static void drum_render(int16_t *buf, int frames)
{
    static int next;
    uint32_t h = __atomic_exchange_n(&d_hit, 0, __ATOMIC_RELAXED);
    const uint8_t *kit = d_kit;
    for (int i = 0; i < 16 && kit; i++)
        if (h >> i & 1)
        {
            int ins = kit[i * 2], note = kit[i * 2 + 1];
            sv_start(&dv[next], ins, syn_note_freq(note ? note : 60), note ? SYN_FS / 3 : -1);
            next = (next + 1) % VOICES;
        }
    for (int i = 0; i < frames; i++)
    {
        float m = 0;
        for (int v = 0; v < VOICES; v++) if (dv[v].on) m += sv_sample(&dv[v]);
        buf[i * 2] = buf[i * 2 + 1] = syn_out(m * 0.8f);
    }
}

void app_drumpad(void)
{
    // per pad: the instrument and its note (0 = a drum)
    static const struct { const char *name; uint32_t color; uint8_t pad[32]; } KIT[4] = {
        {"Electro", 0xFF5A8A, {INS_KICK, 0, INS_SNARE, 0, INS_CLAP, 0, INS_COWBELL, 0, INS_HAT, 0, INS_OPEN, 0, INS_TOM, 0, INS_CRASH, 0,
                               INS_BASS, 36, INS_BASS, 39, INS_BASS, 41, INS_BASS, 43, INS_LEAD, 60, INS_LEAD, 63, INS_LEAD, 65, INS_LEAD, 67}},
        {"Band", 0xFFB23E, {INS_RKICK, 0, INS_RSNARE, 0, INS_RHAT, 0, INS_CRASH, 0, INS_TOM, 0, INS_COWBELL, 0, INS_CLAP, 0, INS_OPEN, 0,
                            INS_PLUCKBASS, 36, INS_PLUCKBASS, 41, INS_PLUCKBASS, 43, INS_PLUCKBASS, 48, INS_GUITAR, 60, INS_GUITAR, 64, INS_GUITAR, 67, INS_GUITAR, 72}},
        {"Voices", 0xA78BFA, {INS_V_BOOM, 0, INS_V_KAH, 0, INS_V_TSS, 0, INS_V_HEY, 0, INS_V_CH, 0, INS_CLAP, 0, INS_V_KAH, 0, INS_V_TSS, 0,
                              INS_OOH, 60, INS_OOH, 64, INS_OOH, 67, INS_OOH, 72, INS_AAH, 60, INS_AAH, 64, INS_ROBOT, 48, INS_EEH, 67}},
        {"8-bit", 0x4ADE80, {INS_C_KICK, 0, INS_C_SNARE, 0, INS_C_HAT, 0, INS_C_BLIP, 0, INS_C_LASER, 60, INS_C_LASER, 72, INS_C_ARP, 60, INS_C_ARP, 67,
                             INS_C_TRI, 36, INS_C_TRI, 43, INS_C_TRI, 48, INS_C_TRI, 51, INS_C_PULSE, 60, INS_C_PULSE, 64, INS_C_SQUARE, 67, INS_C_SQUARE, 72}},
    };
    static int kit;
    int64_t lit[16] = {0}, rec_from = 0, play_from = 0;
    static EXT_RAM_BSS_ATTR struct { uint16_t at; uint8_t pad; } loop[256];       // a loop: what you played while recording
    int loop_n = 0, loop_len = 0, pos = 0;
    memset(dv, 0, sizeof(dv));
    d_kit = KIT[kit].pad;
    d_hit = 0;
    sfx_set_render(drum_render);
    drop_taps();
    int row = -1;                                                // -1 = the pads; the stick to the right goes to the buttons
    while (1)
    {
        int64_t now = millis();
        uint16_t col = HEX(KIT[kit].color);
        gfx_clear(th.bg);
        header("DRUM PAD", col, KIT[kit].name);
        for (int i = 0; i < 16; i++)
        {
            int x = GX + i % 4 * GS, y = GY + i / 4 * GS;
            int glow = lit[i] && now - lit[i] < 300 ? 255 - (int)(now - lit[i]) * 255 / 300 : 0;
            if (i == grid_sel && row < 0) gfx_round_rect(x - 1, y - 1, 48, 48, 12, th.accent);
            gfx_round_rect(x + 1, y + 1, 44, 44, 10, gfx_mix(gfx_mix(th.card, col, i < 8 ? 70 : 35), HEX(0xFFFFFF), glow));
            char k[2] = {PAD_CHARS[i], 0};
            gfx_text_center(x + 23, y + 7, k, F_BOLD, glow > 120 ? HEX(0x101010) : th.bright);
            const char *nm = syn_name(KIT[kit].pad[i * 2]);
            gfx_text(x + 23 - (gfx_text_width(nm, F_SMALL) > 40 ? 20 : gfx_text_width(nm, F_SMALL) / 2), y + 27, nm, F_SMALL, glow > 120 ? HEX(0x101010) : th.text, 41);
        }
        const char *B[4] = {"Sounds", rec_from ? "Stop" : "Record", play_from ? "Pause" : "Play loop", "Back"};
        for (int i = 0; i < 4; i++) gfx_button(224, 34 + i * 34, 88, 28, B[i], row == i, rec_from && i == 1 ? C_RED : th.accent);
        char t[40];
        if (rec_from) snprintf(t, sizeof(t), "REC %.1f s", (now - rec_from) / 1000.0f);
        else if (loop_n) snprintf(t, sizeof(t), "%.1f s, %d hits", loop_len / 1000.0f, loop_n);
        else strcpy(t, "16 keys = 16");
        gfx_text_center(268, 176, t, F_SMALL, rec_from ? C_RED : th.text);
        if (!loop_n && !rec_from) gfx_text_center(268, 189, "sounds", F_SMALL, th.text);
        gfx_text_center(268, 212, "stick >: buttons", F_SMALL, th.dim);
        game_frame();

        input_event_t ev;
        int was = grid_sel, p = -1, act = -1, tx, ty;
        if (row >= 0)
        {
            // on the buttons at the right
            uint32_t keys;
            p = grid_press(&ev, &keys);
            grid_sel = was;
            if (ev == EV_SELECT) { act = row; p = -1; }
            if (ev == EV_LEFT) row = -1;
            if (ev == EV_UP) row = (row + 3) % 4;
            if (ev == EV_DOWN) row = (row + 1) % 4;
        }
        else
        {
            p = grid_press(&ev, NULL);
            if (ev == EV_RIGHT && was % 4 == 3) row = was / 4;
        }
        if (touch_tap(&tx, &ty) && tx >= 220 && ty >= 32 && ty < 34 + 4 * 34) act = (ty - 34) / 34;
        if (ev == EV_EXIT) exit_to_bootmenu();
        if (ev == EV_STOP || act == 3) break;
        if (p >= 0)
        {
            __atomic_or_fetch(&d_hit, 1u << p, __ATOMIC_RELAXED);
            lit[p] = now;
            if (rec_from && loop_n < 256) { loop[loop_n].at = now - rec_from; loop[loop_n++].pad = p; }
        }
        if (act == 0) { kit = (kit + 1) % 4; d_kit = KIT[kit].pad; }
        if (act == 1)
        {
            if (rec_from) { loop_len = now - rec_from; rec_from = 0; if (loop_n) { play_from = now; pos = 0; } }
            else { rec_from = now; loop_n = 0; play_from = 0; }
        }
        if (rec_from && now - rec_from > 30000) { loop_len = 30000; rec_from = 0; if (loop_n) { play_from = now; pos = 0; } }
        if (act == 2 && loop_n) { play_from = play_from ? 0 : now; pos = 0; }
        if (play_from && loop_len > 100)                         // play the loop, round and round
        {
            while (pos < loop_n && now - play_from >= loop[pos].at)
            {
                __atomic_or_fetch(&d_hit, 1u << loop[pos].pad, __ATOMIC_RELAXED);
                lit[loop[pos++].pad] = now;
            }
            if (now - play_from >= loop_len) { play_from += loop_len; pos = 0; }
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    sfx_set_render(NULL);
}
