// Melody Maker: a piano roll (like in FL Studio). Put notes on a grid: up = higher, right = later.
// 4 channels, each with its own instrument, plus a drum beat. Save / load and WAV export.
//
// Joystick: move = cursor, click/A = add or remove a note, SELECT = note length, START = play/stop, B = menu.
// Touch: tap the grid to add / remove notes, tap the buttons at the bottom.
#include "games.h"
#include "touch.h"
#include "ui.h"
#include "synth.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"

#define LEN 64              // 4 bars of 16 steps
#define LOW 48              // lowest note: C3
#define RANGE 36            // 3 octaves
#define CHANS 4
#define MAXN 400
#define VOICES 14
#define MEL_DIR SD_MOUNT "/melody"

#define GX 30
#define GY 24
#define CWID 17
#define CHT 14
#define VCOLS 17
#define VROWS 12

typedef struct { uint8_t step, len, pitch, ch; } note_t;   // pitch 0..35 above LOW

static EXT_RAM_BSS_ATTR note_t notes[MAXN];
static volatile int nnotes;
static uint8_t ch_ins[CHANS] = {INS_PIANO, INS_BASS, INS_STRINGS, INS_FLUTE};
static volatile int bpm = 100;
static volatile int beat = 1;
static int cur_ch, cur_len = 2;
static bool changed;

static const uint8_t ins_list[] = {INS_PIANO, INS_GUITAR, INS_ORGAN, INS_STRINGS, INS_FLUTE, INS_MARIMBA, INS_LEAD,
                                   INS_BASS, INS_PLUCKBASS, INS_AAH, INS_OOH, INS_ROBOT, INS_C_SQUARE, INS_C_PULSE, INS_C_TRI, INS_C_ARP};
#define INS_N (int)sizeof(ins_list)
static const uint32_t ch_cols[CHANS] = {0x5AA9FF, 0xFF7EB6, 0x55DB9A, 0xFFB454};

// drum beats: kick, snare, hat (16 steps each)
typedef struct { const char *name, *k, *s, *h; } beat_t;
static const beat_t beats[] = {
    {"No drums", "", "", ""},
    {"Pop", "x.......x.......", "....x.......x...", "x.x.x.x.x.x.x.x."},
    {"Rock", "x.......x.x.....", "....x.......x...", "x.x.x.x.x.x.x.x."},
    {"Disco", "x...x...x...x...", "....x.......x...", "..x...x...x...x."},
    {"Hip-hop", "x......x..x.....", "....x.......x...", "x.x.x.x.x.x.x.xx"},
    {"Reggae", "........x.......", "........x.......", "..x...x...x...x."},
    {"Waltz-ish", "x.....x.....x...", "...x.....x......", "x.x.x.x.x.x.x.x."},
};
#define BEAT_N (int)(sizeof(beats) / sizeof(beats[0]))

// ------------------------------------------------------------------ engine

typedef struct {
    svoice_t v[VOICES];
    svoice_t drum[3];
    bool playing;
    int step, left, shown, loop_len;
    long steps_done, stop_after;
    volatile int pv_pitch, pv_ch;    // preview a note from the screen (-1 = none)
} mengine_t;

static EXT_RAM_BSS_ATTR mengine_t live;

static int step_samples(void) { return SYN_FS * 60 / bpm / 4; }

static int loop_length(void)
{
    int end = 16;
    for (int i = 0; i < nnotes; i++)
        if (notes[i].step + notes[i].len > end) end = notes[i].step + notes[i].len;
    return (end + 15) / 16 * 16 > LEN ? LEN : (end + 15) / 16 * 16;
}

static void play_note(mengine_t *e, int ch, int pitch, int gate)
{
    // a free voice, or else the quietest one
    int best = 0;
    float quiet = 9;
    for (int i = 0; i < VOICES; i++)
    {
        if (!e->v[i].on) { best = i; break; }
        float l = e->v[i].env + (e->v[i].stage == 2 ? 0 : 1);
        if (l < quiet) { quiet = l; best = i; }
    }
    sv_start(&e->v[best], ch_ins[ch], syn_note_freq(LOW + pitch), gate);
}

static void do_step(mengine_t *e)
{
    int sl = step_samples();
    for (int i = 0; i < nnotes; i++)
        if (notes[i].step == e->step) play_note(e, notes[i].ch, notes[i].pitch, notes[i].len * sl - sl / 8);
    const beat_t *b = &beats[beat];
    int s = e->step % 16;
    static const uint8_t dins[3] = {INS_KICK, INS_SNARE, INS_HAT};
    const char *rows[3] = {b->k, b->s, b->h};
    for (int k = 0; k < 3; k++)
        if ((int)strlen(rows[k]) > s && rows[k][s] == 'x') sv_start(&e->drum[k], dins[k], 0, -1);
    e->shown = e->step;
    e->steps_done++;
    if (++e->step >= e->loop_len) e->step = 0;
}

static void engine_start(mengine_t *e)
{
    e->step = 0;
    e->left = 0;
    e->loop_len = loop_length();
    e->steps_done = 0;
    e->playing = true;
}

static void engine_render(mengine_t *e, int16_t *buf, int frames)
{
    if (e->pv_pitch >= 0)
    {
        play_note(e, e->pv_ch, e->pv_pitch, step_samples() * 2);
        e->pv_pitch = -1;
    }
    int sl = step_samples();
    for (int i = 0; i < frames; i++)
    {
        if (e->playing)
        {
            if (e->left <= 0)
            {
                if (e->stop_after && e->steps_done >= e->stop_after) e->playing = false;
                else { if (e->step == 0) e->loop_len = loop_length(); do_step(e); e->left += sl; }
            }
            e->left--;
        }
        float mix = 0;
        for (int k = 0; k < VOICES; k++)
            if (e->v[k].on) mix += sv_sample(&e->v[k]) * 0.8f;
        for (int k = 0; k < 3; k++)
            if (e->drum[k].on) mix += sv_sample(&e->drum[k]) * 0.8f;
        buf[i * 2] = buf[i * 2 + 1] = syn_out(mix);
    }
}

static void live_render(int16_t *buf, int frames) { engine_render(&live, buf, frames); }

// ------------------------------------------------------------------ notes

static int note_at(int ch, int step, int pitch)
{
    for (int i = 0; i < nnotes; i++)
        if (notes[i].ch == ch && notes[i].pitch == pitch && step >= notes[i].step && step < notes[i].step + notes[i].len) return i;
    return -1;
}

static void toggle_note(int step, int pitch)
{
    int i = note_at(cur_ch, step, pitch);
    if (i >= 0)
    {
        notes[i] = notes[nnotes - 1];
        nnotes--;
    }
    else if (nnotes < MAXN)
    {
        int len = cur_len;
        if (step + len > LEN) len = LEN - step;
        notes[nnotes] = (note_t){step, len, pitch, cur_ch};
        nnotes++;
        live.pv_ch = cur_ch;
        live.pv_pitch = pitch;
    }
    changed = true;
}

static void demo(void)
{
    // "Frere Jacques" as a round: the same tune, 2 bars later on a second channel
    static const int8_t tune[][2] = {
        {0, 2}, {2, 2}, {4, 2}, {0, 2}, {0, 2}, {2, 2}, {4, 2}, {0, 2},
        {4, 2}, {5, 2}, {7, 4}, {4, 2}, {5, 2}, {7, 4}};
    nnotes = 0;
    int t = 0;
    for (unsigned i = 0; i < sizeof(tune) / sizeof(tune[0]); i++)
    {
        notes[nnotes++] = (note_t){t, tune[i][1], 12 + tune[i][0], 0};
        if (t + 16 + tune[i][1] <= LEN) notes[nnotes++] = (note_t){t + 16, tune[i][1], 12 + tune[i][0], 2};
        t += tune[i][1];
    }
    for (int s = 0; s < 48; s += 8) notes[nnotes++] = (note_t){s, 6, (s / 8) % 2 ? 7 : 0, 1};
    bpm = 100;
    beat = 1;
}

// ------------------------------------------------------------------ files

static void slot_path(char *o, size_t n, int s) { snprintf(o, n, MEL_DIR "/melody%d.txt", s); }

static bool save_slot(int s)
{
    if (!sd_mount()) return false;
    mkdir(MEL_DIR, 0775);
    char p[48];
    slot_path(p, sizeof(p), s);
    FILE *f = fopen(p, "w");
    if (!f) return false;
    fprintf(f, "# Melody Maker song. note: channel step length pitch (0 = C3)\nbpm: %d\nbeat: %d\n", bpm, beat);
    for (int c = 0; c < CHANS; c++) fprintf(f, "ch%d: %d\n", c + 1, ch_ins[c]);
    for (int i = 0; i < nnotes; i++) fprintf(f, "note: %d %d %d %d\n", notes[i].ch + 1, notes[i].step, notes[i].len, notes[i].pitch);
    return fclose(f) == 0;
}

static bool load_slot(int s)
{
    if (!sd_mount()) return false;
    char p[48];
    slot_path(p, sizeof(p), s);
    FILE *f = fopen(p, "r");
    if (!f) return false;
    char line[80];
    nnotes = 0;
    while (fgets(line, sizeof(line), f))
    {
        int a, b, c, d;
        if (sscanf(line, "bpm: %d", &a) == 1) bpm = a < 50 ? 50 : a > 200 ? 200 : a;
        else if (sscanf(line, "beat: %d", &a) == 1) beat = a >= 0 && a < BEAT_N ? a : 0;
        else if (sscanf(line, "ch%d: %d", &a, &b) == 2 && a >= 1 && a <= CHANS && b >= INS_BASS && b < INS_COUNT) ch_ins[a - 1] = b;
        else if (sscanf(line, "note: %d %d %d %d", &a, &b, &c, &d) == 4 && nnotes < MAXN && a >= 1 && a <= CHANS &&
                 b >= 0 && b < LEN && c >= 1 && b + c <= LEN && d >= 0 && d < RANGE)
            notes[nnotes++] = (note_t){b, c, d, a - 1};
    }
    fclose(f);
    return true;
}

static int pick_slot(bool saving)
{
    static const char *a[] = {"1", "2", "3"};
    static const char *b[] = {"4", "5", "6"};
    static const char *more[] = {"Slot 1-3", "Slot 4-6", "Cancel"};
    int g = ui_ask(saving ? "Save in which slot?" : "Load which slot?", "/sd/melody/melodyN.txt", more, 3);
    if (g < 0 || g == 2) return 0;
    int k = ui_ask("Pick a number", NULL, g ? b : a, 3);
    return k < 0 ? 0 : g * 3 + k + 1;
}

static bool export_wav(char *name, size_t n)
{
    if (!sd_mount()) return false;
    mkdir(SONGS_DIR, 0775);
    char path[64];
    struct stat st;
    int k;
    for (k = 1; k < 100; k++)
    {
        snprintf(path, sizeof(path), SONGS_DIR "/mysong%02d.wav", k);
        if (stat(path, &st) != 0) break;
    }
    snprintf(name, n, "mysong%02d.wav", k);
    FILE *f = fopen(path, "wb");
    mengine_t *e = heap_caps_calloc(1, sizeof(mengine_t), MALLOC_CAP_SPIRAM);
    int16_t *buf = heap_caps_malloc(1024 * 4, MALLOC_CAP_SPIRAM);
    bool ok = false;
    if (f && e && buf)
    {
        e->pv_pitch = -1;
        wav_begin(f);
        engine_start(e);
        e->stop_after = e->loop_len * 2;   // plays twice
        uint32_t frames = 0;
        int tail = SYN_FS * 2;
        while (tail > 0)
        {
            engine_render(e, buf, 1024);
            if (!e->playing) tail -= 1024;
            fwrite(buf, 4, 1024, f);
            frames += 1024;
            if ((frames & 0x7FFF) == 0)
            {
                char l[40];
                snprintf(l, sizeof(l), "%lu s of music...", (unsigned long)(frames / SYN_FS));
                ui_message("Making the WAV file", l, C_WHITE);
            }
        }
        wav_end(f, frames);
        ok = true;
    }
    if (f) ok = fclose(f) == 0 && ok;
    if (e) { for (int i = 0; i < VOICES; i++) free(e->v[i].ks); }
    free(e); free(buf);
    return ok;
}

// ------------------------------------------------------------------ screens

static const char *note_name(int pitch)
{
    static const char *n[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    static char s[6];
    snprintf(s, sizeof(s), "%s%d", n[pitch % 12], 3 + pitch / 12);
    return s;
}

static bool is_black(int pitch) { int k = pitch % 12; return k == 1 || k == 3 || k == 6 || k == 8 || k == 10; }

static int pick_instrument(int ch)
{
    static EXT_RAM_BSS_ATTR ui_t u;
    ui_clear(&u);
    for (int i = 0; i < INS_N; i++) ui_add(&u, 8 + (i % 4) * 77, 34 + (i / 4) * 40, 72, 34, i);
    for (int i = 0; i < INS_N; i++) if (ins_list[i] == ch_ins[ch]) ui_focus(&u, i);
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        gfx_clear(C_BG);
        char t[40];
        snprintf(t, sizeof(t), "INSTRUMENT FOR CHANNEL %d", ch + 1);
        gfx_text(8, 6, t, F_BOLD_S, HEX(ch_cols[ch]), 0);
        for (int i = 0; i < INS_N; i++)
        {
            ui_btn_t *b = &u.b[i];
            bool on = ins_list[i] == ch_ins[ch];
            gfx_round_rect(b->x, b->y, b->w, b->h, 7, on ? HEX(ch_cols[ch]) : C_CARD2);
            gfx_text_center(b->x + b->w / 2, b->y + 10, syn_name(ins_list[i]), F_SMALL, on ? C_SEL_TEXT : C_WHITE);
        }
        ui_focus_frame(&u, C_YELLOW);
        gfx_text_center(SCREEN_W / 2, 210, "Click / tap: try it and choose    B: done", F_SMALL, C_DIM);
        lcd_flush();
        int act = -1;
        input_event_t ev = input_poll();
        if (ev == EV_EXIT) { sfx_set_render(NULL); exit_to_bootmenu(); }
        if (ev >= EV_UP && ev <= EV_RIGHT) ui_nav(&u, ev);
        else if (ev == EV_SELECT) act = ui_focus_id(&u);
        else if (ev == EV_STOP) return 0;
        if (touch_tap(&tx, &ty)) act = ui_hit(&u, tx, ty);
        if (act >= 0)
        {
            ui_focus(&u, act);
            ch_ins[ch] = ins_list[act];
            changed = true;
            live.pv_ch = ch;
            live.pv_pitch = 12;   // try it: C4
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

enum { M_INS, M_BEAT, M_SLOWER, M_FASTER, M_CLEARCH, M_CLEARALL, M_SAVE, M_LOAD, M_WAV, M_BACK, M_EXIT };

// returns true = leave Melody Maker
static bool menu(void)
{
    static EXT_RAM_BSS_ATTR ui_t u;
    ui_clear(&u);
    static const char *labels[] = {"Instrument", "Drum beat", "Slower", "Faster", "Clear channel", "Clear all",
                                   "Save", "Load", "Make WAV", "Back", "Exit"};
    for (int i = 0; i < 10; i++) ui_add(&u, 10 + (i % 2) * 152, 30 + (i / 2) * 36, 146, 30, i);
    ui_add(&u, 10, 210, 300, 24, M_EXIT);
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        gfx_clear(C_BG);
        char t[64];
        snprintf(t, sizeof(t), "MENU    channel %d: %s   %d bpm", cur_ch + 1, syn_name(ch_ins[cur_ch]), bpm);
        gfx_text(8, 7, t, F_BOLD_S, C_ACCENT, 0);
        for (int i = 0; i < u.n; i++)
        {
            ui_btn_t *b = &u.b[i];
            char l[40];
            if (b->id == M_BEAT) snprintf(l, sizeof(l), "Beat: %s", beats[beat].name);
            else if (b->id == M_INS) snprintf(l, sizeof(l), "%s", syn_name(ch_ins[cur_ch]));
            else snprintf(l, sizeof(l), "%s", labels[b->id]);
            uint16_t bg = b->id == M_EXIT ? HEX(0x8A3434) : b->id == M_BACK ? C_GREEN : b->id == M_INS ? HEX(ch_cols[cur_ch]) : C_CARD2;
            gfx_round_rect(b->x, b->y, b->w, b->h, 7, bg);
            gfx_text_center(b->x + b->w / 2, b->y + (b->h - 12) / 2, l, F_SMALL, (b->id == M_BACK || b->id == M_INS) ? C_SEL_TEXT : C_WHITE);
        }
        ui_focus_frame(&u, C_YELLOW);
        lcd_flush();
        int act = -1;
        input_event_t ev = input_poll();
        if (ev == EV_EXIT) { sfx_set_render(NULL); exit_to_bootmenu(); }
        if (ev >= EV_UP && ev <= EV_RIGHT) ui_nav(&u, ev);
        else if (ev == EV_SELECT) act = ui_focus_id(&u);
        else if (ev == EV_STOP) return false;
        if (touch_tap(&tx, &ty)) { act = ui_hit(&u, tx, ty); if (act >= 0) ui_focus(&u, act); }
        if (act < 0) { vTaskDelay(pdMS_TO_TICKS(15)); continue; }
        static const char *yn[] = {"Yes", "No"};
        switch (act)
        {
        case M_INS: pick_instrument(cur_ch); break;
        case M_BEAT: beat = (beat + 1) % BEAT_N; changed = true; break;
        case M_SLOWER: bpm = bpm > 55 ? bpm - 5 : 50; changed = true; break;
        case M_FASTER: bpm = bpm < 195 ? bpm + 5 : 200; changed = true; break;
        case M_CLEARCH:
            if (ui_ask("Clear this channel?", "Its notes will be gone.", yn, 2) == 0)
            {
                for (int i = nnotes - 1; i >= 0; i--)
                    if (notes[i].ch == cur_ch) notes[i] = notes[--nnotes];
                changed = true;
            }
            break;
        case M_CLEARALL:
            if (ui_ask("Clear everything?", "All notes of all channels.", yn, 2) == 0) { live.playing = false; nnotes = 0; changed = true; }
            break;
        case M_SAVE:
        {
            int s = pick_slot(true);
            if (s && save_slot(s)) { changed = false; ui_message("Saved!", "in /sd/melody", C_GREEN); vTaskDelay(pdMS_TO_TICKS(1200)); }
            else if (s) { ui_message("Saving failed", "Is there an SD card?", C_RED); vTaskDelay(pdMS_TO_TICKS(1500)); }
            break;
        }
        case M_LOAD:
        {
            int s = pick_slot(false);
            if (s)
            {
                live.playing = false;
                if (load_slot(s)) { changed = false; return false; }
                ui_message("Nothing there", "That slot is empty.", C_ORANGE);
                vTaskDelay(pdMS_TO_TICKS(1400));
            }
            break;
        }
        case M_WAV:
        {
            bool was = live.playing;
            live.playing = false;
            char name[24];
            ui_message("Making the WAV file", "one moment...", C_WHITE);
            if (export_wav(name, sizeof(name))) { ui_message(name, "Saved in /songs: play it in the Media Player!", C_GREEN); vTaskDelay(pdMS_TO_TICKS(2500)); }
            else { ui_message("That didn't work", "Is there an SD card?", C_RED); vTaskDelay(pdMS_TO_TICKS(2000)); }
            if (was) engine_start(&live);
            break;
        }
        case M_BACK: return false;
        case M_EXIT:
            if (changed)
            {
                static const char *ans[] = {"Save", "Don't save", "Cancel"};
                int a = ui_ask("Save your song?", "Otherwise it's gone.", ans, 3);
                if (a == 2 || a < 0) break;
                if (a == 0) { int s = pick_slot(true); if (!s || !save_slot(s)) break; }
            }
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

enum { B_PLAY = 1000, B_CH, B_LEN = B_CH + CHANS, B_LEFT, B_RIGHT, B_UP, B_DOWN, B_MENU };

static int vx, vy = 12 + VROWS - 1;   // view: first step, top pitch
static int cx, cy = 12;               // cursor: step, pitch

static void draw(ui_t *u, bool cursor_on)
{
    gfx_clear(C_BG);
    gfx_rect(0, 0, SCREEN_W, 22, C_HEADER);
    gfx_text(6, 4, "MELODY MAKER", F_BOLD_S, C_ACCENT, 0);
    char s[64];
    snprintf(s, sizeof(s), "bar %d   %s   %d bpm", vx / 16 + 1, note_name(cy), bpm);
    gfx_text(124, 5, s, F_SMALL, C_MUTED, 0);
    // piano keys on the left
    for (int r = 0; r < VROWS; r++)
    {
        int pitch = vy - r, y = GY + r * CHT;
        if (pitch < 0) break;
        bool blk = is_black(pitch);
        gfx_rect(0, y, GX - 2, CHT - 1, blk ? HEX(0x1A1A1A) : HEX(0xE8E8E8));
        if (pitch % 12 == 0) gfx_text(2, y + 1, note_name(pitch), F_SMALL, C_SEL_TEXT, 0);
        // the grid row
        uint16_t bg = blk ? C_BG : C_CARD;
        gfx_rect(GX, y, VCOLS * CWID, CHT - 1, bg);
    }
    // bar / beat lines
    for (int c = 0; c <= VCOLS; c++)
    {
        int st = vx + c, x = GX + c * CWID - 1;
        if (x >= SCREEN_W) break;
        uint16_t col = st % 16 == 0 ? C_MUTED : st % 4 == 0 ? C_DIM : C_LINE;
        gfx_rect(x, GY, 1, VROWS * CHT, col);
    }
    // the playhead
    if (live.playing && live.shown >= vx && live.shown < vx + VCOLS)
        gfx_rect(GX + (live.shown - vx) * CWID, GY, CWID - 1, VROWS * CHT, HEX(0x2A3D55));
    // notes: other channels dim first, then the current channel
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < nnotes; i++)
        {
            note_t *n = &notes[i];
            if ((n->ch == cur_ch) != (pass == 1)) continue;
            int r = vy - n->pitch;
            if (r < 0 || r >= VROWS) continue;
            int x0 = GX + (n->step - vx) * CWID, x1 = x0 + n->len * CWID - 2;
            if (x1 < GX || x0 >= SCREEN_W) continue;
            if (x0 < GX) x0 = GX;
            uint16_t c = HEX(ch_cols[n->ch]);
            int y = GY + r * CHT;
            if (pass == 0) gfx_rect(x0, y + 4, x1 - x0, CHT - 9, HEX(0x3C4C60));
            else { gfx_round_rect(x0, y + 1, x1 - x0, CHT - 3, 3, c); gfx_rect(x0, y + 1, 2, CHT - 3, C_WHITE); }
        }
    if (cursor_on)
    {
        int x = GX + (cx - vx) * CWID, y = GY + (vy - cy) * CHT;
        gfx_frame(x - 1, y - 1, cur_len * CWID + 1, CHT + 1, 1, C_YELLOW);
    }
    // buttons
    int y1 = GY + VROWS * CHT + 4;
    gfx_round_rect(4, y1, 44, 22, 6, live.playing ? C_RED : C_GREEN);
    gfx_text_center(26, y1 + 5, live.playing ? "Stop" : "Play", F_SMALL, C_SEL_TEXT);
    for (int c = 0; c < CHANS; c++)
    {
        bool on = c == cur_ch;
        gfx_round_rect(52 + c * 28, y1, 26, 22, 6, on ? HEX(ch_cols[c]) : C_CARD2);
        char l[2] = {'1' + c, 0};
        gfx_text_center(65 + c * 28, y1 + 5, l, F_BOLD_S, on ? C_SEL_TEXT : HEX(ch_cols[c]));
    }
    snprintf(s, sizeof(s), "Len %d", cur_len);
    gfx_round_rect(166, y1, 44, 22, 6, C_CARD2);
    gfx_text_center(188, y1 + 5, s, F_SMALL, C_WHITE);
    static const char *ar[4] = {"<", ">", "^", "v"};
    for (int i = 0; i < 4; i++)
    {
        gfx_round_rect(214 + i * 24, y1, 22, 22, 6, C_CARD2);
        gfx_text_center(225 + i * 24, y1 + 4, ar[i], F_BOLD_S, C_WHITE);
    }
    int y2 = y1 + 26;
    gfx_round_rect(4, y2, 50, 18, 6, C_ACCENT);
    gfx_text_center(29, y2 + 3, "Menu", F_SMALL, C_SEL_TEXT);
    snprintf(s, sizeof(s), "Ch %d: %s    Beat: %s", cur_ch + 1, syn_name(ch_ins[cur_ch]), beats[beat].name);
    gfx_text(60, y2 + 3, s, F_SMALL, HEX(ch_cols[cur_ch]), 256);
    (void)u;
    lcd_flush();
}

static void build(ui_t *u)
{
    ui_clear(u);
    int y1 = GY + VROWS * CHT + 4;
    ui_add(u, 4, y1, 44, 22, B_PLAY);
    for (int c = 0; c < CHANS; c++) ui_add(u, 52 + c * 28, y1, 26, 22, B_CH + c);
    ui_add(u, 166, y1, 44, 22, B_LEN);
    for (int i = 0; i < 4; i++) ui_add(u, 214 + i * 24, y1, 22, 22, B_LEFT + i);
    ui_add(u, 4, y1 + 26, 50, 18, B_MENU);
}

static void follow_cursor(void)
{
    if (cx < vx) vx = cx;
    if (cx >= vx + VCOLS - 1) vx = cx - VCOLS + 2;
    if (vx > LEN - VCOLS + 1) vx = LEN - VCOLS + 1;
    if (vx < 0) vx = 0;
    if (cy > vy) vy = cy;
    if (cy < vy - VROWS + 1) vy = cy + VROWS - 1;
}

void app_melody(void)
{
    static bool first = true;
    if (first) { demo(); first = false; }
    live.pv_pitch = -1;
    live.playing = false;
    sfx_set_render(live_render);
    static EXT_RAM_BSS_ATTR ui_t u;
    build(&u);
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    bool cursor_on = true;
    while (1)
    {
        draw(&u, cursor_on);
        input_event_t ev = input_poll();
        int act = -1;
        if (ev == EV_EXIT) { sfx_set_render(NULL); exit_to_bootmenu(); }
        if (ev == EV_LEFT && cx > 0) cx--;
        else if (ev == EV_RIGHT && cx < LEN - 1) cx++;
        else if (ev == EV_UP && cy < RANGE - 1) cy++;
        else if (ev == EV_DOWN && cy > 0) cy--;
        else if (ev == EV_SELECT) toggle_note(cx, cy);
        else if (ev == EV_OPTION) act = B_LEN;
        else if (ev == EV_SELECT_LONG) act = B_PLAY;
        else if (ev == EV_STOP) act = B_MENU;
        if (ev >= EV_UP && ev <= EV_SELECT) { cursor_on = true; follow_cursor(); }
        if (touch_tap(&tx, &ty))
        {
            cursor_on = false;
            if (tx >= GX && ty >= GY && ty < GY + VROWS * CHT)
            {
                int st = vx + (tx - GX) / CWID, pitch = vy - (ty - GY) / CHT;
                if (st < LEN && pitch >= 0 && pitch < RANGE)
                {
                    // tapping a note: remove it, tapping its start works too
                    int i = note_at(cur_ch, st, pitch);
                    if (i >= 0) toggle_note(notes[i].step, pitch);
                    else toggle_note(st, pitch);
                    cx = st; cy = pitch;
                }
            }
            else if (tx < GX && ty >= GY && ty < GY + VROWS * CHT)   // tap a piano key: hear it
            {
                int pitch = vy - (ty - GY) / CHT;
                if (pitch >= 0) { live.pv_ch = cur_ch; live.pv_pitch = pitch; }
            }
            else act = ui_hit(&u, tx, ty);
        }
        if (act == B_PLAY) { if (live.playing) live.playing = false; else engine_start(&live); }
        else if (act >= B_CH && act < B_CH + CHANS) cur_ch = act - B_CH;
        else if (act == B_LEN) cur_len = cur_len >= 16 ? 1 : cur_len * 2;
        else if (act == B_LEFT) vx = vx >= 8 ? vx - 8 : 0;
        else if (act == B_RIGHT) vx = vx + 8 <= LEN - VCOLS + 1 ? vx + 8 : LEN - VCOLS + 1;
        else if (act == B_UP) vy = vy + 6 < RANGE ? vy + 6 : RANGE - 1;
        else if (act == B_DOWN) vy = vy - 6 >= VROWS - 1 ? vy - 6 : VROWS - 1;
        else if (act == B_MENU)
        {
            if (menu()) { live.playing = false; vTaskDelay(pdMS_TO_TICKS(60)); sfx_set_render(NULL); return; }
            while (touch_tap(&tx, &ty)) {}
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}
