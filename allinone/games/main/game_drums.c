// Drum Machine: make your own beats and songs.
// 9 tracks x 16 steps, 4 patterns (A-D), a song list that plays patterns in order,
// save / load on the SD card (/sd/drums/song1.txt ...) and WAV export to /sd/songs for the Media Player.
//
// Joystick: move = choose a square, click/A = on/off, SELECT = other note (Bass / Lead), START = play/stop.
// Touch: tap the squares and buttons. Tap a Bass / Lead square again for the next note.
#include "games.h"
#include "touch.h"
#include "ui.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "synth.h"

#define STEPS 16
#define TRACKS 9
#define PATS 4
#define SLOTS 16
#define NOTES 10
#define FS SFX_RATE
#define DRUM_DIR SD_MOUNT "/drums"

static const char note_chars[] = ".CDEGAcdega";   // pentatonic: always sounds nice
static const int note_semis[NOTES] = {0, 2, 4, 7, 9, 12, 14, 16, 19, 21};

// the song
static uint8_t pat[PATS][TRACKS][STEPS];   // drums: 0/1, Bass/Lead: 0 = off, 1..10 = note
static int8_t song[SLOTS];                 // pattern per slot, -1 = empty
static volatile int bpm = 110;
static volatile bool muted[TRACKS];
static volatile bool song_mode;
static volatile int edit_pat;              // the pattern on screen
static bool changed;
static int last_note[TRACKS];

// ------------------------------------------------------------------ sound engine

// A kit = which sounds the 9 rows play.
typedef struct {
    const char *title, *prefix;
    const char *names[TRACKS], *keys[TRACKS];
    uint8_t ins[TRACKS];
    uint8_t base[TRACKS];      // 0 = a drum, else the lowest note (MIDI number, 48 = C3)
    const char *role;          // for the dice: k kick, s snare, c clap, h hat, o open, t tom, b bell, B bass, L lead, P pad
    const char *demo[2][TRACKS];
} kit_t;

static const uint32_t track_cols[TRACKS] = {0xFF6868, 0xFFB454, 0xFFE066, 0x55DB9A, 0x39D6C2, 0x5AA9FF, 0xB98CFF, 0xFF7EB6, 0xF5F5F5};

static const kit_t kits[4] = {
    {"BEAT LAB", "song",
     {"Kick", "Snare", "Clap", "HiHat", "Open", "Tom", "Bell", "Bass", "Lead"},
     {"kick", "snare", "clap", "hihat", "open", "tom", "bell", "bass", "lead"},
     {INS_KICK, INS_SNARE, INS_CLAP, INS_HAT, INS_OPEN, INS_TOM, INS_COWBELL, INS_BASS, INS_LEAD},
     {0, 0, 0, 0, 0, 0, 0, 36, 60}, "kschotbBL",
     {{"x.....x...x.....", "....x.......x...", "", "x.x.x.x.x.x.x.x.", "", "", "", "C.....C...G.....", ""},
      {"x.....x...x...x.", "....x.......x..x", "............x...", "x.x.x.x.x.x.x...", "..............x.",
       ".............x.x", "......x.........", "C.....C...A...G.", "c...e...g...e..."}}},
    {"BAND MACHINE", "band",
     {"Kick", "Snare", "HiHat", "Crash", "Bass", "Guitar", "Piano", "Organ", "Strings"},
     {"kick", "snare", "hihat", "crash", "bass", "guitar", "piano", "organ", "strings"},
     {INS_RKICK, INS_RSNARE, INS_RHAT, INS_CRASH, INS_PLUCKBASS, INS_GUITAR, INS_PIANO, INS_ORGAN, INS_STRINGS},
     {0, 0, 0, 0, 36, 48, 60, 48, 60}, "kshoBLLPP",
     {{"x.......x.x.....", "....x.......x...", "x.x.x.x.x.x.x.x.", "x...............", "C.......G...A...",
       "C...E...G...E...", "", "", "C..............."},
      {"x.......x.x...x.", "....x.......x.xx", "x.x.x.x.x.x.x.x.", "", "A.......G...E...",
       "A...c...E...G...", "e.d.c...e.d.c...", "", "A.......G......."}}},
    {"VOICE BOX", "voice",
     {"Boom", "Kah", "Tss", "Ch", "Hey!", "Ooh", "Aah", "Eeh", "Robot"},
     {"boom", "kah", "tss", "ch", "hey", "ooh", "aah", "eeh", "robot"},
     {INS_V_BOOM, INS_V_KAH, INS_V_TSS, INS_V_CH, INS_V_HEY, INS_OOH, INS_AAH, INS_EEH, INS_ROBOT},
     {0, 0, 0, 0, 0, 48, 60, 60, 48}, "ksohcBPPL",
     {{"x.....x...x.....", "....x.......x...", "......x.......x.", "x.x.x...x.x.x...", "", "C.......C...G...", "", "", ""},
      {"x.....x...x...x.", "....x.......x...", "..............x.", "x.x.x.x.x.x.x.x.", "............x...",
       "A.......G...E...", "c.......d...e...", "", "g...e...g.a.g..."}}},
    {"CHIP TUNE", "chip",
     {"Kick", "Snare", "Hat", "Blip", "Bass", "Lead", "Square", "Arp", "Laser"},
     {"kick", "snare", "hat", "blip", "bass", "lead", "square", "arp", "laser"},
     {INS_C_KICK, INS_C_SNARE, INS_C_HAT, INS_C_BLIP, INS_C_TRI, INS_C_PULSE, INS_C_SQUARE, INS_C_ARP, INS_C_LASER},
     {0, 0, 0, 0, 36, 60, 60, 48, 60}, "kshbBLLPP",
     {{"x...x...x...x...", "....x.......x...", "..x...x...x...x.", "", "C.C.C.C.G.G.A.A.", "c.....d.e...g...", "", "C...............", ""},
      {"x...x...x...x.x.", "....x.......x..x", "x.x.x.x.x.x.x.x.", "...............x", "A.A.A.A.G.G.E.E.",
       "e...d...c...d...", "", "A.......G.......", "............c..."}}},
};
static const kit_t *kit = &kits[0];
#define MEL(t) (kit->base[t] != 0)

// ------------------------------------------------------------------ sound engine

typedef struct {
    svoice_t v[TRACKS];
    bool playing;
    int step, pat_now, slot, left;   // next step to play, pattern, song slot, samples until it
    int shown_step, shown_pat, shown_slot;
    uint32_t noise;
    volatile uint32_t preview;       // bit per track: play it now (from the screen)
    volatile uint8_t preview_note[TRACKS];
    long steps_done, stop_after;   // stop_after > 0: stop after that many steps (WAV export)
} engine_t;

static EXT_RAM_BSS_ATTR engine_t live;

static int step_samples(void) { return FS * 60 / bpm / 4; }   // 4 steps per beat

static void trigger(engine_t *e, int t, int note, int gate_steps)
{
    int ins = kit->ins[t];
    if (note < 1) note = 1;
    float f = MEL(t) ? syn_note_freq(kit->base[t] + note_semis[note - 1]) : 0;
    if (ins == INS_HAT)   // a closed hat stops the open one
        for (int k = 0; k < TRACKS; k++)
            if (kit->ins[k] == INS_OPEN) e->v[k].env *= 0.05f;
    sv_start(&e->v[t], ins, f, MEL(t) ? gate_steps * step_samples() : -1);
}

static int first_slot(void)
{
    for (int i = 0; i < SLOTS; i++)
        if (song[i] >= 0) return i;
    return -1;
}

static int next_slot(int s)
{
    for (int k = 1; k <= SLOTS; k++)
    {
        int i = (s + k) % SLOTS;
        if (song[i] >= 0) return i;
    }
    return -1;
}

static void do_step(engine_t *e)
{
    if (e->step == 0)   // start of a pattern: which one?
    {
        if (song_mode && e->slot >= 0 && song[e->slot] >= 0) e->pat_now = song[e->slot];
        else e->pat_now = edit_pat;
    }
    for (int t = 0; t < TRACKS; t++)
    {
        int v = pat[e->pat_now][t][e->step];
        if (v && !muted[t])
        {
            int len = 1;   // a note lasts until the next one on its row (at most 8 steps)
            if (MEL(t)) while (len < 8 && e->step + len < STEPS && !pat[e->pat_now][t][e->step + len]) len++;
            trigger(e, t, v, len);
        }
    }
    e->shown_step = e->step;
    e->shown_pat = e->pat_now;
    e->shown_slot = e->slot;
    e->steps_done++;
    if (++e->step >= STEPS)
    {
        e->step = 0;
        if (song_mode) e->slot = next_slot(e->slot);
    }
}

static void engine_start(engine_t *e)
{
    e->step = 0;
    e->left = 0;
    e->slot = song_mode ? first_slot() : -1;
    e->steps_done = 0;
    e->playing = true;
}

static void engine_render(engine_t *e, int16_t *buf, int frames)
{
    uint32_t pv = e->preview;
    if (pv)
    {
        e->preview = 0;
        for (int t = 0; t < TRACKS; t++)
            if (pv & (1u << t)) trigger(e, t, e->preview_note[t], 2);
    }
    int step_len = step_samples();
    for (int i = 0; i < frames; i++)
    {
        if (e->playing)
        {
            if (e->left <= 0)
            {
                if (e->stop_after && e->steps_done >= e->stop_after) e->playing = false;
                else { do_step(e); e->left += step_len; }
            }
            e->left--;
        }
        float mix = 0;
        for (int t = 0; t < TRACKS; t++)
            if (e->v[t].on) mix += sv_sample(&e->v[t]);
        buf[i * 2] = buf[i * 2 + 1] = syn_out(mix);   // (a soft limiter: no crackling when it's loud)
    }
}

static void live_render(int16_t *buf, int frames) { engine_render(&live, buf, frames); }

static void preview(int t, int note)
{
    live.preview_note[t] = note;
    live.preview |= 1u << t;
}

// ------------------------------------------------------------------ beats

static void demo_song(void)
{
    memset(pat, 0, sizeof(pat));
    for (int t = 0; t < TRACKS; t++)
    {
        last_note[t] = 1;
        for (int p = 0; p < 2; p++)
        {
            const char *src = kit->demo[p][t];
            for (int s = 0; src && s < STEPS && src[s]; s++)
            {
                char ch = src[s];
                if (MEL(t)) { const char *q = ch != '.' ? strchr(note_chars + 1, ch) : NULL; pat[p][t][s] = q ? (uint8_t)(q - note_chars) : 0; }
                else pat[p][t][s] = ch == 'x';
            }
        }
    }
    for (int i = 0; i < SLOTS; i++) song[i] = -1;
    song[0] = 0; song[1] = 0; song[2] = 1; song[3] = 1;
    bpm = 110;
    edit_pat = 0;
    song_mode = false;
    for (int t = 0; t < TRACKS; t++) muted[t] = false;
}

static void dice(int p)
{
    memset(pat[p], 0, sizeof(pat[p]));
    int root = 1 + rnd(5);
    for (int t = 0; t < TRACKS; t++)
        for (int s = 0; s < STEPS; s++)
        {
            int v = 0;
            switch (kit->role[t])
            {
            case 'k': v = s % 8 == 0 || (s % 2 == 0 && rnd(5) == 0) || (s % 2 == 1 && rnd(14) == 0); break;
            case 's': v = s % 8 == 4 || rnd(18) == 0; break;
            case 'c': v = s == 12 && rnd(2); break;
            case 'h': v = s % 2 == 0 ? rnd(6) != 0 : rnd(4) == 0; break;
            case 'o': v = kit->ins[t] == INS_CRASH ? s == 0 && rnd(2) : s % 4 == 2 && rnd(5) == 0; break;
            case 't': v = s >= 12 && rnd(5) == 0; break;
            case 'b': v = rnd(16) == 0; break;
            case 'B': if (s % 4 == 0 || rnd(5) == 0) v = (s % 8 == 0) ? root : 1 + rnd(5); break;
            case 'L': if (rnd(3) == 0) v = 1 + rnd(NOTES); break;
            case 'P': if (s % 8 == 0 && rnd(3)) v = 1 + rnd(5); break;
            }
            pat[p][t][s] = v;
        }
}

// Ready-made styles: a good beat in one click (the drums change, the bass / melody stay).
static const struct { const char *name; int bpm; const char *k, *s, *c, *h, *o, *t, *b; } STYLES[] = {
    {"Rock", 120, "x.......x.x.....", "....x.......x...", "", "x.x.x.x.x.x.x.x.", "", "..............xx", ""},
    {"Hip hop", 90, "x......x..x.....", "....x.......x...", "....x.......x...", "x.x.x.x.x.x.xxx.", "......x.........", "", ""},
    {"Dance", 126, "x...x...x...x...", "....x.......x...", "....x.......x...", "x.x.x.x.x.x.x.x.", "..x...x...x...x.", "", ""},
    {"Funk", 104, "x..x..x...x..x..", "....x..x.x..x..x", "", "xxxxxxxxxxxxxxxx", "...........x....", "", ""},
    {"Reggae", 76, "........x.......", "........x.......", "", "x.x.x.x.x.x.x.x.", "", "", "..x...x...x...x."},
    {"March", 112, "x.......x.......", "x.xxx.x.x.xxx.x.", "", "", "", "", ""},
    {"Slow", 70, "x.........x.....", "........x.......", "", "x...x...x...x...", "", "", ""},
};
#define STYLE_N (int)(sizeof(STYLES) / sizeof(STYLES[0]))

static void apply_style(int p, int st)
{
    for (int t = 0; t < TRACKS; t++)
    {
        const char *src = NULL;
        switch (kit->role[t])
        {
        case 'k': src = STYLES[st].k; break;
        case 's': src = STYLES[st].s; break;
        case 'c': src = STYLES[st].c; break;
        case 'h': src = STYLES[st].h; break;
        case 'o': src = kit->ins[t] == INS_CRASH ? "x..............." : STYLES[st].o; break;
        case 't': src = STYLES[st].t; break;
        case 'b': src = STYLES[st].b; break;
        }
        if (!src) continue;   // bass / melody: keep what is there
        for (int i = 0; i < STEPS; i++) pat[p][t][i] = (int)strlen(src) > i && src[i] == 'x';
    }
    // no bass yet? a simple one on the kick
    for (int t = 0; t < TRACKS; t++)
        if (kit->role[t] == 'B')
        {
            bool any = false;
            for (int i = 0; i < STEPS; i++) any |= pat[p][t][i] != 0;
            if (!any) for (int i = 0; i < STEPS; i++) pat[p][t][i] = STYLES[st].k[i] == 'x' ? 1 : 0;
        }
    bpm = STYLES[st].bpm;
}

// ------------------------------------------------------------------ files

static void slot_path(char *out, size_t n, int slot) { snprintf(out, n, DRUM_DIR "/%s%d.txt", kit->prefix, slot); }

static bool save_song(int slot)
{
    if (!sd_mount()) return false;
    mkdir(DRUM_DIR, 0775);
    char path[48];
    slot_path(path, sizeof(path), slot);
    FILE *f = fopen(path, "w");
    if (!f) return false;
    fprintf(f, "# Drum Machine song. x = hit, . = nothing, Bass/Lead notes: C D E G A c d e g a\n");
    fprintf(f, "bpm: %d\nmode: %s\nsong: ", bpm, song_mode ? "song" : "loop");
    for (int i = 0; i < SLOTS; i++) fputc(song[i] >= 0 ? 'A' + song[i] : '-', f);
    fputc('\n', f);
    for (int p = 0; p < PATS; p++)
    {
        fprintf(f, "\n[%c]\n", 'A' + p);
        for (int t = 0; t < TRACKS; t++)
        {
            fprintf(f, "%-6s ", kit->keys[t]);
            for (int s = 0; s < STEPS; s++)
                fputc(MEL(t) ? note_chars[pat[p][t][s]] : pat[p][t][s] ? 'x' : '.', f);
            fputc('\n', f);
        }
    }
    return fclose(f) == 0;
}

static bool load_song(int slot)
{
    if (!sd_mount()) return false;
    char path[48];
    slot_path(path, sizeof(path), slot);
    FILE *f = fopen(path, "r");
    if (!f) return false;
    memset(pat, 0, sizeof(pat));
    for (int i = 0; i < SLOTS; i++) song[i] = -1;
    char line[96];
    int p = 0;
    while (fgets(line, sizeof(line), f))
    {
        if (line[0] == '#') continue;
        if (line[0] == '[' && line[1] >= 'A' && line[1] < 'A' + PATS) { p = line[1] - 'A'; continue; }
        if (!strncmp(line, "bpm:", 4)) { int b = atoi(line + 4); bpm = b < 60 ? 60 : b > 200 ? 200 : b; continue; }
        if (!strncmp(line, "mode:", 5)) { song_mode = strstr(line, "song") != NULL; continue; }
        if (!strncmp(line, "song:", 5))
        {
            char *s = line + 5;
            while (*s == ' ') s++;
            for (int i = 0; i < SLOTS && s[i] && s[i] != '\n' && s[i] != '\r'; i++)
                song[i] = (s[i] >= 'A' && s[i] < 'A' + PATS) ? s[i] - 'A' : -1;
            continue;
        }
        for (int t = 0; t < TRACKS; t++)
        {
            size_t kl = strlen(kit->keys[t]);
            if (strncmp(line, kit->keys[t], kl) || (line[kl] != ' ' && line[kl] != ':')) continue;
            char *s = line + kl;
            while (*s == ' ' || *s == ':') s++;
            for (int i = 0; i < STEPS && s[i] && s[i] != '\n' && s[i] != '\r'; i++)
            {
                if (MEL(t))
                {
                    const char *q = s[i] != '.' ? strchr(note_chars + 1, s[i]) : NULL;
                    pat[p][t][i] = q ? (uint8_t)(q - note_chars) : 0;
                }
                else pat[p][t][i] = s[i] == 'x' || s[i] == 'X';
            }
        }
    }
    fclose(f);
    return true;
}

static void put16(uint8_t *p, uint16_t v) { p[0] = v; p[1] = v >> 8; }
static void put32le(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

// Renders the song (or the pattern 4 times) into a WAV file the Media Player can play.
static bool export_wav(char *name_out, size_t name_n)
{
    if (!sd_mount()) return false;
    mkdir(SONGS_DIR, 0775);
    char path[64];
    struct stat st;
    int n;
    for (n = 1; n < 100; n++)
    {
        snprintf(path, sizeof(path), SONGS_DIR "/mybeat%02d.wav", n);
        if (stat(path, &st) != 0) break;
    }
    snprintf(name_out, name_n, "mybeat%02d.wav", n);
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    engine_t *e = heap_caps_calloc(1, sizeof(engine_t), MALLOC_CAP_SPIRAM);
    int16_t *buf = heap_caps_malloc(1024 * 4, MALLOC_CAP_SPIRAM);
    if (!e || !buf) { fclose(f); free(e); free(buf); return false; }
    e->noise = 0x12345678;
    long total_steps = STEPS * 4;
    if (song_mode && first_slot() >= 0)
    {
        int count = 0;
        for (int i = 0; i < SLOTS; i++) count += song[i] >= 0;
        total_steps = (long)count * STEPS;
    }
    engine_start(e);
    e->stop_after = total_steps;
    uint8_t hdr[44] = {0};
    fwrite(hdr, 1, 44, f);   // filled in at the end
    uint32_t frames = 0;
    int tail = FS * 3 / 2;   // let the last sounds ring out
    while (tail > 0)
    {
        int n_fr = 1024;
        engine_render(e, buf, n_fr);
        if (!e->playing) tail -= n_fr;
        fwrite(buf, 4, n_fr, f);
        frames += n_fr;
        if ((frames & 0x7FFF) == 0)
        {
            char line[40];
            snprintf(line, sizeof(line), "%lu s of music...", (unsigned long)(frames / FS));
            ui_message("Making the WAV file", line, C_WHITE);
        }
    }
    uint32_t data = frames * 4;
    memcpy(hdr, "RIFF", 4); put32le(hdr + 4, 36 + data); memcpy(hdr + 8, "WAVEfmt ", 8);
    put32le(hdr + 16, 16); put16(hdr + 20, 1); put16(hdr + 22, 2); put32le(hdr + 24, FS);
    put32le(hdr + 28, FS * 4); put16(hdr + 32, 4); put16(hdr + 34, 16);
    memcpy(hdr + 36, "data", 4); put32le(hdr + 40, data);
    fseek(f, 0, SEEK_SET);
    fwrite(hdr, 1, 44, f);
    bool ok = fclose(f) == 0;
    for (int t = 0; t < TRACKS; t++) free(e->v[t].ks);
    free(e); free(buf);
    return ok;
}

// ------------------------------------------------------------------ screens

#define GX 46
#define GY 25
#define CW 16
#define CH 16

enum { ID_CELL = 0, ID_NAME = 200, ID_PLAY = 300, ID_PAT, ID_MODE = ID_PAT + PATS, ID_SLOWER, ID_FASTER,
       ID_SONG, ID_COPY, ID_CLEAR, ID_DICE, ID_SAVE, ID_LOAD, ID_WAV, ID_EXIT };

static char status[48];
static int64_t status_until;
static void say(const char *s) { snprintf(status, sizeof(status), "%s", s); status_until = millis() + 2500; }

static void small_button(int x, int y, int w, int h, const char *label, uint16_t bg, uint16_t fg)
{
    gfx_round_rect(x, y, w, h, 6, bg);
    gfx_text_center(x + w / 2, y + (h - 12) / 2, label, F_SMALL, fg);
}

static void build_ui(ui_t *u)
{
    ui_clear(u);
    for (int t = 0; t < TRACKS; t++)
    {
        ui_add(u, 2, GY + t * CH, GX - 4, CH - 1, ID_NAME + t);
        for (int s = 0; s < STEPS; s++) ui_add(u, GX + s * CW, GY + t * CH, CW - 1, CH - 1, ID_CELL + t * STEPS + s);
    }
    int y1 = GY + TRACKS * CH + 5, y2 = y1 + 30;
    ui_add(u, 4, y1, 54, 26, ID_PLAY);
    for (int p = 0; p < PATS; p++) ui_add(u, 62 + p * 28, y1, 26, 26, ID_PAT + p);
    ui_add(u, 176, y1, 46, 26, ID_MODE);
    ui_add(u, 226, y1, 26, 26, ID_SLOWER);
    ui_add(u, 290, y1, 26, 26, ID_FASTER);
    for (int i = 0; i < 8; i++) ui_add(u, 2 + i * 40, y2, 37, 24, ID_SONG + i);
}

// what the thing under the cursor does (shown in the header)
static const char *describe(int id)
{
    static char t[48];
    if (id >= ID_CELL && id < ID_CELL + TRACKS * STEPS)
    {
        int tr = (id - ID_CELL) / STEPS;
        snprintf(t, sizeof(t), MEL(tr) ? "%s: click = on/off, D = note" : "%s: click = on / off", kit->names[tr]);
        return t;
    }
    if (id >= ID_NAME && id < ID_NAME + TRACKS) { snprintf(t, sizeof(t), "%s: click = mute (silent)", kit->names[id - ID_NAME]); return t; }
    if (id >= ID_PAT && id < ID_PAT + PATS) { snprintf(t, sizeof(t), "Pattern %c: 4 beats you can switch", 'A' + id - ID_PAT); return t; }
    switch (id)
    {
    case ID_PLAY: return "Play / stop (or #)";
    case ID_MODE: return "Loop = this pattern, Song = the list";
    case ID_SLOWER: return "Slower";
    case ID_FASTER: return "Faster";
    case ID_SONG: return "Song: which patterns play in order";
    case ID_COPY: return "Copy this pattern to the next one";
    case ID_CLEAR: return "Clear this pattern";
    case ID_DICE: return "Style: Rock, Hip hop, Dance... or random";
    case ID_SAVE: return "Save on the SD card";
    case ID_LOAD: return "Load a saved song";
    case ID_WAV: return "Make a song file for the Media Player";
    case ID_EXIT: return "Back to the Studio";
    }
    return "";
}

static void draw(ui_t *u)
{
    gfx_clear(C_BG);
    // header
    gfx_rect(0, 0, SCREEN_W, 22, C_HEADER);
    gfx_text(6, 4, kit->title, F_BOLD_S, C_ACCENT, 0);
    char s[48];
    if (millis() < status_until) gfx_text(118, 5, status, F_SMALL, C_YELLOW, 196);
    else
    {
        int pp = live.playing ? live.shown_pat : edit_pat;
        if (song_mode && live.playing && live.shown_slot >= 0)
            snprintf(s, sizeof(s), "Song: part %d of %d", live.shown_slot + 1, SLOTS);
        else snprintf(s, sizeof(s), "Pattern %c   %s", 'A' + edit_pat, live.playing ? "playing" : "");
        (void)pp;
        const char *d = describe(ui_focus_id(u));
        if (d[0] && !live.playing) gfx_text(118, 5, d, F_SMALL, C_ACCENT, 198);
        else gfx_text(118, 5, s, F_SMALL, C_MUTED, 196);
    }
    bool showing_other = live.playing && live.shown_pat != edit_pat;   // song plays a different pattern
    int fid = ui_focus_id(u);
    // grid
    for (int t = 0; t < TRACKS; t++)
    {
        int y = GY + t * CH;
        uint16_t col = HEX(track_cols[t]);
        gfx_text(4, y + 1, kit->names[t], F_SMALL, muted[t] ? C_DIM : col, GX - 6);
        if (muted[t]) gfx_rect(4, y + 8, GX - 10, 1, C_RED);
        for (int st = 0; st < STEPS; st++)
        {
            int x = GX + st * CW;
            int v = pat[edit_pat][t][st];
            bool beat = (st / 4) % 2 == 0;
            uint16_t bg = beat ? C_CARD2 : C_CARD;
            if (live.playing && !showing_other && st == live.shown_step) bg = C_DIM;
            if (v)
            {
                gfx_rect(x, y, CW - 1, CH - 1, muted[t] ? C_DIM : col);
                if (MEL(t))
                {
                    char nc[2] = {note_chars[v], 0};
                    gfx_text_center(x + CW / 2, y + 1, nc, F_BOLD_S, C_SEL_TEXT);
                }
            }
            else gfx_rect(x, y, CW - 1, CH - 1, bg);
        }
    }
    if (live.playing && !showing_other)   // playhead line under the grid
        gfx_rect(GX + live.shown_step * CW, GY + TRACKS * CH, CW - 1, 3, C_YELLOW);
    // buttons
    int y1 = GY + TRACKS * CH + 5, y2 = y1 + 30;
    gfx_round_rect(4, y1, 54, 26, 6, live.playing ? C_RED : C_GREEN);
    if (live.playing) gfx_rect(16, y1 + 8, 10, 10, C_SEL_TEXT);
    else gfx_triangle(16, y1 + 6, 16, y1 + 20, 28, y1 + 13, C_SEL_TEXT);
    gfx_text(32, y1 + 6, live.playing ? "Stop" : "Play", F_SMALL, C_SEL_TEXT, 0);
    for (int p = 0; p < PATS; p++)
    {
        char l[2] = {'A' + p, 0};
        bool on = p == edit_pat;
        bool sounding = live.playing && live.shown_pat == p;
        gfx_round_rect(62 + p * 28, y1, 26, 26, 6, on ? C_WHITE : C_CARD2);
        gfx_text_center(75 + p * 28, y1 + 6, l, F_BOLD_S, on ? C_SEL_TEXT : C_WHITE);
        if (sounding) gfx_rect(66 + p * 28, y1 + 22, 18, 2, C_YELLOW);
    }
    small_button(176, y1, 46, 26, song_mode ? "Song" : "Loop", song_mode ? C_PURPLE : C_CARD2, song_mode ? C_SEL_TEXT : C_WHITE);
    small_button(226, y1, 26, 26, "-", C_CARD2, C_WHITE);
    snprintf(s, sizeof(s), "%d", bpm);
    gfx_text_center(271, y1 + 1, s, F_BOLD_S, C_WHITE);
    gfx_text_center(271, y1 + 13, "bpm", F_SMALL, C_DIM);
    small_button(290, y1, 26, 26, "+", C_CARD2, C_WHITE);
    static const char *row2[8] = {"Song", "Copy", "Clear", "Style", "Save", "Load", "WAV", "Exit"};
    for (int i = 0; i < 8; i++)
        small_button(2 + i * 40, y2, 37, 24, i == 0 ? "Edit" : row2[i], i == 7 ? HEX(0x8A3434) : i == 3 ? C_ORANGE : C_CARD2,
                     i == 3 ? C_SEL_TEXT : C_WHITE);
    (void)fid;
    ui_focus_frame(u, C_YELLOW);
    // tell what the focused thing is
    lcd_flush();
}

// 6 save slots: returns 1..6, or 0 = cancelled
static int slot_screen(bool saving)
{
    static EXT_RAM_BSS_ATTR ui_t u;
    ui_clear(&u);
    for (int i = 0; i < 6; i++) ui_add(&u, 16 + (i % 2) * 148, 40 + (i / 2) * 52, 140, 44, i + 1);
    ui_add(&u, 110, 200, 100, 28, 0);
    bool used[7] = {0};
    if (sd_mount())
        for (int i = 1; i <= 6; i++)
        {
            char p[48];
            struct stat st;
            slot_path(p, sizeof(p), i);
            used[i] = stat(p, &st) == 0;
        }
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        gfx_clear(C_BG);
        gfx_rect(0, 0, SCREEN_W, 26, C_HEADER);
        gfx_text(10, 5, saving ? "SAVE YOUR SONG" : "LOAD A SONG", F_BOLD, C_ACCENT, 0);
        for (int i = 0; i < u.n; i++)
        {
            ui_btn_t *b = &u.b[i];
            if (b->id == 0) { small_button(b->x, b->y, b->w, b->h, "Back", C_CARD2, C_WHITE); continue; }
            gfx_round_rect(b->x, b->y, b->w, b->h, 8, used[b->id] ? C_CARD2 : C_CARD);
            char l[16];
            snprintf(l, sizeof(l), "Song %d", b->id);
            gfx_text(b->x + 12, b->y + 5, l, F_BOLD, C_WHITE, 0);
            gfx_text(b->x + 12, b->y + 24, used[b->id] ? "saved" : "empty", F_SMALL, used[b->id] ? C_GREEN : C_DIM, 0);
        }
        ui_focus_frame(&u, C_YELLOW);
        lcd_flush();
        int act = -1;
        input_event_t ev = input_poll();
        if (ev == EV_EXIT) exit_to_bootmenu();
        if (ev >= EV_UP && ev <= EV_RIGHT) { if (ui_nav(&u, ev)) SFX_MOVE(); }
        else if (ev == EV_SELECT) act = ui_focus_id(&u);
        else if (ev == EV_STOP) return 0;
        if (touch_tap(&tx, &ty)) act = ui_hit(&u, tx, ty);
        if (act == 0) return 0;
        if (act > 0)
        {
            SFX_SELECT();
            if (!saving && !used[act]) { sfx_tone(300, 60); continue; }
            if (saving && used[act])
            {
                static const char *ans[] = {"Replace", "Cancel"};
                if (ui_ask("Replace this song?", "The old one will be gone.", ans, 2) != 0) continue;
            }
            return act;
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

// the song list: which pattern plays when
static void song_screen(void)
{
    static EXT_RAM_BSS_ATTR ui_t u;
    ui_clear(&u);
    for (int i = 0; i < SLOTS; i++) ui_add(&u, 12 + (i % 8) * 38, 56 + (i / 8) * 48, 34, 40, i);
    ui_add(&u, 12, 170, 90, 28, 100);    // play the song
    ui_add(&u, 115, 170, 90, 28, 101);   // empty it
    ui_add(&u, 218, 170, 90, 28, 102);   // done
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        gfx_clear(C_BG);
        gfx_rect(0, 0, SCREEN_W, 26, C_HEADER);
        gfx_text(10, 5, "SONG", F_BOLD, C_ACCENT, 0);
        gfx_text(70, 7, "the patterns play from left to right", F_SMALL, C_MUTED, 0);
        gfx_text_center(SCREEN_W / 2, 34, "Click / tap a box to change it:  -  A  B  C  D", F_SMALL, C_DIM);
        for (int i = 0; i < SLOTS; i++)
        {
            ui_btn_t *b = &u.b[i];
            bool now = live.playing && song_mode && live.shown_slot == i;
            gfx_round_rect(b->x, b->y, b->w, b->h, 6, song[i] >= 0 ? C_CARD2 : C_CARD);
            char l[2] = {song[i] >= 0 ? 'A' + song[i] : '-', 0};
            gfx_text_center(b->x + b->w / 2, b->y + 12, l, F_BOLD, song[i] >= 0 ? C_WHITE : C_DIM);
            if (now) gfx_rect(b->x + 4, b->y + b->h - 5, b->w - 8, 3, C_YELLOW);
            char nb[4];
            snprintf(nb, sizeof(nb), "%d", i + 1);
            gfx_text(b->x + 3, b->y + 1, nb, F_SMALL, C_DIM, 0);
        }
        small_button(12, 170, 90, 28, live.playing ? "Stop" : "Play song", live.playing ? C_RED : C_GREEN, C_SEL_TEXT);
        small_button(115, 170, 90, 28, "Empty it", C_CARD2, C_WHITE);
        small_button(218, 170, 90, 28, "Done", C_ACCENT, C_SEL_TEXT);
        gfx_text_center(SCREEN_W / 2, 214, "Tip: make patterns A, B, C, D first,", F_SMALL, C_DIM);
        gfx_text_center(SCREEN_W / 2, 227, "then put them in order here.", F_SMALL, C_DIM);
        ui_focus_frame(&u, C_YELLOW);
        lcd_flush();
        int act = -1;
        input_event_t ev = input_poll();
        if (ev == EV_EXIT) { sfx_set_render(NULL); exit_to_bootmenu(); }
        if (ev >= EV_UP && ev <= EV_RIGHT) { if (ui_nav(&u, ev)) SFX_MOVE(); }
        else if (ev == EV_SELECT) act = ui_focus_id(&u);
        else if (ev == EV_SELECT_LONG) act = 100;
        else if (ev == EV_STOP) return;
        if (touch_tap(&tx, &ty)) act = ui_hit(&u, tx, ty);
        if (act >= 0 && act < SLOTS)
        {
            song[act] = song[act] >= PATS - 1 ? -1 : song[act] + 1;
            changed = true;
            SFX_MOVE();
        }
        else if (act == 100)
        {
            if (live.playing) live.playing = false;
            else if (first_slot() < 0) { SFX_HIT(); }
            else { song_mode = true; engine_start(&live); }
        }
        else if (act == 101) { for (int i = 0; i < SLOTS; i++) song[i] = -1; changed = true; SFX_HIT(); }
        else if (act == 102) { SFX_SELECT(); return; }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

static void touch_first_time(void)
{
    if (touch_calibrated() || touch_is_off()) return;
    static const char *ans[] = {"Set it up", "No touch"};
    gfx_clear(C_BG);
    int a = ui_ask("Use the touch screen?", "Tap 3 crosses once to set it up.", ans, 2);
    if (a == 0) { if (!touch_setup()) touch_set_off(true); }
    else touch_set_off(true);
}

void app_drums(int which)
{
    static int loaded = -1;
    if (which < 0 || which > 3) which = 0;
    kit = &kits[which];
    if (loaded != which) { demo_song(); loaded = which; }
    touch_first_time();
    live.noise = 0x9E3779B9;
    live.playing = false;
    sfx_set_render(live_render);
    static EXT_RAM_BSS_ATTR ui_t u;
    build_ui(&u);
    ui_focus(&u, ID_CELL + 0);
    say("# = play   click = on/off");
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        draw(&u);
        int act = -1;
        input_event_t ev = input_poll();
        if (ev == EV_EXIT) { sfx_set_render(NULL); exit_to_bootmenu(); }
        if (ev >= EV_UP && ev <= EV_RIGHT) ui_nav(&u, ev);
        else if (ev == EV_SELECT) act = ui_focus_id(&u);
        else if (ev == EV_SELECT_LONG) act = ID_PLAY;
        else if (ev == EV_STOP) { if (live.playing) act = ID_PLAY; }
        else if (ev == EV_OPTION)   // SELECT: next note on Bass / Lead
        {
            int id = ui_focus_id(&u);
            if (id < ID_NAME && MEL(id / STEPS))
            {
                int t = id / STEPS, s = id % STEPS;
                uint8_t *c = &pat[edit_pat][t][s];
                *c = *c >= NOTES ? 1 : *c + 1;
                last_note[t] = *c;
                preview(t, *c);
                changed = true;
            }
        }
        bool tapped = false;
        if (touch_tap(&tx, &ty)) { act = ui_hit(&u, tx, ty); tapped = true; if (act >= 0) ui_focus(&u, act); }
        if (act < 0) { vTaskDelay(pdMS_TO_TICKS(5)); continue; }

        if (act < ID_NAME)   // a square
        {
            int t = act / STEPS, s = act % STEPS;
            uint8_t *c = &pat[edit_pat][t][s];
            if (MEL(t))
            {
                int k = t;
                if (!*c) *c = last_note[k] ? last_note[k] : 1;
                else if (tapped) *c = *c >= NOTES ? 0 : *c + 1;   // tap again = next note, after the last = off
                else *c = 0;
                if (*c) { last_note[k] = *c; preview(t, *c); }
            }
            else
            {
                *c = !*c;
                if (*c && !live.playing) preview(t, 1);
            }
            changed = true;
        }
        else if (act < ID_PLAY)   // a track name: mute
        {
            int t = act - ID_NAME;
            muted[t] = !muted[t];
            say(muted[t] ? "Muted (tap again to hear it)" : "Sound back on");
            if (!muted[t]) preview(t, last_note[t] ? last_note[t] : 1);
        }
        else if (act == ID_PLAY)
        {
            if (live.playing) live.playing = false;
            else engine_start(&live);
        }
        else if (act < ID_MODE) { edit_pat = act - ID_PAT; SFX_MOVE(); }
        else if (act == ID_MODE)
        {
            song_mode = !song_mode;
            if (song_mode && first_slot() < 0) say("The song is empty: press Edit");
            else say(song_mode ? "Song: plays the song list" : "Loop: plays this pattern");
            if (live.playing) engine_start(&live);
        }
        else if (act == ID_SLOWER || act == ID_FASTER)
        {
            int b = bpm + (act == ID_FASTER ? 5 : -5);
            bpm = b < 60 ? 60 : b > 200 ? 200 : b;
            changed = true;
        }
        else if (act == ID_SONG) song_screen();
        else if (act == ID_COPY)
        {
            int to = (edit_pat + 1) % PATS;
            memcpy(pat[to], pat[edit_pat], sizeof(pat[to]));
            char l[40];
            snprintf(l, sizeof(l), "Copied %c to %c", 'A' + edit_pat, 'A' + to);
            edit_pat = to;
            say(l);
            changed = true;
            SFX_SELECT();
        }
        else if (act == ID_CLEAR)
        {
            static const char *ans[] = {"Clear it", "Cancel"};
            char q[32];
            snprintf(q, sizeof(q), "Clear pattern %c?", 'A' + edit_pat);
            if (ui_ask(q, "All squares of this pattern go off.", ans, 2) == 0)
            {
                memset(pat[edit_pat], 0, sizeof(pat[edit_pat]));
                changed = true;
            }
        }
        else if (act == ID_DICE)
        {
            static const char *names[STYLE_N + 1];
            names[0] = "Random (dice)";
            for (int i = 0; i < STYLE_N; i++) names[i + 1] = STYLES[i].name;
            static int last_style = 0;
            int c = choose_level("STYLE", C_ORANGE, names, STYLE_N + 1, last_style);
            if (c == 0) { dice(edit_pat); changed = true; say("A random beat! Roll again?"); SFX_SELECT(); }
            else if (c > 0) { apply_style(edit_pat, c - 1); changed = true; snprintf(status, sizeof(status), "%s beat! Press Play", STYLES[c - 1].name); status_until = millis() + 2500; SFX_SELECT(); }
            if (c >= 0) last_style = c;
        }
        else if (act == ID_SAVE)
        {
            int sl = slot_screen(true);
            if (sl)
            {
                if (save_song(sl)) { changed = false; sfx_play(SFX_LEVEL); char l[32]; snprintf(l, sizeof(l), "Saved as Song %d", sl); say(l); }
                else { say("Saving failed (SD card?)"); SFX_HIT(); }
            }
        }
        else if (act == ID_LOAD)
        {
            int sl = slot_screen(false);
            if (sl)
            {
                live.playing = false;
                if (load_song(sl)) { changed = false; edit_pat = 0; char l[32]; snprintf(l, sizeof(l), "Song %d loaded", sl); say(l); SFX_SELECT(); }
                else { say("Can't read that song"); SFX_HIT(); }
            }
        }
        else if (act == ID_WAV)
        {
            static const char *ans[] = {"Make it", "Cancel"};
            const char *what = song_mode && first_slot() >= 0 ? "It plays the song list once." : "It plays this pattern 4 times.";
            if (ui_ask("Make a WAV file?", what, ans, 2) == 0)
            {
                bool was = live.playing;
                live.playing = false;
                char name[24];
                ui_message("Making the WAV file", "one moment...", C_WHITE);
                if (export_wav(name, sizeof(name)))
                {
                    sfx_play(SFX_WIN);
                    ui_message(name, "Saved in /songs: play it in the Media Player!", C_GREEN);
                    vTaskDelay(pdMS_TO_TICKS(2500));
                }
                else { ui_message("That didn't work", "Is there an SD card?", C_RED); SFX_HIT(); vTaskDelay(pdMS_TO_TICKS(2000)); }
                if (was) engine_start(&live);
            }
        }
        else if (act == ID_EXIT)
        {
            if (changed)
            {
                static const char *ans[] = {"Save", "Don't save", "Cancel"};
                int a = ui_ask("Save your song?", "Otherwise it's gone.", ans, 3);
                if (a == 2 || a < 0) continue;
                if (a == 0)
                {
                    int sl = slot_screen(true);
                    if (!sl || !save_song(sl)) continue;
                }
            }
            live.playing = false;
            vTaskDelay(pdMS_TO_TICKS(60));
            sfx_set_render(NULL);
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}
