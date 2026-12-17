// Flashcards - works like the "Zoufff! Flashcards" web app (projects/flash-cards/index.html):
//   * a card you flip over (click / A)
//   * Vorige / Volgende browse the cards (joystick left / right)
//   * Juist removes the card (joystick up), Fout brings it back 3 cards later (joystick down)
//   * Richting: front -> back, back -> front or Gemengd (mixed), Schudden (shuffle + reset),
//     Bewaren (save progress on the SD card)  ->  START menu
//
// Decks are text files in /sd/flashcards (one card per line, "FRONT = BACK"):
//     title: Mission 1 - Kennismaken
//     front: Frans
//     back: Nederlands
//     [naamwoord]          <- category for the cards below it (optional)
//     un an = een jaar
#include "games.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <strings.h>
#include <ctype.h>
#include <math.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_vfs_fat.h"
#include "driver/sdspi_host.h"

#define DECK_DIR   SD_MOUNT "/flashcards"
#define SAVE_DIR   DECK_DIR "/voortgang"
#define MAX_DECKS  200
#define MAX_CARDS  500
#define MAX_FILE   (96 * 1024)
#define SAVE_MAGIC 0x46435331u   // "FCS1"

// Colors of the web app (dark mode)
#define W_BG     HEX(0x12151C)
#define W_CARD   HEX(0x1D222D)
#define W_BTN    HEX(0x252B38)
#define W_LINE   HEX(0x323A4A)
#define W_SHADOW HEX(0x0A0C10)
#define W_INK    HEX(0xEEF1F7)
#define W_MUTED  HEX(0x97A0B3)
#define W_ACCENT HEX(0x6C93FF)
#define W_GOOD     HEX(0x3ECF7E)
#define W_BAD    HEX(0xFF6B6B)
#define W_WHITE  HEX(0xFFFFFF)

// Screen layout
#define CARD_X 10
#define CARD_Y 46
#define CARD_W 300
#define CARD_H 124
#define ANIM_Y0 (CARD_Y - 3)
#define ANIM_Y1 (CARD_Y + CARD_H + 6)
#define NAV_Y   178
#define NAV_H   24
#define JUDGE_Y 206
#define JUDGE_H 30

typedef struct { char file[64]; char title[64]; int cards; int saved_total, saved_left; } deck_info_t;
typedef struct { char *front, *back, *cat; } card_t;

static deck_info_t *decks;
static int deck_count, deck_sel, deck_top;
static bool sd_mounted;

// the open deck
static char *deck_buf;
static card_t *cards;
static int card_count;
static char deck_title[64], label_front[32], label_back[32];

// study state (same idea as the web app: queue of cards still to learn + position)
static uint16_t *queue;
static int queue_len, idx, total;
static int dir;          // 0 = front -> back, 1 = back -> front, 2 = mixed
static int cur_d;        // direction used for the card on screen (0 or 1)
static bool flipped;
static bool save_on;

static uint16_t *buf_a, *buf_b;   // off-screen pictures for the animations

// ------------------------------------------------------------------ SD card

static bool mount_sd(void)
{
    if (!sd_mounted) sd_mounted = sd_mount();
    return sd_mounted;
}

// ------------------------------------------------------------------ reading deck files

// Swap a few "fancy" characters the font doesn't have for plain ones (never makes the text longer).
static void normalize_text(char *s)
{
    char *o = s;
    while (*s)
    {
        unsigned char c0 = s[0], c1 = c0 ? s[1] : 0, c2 = c1 ? s[2] : 0;
        if (c0 == 0xC5 && c1 == 0x93) { *o++ = 'o'; *o++ = 'e'; s += 2; }                 // œ
        else if (c0 == 0xC5 && c1 == 0x92) { *o++ = 'O'; *o++ = 'E'; s += 2; }            // Œ
        else if (c0 == 0xC2 && c1 == 0xA0) { *o++ = ' '; s += 2; }                        // no-break space
        else if (c0 == 0xE2 && c1 == 0x80 && (c2 == 0x98 || c2 == 0x99)) { *o++ = '\''; s += 3; } // ‘ ’
        else if (c0 == 0xE2 && c1 == 0x80 && (c2 == 0x9C || c2 == 0x9D)) { *o++ = '"'; s += 3; }  // “ ”
        else if (c0 == 0xE2 && c1 == 0x80 && (c2 == 0x93 || c2 == 0x94)) { *o++ = '-'; s += 3; }  // – —
        else if (c0 == 0xE2 && c1 == 0x80 && c2 == 0xA6) { *o++ = '.'; *o++ = '.'; *o++ = '.'; s += 3; } // …
        else if (c0 == 0xE2 && c1 == 0x86 && c2 == 0x92) { *o++ = '-'; *o++ = '>'; s += 3; }      // →
        else *o++ = *s++;
    }
    *o = 0;
}

static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t') s++;
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) *--e = 0;
    return s;
}

typedef struct { char *title; char *front; char *back; int len; } deck_meta_t;

static void meta_copy(char *dst, const char *src, int len) { if (dst) strlcpy(dst, src, len); }

// Parses the text in place. Fills meta (if not NULL) and out[] (if not NULL). Returns the card count.
static int parse_deck(char *buf, deck_meta_t *meta, card_t *out, int max)
{
    int n = 0;
    char *line = buf, *cat = "";
    if ((uint8_t)line[0] == 0xEF && (uint8_t)line[1] == 0xBB && (uint8_t)line[2] == 0xBF)
        line += 3; // UTF-8 marker that Notepad sometimes adds
    normalize_text(line);
    while (line && *line)
    {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        char *l = trim(line);
        char *eq = strchr(l, '=');
        if (*l == '#' || *l == 0)
            ;
        else if (eq)
        {
            *eq = 0;
            char *front = trim(l), *back = trim(eq + 1);
            if (*front && *back && n < max)
            {
                if (out) { out[n].front = front; out[n].back = back; out[n].cat = cat; }
                n++;
            }
        }
        else if (*l == '[' && l[strlen(l) - 1] == ']')
        {
            l[strlen(l) - 1] = 0;
            cat = trim(l + 1);
        }
        else if (meta && !strncasecmp(l, "title:", 6)) meta_copy(meta->title, trim(l + 6), meta->len);
        else if (meta && !strncasecmp(l, "front:", 6)) meta_copy(meta->front, trim(l + 6), 32);
        else if (meta && !strncasecmp(l, "back:", 5)) meta_copy(meta->back, trim(l + 5), 32);
        line = nl ? nl + 1 : NULL;
    }
    return n;
}

static char *read_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len < 0) len = 0;
    if (len > MAX_FILE) len = MAX_FILE;
    char *buf = heap_caps_malloc(len + 1, MALLOC_CAP_SPIRAM);
    if (buf)
    {
        len = fread(buf, 1, len, f);
        buf[len] = 0;
    }
    fclose(f);
    return buf;
}

// "mission2" comes before "mission10"
static int natural_cmp(const void *pa, const void *pb)
{
    const char *a = ((const deck_info_t *)pa)->file, *b = ((const deck_info_t *)pb)->file;
    while (*a && *b)
    {
        if (isdigit((unsigned char)*a) && isdigit((unsigned char)*b))
        {
            char *ea, *eb;
            long x = strtol(a, &ea, 10), y = strtol(b, &eb, 10);
            if (x != y) return x < y ? -1 : 1;
            a = ea, b = eb;
            continue;
        }
        int ca = tolower((unsigned char)*a), cb = tolower((unsigned char)*b);
        if (ca != cb) return ca - cb;
        a++, b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

static uint32_t fnv_hash(const char *s)
{
    uint32_t h = 2166136261u;
    while (*s) { h ^= (uint8_t)tolower((unsigned char)*s++); h *= 16777619u; }
    return h;
}

// ------------------------------------------------------------------ saving progress (like the web app's "Bewaren")

typedef struct { uint32_t magic; uint16_t cards, total, idx, len; } save_hdr_t;

static void save_path(char *out, int n, const char *file) { snprintf(out, n, SAVE_DIR "/%s.sav", file); }

static void save_state(void)
{
    if (!save_on || !card_count) return;
    mkdir(SAVE_DIR, 0777);
    char path[160];
    save_path(path, sizeof(path), decks[deck_sel].file);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    save_hdr_t h = {SAVE_MAGIC, card_count, total, idx, queue_len};
    fwrite(&h, sizeof(h), 1, f);
    fwrite(queue, sizeof(uint16_t), queue_len, f);
    fclose(f);
    decks[deck_sel].saved_total = total;
    decks[deck_sel].saved_left = queue_len;
}

static bool read_save_header(const char *file, save_hdr_t *h, FILE **keep)
{
    char path[160];
    save_path(path, sizeof(path), file);
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    bool ok = fread(h, sizeof(*h), 1, f) == 1 && h->magic == SAVE_MAGIC && h->len <= h->total && h->total == h->cards;
    if (ok && keep) *keep = f;
    else fclose(f);
    return ok;
}

static bool load_state(void)
{
    if (!save_on) return false;
    save_hdr_t h;
    FILE *f = NULL;
    if (!read_save_header(decks[deck_sel].file, &h, &f)) return false;
    bool ok = h.cards == card_count && fread(queue, sizeof(uint16_t), h.len, f) == h.len;
    fclose(f);
    for (int i = 0; ok && i < h.len; i++)
        if (queue[i] >= card_count) ok = false;   // the deck file changed: start over
    if (!ok) return false;
    queue_len = h.len;
    total = h.total;
    idx = h.idx < queue_len ? h.idx : 0;
    return true;
}

static int saved_count(void)
{
    int n = 0;
    for (int i = 0; i < deck_count; i++) if (decks[i].saved_total > 0) n++;
    return n;
}

static void delete_all_saves(void)
{
    DIR *dir_ = opendir(SAVE_DIR);
    if (dir_)
    {
        struct dirent *e;
        char path[300];
        while ((e = readdir(dir_)))
        {
            const char *dot = strrchr(e->d_name, '.');
            if (!dot || strcasecmp(dot, ".sav")) continue;
            snprintf(path, sizeof(path), SAVE_DIR "/%s", e->d_name);
            unlink(path);
        }
        closedir(dir_);
    }
    for (int i = 0; i < deck_count; i++) decks[i].saved_total = decks[i].saved_left = -1;
}

// ------------------------------------------------------------------ deck list

static void scan_decks(void)
{
    deck_count = 0;
    if (!decks) decks = heap_caps_calloc(MAX_DECKS, sizeof(deck_info_t), MALLOC_CAP_SPIRAM);
    DIR *d = opendir(DECK_DIR);
    if (!decks || !d) return;
    struct dirent *e;
    while ((e = readdir(d)) && deck_count < MAX_DECKS)
    {
        const char *dot = strrchr(e->d_name, '.');
        if (e->d_name[0] == '.' || !dot || strcasecmp(dot, ".txt")) continue;
        deck_info_t *di = &decks[deck_count];
        strlcpy(di->file, e->d_name, sizeof(di->file));
        snprintf(di->title, sizeof(di->title), "%.*s", (int)(dot - e->d_name), e->d_name);
        char path[300];
        snprintf(path, sizeof(path), DECK_DIR "/%s", e->d_name);
        char *buf = read_file(path);
        deck_meta_t meta = {di->title, NULL, NULL, sizeof(di->title)};
        di->cards = buf ? parse_deck(buf, &meta, NULL, MAX_CARDS) : 0;
        free(buf);
        save_hdr_t h;
        bool has = read_save_header(di->file, &h, NULL) && h.cards == di->cards;
        di->saved_total = has ? h.total : -1;
        di->saved_left = has ? h.len : -1;
        if (di->cards > 0) deck_count++;
    }
    closedir(d);
    qsort(decks, deck_count, sizeof(deck_info_t), natural_cmp);
}

static bool load_deck(int i)
{
    free(deck_buf);
    deck_buf = NULL;
    card_count = 0;
    char path[300];
    snprintf(path, sizeof(path), DECK_DIR "/%s", decks[i].file);
    deck_buf = read_file(path);
    if (!deck_buf || !cards || !queue) return false;
    strlcpy(deck_title, decks[i].title, sizeof(deck_title));
    strlcpy(label_front, "Voorkant", sizeof(label_front));
    strlcpy(label_back, "Achterkant", sizeof(label_back));
    deck_meta_t meta = {deck_title, label_front, label_back, sizeof(deck_title)};
    card_count = parse_deck(deck_buf, &meta, cards, MAX_CARDS);
    return card_count > 0;
}

// ------------------------------------------------------------------ study logic (same rules as the web app)

static void pick_direction(void)
{
    cur_d = dir == 2 ? rnd(2) : dir;   // Gemengd: each card randomly one way or the other
    flipped = false;
}

static void study_start(bool shuffle)
{
    queue_len = total = card_count;
    for (int i = 0; i < card_count; i++) queue[i] = i;
    if (shuffle)
        for (int i = card_count - 1; i > 0; i--)
        {
            int j = rnd(i + 1);
            uint16_t t = queue[i]; queue[i] = queue[j]; queue[j] = t;
        }
    idx = 0;
    pick_direction();
    save_state();
}

static void judge(bool good)
{
    if (!queue_len) return;
    uint16_t id = queue[idx];
    memmove(queue + idx, queue + idx + 1, (queue_len - idx - 1) * sizeof(uint16_t));
    queue_len--;
    if (!good)   // Fout: the card comes back 3 cards later
    {
        int pos = idx + 3 < queue_len ? idx + 3 : queue_len;
        memmove(queue + pos + 1, queue + pos, (queue_len - pos) * sizeof(uint16_t));
        queue[pos] = id;
        queue_len++;
    }
    if (idx >= queue_len) idx = 0;
    pick_direction();
    save_state();
}

// ------------------------------------------------------------------ drawing helpers

// Splits text into lines that fit max_w pixels. Returns the number of lines.
static int wrap_text(const char *text, const font_t *font, int max_w, char lines[][96], int max_lines)
{
    int n = 0;
    lines[0][0] = 0;
    const char *p = text;
    while (*p && n < max_lines)
    {
        while (*p == ' ') p++;
        const char *ws = p;
        while (*p && *p != ' ') p++;
        char word[96];
        snprintf(word, sizeof(word), "%.*s", (int)(p - ws), ws);
        if (!word[0]) break;
        char trial[200];
        snprintf(trial, sizeof(trial), "%s%s%s", lines[n], lines[n][0] ? " " : "", word);
        if (!lines[n][0] || gfx_text_width(trial, font) <= max_w)
            strlcpy(lines[n], trial, 96);
        else if (++n < max_lines)
            strlcpy(lines[n], word, 96);
    }
    return n < max_lines ? n + 1 : max_lines;
}

// Draws text centered in the box (cx, top..bottom). Short text is drawn twice as big.
static void draw_text_block(const char *text, int cx, int top, int bottom, int max_w, uint16_t color)
{
    int h = bottom - top;
    if (gfx_text_width(text, F_BOLD) * 2 <= max_w && F_BOLD->height * 2 <= h)
    {
        int w = gfx_text_width(text, F_BOLD) * 2;
        gfx_text_big(cx - w / 2, top + (h - F_BOLD->height * 2) / 2, text, F_BOLD, color, 2);
        return;
    }
    static EXT_RAM_BSS_ATTR char lines[8][96];
    const font_t *font = F_BOLD;
    int lh = font->height + 2;
    int n = wrap_text(text, font, max_w, lines, 8);
    if (n * lh > h)
    {
        font = F_SMALL;
        lh = font->height + 1;
        n = wrap_text(text, font, max_w, lines, 8);
        if (n * lh > h) n = h / lh;
    }
    int y = top + (h - n * lh) / 2;
    for (int i = 0; i < n; i++, y += lh)
    {
        int w = gfx_text_width(lines[i], font);
        gfx_text(cx - (w > max_w ? max_w : w) / 2, y, lines[i], font, color, max_w);
    }
}

// Upper case for ASCII and Latin-1 letters in UTF-8 ("Frans · naamwoord" -> "FRANS · NAAMWOORD")
static void upcase(char *s)
{
    for (unsigned char *p = (unsigned char *)s; *p; p++)
    {
        if (*p >= 'a' && *p <= 'z') *p -= 32;
        else if (p[0] == 0xC3 && p[1] >= 0xA0 && p[1] <= 0xBE && p[1] != 0xB7) { p[1] -= 0x20; p++; }
    }
}

static void thick_line(int x0, int y0, int x1, int y1, int t, uint16_t c)
{
    int steps = abs(x1 - x0) > abs(y1 - y0) ? abs(x1 - x0) : abs(y1 - y0);
    if (steps == 0) steps = 1;
    for (int i = 0; i <= steps; i++)
        gfx_rect(x0 + (x1 - x0) * i / steps - t / 2, y0 + (y1 - y0) * i / steps - t / 2, t, t, c);
}

static void icon_check(int x, int y, uint16_t c) { thick_line(x, y + 5, x + 4, y + 9, 3, c); thick_line(x + 4, y + 9, x + 11, y, 3, c); }
static void icon_cross(int x, int y, uint16_t c) { thick_line(x, y, x + 9, y + 9, 3, c); thick_line(x + 9, y, x, y + 9, 3, c); }

static void icon_floppy(int x, int y, uint16_t c, uint16_t bg)
{
    gfx_round_rect(x, y, 14, 14, 2, c);
    gfx_rect(x + 3, y + 1, 7, 4, bg);
    gfx_rect(x + 7, y + 2, 2, 2, c);
    gfx_rect(x + 3, y + 8, 8, 5, bg);
}

// "Frans → Nederlands" with a drawn arrow (the font has no arrow)
static int text_arrow(int x, int y, const char *a, const char *b, const font_t *f, uint16_t c, bool measure_only)
{
    int wa = gfx_text_width(a, f), wb = gfx_text_width(b, f);
    if (!measure_only)
    {
        gfx_text(x, y, a, f, c, 0);
        int ax = x + wa + 6, ay = y + f->height / 2;
        gfx_rect(ax, ay - 1, 10, 2, c);
        gfx_triangle(ax + 14, ay, ax + 9, ay - 4, ax + 9, ay + 4, c);
        gfx_text(ax + 20, y, b, f, c, 0);
    }
    return wa + 26 + wb;
}

static void dir_text(int d, char *a, char *b)   // which side is shown first for direction d
{
    if (d == 0) { strcpy(a, label_front); strcpy(b, label_back); }
    else { strcpy(a, label_back); strcpy(b, label_front); }
}

// ------------------------------------------------------------------ the study screen

enum { BTN_NONE = -1, BTN_PREV, BTN_NEXT, BTN_BAD, BTN_GOOD };

// What the joystick has selected (blue ring). Clicking presses it.
enum { FOC_OPT, FOC_CARD, FOC_PREV, FOC_NEXT, FOC_BAD, FOC_GOOD };
static int focus = FOC_CARD, focus_col = 1;   // focus_col: 0 = left button, 1 = right button

static void focus_ring(int x, int y, int w, int h, int r)
{
    gfx_round_rect(x - 3, y - 3, w + 6, h + 6, r + 3, W_ACCENT);
    gfx_round_rect(x - 1, y - 1, w + 2, h + 2, r + 1, W_BG);
}

static void draw_button(int x, int y, int w, int h, uint16_t bg, uint16_t fg, uint16_t border, const char *text)
{
    gfx_round_rect(x, y, w, h, 9, border);
    gfx_round_rect(x + 1, y + 1, w - 2, h - 2, 8, bg);
    if (text) gfx_text_center(x + w / 2, y + (h - F_BOLD->height) / 2 + 1, text, F_BOLD, fg);
}

// "✗ Fout (herhalen)" / "✓ Juist"
static void draw_judge(int x, bool good, bool hl)
{
    uint16_t bg = good ? (hl ? HEX(0x7FE3A9) : W_GOOD) : (hl ? HEX(0xFF9A9A) : W_BAD);
    if (focus == (good ? FOC_GOOD : FOC_BAD)) focus_ring(x, JUDGE_Y, 146, JUDGE_H, 9);
    draw_button(x, JUDGE_Y, 146, JUDGE_H, bg, W_WHITE, bg, NULL);
    const char *word = good ? "Juist" : "Fout";
    int ww = gfx_text_width(word, F_BOLD), extra = good ? 0 : 4 + gfx_text_width("(herhalen)", F_SMALL);
    int gx = x + (146 - (16 + ww + extra)) / 2;   // icon + text centered
    int ty = JUDGE_Y + (JUDGE_H - F_BOLD->height) / 2 + 1;
    if (good) icon_check(gx, JUDGE_Y + 10, W_WHITE);
    else icon_cross(gx + 1, JUDGE_Y + 10, W_WHITE);
    gfx_text(gx + 16, ty, word, F_BOLD, W_WHITE, 0);
    if (!good) gfx_text(gx + 16 + ww + 4, ty + 2, "(herhalen)", F_SMALL, W_WHITE, 0);
}

static void draw_card_face(bool back_side)
{
    int c = queue[idx];
    if (focus == FOC_CARD) focus_ring(CARD_X, CARD_Y, CARD_W, CARD_H, 16);
    else gfx_round_rect(CARD_X + 2, CARD_Y + 4, CARD_W, CARD_H, 16, W_SHADOW);
    gfx_round_rect(CARD_X, CARD_Y, CARD_W, CARD_H, 16, W_CARD);
    // question side shows the deck's front when cur_d == 0
    bool show_front = back_side ? (cur_d == 1) : (cur_d == 0);
    const char *text = show_front ? cards[c].front : cards[c].back;
    char tag[96];
    if (!back_side && cards[c].cat[0])
        snprintf(tag, sizeof(tag), "%s \xC2\xB7 %s", show_front ? label_front : label_back, cards[c].cat);
    else
        snprintf(tag, sizeof(tag), "%s", show_front ? label_front : label_back);
    upcase(tag);
    gfx_text(CARD_X + 16, CARD_Y + 10, tag, F_BOLD_S, W_MUTED, CARD_W - 32);
    if (back_side)
        draw_text_block(text, SCREEN_W / 2, CARD_Y + 26, CARD_Y + CARD_H - 10, CARD_W - 32, W_INK);
    else
    {
        draw_text_block(text, SCREEN_W / 2, CARD_Y + 26, CARD_Y + CARD_H - 24, CARD_W - 32, W_INK);
        gfx_text_center(SCREEN_W / 2, CARD_Y + CARD_H - 20, "klik om om te draaien", F_SMALL, W_MUTED);
    }
}

static void draw_study(bool back_side, int hl)
{
    gfx_clear(W_BG);
    // title, "Bewaren" indicator and the Opties button (the web app's top bar)
    gfx_text(10, 3, deck_title, F_BOLD, W_INK, 206);
    icon_floppy(224, 4, save_on ? W_ACCENT : W_LINE, W_BG);
    if (focus == FOC_OPT) focus_ring(244, 2, 66, 18, 7);
    gfx_round_rect(244, 2, 66, 18, 7, focus == FOC_OPT ? W_ACCENT : W_LINE);
    gfx_round_rect(245, 3, 64, 16, 6, focus == FOC_OPT ? W_ACCENT : W_BTN);
    gfx_text_center(277, 3, "Opties", F_SMALL, focus == FOC_OPT ? W_WHITE : W_INK);
    // stats line, like "12 / 34 gekend · nog 22 te oefenen"
    char stats[80];
    snprintf(stats, sizeof(stats), "%d / %d gekend \xC2\xB7 nog %d te oefenen", total - queue_len, total, queue_len);
    gfx_text_center(SCREEN_W / 2, 22, stats, F_SMALL, W_MUTED);
    // progress bar
    gfx_round_rect(10, 36, 300, 5, 2, W_LINE);
    int pw = total ? 300 * (total - queue_len) / total : 0;
    if (pw >= 5) gfx_round_rect(10, 36, pw, 5, 2, W_GOOD);

    draw_card_face(back_side);

    // Vorige / Volgende
    uint16_t hb = HEX(0x33405A);
    if (focus == FOC_PREV) focus_ring(10, NAV_Y, 146, NAV_H, 9);
    if (focus == FOC_NEXT) focus_ring(164, NAV_Y, 146, NAV_H, 9);
    draw_button(10, NAV_Y, 146, NAV_H, hl == BTN_PREV ? hb : W_BTN, W_INK, hl == BTN_PREV ? W_ACCENT : W_LINE, "Vorige");
    gfx_triangle(24, NAV_Y + 12, 31, NAV_Y + 7, 31, NAV_Y + 17, W_MUTED);
    draw_button(164, NAV_Y, 146, NAV_H, hl == BTN_NEXT ? hb : W_BTN, W_INK, hl == BTN_NEXT ? W_ACCENT : W_LINE, "Volgende");
    gfx_triangle(296, NAV_Y + 12, 289, NAV_Y + 7, 289, NAV_Y + 17, W_MUTED);
    // Fout / Juist
    draw_judge(10, false, hl == BTN_BAD);
    draw_judge(164, true, hl == BTN_GOOD);
}

static void show_study(int hl)
{
    draw_study(flipped, hl);
    game_frame();
}

static float ease(float t) { return t * t * (3 - 2 * t); }

static void render_into(uint16_t *buf, bool back_side, int hl)
{
    lcd_set_target(buf);
    draw_study(back_side, hl);
    lcd_set_target(NULL);
}

// Flip the card over: it gets thinner, turns, and grows again showing the other side.
static void animate_flip(int hl)
{
    if (!buf_a || !buf_b) { flipped = !flipped; show_study(hl); return; }
    render_into(buf_a, flipped, hl);
    flipped = !flipped;
    render_into(buf_b, flipped, hl);
    uint16_t *fb = lcd_framebuffer();
    memcpy(fb, buf_b, SCREEN_W * SCREEN_H * 2);
    lcd_flush_rows(0, ANIM_Y0);
    lcd_flush_rows(ANIM_Y1, SCREEN_H);
    const int frames = 9;
    for (int f = 1; f <= frames; f++)
    {
        float t = ease((float)f / frames);
        const uint16_t *src = t < 0.5f ? buf_a : buf_b;
        float s = fabsf(cosf(t * 3.14159265f));
        int w = (int)(CARD_W * s + 0.5f);
        int h = (int)(CARD_H * (1.0f - 0.08f * sinf(t * 3.14159265f)));
        int x0 = CARD_X + (CARD_W - w) / 2, y0 = CARD_Y + (CARD_H - h) / 2;
        for (int y = ANIM_Y0; y < ANIM_Y1; y++)
            for (int x = 0; x < SCREEN_W; x++) fb[y * SCREEN_W + x] = W_BG;
        if (f == frames) // last frame: the real picture, with its shadow
            memcpy(fb + ANIM_Y0 * SCREEN_W, buf_b + ANIM_Y0 * SCREEN_W, (ANIM_Y1 - ANIM_Y0) * SCREEN_W * 2);
        else if (w >= 2)
            for (int y = 0; y < h; y++)
            {
                const uint16_t *srow = src + (CARD_Y + y * CARD_H / h) * SCREEN_W + CARD_X;
                uint16_t *drow = fb + (y0 + y) * SCREEN_W + x0;
                for (int x = 0; x < w; x++) drow[x] = srow[x * CARD_W / w];
            }
        lcd_flush_rows(ANIM_Y0, ANIM_Y1);
    }
}

// Slide to another card: way = +1 new card comes in from the right, -1 from the left.
static void animate_slide(int way, int hl)
{
    if (!buf_a || !buf_b) { show_study(hl); return; }
    // buf_a must already hold the old picture
    render_into(buf_b, flipped, hl);
    uint16_t *fb = lcd_framebuffer();
    memcpy(fb, buf_b, SCREEN_W * SCREEN_H * 2);
    lcd_flush_rows(0, ANIM_Y0);
    lcd_flush_rows(ANIM_Y1, SCREEN_H);
    const int frames = 7;
    for (int f = 1; f <= frames; f++)
    {
        int off = (int)(ease((float)f / frames) * SCREEN_W);
        for (int y = ANIM_Y0; y < ANIM_Y1; y++)
        {
            uint16_t *d = fb + y * SCREEN_W;
            const uint16_t *ra = buf_a + y * SCREEN_W, *rb = buf_b + y * SCREEN_W;
            for (int x = 0; x < SCREEN_W; x++)
            {
                int xa = x + way * off, xb = xa - way * SCREEN_W;
                d[x] = (xa >= 0 && xa < SCREEN_W) ? ra[xa] : (xb >= 0 && xb < SCREEN_W) ? rb[xb] : W_BG;
            }
        }
        lcd_flush_rows(ANIM_Y0, ANIM_Y1);
    }
}

// ------------------------------------------------------------------ "Bravo! Alles gekend!"

typedef enum { DONE_AGAIN, DONE_LIST } done_t;

static done_t done_screen(void)
{
    static const uint16_t colors[] = {HEX(0xFF6B6B), HEX(0x3ECF7E), HEX(0x6C93FF), HEX(0xFFD166), HEX(0xC792EA), HEX(0xFF9F43)};
    struct { float x, y, vy; int c, w; } bits[40];
    for (int i = 0; i < 40; i++)
    {
        bits[i].x = rnd(SCREEN_W);
        bits[i].y = -rnd(160);
        bits[i].vy = 2 + rnd(30) / 10.0f;
        bits[i].c = rnd(6);
        bits[i].w = 3 + rnd(4);
    }
    sfx_play(SFX_WIN);
    int sel = 0;
    int64_t t0 = millis();
    while (1)
    {
        bool falling = millis() - t0 < 1800;
        gfx_clear(W_BG);
        gfx_text(10, 3, deck_title, F_BOLD, W_INK, 290);
        char stats[48];
        snprintf(stats, sizeof(stats), "%d / %d gekend", total, total);
        gfx_text_center(SCREEN_W / 2, 22, stats, F_SMALL, W_MUTED);
        gfx_round_rect(10, 36, 300, 5, 2, W_GOOD);
        for (int i = 0; i < 40; i++)
        {
            if (falling) bits[i].y += bits[i].vy;
            if (bits[i].y > -8) gfx_rect((int)bits[i].x, (int)bits[i].y, bits[i].w, bits[i].w + 2, colors[bits[i].c]);
        }
        gfx_text_center(SCREEN_W / 2, 64, "Bravo!", F_BOLD, W_GOOD);
        int w = gfx_text_width("Alles gekend!", F_BOLD) * 2;
        gfx_text_big(SCREEN_W / 2 - w / 2, 84, "Alles gekend!", F_BOLD, W_INK, 2);
        gfx_text_center(SCREEN_W / 2, 124, "Je hebt alle kaartjes van deze mission goed.", F_SMALL, W_MUTED);
        static const char *items[] = {"Opnieuw beginnen", "Andere mission"};
        for (int i = 0; i < 2; i++)
        {
            int y = 152 + i * 34;
            bool s = i == sel;
            gfx_round_rect(70, y, 180, 28, 9, s ? W_ACCENT : W_LINE);
            gfx_round_rect(71, y + 1, 178, 26, 8, s ? W_ACCENT : W_BTN);
            gfx_text_center(SCREEN_W / 2, y + 6, items[i], F_BOLD, s ? W_WHITE : W_INK);
        }
        game_frame();
        input_event_t ev = game_input();
        if (millis() - t0 < 500) ev = EV_NONE; // don't skip it by accident
        if (ev == EV_UP || ev == EV_DOWN) { sel ^= 1; SFX_MOVE(); }
        else if (ev == EV_SELECT) { SFX_SELECT(); return sel ? DONE_LIST : DONE_AGAIN; }
        else if (ev == EV_STOP) return DONE_LIST;
        vTaskDelay(pdMS_TO_TICKS(falling ? 5 : 20));
    }
}

// ------------------------------------------------------------------ START menu (the web app's top bar)

typedef enum { MENU_CLOSE, MENU_LIST } menu_t;

static menu_t options_menu(void)
{
    // keep the study picture to draw the menu over it
    if (buf_a) render_into(buf_a, flipped, BTN_NONE);
    int sel = 0;
    int64_t confirm_until = 0;    // "Voortgang weg?" asks for a second click within 4 s
    int confirm_item = -1;
    int old_dir = dir;
    SFX_SELECT();
    while (1)
    {
        if (buf_a) memcpy(lcd_framebuffer(), buf_a, SCREEN_W * SCREEN_H * 2);
        else gfx_clear(W_BG);
        if (confirm_item >= 0 && millis() > confirm_until) confirm_item = -1;

        gfx_round_rect(28, 26, 264, 196, 14, W_ACCENT);
        gfx_round_rect(30, 28, 260, 192, 13, W_CARD);
        gfx_text_center(SCREEN_W / 2, 36, "Opties", F_BOLD, W_INK);
        const int n = 5;
        for (int i = 0; i < n; i++)
        {
            int y = 60 + i * 31;
            bool s = i == sel, warn = i == confirm_item;
            uint16_t bg = warn ? W_BAD : s ? W_ACCENT : W_BTN, fg = (warn || s) ? W_WHITE : W_INK;
            gfx_round_rect(42, y, 236, 26, 8, bg);
            char a[32], b[32], line[64];
            switch (i)
            {
            case 0:
                if (dir == 2) gfx_text_center(SCREEN_W / 2, y + 5, "Gemengd (Mixed)", F_NORMAL, fg);
                else
                {
                    dir_text(dir, a, b);
                    int w = text_arrow(0, 0, a, b, F_NORMAL, fg, true);
                    text_arrow(SCREEN_W / 2 - w / 2, y + 5, a, b, F_NORMAL, fg, false);
                }
                break;
            case 1:
                gfx_text_center(SCREEN_W / 2, y + 5, warn ? "Voortgang weg? Klik nog eens" : "Schudden (opnieuw)", F_NORMAL, fg);
                break;
            case 2:
                if (warn) snprintf(line, sizeof(line), "Alles wissen? Klik nog eens");
                else snprintf(line, sizeof(line), "Bewaren: %s", save_on ? "aan" : "uit");
                gfx_text_center(SCREEN_W / 2 + (warn ? 0 : 10), y + 5, line, F_NORMAL, fg);
                if (!warn) icon_floppy(SCREEN_W / 2 - gfx_text_width(line, F_NORMAL) / 2 - 12, y + 6, save_on ? (s ? W_WHITE : W_ACCENT) : W_MUTED, bg);
                break;
            case 3: gfx_text_center(SCREEN_W / 2, y + 5, "Andere mission", F_NORMAL, fg); break;
            case 4: gfx_text_center(SCREEN_W / 2, y + 5, "Verder oefenen", F_NORMAL, fg); break;
            }
        }
        gfx_text_center(SCREEN_W / 2, 220 - 16, "B of #: sluiten", F_SMALL, W_MUTED);
        game_frame();

        input_event_t ev = game_input();
        if (ev == EV_UP) { sel = (sel + n - 1) % n; confirm_item = -1; SFX_MOVE(); }
        else if (ev == EV_DOWN) { sel = (sel + 1) % n; confirm_item = -1; SFX_MOVE(); }
        else if (sel == 0 && ev == EV_SELECT) // click: next direction
        {
            dir = (dir + 1) % 3;
            score_save("fc_dir", dir);
            SFX_MOVE();
        }
        else if (ev == EV_SELECT && sel == 1)
        {
            if (total - queue_len > 0 && confirm_item != 1) { confirm_item = 1; confirm_until = millis() + 4000; SFX_HIT(); }
            else { study_start(true); SFX_SELECT(); return MENU_CLOSE; }
        }
        else if (ev == EV_SELECT && sel == 2)
        {
            if (save_on && saved_count() > 0 && confirm_item != 2) { confirm_item = 2; confirm_until = millis() + 4000; SFX_HIT(); }
            else
            {
                save_on = !save_on;
                score_save("fc_save", save_on);
                if (!save_on) delete_all_saves();   // niet bewaren = ook niets bijhouden
                else save_state();
                confirm_item = -1;
                SFX_SELECT();
            }
        }
        else if (ev == EV_SELECT && sel == 3) { SFX_SELECT(); return MENU_LIST; }
        else if ((ev == EV_SELECT && sel == 4) || ev == EV_STOP || ev == EV_SELECT_LONG)
        {
            if (dir != old_dir) pick_direction(); // new direction: show the card from its new first side
            return MENU_CLOSE;
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

// ------------------------------------------------------------------ study loop

// Returns when the player wants the mission list again.
static void study(void)
{
    if (!load_state()) study_start(false);
    pick_direction();
    int hl = BTN_NONE;
    int64_t hl_until = 0;
    focus = FOC_CARD;
    show_study(hl);
    while (1)
    {
        if (queue_len == 0)
        {
            if (done_screen() == DONE_LIST) return;
            study_start(false);
            show_study(BTN_NONE);
            continue;
        }
        if (hl != BTN_NONE && millis() > hl_until) { hl = BTN_NONE; show_study(hl); }

        input_event_t ev = game_input();
        if (ev == EV_NONE || ev == EV_OPTION) { if (ev == EV_OPTION) show_study(hl); vTaskDelay(pdMS_TO_TICKS(10)); continue; }

        // ---- joystick: only moves the blue ring
        //   [Opties]
        //   [  card  ]
        //   [Vorige ] [Volgende]
        //   [Fout   ] [Juist   ]
        int old_focus = focus;
        if (ev == EV_UP)
        {
            if (focus >= FOC_BAD) focus = FOC_PREV + focus_col;
            else if (focus >= FOC_PREV) focus = FOC_CARD;
            else focus = FOC_OPT;
        }
        else if (ev == EV_DOWN)
        {
            if (focus == FOC_OPT) focus = FOC_CARD;
            else if (focus == FOC_CARD) focus = FOC_PREV + focus_col;
            else if (focus <= FOC_NEXT) focus = FOC_BAD + focus_col;
        }
        else if ((ev == EV_LEFT || ev == EV_RIGHT) && focus >= FOC_PREV)
        {
            focus_col = ev == EV_RIGHT;
            focus = (focus >= FOC_BAD ? FOC_BAD : FOC_PREV) + focus_col;
        }
        if (focus != old_focus) { SFX_MOVE(); show_study(hl); continue; }

        // ---- click (joystick or A): press what is selected
        if (ev == EV_SELECT && focus == FOC_CARD) { SFX_SELECT(); animate_flip(hl); }
        else if (ev == EV_SELECT && (focus == FOC_PREV || focus == FOC_NEXT))
        {
            int way = focus == FOC_NEXT ? 1 : -1;
            hl = way > 0 ? BTN_NEXT : BTN_PREV;
            hl_until = millis() + 160;
            if (buf_a) render_into(buf_a, flipped, BTN_NONE);
            idx = (idx + way + queue_len) % queue_len;
            pick_direction();
            save_state();
            SFX_MOVE();
            animate_slide(way, hl);
        }
        else if (ev == EV_SELECT && (focus == FOC_GOOD || focus == FOC_BAD))
        {
            bool good = focus == FOC_GOOD;
            hl = good ? BTN_GOOD : BTN_BAD;
            hl_until = millis() + 220;
            if (buf_a) render_into(buf_a, flipped, BTN_NONE);
            if (good) SFX_POINT(); else SFX_HIT();
            judge(good);
            if (queue_len) animate_slide(1, hl);
        }
        else if ((ev == EV_SELECT && focus == FOC_OPT) || ev == EV_SELECT_LONG)
        {
            if (options_menu() == MENU_LIST) return;
            show_study(BTN_NONE);
        }
        else if (ev == EV_STOP)
            return; // B / GPIO3: back to the missions (progress stays saved)
    }
}

// ------------------------------------------------------------------ mission list

#define ROWS 6
#define ROW_H 31

static void message(const char *line1, const char *line2)
{
    gfx_clear(W_BG);
    gfx_text(10, 3, "Flashcards", F_BOLD, W_INK, 0);
    gfx_text_center(SCREEN_W / 2, 90, line1, F_BOLD, W_INK);
    if (line2) draw_text_block(line2, SCREEN_W / 2, 112, 170, 290, W_MUTED);
    gfx_text_center(SCREEN_W / 2, 222, "Klik of B: terug", F_SMALL, W_MUTED);
    game_frame();
    while (1)
    {
        input_event_t ev = game_input();
        if (ev == EV_SELECT || ev == EV_STOP || ev == EV_LEFT) return;
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

static void draw_list(void)
{
    gfx_clear(W_BG);
    gfx_text(10, 3, "Flashcards", F_BOLD, W_INK, 0);
    icon_floppy(296, 4, save_on ? W_ACCENT : W_LINE, W_BG);
    char right[24];
    snprintf(right, sizeof(right), "%d lijsten", deck_count);
    gfx_text(288 - gfx_text_width(right, F_SMALL), 6, right, F_SMALL, W_MUTED, 0);
    if (deck_sel < deck_top) deck_top = deck_sel;
    if (deck_sel >= deck_top + ROWS) deck_top = deck_sel - ROWS + 1;
    for (int r = 0; r < ROWS && deck_top + r < deck_count; r++)
    {
        int i = deck_top + r, y = 26 + r * ROW_H;
        const deck_info_t *d = &decks[i];
        bool s = i == deck_sel;
        gfx_round_rect(8, y, 296, ROW_H - 4, 9, s ? W_ACCENT : W_LINE);
        gfx_round_rect(9, y + 1, 294, ROW_H - 6, 8, s ? W_ACCENT : W_CARD);
        uint16_t fg = s ? W_WHITE : W_INK;
        char info[24];
        bool has = d->saved_total > 0;
        if (has && d->saved_left == 0) info[0] = 0;
        else if (has) snprintf(info, sizeof(info), "%d/%d", d->saved_total - d->saved_left, d->saved_total);
        else snprintf(info, sizeof(info), "%d kaartjes", d->cards);
        int iw = info[0] ? gfx_text_width(info, F_SMALL) : 14;
        gfx_text(18, y + 4, d->title, F_NORMAL, fg, 268 - iw - 18);
        if (has && d->saved_left == 0) icon_check(282, y + 8, s ? W_WHITE : W_GOOD);
        else gfx_text(294 - iw, y + 6, info, F_SMALL, s ? W_WHITE : W_MUTED, 0);
        if (has) // small progress bar under the title
        {
            gfx_rect(18, y + 22, 200, 2, s ? HEX(0x9DB5FF) : W_LINE);
            gfx_rect(18, y + 22, 200 * (d->saved_total - d->saved_left) / d->saved_total, 2, s ? W_WHITE : W_GOOD);
        }
    }
    if (deck_count > ROWS)
    {
        int bar_h = 184 * ROWS / deck_count;
        int bar_y = 26 + (184 - bar_h) * deck_top / (deck_count - ROWS);
        gfx_rect(310, 26, 4, 184, W_LINE);
        gfx_rect(310, bar_y, 4, bar_h, W_ACCENT);
    }
    gfx_text_center(SCREEN_W / 2, 222, "Klik: oefenen    B: terug naar Games", F_SMALL, W_MUTED);
    game_frame();
}

void game_flashcards(void)
{
    gfx_clear(W_BG);
    gfx_text_center(SCREEN_W / 2, 110, "SD-kaart lezen...", F_NORMAL, W_MUTED);
    game_frame();
    if (!cards) cards = heap_caps_malloc(MAX_CARDS * sizeof(card_t), MALLOC_CAP_SPIRAM);
    if (!queue) queue = heap_caps_malloc(MAX_CARDS * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    if (!buf_a) buf_a = heap_caps_malloc(SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);
    if (!buf_b) buf_b = heap_caps_malloc(SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);
    dir = score_load("fc_dir", 0);
    if (dir < 0 || dir > 2) dir = 0;
    save_on = score_load("fc_save", 1);

    if (!mount_sd()) { message("Geen SD-kaart gevonden", "Steek de SD-kaart erin en probeer opnieuw."); return; }
    scan_decks();
    if (deck_count == 0)
    {
        message("Geen lijsten gevonden", "Maak een map flashcards op de SD-kaart en zet er .txt bestanden in.");
        return;
    }
    // start on the mission used last time
    int last = score_load("fc_last", 0);
    for (int i = 0; i < deck_count; i++)
        if ((int)fnv_hash(decks[i].file) == last) deck_sel = i;
    if (deck_sel >= deck_count) deck_sel = 0;

    bool dirty = true;
    while (1)
    {
        if (dirty) { draw_list(); dirty = false; }
        input_event_t ev = game_input();
        if (ev == EV_NONE) { vTaskDelay(pdMS_TO_TICKS(10)); continue; }
        dirty = true;
        if (ev == EV_UP) { deck_sel = (deck_sel + deck_count - 1) % deck_count; SFX_MOVE(); }
        else if (ev == EV_DOWN) { deck_sel = (deck_sel + 1) % deck_count; SFX_MOVE(); }
        else if (ev == EV_LEFT) { deck_sel = deck_sel >= ROWS ? deck_sel - ROWS : 0; SFX_MOVE(); }
        else if (ev == EV_RIGHT) { deck_sel = deck_sel + ROWS < deck_count ? deck_sel + ROWS : deck_count - 1; SFX_MOVE(); }
        else if (ev == EV_STOP) return;
        else if (ev == EV_SELECT)
        {
            SFX_SELECT();
            score_save("fc_last", (int)fnv_hash(decks[deck_sel].file));
            if (!load_deck(deck_sel)) message("Kan deze lijst niet lezen", decks[deck_sel].file);
            else study();
            for (int i = 0; i < 20; i++) { input_poll(); vTaskDelay(pdMS_TO_TICKS(5)); }
        }
    }
}
