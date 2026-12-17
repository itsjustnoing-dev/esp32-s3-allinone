// Piano: play 2 octaves on the screen with 16 instruments, or learn a song (the next key lights up).
// Touch: press the keys (slide for a glissando). Joystick: Left/Right = key, hold click/A = play,
// Up/Down = octave, SELECT = next instrument, START = learn a song, B = back.
#include "games.h"
#include "touch.h"
#include "ui.h"
#include "synth.h"
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define VOICES 8
#define KEYS 25            // C .. C two octaves up
#define WK 15              // white keys
#define KW 21
#define KX 2
#define KY 64
#define KH 172
#define BH 104
#define BW 13

static const uint8_t ins_list[] = {INS_PIANO, INS_GUITAR, INS_ORGAN, INS_STRINGS, INS_FLUTE, INS_MARIMBA, INS_LEAD, INS_BASS,
                                   INS_PLUCKBASS, INS_AAH, INS_OOH, INS_EEH, INS_ROBOT, INS_C_SQUARE, INS_C_PULSE, INS_C_TRI};
#define INS_N (int)sizeof(ins_list)

static EXT_RAM_BSS_ATTR svoice_t voice[VOICES];
static int8_t voice_key[VOICES];       // which midi note each voice plays (-1 = none)
static int ins_i, octave = 4;
// commands from the screen to the sound task: +note = on, -note-1 = off
static volatile int cmd[16];
static volatile int cmd_w, cmd_r;

static void send(int c) { int w = cmd_w; cmd[w & 15] = c; cmd_w = w + 1; }
static void note_on(int midi) { send(midi); }
static void note_off(int midi) { send(-midi - 1); }

static void render(int16_t *buf, int frames)
{
    while (cmd_r != cmd_w)
    {
        int c = cmd[cmd_r & 15];
        cmd_r++;
        if (c >= 0)
        {
            int best = 0;
            float quiet = 9;
            for (int i = 0; i < VOICES; i++)
            {
                if (!voice[i].on) { best = i; break; }
                float l = voice[i].env + (voice[i].stage == 2 ? 0 : 1);
                if (l < quiet) { quiet = l; best = i; }
            }
            sv_start(&voice[best], ins_list[ins_i], syn_note_freq(c), -1);
            voice_key[best] = c;
        }
        else
            for (int i = 0; i < VOICES; i++)
                if (voice_key[i] == -c - 1) { sv_release(&voice[i]); voice_key[i] = -1; }
    }
    for (int i = 0; i < frames; i++)
    {
        float mix = 0;
        for (int k = 0; k < VOICES; k++)
            if (voice[k].on) mix += sv_sample(&voice[k]) * 0.8f;
        buf[i * 2] = buf[i * 2 + 1] = syn_out(mix);
    }
}

// ------------------------------------------------------------------ songs to learn (all very old = free for everyone)

typedef struct { const char *name; const uint8_t *notes; int n; } song_t;
static const uint8_t s_twinkle[] = {60, 60, 67, 67, 69, 69, 67, 65, 65, 64, 64, 62, 62, 60, 67, 67, 65, 65, 64, 64, 62,
                                    67, 67, 65, 65, 64, 64, 62, 60, 60, 67, 67, 69, 69, 67, 65, 65, 64, 64, 62, 62, 60};
static const uint8_t s_ode[] = {64, 64, 65, 67, 67, 65, 64, 62, 60, 60, 62, 64, 64, 62, 62,
                                64, 64, 65, 67, 67, 65, 64, 62, 60, 60, 62, 64, 62, 60, 60};
static const uint8_t s_jacques[] = {67, 69, 71, 67, 67, 69, 71, 67, 71, 72, 74, 71, 72, 74,
                                    74, 76, 74, 72, 71, 67, 74, 76, 74, 72, 71, 67, 67, 62, 67, 67, 62, 67};
static const uint8_t s_lune[] = {67, 67, 67, 69, 71, 69, 67, 71, 69, 69, 67, 67, 67, 67, 69, 71, 69, 67, 71, 69, 69, 67,
                                 69, 69, 69, 69, 64, 64, 69, 67, 66, 64, 62, 67, 67, 67, 69, 71, 69, 67, 71, 69, 69, 67};
static const uint8_t s_birthday[] = {62, 62, 64, 62, 67, 66, 62, 62, 64, 62, 69, 67, 62, 62, 74, 71, 67, 66, 64, 72, 72, 71, 67, 69, 67};
static const uint8_t s_jingle[] = {64, 64, 64, 64, 64, 64, 64, 67, 60, 62, 64, 65, 65, 65, 65, 65, 64, 64, 64, 64, 62, 62, 64, 62, 67};
#define SONG(n, a) {n, a, sizeof(a)}
static const song_t songs[] = {
    SONG("Twinkle Twinkle", s_twinkle), SONG("Ode to Joy", s_ode), SONG("Frere Jacques", s_jacques),
    SONG("Au clair de la lune", s_lune), SONG("Happy Birthday", s_birthday), SONG("Jingle Bells", s_jingle),
};
#define SONG_N (int)(sizeof(songs) / sizeof(songs[0]))

// ------------------------------------------------------------------ keyboard

static const int white_semi[7] = {0, 2, 4, 5, 7, 9, 11};

static bool key_is_black(int k) { int s = k % 12; return s == 1 || s == 3 || s == 6 || s == 8 || s == 10; }

static void key_rect(int k, int *x, int *w, int *h)
{
    int oct = k / 12, s = k % 12;
    if (!key_is_black(k))
    {
        int wi = 0;
        while (white_semi[wi] != s) wi++;
        *x = KX + (oct * 7 + wi) * KW;
        *w = KW - 1;
        *h = KH;
    }
    else
    {
        int left_white = s == 1 ? 0 : s == 3 ? 1 : s == 6 ? 3 : s == 8 ? 4 : 5;
        *x = KX + (oct * 7 + left_white + 1) * KW - BW / 2 - 1;
        *w = BW;
        *h = BH;
    }
}

static int key_at(int x, int y)
{
    if (y < KY || y >= KY + KH) return -1;
    if (y < KY + BH)
        for (int k = 0; k < KEYS; k++)
        {
            if (!key_is_black(k)) continue;
            int kx, kw, kh;
            key_rect(k, &kx, &kw, &kh);
            if (x >= kx && x < kx + kw) return k;
        }
    int wi = (x - KX) / KW;
    if (wi < 0 || wi >= WK) return -1;
    return (wi / 7) * 12 + white_semi[wi % 7];
}

static const char *nname(int midi)
{
    static const char *n[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    return n[midi % 12];
}

static void draw(int down_key, int sel_key, bool joy, const song_t *learn, int pos, const char *msg)
{
    gfx_clear(C_BG);
    gfx_rect(0, 0, SCREEN_W, 22, C_HEADER);
    gfx_text(6, 4, "PIANO", F_BOLD_S, C_ACCENT, 0);
    // instrument  < name >   octave - n +   Learn
    gfx_round_rect(58, 2, 18, 18, 5, C_CARD2); gfx_text_center(67, 4, "<", F_BOLD_S, C_WHITE);
    gfx_text_center(122, 5, syn_name(ins_list[ins_i]), F_SMALL, C_YELLOW);
    gfx_round_rect(168, 2, 18, 18, 5, C_CARD2); gfx_text_center(177, 4, ">", F_BOLD_S, C_WHITE);
    gfx_round_rect(194, 2, 18, 18, 5, C_CARD2); gfx_text_center(203, 4, "-", F_BOLD_S, C_WHITE);
    char s[64];
    snprintf(s, sizeof(s), "C%d", octave);
    gfx_text_center(226, 5, s, F_SMALL, C_WHITE);
    gfx_round_rect(240, 2, 18, 18, 5, C_CARD2); gfx_text_center(249, 4, "+", F_BOLD_S, C_WHITE);
    gfx_round_rect(264, 2, 52, 18, 5, learn ? C_ORANGE : C_PURPLE);
    gfx_text_center(290, 5, learn ? "Stop" : "Learn", F_SMALL, C_SEL_TEXT);

    int target = learn && pos < learn->n ? learn->notes[pos] - octave * 12 - 12 : -99;
    if (learn)
    {
        snprintf(s, sizeof(s), "%s   %d / %d", learn->name, pos, learn->n);
        gfx_text(8, 28, s, F_BOLD_S, C_ORANGE, 0);
        if (pos < learn->n)
        {
            snprintf(s, sizeof(s), "Next: %s", nname(learn->notes[pos]));
            gfx_text(8, 44, s, F_NORMAL, C_YELLOW, 0);
            // the next few notes
            int x = 90;
            for (int i = pos + 1; i < learn->n && i < pos + 9; i++) x = gfx_text(x, 46, nname(learn->notes[i]), F_SMALL, C_DIM, 0) + 8;
        }
    }
    else gfx_text(8, 34, joy ? "Left/Right: key   hold click: play   Up/Down: octave" : "Play with your finger! Slide along the keys.", F_SMALL, C_MUTED, 0);
    if (msg) gfx_text_center(SCREEN_W / 2, 44, msg, F_BOLD, C_GREEN);

    for (int pass = 0; pass < 2; pass++)
        for (int k = 0; k < KEYS; k++)
        {
            if (key_is_black(k) != (pass == 1)) continue;
            int x, w, h;
            key_rect(k, &x, &w, &h);
            bool blk = pass == 1;
            uint16_t c = blk ? HEX(0x15151A) : HEX(0xF2F2F2);
            if (k == target) c = C_YELLOW;
            if (k == down_key) c = blk ? C_ACCENT : HEX(0x9FE8DE);
            gfx_rect(x, KY, w, h, c);
            if (!blk) gfx_rect(x, KY + h - 4, w, 4, HEX(0xBDBDBD));
            if (!blk && k % 12 == 0)
            {
                snprintf(s, sizeof(s), "C%d", octave + k / 12);
                gfx_text_center(x + w / 2, KY + h - 20, s, F_SMALL, HEX(0x707070));
            }
            if (joy && k == sel_key) gfx_frame(x, KY + h - 12, w, 8, 2, C_RED);
        }
    lcd_flush();
}

static const song_t *pick_song(void)
{
    static EXT_RAM_BSS_ATTR ui_t u;
    ui_clear(&u);
    for (int i = 0; i < SONG_N; i++) ui_add(&u, 20, 30 + i * 30, 280, 26, i);
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        gfx_clear(C_BG);
        gfx_text(10, 6, "LEARN A SONG", F_BOLD, C_ORANGE, 0);
        for (int i = 0; i < SONG_N; i++)
        {
            gfx_round_rect(20, 30 + i * 30, 280, 26, 7, C_CARD2);
            gfx_text(34, 34 + i * 30, songs[i].name, F_NORMAL, C_WHITE, 0);
        }
        ui_focus_frame(&u, C_YELLOW);
        gfx_text_center(SCREEN_W / 2, 218, "The next key lights up yellow. B: back", F_SMALL, C_DIM);
        lcd_flush();
        input_event_t ev = input_poll();
        int act = -1;
        if (ev == EV_EXIT) { sfx_set_render(NULL); exit_to_bootmenu(); }
        if (ev == EV_UP || ev == EV_DOWN) ui_nav(&u, ev);
        else if (ev == EV_SELECT) act = ui_focus_id(&u);
        else if (ev == EV_STOP) return NULL;
        if (touch_tap(&tx, &ty)) act = ui_hit(&u, tx, ty);
        if (act >= 0) return &songs[act];
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

void app_piano(void)
{
    memset(voice_key, -1, sizeof(voice_key));
    cmd_r = cmd_w = 0;
    sfx_set_render(render);
    int sel = 12, down = -1, down_midi = -1;   // joystick key, key that sounds now (and its note)
    bool joy = !touch_enabled(), click_was = false, touch_was = false;
    const song_t *learn = NULL;
    int pos = 0;
    const char *msg = NULL;
    int64_t msg_until = 0;
    while (1)
    {
        input_event_t ev = input_poll();
        if (ev == EV_EXIT) { sfx_set_render(NULL); exit_to_bootmenu(); }
        if (ev == EV_STOP) break;
        if (ev == EV_LEFT && sel > 0) { sel--; joy = true; }
        else if (ev == EV_RIGHT && sel < KEYS - 1) { sel++; joy = true; }
        else if (ev == EV_UP && octave < 5 && !learn) octave++;
        else if (ev == EV_DOWN && octave > 2 && !learn) octave--;
        else if (ev == EV_OPTION) ins_i = (ins_i + 1) % INS_N;
        else if (ev == EV_SELECT_LONG && !input_click_held())
        {
            if (learn) learn = NULL;
            else if ((learn = pick_song())) { pos = 0; octave = 4; }
        }

        // which key is pressed now?
        int k = -1, tx, ty;
        bool t = touch_read(&tx, &ty);
        if (t)
        {
            joy = false;
            if (!touch_was && ty < 22)   // the top buttons
            {
                if (tx >= 56 && tx < 78) ins_i = (ins_i + INS_N - 1) % INS_N;
                else if (tx >= 166 && tx < 188) ins_i = (ins_i + 1) % INS_N;
                else if (tx >= 192 && tx < 214 && octave > 2 && !learn) octave--;
                else if (tx >= 238 && tx < 260 && octave < 5 && !learn) octave++;
                else if (tx >= 262)
                {
                    if (learn) learn = NULL;
                    else { if (down_midi >= 0) note_off(down_midi); down = down_midi = -1; if ((learn = pick_song())) { pos = 0; octave = 4; } }
                }
            }
            k = key_at(tx, ty);
        }
        touch_was = t;
        bool click = input_click_held();
        if (click) k = sel;
        if (click && !click_was) joy = true;
        click_was = click;

        if (k != down)
        {
            if (down_midi >= 0) note_off(down_midi);
            down_midi = -1;
            if (k >= 0)
            {
                int midi = k + octave * 12 + 12;
                note_on(midi);
                down_midi = midi;
                if (learn && pos < learn->n)
                {
                    if (midi == learn->notes[pos]) pos++;
                    if (pos == learn->n) { msg = "Bravo! You played it!"; msg_until = millis() + 3000; }
                }
            }
            down = k;
        }
        if (msg && millis() > msg_until) { msg = NULL; if (learn && pos >= learn->n) learn = NULL; }
        draw(down, sel, joy, learn, pos, msg);
        vTaskDelay(pdMS_TO_TICKS(4));
    }
    if (down_midi >= 0) note_off(down_midi);
    vTaskDelay(pdMS_TO_TICKS(80));
    sfx_set_render(NULL);
}
