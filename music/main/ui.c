// Media Player screens: Home, Library, Now Playing, Videos, Settings.
// Everything works with the joystick / buttons AND with touch:
//   tap = press that thing, swipe right = back, swipe up / down = scroll lists.
#include "ui.h"
#include "nvs.h"
#include "transition.h"
#include "gfx.h"
#include "audio.h"
#include "enhance.h"
#include "library.h"
#include "storage.h"
#include "remote.h"
#include "video.h"
#include "pictures.h"
#include "board.h"
#include "syscfg.h"
#include "link.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"

// ------------------------------------------------------------------ colors
#include "theme.h"
// Dark / Light + the accent color from Boot Manager > Settings (see theme.h)
#define C_BG       th.bg
#define C_HEADER   th.bar
#define C_CARD     th.card
#define C_CARD2    th.card2
#define C_WHITE    th.bright        // (the main text color: white in Dark mode)
#define C_MUTED    th.muted
#define C_DIM      th.dim
#define C_GREEN    HEX(0x55DB9A)
#define C_RED      HEX(0xFF6868)
#define C_ORANGE   HEX(0xFFB454)
#define C_BLUE     HEX(0x5AA9FF)
#define C_LINE     th.line
#define C_SEL_TEXT th.on_accent
static uint16_t C_ACCENT, C_ACCENT2;     // from the theme in Boot Manager > Settings

#define F_SMALL  (&font_small)
#define F_NORMAL (&font_normal)
#define F_BOLD   (&font_bold)
#define F_BOLD_S (&font_bold_s)

typedef enum { SCR_HOME, SCR_LIBRARY, SCR_PLAYER, SCR_VIDEOS, SCR_SETTINGS } screen_t;

static screen_t screen = SCR_HOME;
static bool sd_ready;
static bool dirty = true;
static int64_t last_draw;

#define HOME_ITEMS 4                         // music, videos, pictures, settings (+ the now playing card)
static int home_sel = 0;                     // -1 = the now playing card
static int lib_sel = 0, lib_top = 0;
static int vid_sel = 0, vid_top = 0;
static int player_btn = 2;                   // 0 shuffle, 1 prev, 2 play, 3 next, 4 loop, 5 volume, 6 the time bar

// ---- the time bar (jump to the best part) and the speed
static const float SPEEDS[] = {0.2f, 0.5f, 0.75f, 1.0f, 1.25f, 1.5f, 2.0f};
#define SPEED_N 7
static float seek_preview = -1;     // 0..1 while a finger drags the time bar
static int64_t seek_target_ms = -1, seek_target_at;
static void show_toast(const char *t);
static int64_t now_ms(void);
static void draw_progress(int x, int y, int w, int h, float frac, uint16_t fg);

static void speed_text(char *out, int len)
{
    float sp = audio_get_speed();
    if (sp == (int)sp) snprintf(out, len, "%dx", (int)sp);
    else snprintf(out, len, "%gx", sp);
}

static void cycle_speed(void)
{
    float sp = audio_get_speed();
    int k = 3;
    for (int i = 0; i < SPEED_N; i++) if (SPEEDS[i] == sp) k = i;
    k = (k + 1) % SPEED_N;
    audio_set_speed(SPEEDS[k]);
    char t[24], v[8];
    speed_text(v, sizeof(v));
    snprintf(t, sizeof(t), "Speed %s", v);
    show_toast(t);
}

static void seek_to_frac(float f)
{
    audio_status_t a;
    audio_get_status(&a);
    if (!a.sample_rate || !a.total_frames) return;
    if (f < 0) f = 0;
    if (f > 0.995f) f = 0.995f;
    seek_target_ms = (int64_t)(f * a.total_frames / a.sample_rate * 1000);
    seek_target_at = now_ms();
    audio_seek_ms((uint32_t)seek_target_ms);
}

static void seek_by(int ms)
{
    audio_status_t a;
    audio_get_status(&a);
    if (!a.sample_rate || !a.total_frames) return;
    // pressed again quickly: go on from where the last jump went (the player may not be there yet)
    int64_t from = (seek_target_ms >= 0 && now_ms() - seek_target_at < 600) ? seek_target_ms : (int64_t)a.pos_frames * 1000 / a.sample_rate;
    int64_t tot = (int64_t)a.total_frames * 1000 / a.sample_rate, to = from + ms;
    if (to < 0) to = 0;
    if (to > tot - 500) to = tot - 500;
    seek_target_ms = to;
    seek_target_at = now_ms();
    audio_seek_ms((uint32_t)to);
}

// the speed pill + the focus look of the time bar
static void draw_seek_extras(int x, int y, int w, int pill_y, float frac)
{
    if (seek_preview >= 0) frac = seek_preview;
    if (player_btn == 6 || seek_preview >= 0)
    {
        gfx_round_rect(x - 3, y - 3, w + 6, 11, 5, C_CARD2);
        draw_progress(x, y, w, 5, frac, C_WHITE);
        gfx_circle(x + (int)(w * (frac > 1 ? 1 : frac)), y + 2, 7, C_ACCENT);
    }
    char sp[8];
    speed_text(sp, sizeof(sp));
    int pw = gfx_text_width(sp, F_BOLD_S) + 14, cx = x + w / 2;
    bool on = audio_get_speed() != 1.0f;
    if (!on && player_btn != 6) return;   // normal speed: no pill (it touched the Play button)
    gfx_round_rect(cx - pw / 2, pill_y, pw, 15, 7, on ? C_ACCENT : C_CARD2);
    gfx_text_center(cx, pill_y + 1, sp, F_BOLD_S, on ? C_SEL_TEXT : C_MUTED);
    if (player_btn == 6) gfx_text_center(cx, pill_y + 16, "< > jump  click: speed  up: visualizer", F_SMALL, C_DIM);
}

static int set_sel = 0;

static settings_t cfg = {.volume = 70, .loop = false, .autoplay = true, .shuffle = false, .bluetooth = false, .eq = EQ_SPEAKER, .mono = true};
static int64_t toast_until;
static char toast[48];

#define LIST_ROWS (lcd_height() > 240 ? 10 : 7)   // more rows when the screen stands tall
#define LIST_ROW_H 26
#define LIST_Y 34
#define VID_ROWS 4          // the video list: rows with a picture of the video
#define VID_ROW_H 52
#define VID_Y 32

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

static void show_toast(const char *msg)
{
    strlcpy(toast, msg, sizeof(toast));
    toast_until = now_ms() + 1500;
    dirty = true;
}

// Settings are written to the flash 3 s after the last change, not at every press: writing the flash stops both
// processors for a moment (holding volume + used to write ~7 times a second = the sound and the video stuttered).
static int64_t save_due;
static void save_settings(void) { save_due = now_ms() + 3000; }
static void save_now(void) { if (save_due) { save_due = 0; storage_settings_save(&cfg); } }
static int64_t vol_until;   // the volume flyout shows until then

static void fmt_time(char *out, uint32_t seconds)
{
    if (seconds >= 3600)
        sprintf(out, "%lu:%02lu:%02lu", (unsigned long)(seconds / 3600), (unsigned long)(seconds / 60 % 60), (unsigned long)(seconds % 60));
    else
        sprintf(out, "%lu:%02lu", (unsigned long)(seconds / 60), (unsigned long)(seconds % 60));
}

static uint16_t kind_color(song_kind_t k)
{
    return k == KIND_MP3 || k == KIND_M4A ? C_ACCENT : k == KIND_WAV || k == KIND_FLAC ? C_GREEN : C_ORANGE;
}

static const char *display_title(const audio_status_t *a, const song_t *s)
{
    return a->title[0] ? a->title : s ? s->name : "";
}

static uint32_t name_hash(const char *s)
{
    uint32_t h = 2166136261u;
    while (s && *s) h = (h ^ (uint8_t)*s++) * 16777619u;
    return h;
}

// ------------------------------------------------------------------ icons

static void icon_play(int cx, int cy, int s, uint16_t c) { gfx_triangle(cx - s / 2 + 1, cy - s / 2, cx - s / 2 + 1, cy + s / 2, cx + s / 2 + 2, cy, c); }
static void icon_pause(int cx, int cy, int s, uint16_t c)
{
    gfx_round_rect(cx - s / 2, cy - s / 2, s / 3, s + 1, 1, c);
    gfx_round_rect(cx + s / 2 - s / 3 + 1, cy - s / 2, s / 3, s + 1, 1, c);
}
static void icon_prev(int cx, int cy, int s, uint16_t c)
{
    gfx_rect(cx - s / 2 - 2, cy - s / 2, 3, s + 1, c);
    gfx_triangle(cx + 1, cy - s / 2, cx + 1, cy + s / 2, cx - s / 2 + 1, cy, c);
    gfx_triangle(cx + s / 2 + 2, cy - s / 2, cx + s / 2 + 2, cy + s / 2, cx + 1, cy, c);
}
static void icon_next(int cx, int cy, int s, uint16_t c)
{
    gfx_triangle(cx - s / 2 - 2, cy - s / 2, cx - s / 2 - 2, cy + s / 2, cx - 1, cy, c);
    gfx_triangle(cx - 1, cy - s / 2, cx - 1, cy + s / 2, cx + s / 2 - 1, cy, c);
    gfx_rect(cx + s / 2, cy - s / 2, 3, s + 1, c);
}
static void icon_loop(int cx, int cy, int s, uint16_t c, uint16_t bg)
{
    gfx_round_rect(cx - s / 2 - 2, cy - s / 2 + 1, s + 4, s - 2, 5, c);
    gfx_round_rect(cx - s / 2 + 1, cy - s / 2 + 4, s - 2, s - 8, 3, bg);
    gfx_rect(cx - 3, cy - s / 2, 6, 6, bg);
    gfx_triangle(cx - 3, cy - s / 2 - 2, cx - 3, cy - s / 2 + 6, cx + 3, cy - s / 2 + 2, c);
}
static void icon_shuffle(int cx, int cy, uint16_t c)
{
    for (int i = 0; i < 12; i++) { gfx_rect(cx - 7 + i, cy - 4 + i * 8 / 12, 2, 2, c); gfx_rect(cx - 7 + i, cy + 4 - i * 8 / 12, 2, 2, c); }
    gfx_triangle(cx + 5, cy - 8, cx + 5, cy, cx + 9, cy - 4, c);
    gfx_triangle(cx + 5, cy, cx + 5, cy + 8, cx + 9, cy + 4, c);
}
static void icon_speaker(int x, int cy, uint16_t c)
{
    gfx_rect(x, cy - 3, 4, 7, c);
    gfx_triangle(x + 3, cy, x + 9, cy - 6, x + 9, cy + 6, c);
}
static void icon_note(int x, int y, uint16_t c)
{
    gfx_circle(x + 3, y + 10, 3, c);
    gfx_rect(x + 5, y, 2, 10, c);
    gfx_rect(x + 5, y, 6, 2, c);
}
// a piece of film: a strip with holes along both edges and 2 little pictures in the middle
static void icon_film(int x, int y, uint16_t c, uint16_t bg)
{
    gfx_rect(x, y, 16, 14, c);
    for (int i = 0; i < 4; i++)
    {
        gfx_rect(x + 1 + i * 4, y + 1, 2, 2, bg);
        gfx_rect(x + 1 + i * 4, y + 11, 2, 2, bg);
    }
    gfx_rect(x + 1, y + 4, 6, 6, HEX(0x7FB8FF));
    gfx_rect(x + 9, y + 4, 6, 6, HEX(0xFFC86A));
}

// ---- file type icons, drawn on the 18x18 colored square of a song (x, y = its top left corner)

// a thick line made of 2x2 dots
static void thick_line(int x0, int y0, int x1, int y1, uint16_t c)
{
    int dx = x1 - x0, dy = y1 - y0;
    int n = (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy) ? (dx < 0 ? -dx : dx) : (dy < 0 ? -dy : dy);
    if (n == 0) n = 1;
    for (int i = 0; i <= n; i++)
        gfx_rect(x0 + dx * i / n, y0 + dy * i / n, 2, 2, c);
}

// the top half of a ring (for the headphones' band)
static void top_arc(int cx, int cy, int r_out, int r_in, uint16_t c)
{
    for (int dy = -r_out; dy <= 0; dy++)
        for (int dx = -r_out; dx <= r_out; dx++)
        {
            int d = dx * dx + dy * dy;
            if (d <= r_out * r_out && d > r_in * r_in)
                gfx_rect(cx + dx, cy + dy, 1, 1, c);
        }
}

// MIDI: a CD
static void icon_cd(int x, int y, uint16_t bg)
{
    int cx = x + 9, cy = y + 9;
    gfx_circle(cx, cy, 8, HEX(0xD5DDE8));
    gfx_triangle(cx, cy, cx - 8, cy - 2, cx - 2, cy - 8, HEX(0xF6F9FD));   // shine
    gfx_triangle(cx, cy, cx + 8, cy + 2, cx + 2, cy + 8, HEX(0xE4CCFF));   // a bit of rainbow
    gfx_triangle(cx, cy, cx + 2, cy + 8, cx - 4, cy + 7, HEX(0xC8F0FF));
    gfx_circle(cx, cy, 3, HEX(0x8D99AB));
    gfx_circle(cx, cy, 1, bg);                                             // the hole
}

// MP3: headphones
static void icon_headphones(int x, int y, uint16_t c)
{
    int cx = x + 9, cy = y + 10;
    top_arc(cx, cy, 7, 5, c);
    gfx_round_rect(cx - 8, cy - 1, 4, 7, 1, c);
    gfx_round_rect(cx + 5, cy - 1, 4, 7, 1, c);
}

// WAV: a sound wave (zigzag)
static void icon_wave(int x, int y, uint16_t c)
{
    static const int8_t h[] = {0, -2, 4, -6, 6, -4, 2, 0};
    for (int i = 0; i < 7; i++)
        thick_line(x + 1 + i * 2, y + 8 + h[i], x + 3 + i * 2, y + 8 + h[i + 1], c);
}

static void icon_kind(song_kind_t k, int x, int y, uint16_t bg)
{
    if (k == KIND_MIDI) icon_cd(x, y, bg);
    else if (k == KIND_MP3 || k == KIND_M4A) icon_headphones(x, y, HEX(0xFFFFFF));
    else icon_wave(x, y, HEX(0xFFFFFF));
}
static void icon_bt(int x, int y, uint16_t c)
{
    gfx_rect(x + 3, y, 2, 12, c);
    gfx_triangle(x + 5, y, x + 9, y + 3, x + 5, y + 6, c);
    gfx_triangle(x + 5, y + 6, x + 9, y + 9, x + 5, y + 12, c);
    gfx_triangle(x, y + 3, x + 4, y + 6, x, y + 4, c);
    gfx_triangle(x, y + 9, x + 4, y + 6, x, y + 8, c);
}
static void icon_gear(int cx, int cy, uint16_t c, uint16_t bg)
{
    for (int k = 0; k < 8; k++)
    {
        static const int dx[8] = {0, 7, 10, 7, 0, -7, -10, -7}, dy[8] = {-10, -7, 0, 7, 10, 7, 0, -7};
        gfx_circle(cx + dx[k], cy + dy[k], 3, c);
    }
    gfx_circle(cx, cy, 8, c);
    gfx_circle(cx, cy, 3, bg);
}
static void icon_picture(int cx, int cy, uint16_t c, uint16_t bg)
{
    gfx_round_rect(cx - 12, cy - 9, 24, 19, 3, c);
    gfx_rect(cx - 10, cy - 7, 20, 15, bg);
    gfx_circle(cx + 5, cy - 3, 3, HEX(0xFFD23A));
    gfx_triangle(cx - 9, cy + 7, cx - 2, cy - 2, cx + 5, cy + 7, c);
    gfx_triangle(cx, cy + 7, cx + 5, cy + 1, cx + 10, cy + 7, c);
}

// the song's color (the same as its "album art")
static uint16_t art_color(const char *name)
{
    uint32_t h = name_hash(name);
    return RGB(60 + (h & 0x7F), 40 + ((h >> 8) & 0x7F), 90 + ((h >> 16) & 0x7F));
}

// a soft glow in the song's color that fades into the background (like the big players on a PC)
static void draw_glow(int y0, int h, const char *name)
{
    uint16_t c = art_color(name);
    for (int i = 0; i < h; i += 2)
        gfx_rect(0, y0 + i, lcd_width(), 2, gfx_mix(C_BG, c, th.light ? 70 - 70 * i / h : 96 - 96 * i / h));
}

// the big round Play button; selected = a ring around it (it used to turn white, with a white icon on it)
static void draw_play_button(int cx, int cy, int r, bool sel, bool playing)
{
    if (sel)
    {
        gfx_circle(cx, cy, r + 4, C_WHITE);
        gfx_circle(cx, cy, r + 2, C_BG);
    }
    gfx_circle(cx, cy, r, C_ACCENT);
    if (playing) icon_pause(cx, cy, r * 3 / 4, C_SEL_TEXT);
    else icon_play(cx, cy, r * 4 / 5, C_SEL_TEXT);
}

// "album art": a color picture made from the song name, with a note on it
static void draw_art(int x, int y, int s, const char *name, bool playing)
{
    // a record in its sleeve: the colors come from the name of the song, it turns while the song plays
    static float turn;
    static int64_t before;
    int64_t now = now_ms();
    if (playing && now - before < 1000) turn += (now - before) * 0.0035f;       // 33 turns a minute, like a real one
    before = now;
    uint32_t h = name_hash(name);
    uint16_t c1 = gfx_mix(HEX(0x000000), RGB(90 + (h & 0x7F), 60 + ((h >> 8) & 0x7F), 100 + ((h >> 16) & 0x7F)), 240);
    uint16_t c2 = RGB(130 + ((h >> 5) & 0x7D), 110 + ((h >> 13) & 0x7F), 90 + ((h >> 20) & 0x7F));
    gfx_round_rect(x, y, s, s, 12, gfx_mix(c1, HEX(0x000000), 90));
    for (int i = 0; i < 3; i++) gfx_circle(x + s - 13, y + 13, 9 - i * 3, gfx_mix(c1, c2, 60 + i * 70));
    int cx = x + s / 2, cy = y + s / 2, r = s / 2 - 4;
    gfx_circle(cx, cy, r, HEX(0x0B0C12));
    for (int q = r - 4; q > r * 2 / 5 + 2; q -= 5) gfx_ring(cx, cy, q, 1, HEX(0x23252F));
    for (int k = 0; k < 2; k++)                                // the light on the grooves
    {
        int a = (int)(turn * 57.3f) + k * 180;
        for (int q = r - 3; q > r * 2 / 5 + 3; q -= 4) gfx_arc(cx, cy, q, 2, a % 360, a % 360 + 26, HEX(0x3C404E));
    }
    int l = r * 2 / 5;
    gfx_circle(cx, cy, l, c2);
    gfx_circle(cx + (int)(cosf(turn) * l * 0.58f), cy + (int)(sinf(turn) * l * 0.58f), l / 5 + 1, c1);
    gfx_circle(cx - (int)(cosf(turn) * l * 0.58f), cy - (int)(sinf(turn) * l * 0.58f), l / 5 + 1, HEX(0xFFFFFF));
    gfx_circle(cx, cy, 2, HEX(0x0B0C12));
}

// ------------------------------------------------------------------ shared pieces

static void draw_header(const char *title, const char *right, bool back)
{
    gfx_rect(0, 0, SCREEN_W, 28, C_HEADER);
    int x = 10;
    if (back)
    {
        gfx_circle(16, 14, 10, C_CARD2);
        gfx_triangle(19, 8, 19, 20, 11, 14, C_WHITE);
        x = 32;
    }
    gfx_text(x, 6, title, F_BOLD, C_WHITE, 0);
    int rx = SCREEN_W - 10;
    if (right)
    {
        rx -= gfx_text_width(right, F_SMALL);
        gfx_text(rx, 8, right, F_SMALL, C_MUTED, 0);
    }
    if (remote_is_on())
        icon_bt(rx - 16, 8, remote_connected() ? C_BLUE : C_DIM);
}

static void draw_progress(int x, int y, int w, int h, float frac, uint16_t fg)
{
    if (frac < 0) frac = 0;
    if (frac > 1) frac = 1;
    gfx_round_rect(x, y, w, h, h / 2, C_LINE);
    int fw = (int)(w * frac);
    if (fw > 0)
        gfx_round_rect(x, y, fw < h ? h : fw, h, h / 2, fg);
}

// ------------------------------------------------------------------ hand control (camera board AI)
// Open hand = pause / play, thumb up = next song, thumb down = back, 1 finger = louder, 2 fingers (peace) = softer.
// A gesture counts after it is held for half a second; volume repeats while the fingers stay up.
static int hand_seen = -1;
static int64_t hand_seen_until;
static void cmd_next(void);
static void cmd_prev(void);
static void change_volume(int delta);
static void show_toast(const char *msg);

static void hands_tick(void)
{
    static bool on;
    static int64_t next, held_since, last_fire;
    static int last_g = -1, fired = -1, fails;
    if (!cfg.hands) { on = false; return; }
    int64_t now = now_ms();
    if (now < next) return;
    if (!on)
    {
        next = now + 4000;                 // no camera board: try again later
        if (!link_ai_set(LKA_HAND)) return;
        on = true;
        fails = 0;
    }
    next = now + 120;
    lk_ai_t a;
    if (!link_ai_result(&a) || a.mode != LKA_HAND) { if (++fails > 30) on = false; return; }
    fails = 0;
    int g = LKG_NONE, best = 0;
    for (int i = 0; i < a.count && i < LK_AI_MAX; i++)
        if (a.obj[i].score >= 45 && a.obj[i].label_score >= 55 && a.obj[i].score > best) { best = a.obj[i].score; g = a.obj[i].label; }
    if (g == LKG_OTHER || g == LKG_CALL || g == LKG_OK || g == LKG_THREE || g == LKG_FOUR) g = LKG_NONE;
    if (g != last_g) { last_g = g; held_since = now; fired = -1; }
    if (g == LKG_NONE) return;
    hand_seen = g;
    hand_seen_until = now + 700;
    dirty = true;
    if (now - held_since < 500) return;
    bool repeat = g == LKG_ONE || g == LKG_TWO;
    if (fired == g && (!repeat || now - last_fire < 450)) return;
    fired = g;
    last_fire = now;
    switch (g)
    {
    case LKG_FIVE: audio_toggle_pause(); show_toast("Hand: pause / play"); break;
    case LKG_LIKE: cmd_next(); show_toast("Thumb up: next song"); break;
    case LKG_DISLIKE: cmd_prev(); show_toast("Thumb down: back"); break;
    case LKG_ONE: change_volume(5); break;
    case LKG_TWO: change_volume(-5); break;
    }
}

static void draw_hand_badge(void)
{
    if (!cfg.hands) return;
    int W = lcd_width(), x = W - 26, y = 2;
    bool seen = now_ms() < hand_seen_until;
    gfx_round_rect(x, y, 22, 18, 7, seen ? C_ACCENT : th.card2);
    uint16_t c = seen ? C_SEL_TEXT : C_MUTED;
    gfx_rect(x + 6, y + 8, 10, 7, c);                       // palm
    for (int k = 0; k < 4; k++) gfx_rect(x + 6 + k * 3, y + 3, 2, 6, c);   // fingers
    gfx_rect(x + 3, y + 8, 3, 2, c);                        // thumb
}

static void icon_speaker(int x, int cy, uint16_t c);
static void draw_progress(int x, int y, int w, int h, float frac, uint16_t fg);

static void draw_toast(void)
{
    draw_hand_badge();
    int W = lcd_width(), Y = lcd_height() - 50;
    if (now_ms() < vol_until)
    {
        // like the volume flyout on a PC: speaker, bar, number
        int w = 200, h = 32, x = (W - w) / 2;
        gfx_round_rect(x - 1, Y - 1, w + 2, h + 2, 17, C_LINE);
        gfx_round_rect(x, Y, w, h, 16, C_CARD2);
        icon_speaker(x + 14, Y + h / 2, C_WHITE);
        if (cfg.volume == 0) { gfx_rect(x + 26, Y + h / 2 - 1, 7, 2, C_RED); }
        else for (int k = 0; k < (cfg.volume > 66 ? 3 : cfg.volume > 33 ? 2 : 1); k++)
            gfx_rect(x + 27 + k * 3, Y + h / 2 - 2 - k * 2, 2, 5 + k * 4, C_WHITE);
        draw_progress(x + 44, Y + h / 2 - 2, w - 86, 5, cfg.volume / 100.0f, C_ACCENT);
        gfx_circle(x + 44 + (w - 86) * cfg.volume / 100, Y + h / 2, 6, C_WHITE);
        gfx_circle(x + 44 + (w - 86) * cfg.volume / 100, Y + h / 2, 3, C_ACCENT);
        char v[8];
        snprintf(v, sizeof(v), "%d", cfg.volume);
        gfx_text(x + w - 12 - gfx_text_width(v, F_BOLD_S), Y + 10, v, F_BOLD_S, C_WHITE, 0);
        return;
    }
    if (now_ms() > toast_until)
        return;
    int w = gfx_text_width(toast, F_BOLD_S) + 32;
    gfx_round_rect((W - w) / 2 - 1, Y + 2, w + 2, 28, 14, C_LINE);
    gfx_round_rect((W - w) / 2, Y + 3, w, 26, 13, C_CARD2);
    gfx_text_center(W / 2, Y + 9, toast, F_BOLD_S, C_WHITE);
}

static void draw_scrollbar_n(int top, int n, int rows, int y0, int row_h)
{
    if (n <= rows) return;
    int track_h = rows * row_h - 2;
    int bar_h = track_h * rows / n;
    if (bar_h < 14) bar_h = 14;
    int bar_y = y0 + (track_h - bar_h) * top / (n - rows);
    gfx_round_rect(lcd_width() - 6, y0, 3, track_h, 1, C_LINE);
    gfx_round_rect(lcd_width() - 6, bar_y, 3, bar_h, 1, C_ACCENT);
}
static void draw_scrollbar(int top, int n) { draw_scrollbar_n(top, n, LIST_ROWS, LIST_Y, LIST_ROW_H); }

static void keep_visible_n(int *sel, int *top, int n, int rows)
{
    if (*sel < 0) *sel = 0;
    if (*sel > n - 1) *sel = n > 0 ? n - 1 : 0;
    if (*sel < *top) *top = *sel;
    if (*sel >= *top + rows) *top = *sel - rows + 1;
    if (*top > n - rows) *top = n - rows;
    if (*top < 0) *top = 0;
}

static void keep_visible(int *sel, int *top, int n)
{
    if (*sel < 0) *sel = 0;
    if (*sel > n - 1) *sel = n > 0 ? n - 1 : 0;
    if (*sel < *top) *top = *sel;
    if (*sel >= *top + LIST_ROWS) *top = *sel - LIST_ROWS + 1;
    if (*top > n - LIST_ROWS) *top = n - LIST_ROWS;
    if (*top < 0) *top = 0;
}

// a mini player at the bottom of the list screens (tap it to open Now Playing)
static void draw_mini_player(void)
{
    audio_status_t a;
    audio_get_status(&a);
    int W = lcd_width(), Y = lcd_height() - 24;
    gfx_rect(0, Y, W, 24, C_HEADER);
    const song_t *s = library_get(a.song_index);
    if (!s) { gfx_text(10, Y + 5, "Tap a song to play it", F_SMALL, C_DIM, 0); return; }
    float frac = a.total_frames ? (float)a.pos_frames / a.total_frames : 0;
    gfx_rect(0, Y, (int)(W * (frac > 1 ? 1 : frac)), 2, C_ACCENT);
    icon_note(8, Y + 6, a.state == PLAYER_PLAYING ? C_ACCENT : C_DIM);
    gfx_text(26, Y + 5, display_title(&a, s), F_SMALL, C_WHITE, W - 90);
    if (a.state == PLAYER_PLAYING) icon_pause(W - 22, Y + 12, 11, C_WHITE);
    else icon_play(W - 22, Y + 12, 12, C_WHITE);
}

// ------------------------------------------------------------------ exit to Boot Manager

// The song that plays when you leave goes on in the background on the home screen (Boot Manager bgmusic.c),
// and comes back here at the same place when you open the Media Player again. NVS "bgm".
static void bgm_save(void)
{
    audio_status_t a;
    audio_get_status(&a);
    const song_t *s = a.song_index >= 0 ? library_get(a.song_index) : NULL;
    nvs_handle_t h;
    if (nvs_open("bgm", NVS_READWRITE, &h) != ESP_OK) return;
    bool on = s && a.state == PLAYER_PLAYING && a.sample_rate;
    nvs_set_i32(h, "on", on);
    if (on)
    {
        nvs_set_str(h, "path", s->path);
        nvs_set_str(h, "title", a.title[0] ? a.title : s->name);
        nvs_set_i32(h, "kind", s->kind);
        nvs_set_i32(h, "ms", (int32_t)((uint64_t)a.pos_frames * 1000 / a.sample_rate));
        nvs_set_i32(h, "vol", cfg.volume);
    }
    nvs_commit(h);
    nvs_close(h);
}

static void bgm_resume(void)
{
    nvs_handle_t h;
    if (nvs_open("bgm", NVS_READWRITE, &h) != ESP_OK) return;
    int32_t on = 0, ms = 0;
    char path[256];
    size_t len = sizeof(path);
    nvs_get_i32(h, "on", &on);
    nvs_get_i32(h, "ms", &ms);
    bool have = on && nvs_get_str(h, "path", path, &len) == ESP_OK;
    nvs_set_i32(h, "on", 0);   // the Media Player owns the music now
    nvs_commit(h);
    nvs_close(h);
    if (!have) return;
    for (int i = 0; i < library_count(); i++)
        if (!strcmp(library_get(i)->path, path))
        {
            audio_play_at(i, (uint32_t)ms);
            lib_sel = i;
            keep_visible(&lib_sel, &lib_top, library_count());
            screen = SCR_PLAYER;
            player_btn = 2;
            return;
        }
}

static void exit_to_bootmenu(void)
{
    save_now();
    bgm_save();
    audio_stop();
    trans_home();   // the player darkens, the "Home" card zooms in
    remote_stop();
    vTaskDelay(pdMS_TO_TICKS(250));
    const esp_partition_t *bm = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
    if (bm)
        esp_ota_set_boot_partition(bm);
    esp_restart(); // restarting gives the next program clean memory
}

// the home button of the phone buttons at the bottom (Settings > Phone buttons)
void topbar_go_home(void) { exit_to_bootmenu(); }

// ------------------------------------------------------------------ HOME

#define CARD_Y 34
#define CARD_H 92
#define TILE_Y 134
#define TILE_W 74
#define TILE_H 74

static void draw_home(void)
{
    audio_status_t a;
    audio_get_status(&a);
    gfx_clear(C_BG);

    gfx_rect(0, 0, SCREEN_W, 28, C_HEADER);
    gfx_circle(16, 14, 9, C_ACCENT);
    icon_note(11, 7, C_SEL_TEXT);
    gfx_text(32, 6, "MEDIA", F_BOLD, C_WHITE, 0);
    char pill[32];
    if (sd_ready) snprintf(pill, sizeof(pill), "%d songs", library_count());
    else strcpy(pill, "NO SD CARD");
    int pw = gfx_text_width(pill, F_SMALL) + 16;
    gfx_round_rect(SCREEN_W - pw - 6, 5, pw, 19, 9, sd_ready ? C_CARD2 : HEX(0x552832));
    gfx_text(SCREEN_W - pw + 2, 8, pill, F_SMALL, sd_ready ? C_MUTED : C_RED, 0);
    if (remote_is_on())
        icon_bt(SCREEN_W - pw - 22, 8, remote_connected() ? C_BLUE : C_DIM);

    // the now playing card
    bool card_sel = home_sel < 0;
    gfx_round_rect(8, CARD_Y, 304, CARD_H, 14, card_sel ? C_CARD2 : C_CARD);
    if (card_sel) { gfx_rect(8, CARD_Y + 14, 3, CARD_H - 28, C_ACCENT); }
    const song_t *s = library_get(a.song_index);
    if (s)
    {
        draw_art(16, CARD_Y + 8, 76, s->name, a.state == PLAYER_PLAYING);
        gfx_text(102, CARD_Y + 8, a.state == PLAYER_PLAYING ? "NOW PLAYING" : a.state == PLAYER_PAUSED ? "PAUSED" : "LAST SONG",
                 F_BOLD_S, C_ACCENT, 0);
        gfx_text(102, CARD_Y + 24, display_title(&a, s), F_BOLD, C_WHITE, 200);
        gfx_text(102, CARD_Y + 43, a.artist[0] ? a.artist : library_kind_name(s->kind), F_SMALL, C_MUTED, 160);
        draw_progress(102, CARD_Y + 66, 150, 4, a.total_frames ? (float)a.pos_frames / a.total_frames : 0, C_ACCENT);
        char t1[12];
        fmt_time(t1, a.sample_rate ? a.pos_frames / a.sample_rate : 0);
        gfx_text(102, CARD_Y + 73, t1, F_SMALL, C_DIM, 0);
        // play / pause button
        gfx_circle(282, CARD_Y + 58, 18, C_ACCENT);
        if (a.state == PLAYER_PLAYING) icon_pause(282, CARD_Y + 58, 14, C_SEL_TEXT);
        else icon_play(282, CARD_Y + 58, 16, C_SEL_TEXT);
    }
    else
    {
        gfx_round_rect(16, CARD_Y + 8, 76, 76, 12, C_CARD2);
        icon_note(46, CARD_Y + 36, C_DIM);
        gfx_text(102, CARD_Y + 22, "Nothing playing yet", F_BOLD, C_WHITE, 0);
        gfx_text(102, CARD_Y + 44, "Open Music and tap a song", F_SMALL, C_MUTED, 0);
    }

    // the 4 tiles
    static const char *items[HOME_ITEMS] = {"Music", "Videos", "Pictures", "Settings"};
    static const unsigned tile_col[HOME_ITEMS] = {0x2B6FE0, 0xE0503A, 0x28A86A, 0x5A6478};
    for (int i = 0; i < HOME_ITEMS; i++)
    {
        int x = 8 + i * (TILE_W + 2);
        bool sel = (i == home_sel);
        if (sel) gfx_round_rect(x - 2, TILE_Y - 2, TILE_W + 4, TILE_H + 4, 14, C_ACCENT);
        uint16_t bg = HEX(tile_col[i]);
        gfx_round_rect(x, TILE_Y, TILE_W, TILE_H, 12, bg);
        int cx = x + TILE_W / 2, cy = TILE_Y + 24;
        if (i == 0) { gfx_circle(cx - 5, cy + 7, 5, HEX(0xFFFFFF)); gfx_circle(cx + 9, cy + 4, 5, HEX(0xFFFFFF)); gfx_rect(cx - 1, cy - 12, 3, 19, HEX(0xFFFFFF)); gfx_rect(cx + 13, cy - 15, 3, 19, HEX(0xFFFFFF)); gfx_rect(cx - 1, cy - 15, 17, 4, HEX(0xFFFFFF)); }
        if (i == 1) { gfx_round_rect(cx - 14, cy - 10, 28, 21, 4, HEX(0xFFFFFF)); icon_play(cx, cy, 10, bg); }
        if (i == 2) icon_picture(cx, cy, HEX(0xFFFFFF), bg);
        if (i == 3) icon_gear(cx, cy, HEX(0xFFFFFF), bg);
        gfx_text_center(cx, TILE_Y + 41, items[i], F_BOLD_S, HEX(0xFFFFFF));
        int count = i == 0 ? library_count() : i == 1 ? video_count() : i == 2 ? pictures_count() : -1;
        if (count >= 0)
        {
            char n[12];
            snprintf(n, sizeof(n), "%d", count);
            gfx_text_center(cx, TILE_Y + 56, n, F_SMALL, HEX(0xDDE6F2));
        }
    }
    gfx_text_center(SCREEN_W / 2, 222, "tap a tile   -   B / swipe right = back", F_SMALL, C_DIM);
    draw_toast();
}

// ------------------------------------------------------------------ LIBRARY

static void draw_library(void)
{
    audio_status_t a;
    audio_get_status(&a);
    int n = library_count();
    gfx_clear(C_BG);
    char right[32];
    snprintf(right, sizeof(right), "%s%d / %d", cfg.shuffle ? "shuffle  " : "", n ? lib_sel + 1 : 0, n);
    draw_header("Music", right, true);

    if (!sd_ready)
        gfx_text_center(SCREEN_W / 2, 100, "No SD card found", F_BOLD, C_RED);
    else if (n == 0)
    {
        gfx_text_center(SCREEN_W / 2, 80, "No songs found", F_BOLD, C_WHITE);
        gfx_text_center(SCREEN_W / 2, 105, "Put MP3 / WAV / MIDI files in", F_SMALL, C_MUTED);
        gfx_text_center(SCREEN_W / 2, 121, "the \"songs\" folder on the SD card", F_SMALL, C_MUTED);
    }

    for (int r = 0; r < LIST_ROWS; r++)
    {
        int i = lib_top + r;
        const song_t *s = library_get(i);
        if (!s) break;
        int y = LIST_Y + r * LIST_ROW_H;
        bool sel = (i == lib_sel);
        bool playing = (i == a.song_index && a.state != PLAYER_STOPPED);
        if (sel) gfx_round_rect(4, y, lcd_width() - 14, LIST_ROW_H - 2, 8, C_CARD2);
        // a small colored square for every song (same colors as its "album art")
        uint32_t h = name_hash(s->name);
        uint16_t sq = RGB(60 + (h & 0x7F), 40 + ((h >> 8) & 0x7F), 90 + ((h >> 16) & 0x7F));
        gfx_round_rect(10, y + 3, 18, 18, 4, sq);
        if (!playing)
            icon_kind(s->kind, 10, y + 3, sq);   // CD = MIDI, headphones = MP3, wave = WAV
        if (playing)
        {
            // little moving bars = this one is playing
            for (int b = 0; b < 3; b++)
            {
                int bh = a.state == PLAYER_PLAYING ? 3 + (int)((now_ms() / (90 + b * 30) + b * 3) % 9) : 4;
                gfx_rect(13 + b * 5, y + 19 - bh, 3, bh, C_WHITE);
            }
        }
        gfx_text(36, y + 4, s->name, F_NORMAL, playing ? C_ACCENT : C_WHITE, lcd_width() - 92);
        const char *k = library_kind_name(s->kind);
        gfx_text(lcd_width() - 16 - gfx_text_width(k, F_SMALL), y + 6, k, F_SMALL, kind_color(s->kind), 0);
        if (sel) gfx_rect(4, y + 5, 3, LIST_ROW_H - 12, C_ACCENT);
    }
    draw_scrollbar(lib_top, n);
    draw_mini_player();
    draw_toast();
}

// ------------------------------------------------------------------ VIDEOS

static void draw_videos(void)
{
    int n = video_count();
    gfx_clear(C_BG);
    char right[24];
    snprintf(right, sizeof(right), "%d / %d", n ? vid_sel + 1 : 0, n);
    draw_header("Videos", right, true);
    if (n == 0)
    {
        gfx_text_center(SCREEN_W / 2, 60, "No videos yet", F_BOLD, C_WHITE);
        gfx_text_center(SCREEN_W / 2, 88, "Film one with the Camera app, or on your PC", F_SMALL, C_MUTED);
        gfx_text_center(SCREEN_W / 2, 104, "run convert_videos.ps1 (in the music folder)", F_SMALL, C_MUTED);
        gfx_text_center(SCREEN_W / 2, 120, "and copy the results to the \"videos\" folder.", F_SMALL, C_MUTED);
    }
    // the helper makes the pictures of these (and the next few, for scrolling)
    video_thumbs_want(vid_top, vid_top + VID_ROWS + 3);
    for (int r = 0; r < VID_ROWS; r++)
    {
        int i = vid_top + r;
        const char *name = video_name(i);
        if (!name) break;
        int y = VID_Y + r * VID_ROW_H;
        bool sel = (i == vid_sel);
        uint16_t rowbg = sel ? C_CARD2 : C_BG;
        if (sel) gfx_round_rect(4, y + 1, 306, VID_ROW_H - 2, 10, C_CARD2);
        // the picture
        uint32_t kb = 0;
        const uint16_t *px = video_thumb(i, &kb);
        int tx = 10, ty = y + 2;
        if (px) gfx_blit(tx, ty, VIDEO_THUMB_W, VIDEO_THUMB_H, px, 6, rowbg);
        else
        {
            gfx_round_rect(tx, ty, VIDEO_THUMB_W, VIDEO_THUMB_H, 6, C_CARD);
            if (video_thumb_state(i) == 2) icon_film(tx + 24, ty + 17, C_DIM, C_CARD);
            else for (int k = 0; k < 3; k++)   // loading: 3 dots that take turns
                gfx_circle(tx + 22 + k * 10, ty + 24, 2, (now_ms() / 250) % 3 == k ? C_WHITE : C_DIM);
        }
        if (sel && px)
        {
            gfx_circle(tx + 32, ty + 24, 12, HEX(0x0E1218));
            icon_play(tx + 32, ty + 24, 11, HEX(0xFFFFFF));
        }
        // name + what it is
        bool cam = !strncmp(name, "VID_", 4) || !strncmp(name, "SLOWMO_", 7) || !strncmp(name, "TIMELAPSE_", 10);
        gfx_text(84, y + 9, name, F_BOLD_S, C_WHITE, 214);
        char info[40];
        const char *what = !strncmp(name, "SLOWMO_", 7) ? "Slow motion" : !strncmp(name, "TIMELAPSE_", 10) ? "Time-lapse" : cam ? "Camera" : video_is_mp4(i) ? "MP4" : "Video";
        if (kb >= 1024) snprintf(info, sizeof(info), "%s  -  %.1f MB", what, kb / 1024.0f);
        else if (kb) snprintf(info, sizeof(info), "%s  -  %lu KB", what, (unsigned long)kb);
        else snprintf(info, sizeof(info), "%s", what);
        gfx_text(84, y + 28, info, F_SMALL, cam ? C_ACCENT : C_MUTED, 214);
        if (sel) gfx_rect(4, y + 12, 3, VID_ROW_H - 24, C_ACCENT);
    }
    draw_scrollbar_n(vid_top, n, VID_ROWS, VID_Y, VID_ROW_H);
    draw_toast();
}

// ------------------------------------------------------------------ PLAYER (Now Playing)

#define PB_Y 186
static const int pb_x[5] = {34, 92, 160, 228, 286};

static void draw_player(void)
{
    audio_status_t a;
    audio_get_status(&a);
    const song_t *s = library_get(a.song_index);
    gfx_clear(C_BG);
    if (s) draw_glow(28, 130, s->name);
    char right[32] = "";
    if (s) snprintf(right, sizeof(right), "%d / %d", a.song_index + 1, library_count());
    draw_header("Now Playing", right, true);
    bool playing = a.state == PLAYER_PLAYING;

    if (s)
    {
        draw_art(10, 34, 86, s->name, playing);
        gfx_text(106, 38, display_title(&a, s), F_BOLD, C_WHITE, 206);
        gfx_text(106, 58, a.artist[0] ? a.artist : library_kind_name(s->kind), F_NORMAL, C_ACCENT, 206);
        const char *line = a.error[0] ? a.error : a.state == PLAYER_LOADING ? "Loading..." : a.info;
        gfx_text(106, 78, line, F_SMALL, a.error[0] ? C_RED : C_DIM, 206);
        char eqs[40];
        snprintf(eqs, sizeof(eqs), "Sound: %s%s", eq_preset_name(cfg.eq), cfg.mono ? ", 1 speaker" : "");
        gfx_text(106, 94, eqs, F_SMALL, C_MUTED, 206);
    }
    else
    {
        gfx_round_rect(10, 34, 86, 86, 12, C_CARD);
        gfx_text(106, 44, "Nothing selected", F_BOLD, C_WHITE, 0);
        gfx_text(106, 66, "Pick a song in Music", F_SMALL, C_MUTED, 0);
    }

    // real spectrum: 8 frequency bands, spread over 24 bars, with falling caps
    static float bars[24], caps[24];
    float band[EQ_BANDS];
    eq_bands(band);
    for (int i = 0; i < 24; i++)
    {
        float pos = i * (EQ_BANDS - 1) / 23.0f;
        int b0 = (int)pos;
        float f = pos - b0;
        float v = playing ? band[b0] * (1 - f) + band[b0 + 1 < EQ_BANDS ? b0 + 1 : b0] * f : 0;
        v *= 0.85f + (float)(esp_random() % 300) / 1000.0f;
        bars[i] = bars[i] * 0.5f + v * 0.5f;
        if (bars[i] > caps[i]) caps[i] = bars[i]; else caps[i] -= 0.02f;
        if (caps[i] < 0) caps[i] = 0;
        int h = 2 + (int)(bars[i] * 40);
        if (h > 40) h = 40;
        int x = 106 + i * 9, base = 152;
        gfx_round_rect(x, base - h, 6, h, 2, h > 28 ? C_WHITE : C_ACCENT);
        int ch = (int)(caps[i] * 40);
        if (ch > 40) ch = 40;
        gfx_rect(x, base - ch - 3, 6, 2, C_ACCENT2);
    }

    // progress
    float frac = a.total_frames ? (float)a.pos_frames / a.total_frames : 0;
    draw_progress(10, 158, 300, 5, frac, C_ACCENT);
    if (a.total_frames) gfx_circle(10 + (int)(300 * (frac > 1 ? 1 : frac)), 160, 5, C_WHITE);
    uint32_t pos_s = a.sample_rate ? a.pos_frames / a.sample_rate : 0;
    uint32_t tot_s = a.sample_rate ? a.total_frames / a.sample_rate : 0;
    char t[16], t2[20];
    fmt_time(t, pos_s);
    gfx_text(10, 166, t, F_SMALL, C_MUTED, 0);
    fmt_time(t2, tot_s);
    if (!a.exact_length && a.total_frames) strcat(t2, "~");
    gfx_text(310 - gfx_text_width(t2, F_SMALL), 166, t2, F_SMALL, C_MUTED, 0);
    draw_seek_extras(10, 158, 300, 166, frac);

    // buttons: shuffle, previous, PLAY, next, loop
    for (int b = 0; b < 5; b++)
    {
        int cx = pb_x[b], cy = PB_Y + 14;
        bool sel = player_btn == b;
        if (b == 2) { draw_play_button(cx, cy - 2, 19, sel, playing); continue; }
        if (sel) gfx_circle(cx, cy, 16, C_CARD2);
        uint16_t fg = (b == 0 && cfg.shuffle) || (b == 4 && cfg.loop) ? C_ACCENT : C_WHITE;
        if (b == 0) icon_shuffle(cx, cy, fg);
        if (b == 1) icon_prev(cx, cy, 13, fg);
        if (b == 3) icon_next(cx, cy, 13, fg);
        if (b == 4) icon_loop(cx, cy, 15, fg, sel ? C_CARD2 : C_BG);
    }
    // volume (drag or tap on the bar)
    bool vsel = player_btn == 5;
    if (vsel) gfx_round_rect(4, 221, 312, 18, 9, C_CARD2);
    icon_speaker(12, 229, vsel ? C_WHITE : C_MUTED);
    draw_progress(30, 226, 248, 6, cfg.volume / 100.0f, C_ACCENT);
    gfx_circle(30 + 248 * cfg.volume / 100, 229, vsel ? 6 : 4, C_WHITE);
    char v[8];
    snprintf(v, sizeof(v), "%d", cfg.volume);
    gfx_text(306 - gfx_text_width(v, F_SMALL), 222, v, F_SMALL, C_MUTED, 0);
    draw_toast();
}

// ------------------------------------------------------------------ SETTINGS

enum { SET_SOUND, SET_MONO, SET_VOLUME, SET_LOOP, SET_SHUFFLE, SET_AUTOPLAY, SET_BT, SET_HANDS, SET_RESCAN, SET_COUNT };
#define SET_Y 28
#define SET_H 21

static void draw_settings(void)
{
    gfx_clear(C_BG);
    draw_header("Settings", NULL, true);
    static const char *names[SET_COUNT] = {"Sound", "One speaker (mono)", "Volume", "Repeat song", "Shuffle",
                                           "Play the next song", "Bluetooth remote", "Hand control (camera)", "Look for new files"};
    for (int i = 0; i < SET_COUNT; i++)
    {
        int y = SET_Y + i * SET_H;
        bool sel = (i == set_sel);
        if (sel) gfx_round_rect(4, y, 312, SET_H - 1, 8, C_CARD2);
        gfx_text(14, y + 2, names[i], F_NORMAL, C_WHITE, 0);
        int rx = 306;
        bool is_switch = i == SET_MONO || i == SET_LOOP || i == SET_SHUFFLE || i == SET_AUTOPLAY || i == SET_BT || i == SET_HANDS;
        if (is_switch)
        {
            bool on = i == SET_MONO ? cfg.mono : i == SET_LOOP ? cfg.loop : i == SET_SHUFFLE ? cfg.shuffle : i == SET_AUTOPLAY ? cfg.autoplay : i == SET_HANDS ? cfg.hands : cfg.bluetooth;
            gfx_round_rect(rx - 32, y + 3, 32, 15, 7, on ? C_ACCENT : th.line);
            gfx_circle(on ? rx - 8 : rx - 24, y + 10, 5, C_WHITE);
            if (i == SET_BT && cfg.bluetooth && remote_connected()) gfx_text(rx - 106, y + 4, "connected", F_SMALL, C_BLUE, 0);
        }
        else
        {
            char v[32] = "";
            if (i == SET_SOUND) snprintf(v, sizeof(v), "%s", eq_preset_name(cfg.eq));
            if (i == SET_VOLUME) snprintf(v, sizeof(v), "%d%%", cfg.volume);
            if (i == SET_RESCAN) snprintf(v, sizeof(v), "tap");
            int w = gfx_text_width(v, F_BOLD_S);
            gfx_text(rx - w - 8, y + 5, v, F_BOLD_S, i == SET_RESCAN ? C_DIM : C_ACCENT, 0);
            if (sel && i != SET_RESCAN)
            {
                gfx_triangle(rx - w - 14, y + 6, rx - w - 14, y + 16, rx - w - 19, y + 11, C_ACCENT);
                gfx_triangle(rx - 4, y + 6, rx - 4, y + 16, rx + 1, y + 11, C_ACCENT);
            }
        }
    }
    char info[80];
    if (set_sel == SET_SOUND) snprintf(info, sizeof(info), "Speaker boost = fuller + louder on the little speaker");
    else if (set_sel == SET_MONO) snprintf(info, sizeof(info), "On: you hear BOTH sides of the song on one speaker");
    else if (set_sel == SET_BT) snprintf(info, sizeof(info), "Open remote.html in Chrome, connect \"ESP32 Media Player\"");
    else if (set_sel == SET_HANDS) snprintf(info, sizeof(info), "Hand=pause  Thumb up/down=next/back  1/2 fingers=vol");
    else snprintf(info, sizeof(info), "%d songs (%d MP3/M4A, %d WAV/FLAC, %d MIDI)   %d videos", library_count(),
                  library_count_kind(KIND_MP3) + library_count_kind(KIND_M4A), library_count_kind(KIND_WAV) + library_count_kind(KIND_FLAC),
                  library_count_kind(KIND_MIDI), video_count());
    gfx_rect(0, 218, SCREEN_W, 22, C_HEADER);
    gfx_text(10, 222, info, F_SMALL, C_MUTED, 300);
    draw_toast();
}

// ------------------------------------------------------------------ actions

static void change_volume(int delta)
{
    cfg.volume += delta;
    if (cfg.volume < 0) cfg.volume = 0;
    if (cfg.volume > 100) cfg.volume = 100;
    audio_set_volume(cfg.volume);
    save_settings();
    vol_until = now_ms() + 1500;   // the volume flyout
    toast_until = 0;
    dirty = true;
}

static void video_volume_cb(int v)
{
    cfg.volume = v;
    audio_set_volume(v);
    save_settings();
}

static void play_index(int i)
{
    int n = library_count();
    if (n == 0) return;
    i = (i % n + n) % n;
    audio_play(i);
    lib_sel = i;
    keep_visible(&lib_sel, &lib_top, n);
}

static int next_index(int cur)
{
    int n = library_count();
    if (cfg.shuffle && n > 1)
    {
        int r;
        do r = esp_random() % n; while (r == cur);
        return r;
    }
    return cur + 1;
}

static void cmd_next(void)
{
    audio_status_t a;
    audio_get_status(&a);
    play_index(a.song_index >= 0 ? next_index(a.song_index) : lib_sel);
}

static void cmd_prev(void)
{
    audio_status_t a;
    audio_get_status(&a);
    if (a.song_index < 0) return;
    bool restart = a.sample_rate && a.pos_frames / a.sample_rate >= 3;
    play_index(restart ? a.song_index : a.song_index - 1);
}

static void cmd_toggle(void)
{
    audio_status_t a;
    audio_get_status(&a);
    if (a.song_index < 0) play_index(lib_sel);
    else audio_toggle_pause();
}

static void toggle_loop(void)
{
    cfg.loop = !cfg.loop;
    audio_set_loop(cfg.loop);
    save_settings();
    show_toast(cfg.loop ? "Repeat: ON" : "Repeat: OFF");
}

static void toggle_shuffle(void)
{
    cfg.shuffle = !cfg.shuffle;
    save_settings();
    show_toast(cfg.shuffle ? "Shuffle: ON" : "Shuffle: OFF");
}

static void set_bluetooth(bool on)
{
    cfg.bluetooth = on;
    save_settings();
    if (on) remote_start();
    else remote_stop();
    show_toast(on ? "Bluetooth remote ON" : "Bluetooth OFF");
}

static void set_eq(int dir)
{
    cfg.eq = (cfg.eq + dir + EQ_PRESETS) % EQ_PRESETS;
    eq_set_preset(cfg.eq);
    save_settings();
}

static void press_player_button(int b)
{
    if (b == 0) toggle_shuffle();
    else if (b == 1) cmd_prev();
    else if (b == 2) cmd_toggle();
    else if (b == 3) cmd_next();
    else if (b == 4) toggle_loop();
}

// ------------------------------------------------------------------ the visualizer (full screen)
// The music as moving pictures, made from the 8 frequency bands of the analyzer.
// Left / right = style (Bars, Sun, Stars, Waves), click / A = pause, START = next song, SELECT = volume,
// B / GPIO3 / up = back. Tap = next style.

static uint16_t hue565(float h, float bright)   // h 0..1 around the color wheel
{
    h -= floorf(h);
    float r = fabsf(h * 6 - 3) - 1, g = 2 - fabsf(h * 6 - 2), b = 2 - fabsf(h * 6 - 4);
    r = r < 0 ? 0 : r > 1 ? 1 : r; g = g < 0 ? 0 : g > 1 ? 1 : g; b = b < 0 ? 0 : b > 1 ? 1 : b;
    return RGB((int)(r * 255 * bright), (int)(g * 255 * bright), (int)(b * 255 * bright));
}

static void visualizer(void)
{
    static const char *const NAMES[4] = {"Bars", "Sun", "Stars", "Waves"};
    static int style;
    lcd_set_rotation(0);
    float sm[EQ_BANDS] = {0}, caps[32] = {0}, bass_avg = 0.1f;
    float sx[60], sy[60], sz[60];
    for (int i = 0; i < 60; i++) { sx[i] = (esp_random() % 2000) / 1000.0f - 1; sy[i] = (esp_random() % 2000) / 1000.0f - 1; sz[i] = (esp_random() % 1000) / 1000.0f + 0.05f; }
    int64_t title_until = now_ms() + 3000, last = now_ms();
    float t = 0, hue = 0;
    while (1)
    {
        ui_background();
        hands_tick();
        input_event_t ev = input_poll();
        if (ev == EV_EXIT) exit_to_bootmenu();
        if (ev == EV_BACK || ev == EV_STOP || ev == EV_UP || ev == EV_SWIPE_DOWN) break;
        if (ev == EV_LEFT || ev == EV_SWIPE_RIGHT) { style = (style + 3) % 4; title_until = now_ms() + 1500; }
        if (ev == EV_RIGHT || ev == EV_SWIPE_LEFT || ev == EV_TAP) { style = (style + 1) % 4; title_until = now_ms() + 1500; }
        if (ev == EV_SELECT || ev == EV_PLAY) cmd_toggle();
        if (ev == EV_NEXT) { cmd_next(); title_until = now_ms() + 3000; }
        if (ev == EV_VOL_UP) change_volume(5);
        if (ev == EV_VOL_DOWN) change_volume(-5);

        int64_t now = now_ms();
        float dt = (now - last) / 1000.0f;
        if (dt > 0.1f) dt = 0.1f;
        last = now;
        t += dt;
        audio_status_t a;
        audio_get_status(&a);
        bool playing = a.state == PLAYER_PLAYING;
        float band[EQ_BANDS];
        eq_bands(band);
        for (int i = 0; i < EQ_BANDS; i++) { float v = playing ? band[i] : 0; sm[i] = sm[i] * 0.55f + v * 0.45f; }
        float bass = (sm[0] + sm[1]) / 2, mid = (sm[3] + sm[4]) / 2, high = (sm[6] + sm[7]) / 2;
        bass_avg = bass_avg * 0.97f + bass * 0.03f;
        bool kick = bass > bass_avg * 1.35f && bass > 0.15f;   // a beat!
        hue += dt * (0.03f + mid * 0.2f);

        uint16_t *fb = lcd_framebuffer();
        switch (style)
        {
        case 0: // mirrored rainbow bars with falling caps
        {
            gfx_clear(RGB(4, 6, 14));
            for (int i = 0; i < 32; i++)
            {
                float pos = i * (EQ_BANDS - 1) / 31.0f;
                int b0 = (int)pos;
                float f = pos - b0, v = sm[b0] * (1 - f) + sm[b0 + 1 < EQ_BANDS ? b0 + 1 : b0] * f;
                int h = (int)(v * 105);
                if (h > 105) h = 105;
                if (h > caps[i]) caps[i] = h; else caps[i] -= 60 * dt;
                if (caps[i] < 0) caps[i] = 0;
                uint16_t c = hue565(hue + i / 40.0f, 1);
                int x = 4 + i * 10;
                gfx_rect(x, 120 - h, 8, h, c);
                gfx_rect(x, 121, 8, h / 2, hue565(hue + i / 40.0f, 0.35f));   // a reflection
                gfx_rect(x, 116 - (int)caps[i], 8, 2, HEX(0xFFFFFF));
            }
            gfx_rect(0, 120, SCREEN_W, 1, RGB(40, 50, 70));
            break;
        }
        case 1: // a sun: rays around a circle that jumps on every beat
        {
            uint16_t bg = kick ? RGB(28, 12, 40) : RGB(8, 6, 20);
            for (int i = 0; i < SCREEN_W * SCREEN_H; i++) fb[i] = bg;
            int cx = SCREEN_W / 2, cy = SCREEN_H / 2, r = 26 + (int)(bass * 30);
            for (int k = 0; k < 48; k++)
            {
                float ang = k * 6.2832f / 48 + t * 0.4f;
                float v = sm[k % EQ_BANDS] * 0.6f + sm[(k * 3) % EQ_BANDS] * 0.4f;
                int len = 8 + (int)(v * 80);
                for (int s = 0; s < len; s += 3)
                {
                    int x = cx + (int)(cosf(ang) * (r + 4 + s)), y = cy + (int)(sinf(ang) * (r + 4 + s));
                    if (x >= 1 && y >= 1 && x < SCREEN_W - 2 && y < SCREEN_H - 2) gfx_rect(x, y, 3, 3, hue565(hue + k / 48.0f, 1 - s / 120.0f));
                }
            }
            gfx_circle(cx, cy, r + 3, hue565(hue + 0.5f, 0.6f));
            gfx_circle(cx, cy, r, hue565(hue, 1));
            gfx_circle(cx, cy, r * 6 / 10, RGB(255, 245, 220));
            break;
        }
        case 2: // stars flying at you, faster when it's loud
        {
            gfx_clear(RGB(0, 0, 6));
            float speed = 0.3f + bass * 2.5f + mid;
            for (int i = 0; i < 60; i++)
            {
                sz[i] -= dt * speed * 0.6f;
                if (sz[i] < 0.05f) { sx[i] = (esp_random() % 2000) / 1000.0f - 1; sy[i] = (esp_random() % 2000) / 1000.0f - 1; sz[i] = 1; }
                int x = SCREEN_W / 2 + (int)(sx[i] / sz[i] * 80), y = SCREEN_H / 2 + (int)(sy[i] / sz[i] * 60);
                if (x < 0 || y < 0 || x >= SCREEN_W - 4 || y >= SCREEN_H - 4) { sz[i] = 0; continue; }
                int s = 1 + (int)((1 - sz[i]) * 4);
                gfx_rect(x, y, s, s, hue565(hue + i / 60.0f, 0.4f + (1 - sz[i]) * 0.6f));
            }
            if (kick) gfx_circle(SCREEN_W / 2, SCREEN_H / 2, 6 + (int)(bass * 20), hue565(hue, 1));
            break;
        }
        case 3: // waves: low, middle and high sounds as three waves
        {
            gfx_clear(RGB(4, 8, 18));
            float amp[3] = {bass, mid, high * 1.5f};
            for (int w = 0; w < 3; w++)
            {
                uint16_t c = hue565(hue + w * 0.33f, 1);
                int base = 70 + w * 50;
                for (int x = 0; x < SCREEN_W; x += 2)
                {
                    float y = sinf(x * (0.02f + w * 0.015f) + t * (2 + w * 1.5f)) * amp[w] * 55 +
                              sinf(x * 0.05f - t * 3) * amp[w] * 12;
                    gfx_rect(x, base + (int)y, 2, 3, c);
                    gfx_rect(x, base + (int)y + 3, 2, 2, hue565(hue + w * 0.33f, 0.35f));
                }
            }
            break;
        }
        }
        // the song name and the style for a few seconds
        if (now < title_until || !playing)
        {
            const song_t *s = a.song_index >= 0 ? library_get(a.song_index) : NULL;
            char line[80];
            snprintf(line, sizeof(line), "%s%s", playing ? "" : "|| ", s ? s->name : "No song playing");
            gfx_round_rect(10, 206, 300, 26, 13, RGB(10, 14, 26));
            gfx_text(22, 211, line, F_BOLD_S, HEX(0xFFFFFF), 200);
            gfx_text(306 - gfx_text_width(NAMES[style], F_SMALL), 212, NAMES[style], F_SMALL, C_ACCENT, 0);
        }
        lcd_flush();
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    dirty = true;
}

static void watch_video(int i)
{
    video_result_t r;
    lcd_set_rotation(0);   // videos are wide
    while ((r = video_play(i, &cfg.volume, video_volume_cb)) == VIDEO_NEXT) // START = next video
    {
        i = (i + 1) % video_count();
        vid_sel = i;
        keep_visible_n(&vid_sel, &vid_top, video_count(), VID_ROWS);
    }
    if (r == VIDEO_EXIT_REQUESTED)
        exit_to_bootmenu();
    if (video_error())
    {
        char t[sizeof(toast)];
        snprintf(t, sizeof(t), "%s", video_error());
        show_toast(t);
        toast_until = now_ms() + 5000;   // (time to read it)
    }
    dirty = true;
}

static void open_pictures(void)
{
    lcd_set_rotation(0);   // pictures are wide
    if (pictures_browse() == PICS_EXIT) { exit_to_bootmenu(); return; }
    for (int i = 0; i < 10; i++) { input_poll(); vTaskDelay(pdMS_TO_TICKS(5)); }
}

static void open_home_item(int i)
{
    if (i < 0) { screen = SCR_PLAYER; player_btn = 2; }
    else if (i == 0) { screen = SCR_LIBRARY; keep_visible(&lib_sel, &lib_top, library_count()); }
    else if (i == 1) { screen = SCR_VIDEOS; keep_visible_n(&vid_sel, &vid_top, video_count(), VID_ROWS); }
    else if (i == 2) open_pictures();
    else { screen = SCR_SETTINGS; set_sel = 0; }
}

static void settings_change(int dir, bool click)
{
    switch (set_sel)
    {
    case SET_SOUND: set_eq(dir); break;
    case SET_MONO: cfg.mono = !cfg.mono; eq_set_mono(cfg.mono); save_settings(); break;
    case SET_VOLUME: change_volume(dir * 5); break;
    case SET_LOOP: toggle_loop(); break;
    case SET_SHUFFLE: toggle_shuffle(); break;
    case SET_AUTOPLAY: cfg.autoplay = !cfg.autoplay; save_settings(); break;
    case SET_BT: set_bluetooth(!cfg.bluetooth); break;
    case SET_HANDS:
        cfg.hands = !cfg.hands;
        save_settings();
        if (!cfg.hands) link_ai_set(LKA_OFF);
        show_toast(cfg.hands ? (link_ping(NULL) ? "Show your hand to the camera!" : "No camera board found") : "Hand control off");
        break;
    case SET_RESCAN:
        if (!click) break;
        {
            audio_stop();
            library_scan();
            video_scan();
            pictures_scan();
            char msg[48];
            snprintf(msg, sizeof(msg), "%d songs, %d videos, %d pics", library_count(), video_count(), pictures_count());
            lib_sel = lib_top = vid_sel = vid_top = 0;
            show_toast(msg);
        }
        break;
    }
}

static void go_back(void)
{
    if (screen == SCR_LIBRARY) { screen = SCR_HOME; home_sel = 0; }
    else if (screen == SCR_VIDEOS) { screen = SCR_HOME; home_sel = 1; }
    else if (screen == SCR_SETTINGS) { screen = SCR_HOME; home_sel = 3; }
    else if (screen == SCR_PLAYER) { screen = SCR_LIBRARY; keep_visible(&lib_sel, &lib_top, library_count()); }
    else exit_to_bootmenu();   // B on the home screen = back to the home screen of the device
}

// ------------------------------------------------------------------ Bluetooth remote protocol

static void json_str(char **o, char *end, const char *s)
{
    if (*o < end) *(*o)++ = '"';
    for (; *s && *o + 2 < end; s++)
    {
        unsigned char c = *s;
        if (c == '"' || c == '\\') { *(*o)++ = '\\'; *(*o)++ = c; }
        else if (c >= 0x20) *(*o)++ = c;
    }
    if (*o < end) *(*o)++ = '"';
    **o = 0;
}

static void send_status(void)
{
    if (!remote_connected()) return;
    audio_status_t a;
    audio_get_status(&a);
    const song_t *s = library_get(a.song_index);
    char buf[420], *o = buf, *end = buf + sizeof(buf) - 4;
    const char *st = a.state == PLAYER_PLAYING ? "playing" : a.state == PLAYER_PAUSED ? "paused" :
                     a.state == PLAYER_LOADING ? "loading" : "stopped";
    o += snprintf(o, end - o, "{\"t\":\"status\",\"state\":\"%s\",\"i\":%d,\"count\":%d,\"pos\":%lu,\"len\":%lu,"
                  "\"vol\":%d,\"loop\":%d,\"shuffle\":%d,\"name\":", st, a.song_index, library_count(),
                  (unsigned long)(a.sample_rate ? a.pos_frames / a.sample_rate : 0),
                  (unsigned long)(a.sample_rate ? a.total_frames / a.sample_rate : 0), cfg.volume, cfg.loop, cfg.shuffle);
    json_str(&o, end, s ? s->name : "");
    o += snprintf(o, end - o, ",\"title\":");
    json_str(&o, end, a.title);
    o += snprintf(o, end - o, ",\"artist\":");
    json_str(&o, end, a.artist);
    o += snprintf(o, end - o, ",\"kind\":\"%s\"}", s ? library_kind_name(s->kind) : "");
    remote_send(buf);
}

static void send_list(int start, int n)
{
    if (n > 8) n = 8;
    char buf[900], *o = buf, *end = buf + sizeof(buf) - 8;
    o += snprintf(o, end - o, "{\"t\":\"list\",\"start\":%d,\"total\":%d,\"items\":[", start, library_count());
    for (int i = start; i < start + n; i++)
    {
        const song_t *s = library_get(i);
        if (!s) break;
        if (i > start && o < end) *o++ = ',';
        o += snprintf(o, end - o, "{\"i\":%d,\"k\":\"%s\",\"n\":", i, library_kind_name(s->kind));
        char name[60];
        strlcpy(name, s->name, sizeof(name));
        json_str(&o, end, name);
        if (o < end) *o++ = '}';
    }
    o += snprintf(o, end + 8 - o, "]}");
    remote_send(buf);
}

static void handle_remote_command(const char *c)
{
    int a = 0, b = 0;
    if (!strcmp(c, "status")) { /* reply below */ }
    else if (sscanf(c, "list %d %d", &a, &b) == 2) { send_list(a, b); return; }
    else if (sscanf(c, "play %d", &a) == 1) play_index(a);
    else if (!strcmp(c, "toggle")) cmd_toggle();
    else if (!strcmp(c, "stop")) audio_stop();
    else if (!strcmp(c, "next")) cmd_next();
    else if (!strcmp(c, "prev")) cmd_prev();
    else if (sscanf(c, "vol %d", &a) == 1) change_volume(a - cfg.volume);
    else if (!strcmp(c, "loop")) toggle_loop();
    else if (!strcmp(c, "shuffle")) { cfg.shuffle = !cfg.shuffle; save_settings(); }
    dirty = true;
    vTaskDelay(pdMS_TO_TICKS(30)); // let the player react before reporting
    send_status();
}

// ------------------------------------------------------------------ touch

// ------------------------------------------------------------------ PHONE LOOK (the screen stands tall)
// Boot Manager > Settings > Device look = Phone: home, the song list and Now Playing stand tall like a phone app.
// Videos, pictures and settings turn the screen wide again (like a phone does for videos).

static bool phone_look(void) { int l = sys_get(SYS_LOOK); return l == 1 || l == 2; }
static bool tall_now(void) { return lcd_height() > lcd_width(); }
#define PH_PB_Y 268
static const int pb_x_tall[5] = {28, 74, 120, 166, 212};

static void draw_home_phone(void)
{
    int W = lcd_width();
    audio_status_t a;
    audio_get_status(&a);
    gfx_clear(C_BG);
    gfx_rect(0, 0, W, 28, C_HEADER);
    gfx_circle(16, 14, 9, C_ACCENT);
    icon_note(11, 7, C_SEL_TEXT);
    gfx_text(32, 6, "MEDIA", F_BOLD, C_WHITE, 0);
    char pill[24];
    if (sd_ready) snprintf(pill, sizeof(pill), "%d songs", library_count());
    else strcpy(pill, "NO SD");
    int pw = gfx_text_width(pill, F_SMALL) + 16;
    gfx_round_rect(W - pw - 6, 5, pw, 19, 9, C_CARD2);
    gfx_text(W - pw + 2, 8, pill, F_SMALL, C_MUTED, 0);

    // the big now playing card
    bool card_sel = home_sel < 0;
    gfx_round_rect(8, 34, W - 16, 196, 16, card_sel ? C_CARD2 : C_CARD);
    const song_t *s = library_get(a.song_index);
    if (s)
    {
        draw_art(W / 2 - 55, 42, 110, s->name, a.state == PLAYER_PLAYING);
        gfx_text_center(W / 2, 156, a.state == PLAYER_PLAYING ? "NOW PLAYING" : a.state == PLAYER_PAUSED ? "PAUSED" : "LAST SONG", F_BOLD_S, C_ACCENT);
        char t[64];
        snprintf(t, sizeof(t), "%s", display_title(&a, s));
        if (gfx_text_width(t, F_BOLD) > W - 40) gfx_text(20, 172, t, F_BOLD, C_WHITE, W - 40);
        else gfx_text_center(W / 2, 172, t, F_BOLD, C_WHITE);
        gfx_text_center(W / 2, 191, a.artist[0] ? a.artist : library_kind_name(s->kind), F_SMALL, C_MUTED);
        draw_progress(20, 212, W - 80, 4, a.total_frames ? (float)a.pos_frames / a.total_frames : 0, C_ACCENT);
        gfx_circle(W - 36, 213, 15, C_ACCENT);
        if (a.state == PLAYER_PLAYING) icon_pause(W - 36, 213, 11, C_SEL_TEXT);
        else icon_play(W - 36, 213, 13, C_SEL_TEXT);
    }
    else
    {
        gfx_round_rect(W / 2 - 55, 42, 110, 110, 16, C_CARD2);
        icon_note(W / 2 - 8, 88, C_DIM);
        gfx_text_center(W / 2, 168, "Nothing playing yet", F_BOLD, C_WHITE);
        gfx_text_center(W / 2, 190, "Open Music and pick a song", F_SMALL, C_MUTED);
    }
    // the 4 tiles in one row
    static const char *items[HOME_ITEMS] = {"Music", "Videos", "Pictures", "Settings"};
    static const unsigned tile_col[HOME_ITEMS] = {0x2B6FE0, 0xE0503A, 0x28A86A, 0x5A6478};
    for (int i = 0; i < HOME_ITEMS; i++)
    {
        int x = 8 + i * 57, y = 238;
        bool sel = i == home_sel;
        if (sel) gfx_round_rect(x - 2, y - 2, 56, 66, 13, C_ACCENT);
        uint16_t bg = HEX(tile_col[i]);
        gfx_round_rect(x, y, 52, 62, 11, bg);
        int cx = x + 26, cy = y + 22;
        if (i == 0) { gfx_circle(cx - 5, cy + 6, 4, HEX(0xFFFFFF)); gfx_circle(cx + 7, cy + 4, 4, HEX(0xFFFFFF)); gfx_rect(cx - 2, cy - 9, 3, 15, HEX(0xFFFFFF)); gfx_rect(cx + 10, cy - 11, 3, 15, HEX(0xFFFFFF)); gfx_rect(cx - 2, cy - 11, 15, 3, HEX(0xFFFFFF)); }
        if (i == 1) { gfx_round_rect(cx - 12, cy - 9, 24, 18, 4, HEX(0xFFFFFF)); icon_play(cx, cy, 8, bg); }
        if (i == 2) icon_picture(cx, cy, HEX(0xFFFFFF), bg);
        if (i == 3) icon_gear(cx, cy, HEX(0xFFFFFF), bg);
        gfx_text_center(cx, y + 42, items[i], F_SMALL, HEX(0xFFFFFF));
    }
    gfx_text_center(W / 2, 306, "tap or click   -   B = back", F_SMALL, C_DIM);
    draw_toast();
}

static void draw_player_phone(void)
{
    int W = lcd_width();
    audio_status_t a;
    audio_get_status(&a);
    const song_t *s = library_get(a.song_index);
    gfx_clear(C_BG);
    char right[24] = "";
    if (s) snprintf(right, sizeof(right), "%d / %d", a.song_index + 1, library_count());
    draw_header("Playing", right, true);
    bool playing = a.state == PLAYER_PLAYING;
    if (s)
    {
        draw_art(W / 2 - 65, 34, 130, s->name, playing);
        char t[64];
        snprintf(t, sizeof(t), "%s", display_title(&a, s));
        if (gfx_text_width(t, F_BOLD) > W - 20) gfx_text(10, 170, t, F_BOLD, C_WHITE, W - 20);
        else gfx_text_center(W / 2, 170, t, F_BOLD, C_WHITE);
        gfx_text_center(W / 2, 189, a.artist[0] ? a.artist : library_kind_name(s->kind), F_SMALL, C_ACCENT);
    }
    else
    {
        gfx_round_rect(W / 2 - 65, 34, 130, 130, 16, C_CARD);
        gfx_text_center(W / 2, 176, "Nothing selected", F_BOLD, C_WHITE);
    }
    // a small spectrum
    static float bars[20];
    float band[EQ_BANDS];
    eq_bands(band);
    for (int i = 0; i < 20; i++)
    {
        float pos = i * (EQ_BANDS - 1) / 19.0f;
        int b0 = (int)pos;
        float v = playing ? band[b0] : 0;
        v *= 0.85f + (float)(esp_random() % 300) / 1000.0f;
        bars[i] = bars[i] * 0.5f + v * 0.5f;
        int h = 2 + (int)(bars[i] * 18);
        if (h > 18) h = 18;
        gfx_rect(22 + i * 10, 224 - h, 7, h, h > 13 ? C_WHITE : C_ACCENT);
    }
    // progress + times
    float frac = a.total_frames ? (float)a.pos_frames / a.total_frames : 0;
    draw_progress(14, 230, W - 28, 5, frac, C_ACCENT);
    if (a.total_frames) gfx_circle(14 + (int)((W - 28) * (frac > 1 ? 1 : frac)), 232, 5, C_WHITE);
    char t1[16], t2[20];
    fmt_time(t1, a.sample_rate ? a.pos_frames / a.sample_rate : 0);
    fmt_time(t2, a.sample_rate ? a.total_frames / a.sample_rate : 0);
    gfx_text(14, 238, t1, F_SMALL, C_MUTED, 0);
    gfx_text(W - 14 - gfx_text_width(t2, F_SMALL), 238, t2, F_SMALL, C_MUTED, 0);
    draw_seek_extras(14, 230, W - 28, 238, frac);
    // buttons
    for (int b = 0; b < 5; b++)
    {
        int cx = pb_x_tall[b], cy = PH_PB_Y;
        bool sel = player_btn == b;
        if (b == 2) { draw_play_button(cx, cy, 20, sel, playing); continue; }
        if (sel) gfx_circle(cx, cy, 16, C_CARD2);
        uint16_t fg = (b == 0 && cfg.shuffle) || (b == 4 && cfg.loop) ? C_ACCENT : C_WHITE;
        if (b == 0) icon_shuffle(cx, cy, fg);
        if (b == 1) icon_prev(cx, cy, 12, fg);
        if (b == 3) icon_next(cx, cy, 12, fg);
        if (b == 4) icon_loop(cx, cy, 14, fg, sel ? C_CARD2 : C_BG);
    }
    // volume
    bool vsel = player_btn == 5;
    gfx_round_rect(4, 296, W - 8, 20, 10, vsel ? C_CARD2 : C_BG);
    icon_speaker(12, 306, vsel ? C_WHITE : C_MUTED);
    draw_progress(30, 303, W - 70, 6, cfg.volume / 100.0f, C_ACCENT);
    gfx_circle(30 + (W - 70) * cfg.volume / 100, 306, vsel ? 6 : 4, C_WHITE);
    char v[8];
    snprintf(v, sizeof(v), "%d", cfg.volume);
    gfx_text(W - 10 - gfx_text_width(v, F_SMALL), 299, v, F_SMALL, C_MUTED, 0);
    draw_toast();
}

// taps on the tall screens; true = handled
static bool handle_tap_phone(int x, int y)
{
    int W = lcd_width();
    if (screen == SCR_HOME)
    {
        if (y >= 34 && y < 230)
        {
            audio_status_t a;
            audio_get_status(&a);
            if (a.song_index >= 0 && x > W - 60 && y > 190) cmd_toggle();
            else { home_sel = -1; open_home_item(-1); }
        }
        else if (y >= 238 && y < 300)
        {
            int i = (x - 8) / 57;
            if (i >= 0 && i < HOME_ITEMS) { home_sel = i; open_home_item(i); }
        }
        return true;
    }
    if (screen == SCR_PLAYER)
    {
        if (y < 28 && x < 90) { go_back(); return true; }
        if (y >= 42 && y < 152 && abs(x - W / 2) < 56) { visualizer(); return true; }   // the picture = visualizer
        if (y >= 222 && y < 246)
        {
            if (y >= 236 && abs(x - W / 2) < 22) cycle_speed();
            else seek_to_frac((x - 14) / (float)(W - 28));
        }
        else if (y >= PH_PB_Y - 22 && y < PH_PB_Y + 22)
        {
            for (int b = 0; b < 5; b++)
                if (abs(x - pb_x_tall[b]) < 22) { player_btn = b; press_player_button(b); }
        }
        else if (y >= 292)
        {
            int v = (x - 30) * 100 / (W - 70);
            change_volume((v < 0 ? 0 : v > 100 ? 100 : v) - cfg.volume);
            player_btn = 5;
        }
        else if (y >= 28 && y < 165) { screen = SCR_LIBRARY; keep_visible(&lib_sel, &lib_top, library_count()); }
        return true;
    }
    return false;   // the song list works with the normal code (it reads the size)
}

static void handle_tap(int x, int y)
{
    if (tall_now() && handle_tap_phone(x, y)) return;
    // the round back button in the top left corner (every screen but home)
    if (screen != SCR_HOME && y < 28 && x < 90) { go_back(); return; }
    switch (screen)
    {
    case SCR_HOME:
        if (y >= CARD_Y && y < CARD_Y + CARD_H)
        {
            audio_status_t a;
            audio_get_status(&a);
            if (a.song_index >= 0 && x > 250) cmd_toggle();      // the round play button
            else { home_sel = -1; open_home_item(-1); }
        }
        else if (y >= TILE_Y && y < TILE_Y + TILE_H)
        {
            int i = (x - 8) / (TILE_W + 2);
            if (i >= 0 && i < HOME_ITEMS) { home_sel = i; open_home_item(i); }
        }
        break;
    case SCR_LIBRARY:
        if (y >= lcd_height() - 24) { screen = SCR_PLAYER; player_btn = 2; break; }   // the mini player
        if (y >= LIST_Y && y < LIST_Y + LIST_ROWS * LIST_ROW_H)
        {
            int i = lib_top + (y - LIST_Y) / LIST_ROW_H;
            if (i < library_count()) { play_index(i); screen = SCR_PLAYER; player_btn = 2; }
        }
        break;
    case SCR_VIDEOS:
        if (y >= VID_Y && y < VID_Y + VID_ROWS * VID_ROW_H)
        {
            int i = vid_top + (y - VID_Y) / VID_ROW_H;
            if (i < video_count()) { vid_sel = i; watch_video(i); }
        }
        break;
    case SCR_PLAYER:
        if (y >= 150 && y < 182)
        {
            if (y >= 164 && abs(x - 160) < 22) cycle_speed();   // the speed pill
            else seek_to_frac((x - 10) / 300.0f);               // the time bar
        }
        else if (y >= PB_Y - 8 && y < PB_Y + 36)
        {
            for (int b = 0; b < 5; b++)
                if (abs(x - pb_x[b]) < 26) { player_btn = b; press_player_button(b); }
        }
        else if (y >= 216)
        {
            int v = (x - 30) * 100 / 248;
            change_volume((v < 0 ? 0 : v > 100 ? 100 : v) - cfg.volume);
            player_btn = 5;
        }
        else if (y >= 28 && y < 124 && x < 100) visualizer();   // tap the picture = full screen visualizer
        break;
    case SCR_SETTINGS:
        if (y >= SET_Y && y < SET_Y + SET_COUNT * SET_H)
        {
            int i = (y - SET_Y) / SET_H;
            set_sel = i;
            settings_change(x < 160 && (i == SET_SOUND || i == SET_VOLUME) ? -1 : 1, true);
        }
        break;
    }
}

// ------------------------------------------------------------------ input

void ui_handle(input_event_t ev)
{
    if (ev == EV_NONE) return;
    dirty = true;

    if (ev == EV_EXIT) { exit_to_bootmenu(); return; }
    if (ev == EV_TAP) { int x, y; input_tap_pos(&x, &y); handle_tap(x, y); return; }
    if (ev == EV_SWIPE_RIGHT) { go_back(); return; }
    if (ev == EV_SWIPE_UP || ev == EV_SWIPE_DOWN)
    {
        int d = ev == EV_SWIPE_UP ? LIST_ROWS - 1 : -(LIST_ROWS - 1);
        if (screen == SCR_LIBRARY) { lib_top += d; lib_sel += d; keep_visible(&lib_sel, &lib_top, library_count()); }
        else if (screen == SCR_VIDEOS) { d = d > 0 ? VID_ROWS - 1 : 1 - VID_ROWS; vid_top += d; vid_sel += d; keep_visible_n(&vid_sel, &vid_top, video_count(), VID_ROWS); }
        else if (screen == SCR_PLAYER) { change_volume(ev == EV_SWIPE_UP ? 10 : -10); }
        return;
    }
    if (ev == EV_SWIPE_LEFT) { if (screen == SCR_PLAYER) cmd_next(); else if (screen == SCR_HOME) open_home_item(-1); return; }
    if (ev == EV_STOP) // GPIO3 button: stop on every screen
    {
        audio_stop();
        show_toast("Stopped - 0:00");
        return;
    }
    if (ev == EV_SELECT_LONG) // hold the click = play/pause from anywhere
    {
        audio_status_t a;
        audio_get_status(&a);
        if (a.song_index >= 0) audio_toggle_pause();
        return;
    }

    // A / START / SELECT buttons work on every screen
    if (ev == EV_PLAY) { cmd_toggle(); return; }
    if (ev == EV_NEXT) { cmd_next(); show_toast("Next song"); return; }
    if (ev == EV_VOL_UP || ev == EV_VOL_DOWN)
    {
        change_volume(ev == EV_VOL_UP ? 5 : -5);   // (shows the volume flyout)
        return;
    }
    if (ev == EV_BACK) { go_back(); return; }

    switch (screen)
    {
    case SCR_HOME:
        if (ev == EV_LEFT) { if (home_sel > 0) home_sel--; else home_sel = HOME_ITEMS - 1; }
        else if (ev == EV_RIGHT) { if (home_sel < 0) home_sel = 0; else home_sel = (home_sel + 1) % HOME_ITEMS; }
        else if (ev == EV_UP) home_sel = -1;
        else if (ev == EV_DOWN) { if (home_sel < 0) home_sel = 0; }
        else if (ev == EV_SELECT) open_home_item(home_sel);
        break;

    case SCR_LIBRARY:
        if (ev == EV_UP) { if (lib_sel > 0) lib_sel--; else lib_sel = library_count() - 1; }
        else if (ev == EV_DOWN) { if (lib_sel < library_count() - 1) lib_sel++; else lib_sel = 0; }
        else if (ev == EV_LEFT) { screen = SCR_HOME; home_sel = 0; }
        else if (ev == EV_RIGHT) { screen = SCR_PLAYER; player_btn = 2; }
        else if (ev == EV_SELECT && library_count() > 0)
        {
            play_index(lib_sel);
            screen = SCR_PLAYER;
            player_btn = 2;
        }
        keep_visible(&lib_sel, &lib_top, library_count());
        break;

    case SCR_VIDEOS:
        if (ev == EV_UP) { if (vid_sel > 0) vid_sel--; else vid_sel = video_count() - 1; }
        else if (ev == EV_DOWN) { if (vid_sel < video_count() - 1) vid_sel++; else vid_sel = 0; }
        else if (ev == EV_LEFT) { screen = SCR_HOME; home_sel = 1; }
        else if (ev == EV_SELECT && video_count() > 0) watch_video(vid_sel);
        keep_visible_n(&vid_sel, &vid_top, video_count(), VID_ROWS);
        break;

    case SCR_PLAYER:
        if (player_btn == 6)
        {
            // the time bar: jump back / forward, click = speed
            if (ev == EV_LEFT) seek_by(-5000);
            else if (ev == EV_RIGHT) seek_by(5000);
            else if (ev == EV_SELECT) cycle_speed();
            else if (ev == EV_DOWN) player_btn = 2;
            else if (ev == EV_UP) { player_btn = 2; visualizer(); }   // up again = the full screen visualizer
        }
        else if (player_btn == 5)
        {
            if (ev == EV_LEFT) change_volume(-5);
            else if (ev == EV_RIGHT) change_volume(5);
            else if (ev == EV_UP || ev == EV_SELECT) player_btn = 2;
        }
        else
        {
            if (ev == EV_LEFT) player_btn = (player_btn + 4) % 5;
            else if (ev == EV_RIGHT) player_btn = (player_btn + 1) % 5;
            else if (ev == EV_DOWN) player_btn = 5;
            else if (ev == EV_UP) player_btn = 6;   // up to the time bar
            else if (ev == EV_SELECT) press_player_button(player_btn);
        }
        break;

    case SCR_SETTINGS:
        if (ev == EV_UP) set_sel = (set_sel + SET_COUNT - 1) % SET_COUNT;
        else if (ev == EV_DOWN) set_sel = (set_sel + 1) % SET_COUNT;
        else if (ev == EV_LEFT) settings_change(-1, false);
        else if (ev == EV_RIGHT) settings_change(1, false);
        else if (ev == EV_SELECT) settings_change(1, true);
        break;
    }
}

void ui_init(bool sd_ok)
{
    sd_ready = sd_ok;
    theme_load();
    unsigned c = th.accent_rgb;
    C_ACCENT = th.accent;
    C_ACCENT2 = RGB(((c >> 16) & 0xFF) / 2 + 100, ((c >> 8) & 0xFF) / 2 + 100, (c & 0xFF) / 2 + 100);
    storage_settings_load(&cfg);
    if (cfg.eq < 0 || cfg.eq >= EQ_PRESETS) cfg.eq = EQ_SPEAKER;
    cfg.volume = sys_volume();                // the volume of the whole device (home screen, Radio, games)
    audio_set_volume(cfg.volume);
    audio_set_loop(cfg.loop);
    eq_set_preset(cfg.eq);
    eq_set_mono(cfg.mono);
    if (cfg.bluetooth)
        remote_start();
    if (sd_ok) bgm_resume();
    dirty = true;
}

int ui_volume(int delta)
{
    change_volume(delta);
    return cfg.volume;
}

// test mode: "=04.mid" or "=overtime" plays the first song / video with that in its name ("=v:" = only videos)
static char want_open[64];
void devtest_open(const char *name) { snprintf(want_open, sizeof(want_open), "%s", name); }

static void open_wanted(void)
{
    const char *n = want_open;
    bool video = !strncmp(n, "v:", 2);
    if (video) n += 2;
    for (int i = 0; !video && i < library_count(); i++)
        if (strcasestr(library_get(i)->path, n))
        {
            printf("test: song %s\n", library_get(i)->path);
            want_open[0] = 0;
            screen = SCR_PLAYER;
            play_index(i);
            dirty = true;
            return;
        }
    for (int i = 0; i < video_count(); i++)
        if (strcasestr(video_name(i), n))
        {
            printf("test: video %s (%s)\n", video_name(i), video_is_mp4(i) ? "mp4" : "mjpeg");
            want_open[0] = 0;
            screen = SCR_VIDEOS;
            vid_sel = i;
            keep_visible_n(&vid_sel, &vid_top, video_count(), VID_ROWS);
            watch_video(i);
            return;
        }
    printf("test: nothing is called '%s'\n", n);
    want_open[0] = 0;
}

void ui_tick(void)
{
    if (want_open[0]) open_wanted();
    ui_background();
    hands_tick();
    if (cfg.volume != sys_volume()) { cfg.volume = sys_volume(); dirty = true; }   // (* + 2 / 8 on the keypad)
    int64_t now = now_ms();
    if (save_due && now > save_due) save_now();
    if (screen == SCR_VIDEOS) { if (video_thumbs_changed()) dirty = true; }
    else video_thumbs_want(0, -1);   // the picture helper rests
    int period = screen == SCR_PLAYER ? 50 : screen == SCR_LIBRARY ? 150 : screen == SCR_HOME ? 120 : 500;
    if (toast_until && now < toast_until + 100) period = period > 100 ? 100 : period;
    if (!dirty && now - last_draw < period)
        return;
    dirty = false;
    last_draw = now;

    // Phone look: home, songs and Now Playing stand tall; videos and settings are wide
    int want = phone_look() && (screen == SCR_HOME || screen == SCR_LIBRARY || screen == SCR_PLAYER) ? (sys_get(SYS_LOOK) == 2 ? 2 : 1) : 0;
    if (lcd_rotation() != want) lcd_set_rotation(want);
    switch (screen)
    {
    case SCR_HOME: if (tall_now()) draw_home_phone(); else draw_home(); break;
    case SCR_LIBRARY: draw_library(); break;
    case SCR_PLAYER: if (tall_now()) draw_player_phone(); else draw_player(); break;
    case SCR_VIDEOS: draw_videos(); break;
    case SCR_SETTINGS: draw_settings(); break;
    }
    lcd_flush();

    // dragging the time bar on Now Playing: show where, jump when the finger lifts
    int x, y;
    if (screen == SCR_PLAYER)
    {
        bool tall = tall_now();
        int bx = tall ? 14 : 10, bw = tall ? lcd_width() - 28 : 300, by = tall ? 230 : 158;
        bool t = input_touching(&x, &y);
        if (t && y >= by - 10 && y < by + 8) { input_touch_used(); seek_preview = (x - bx) / (float)bw; if (seek_preview < 0) seek_preview = 0; if (seek_preview > 1) seek_preview = 1; dirty = true; }
        else if (!t && seek_preview >= 0) { seek_to_frac(seek_preview); seek_preview = -1; dirty = true; }
    }
    else seek_preview = -1;
    // dragging the volume bar on Now Playing
    if (screen == SCR_PLAYER && input_touching(&x, &y) && y >= (tall_now() ? 292 : 214))
    {
        input_touch_used();
        int v = tall_now() ? (x - 30) * 100 / (lcd_width() - 70) : (x - 30) * 100 / 248;
        v = v < 0 ? 0 : v > 100 ? 100 : v;
        if (v != cfg.volume) { cfg.volume = v; audio_set_volume(v); save_settings(); dirty = true; }
    }
}

void ui_background(void)
{
    // Song ended by itself: next one (or a random one with shuffle)
    if (audio_take_finished())
    {
        audio_status_t a;
        audio_get_status(&a);
        if (cfg.autoplay && a.song_index >= 0)
        {
            int nxt = next_index(a.song_index);
            if (cfg.shuffle || nxt < library_count())
                play_index(nxt);
        }
        dirty = true;
    }

    // Bluetooth remote
    char cmd[64];
    while (remote_get_command(cmd, sizeof(cmd)))
        handle_remote_command(cmd);
    static int64_t last_status;
    static bool was_connected;
    bool conn = remote_connected();
    if (conn != was_connected) { was_connected = conn; dirty = true; }
    if (conn && now_ms() - last_status > 1000)
    {
        last_status = now_ms();
        send_status();
    }
}
