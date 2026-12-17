// Notepad: type text with the on-screen keyboard and save it on the SD card (/sd/texts/mytext01.txt...).
// Touch: tap the keys, tap in the text to move the cursor.
// Joystick: move = choose a key, click/A = type it, B = delete, SELECT = Shift, START = menu.
#include "games.h"
#include "touch.h"
#include "ui.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"

#define TEXT_DIR SD_MOUNT "/texts"
#define MAXT 8000
#define TX 6
#define TY 25
#define TW 306
#define LH 16
#define TLINES 6
#define KY 123
#define KH 28
#define KP 29

static char *text;
static int len, cur;
static char fname[40];       // "" = not saved yet
static bool changed;
static int page;             // 0 letters, 1 numbers, 2 accents, 3 emoji
static bool shift, azerty;
static int top_line;

static const char *rows_qwerty[3][10] = {
    {"q", "w", "e", "r", "t", "y", "u", "i", "o", "p"},
    {"a", "s", "d", "f", "g", "h", "j", "k", "l", "'"},
    {"z", "x", "c", "v", "b", "n", "m", ",", ".", "?"}};
static const char *rows_azerty[3][10] = {
    {"a", "z", "e", "r", "t", "y", "u", "i", "o", "p"},
    {"q", "s", "d", "f", "g", "h", "j", "k", "l", "m"},
    {"w", "x", "c", "v", "b", "n", ",", ".", "'", "?"}};
static const char *rows_num[3][10] = {
    {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0"},
    {"-", "/", ":", ";", "(", ")", "_", "&", "@", "\""},
    {".", ",", "?", "!", "'", "+", "=", "*", "#", "%"}};
static const char *rows_acc[3][10] = {
    {"\xC3\xA9", "\xC3\xA8", "\xC3\xAA", "\xC3\xAB", "\xC3\xA0", "\xC3\xA2", "\xC3\xA7", "\xC3\xB9", "\xC3\xBB", "\xC3\xBC"},   // é è ê ë à â ç ù û ü
    {"\xC3\xAE", "\xC3\xAF", "\xC3\xB4", "\xC3\xB6", "\xC3\xA6", "\xC3\xB1", "\xC2\xAB", "\xC2\xBB", "\xC2\xB0", "\xC2\xBF"},   // î ï ô ö æ ñ « » ° ¿
    {"\xC3\x89", "\xC3\x88", "\xC3\x80", "\xC3\x87", "\xC3\x8A", "\xC3\x94", "\xC3\x8E", "\xC3\x9B", "\xC2\xA1", "\xC3\x9F"}};  // É È À Ç Ê Ô Î Û ¡ ß

static const char *rows_emo[3][10] = {
    {"😀", "😂", "🤣", "😊", "😍", "😎", "🤔", "😭", "😡", "😴"},
    {"👍", "👎", "👏", "🙏", "✌", "💪", "👋", "❤", "💔", "🔥"},
    {"⭐", "✨", "🎉", "🎂", "🍕", "⚽", "🎮", "🎵", "📚", "✅"}};

enum { K_SHIFT = 30, K_PAGE, K_ACC, K_SPACE, K_LEFT, K_RIGHT, K_BACK, K_ENTER, K_SAVE, K_MENU };
static const int ctl_w[8] = {36, 38, 34, 90, 26, 26, 32, 30};

static const char *key_label(int id)
{
    const char *(*rows)[10] = page == 1 ? rows_num : page == 2 ? rows_acc : page == 3 ? rows_emo : azerty ? rows_azerty : rows_qwerty;
    return rows[id / 10][id % 10];
}

// ------------------------------------------------------------------ editing

static int prev_char(int i) { if (i <= 0) return 0; i--; while (i > 0 && ((unsigned char)text[i] & 0xC0) == 0x80) i--; return i; }
static int next_char(int i) { if (i >= len) return len; i++; while (i < len && ((unsigned char)text[i] & 0xC0) == 0x80) i++; return i; }

static void insert(const char *s)
{
    int n = strlen(s);
    if (len + n >= MAXT) { SFX_HIT(); return; }
    memmove(text + cur + n, text + cur, len - cur + 1);
    memcpy(text + cur, s, n);
    len += n;
    cur += n;
    changed = true;
}

static void backspace(void)
{
    if (cur == 0) return;
    int p = prev_char(cur);
    memmove(text + p, text + cur, len - cur + 1);
    len -= cur - p;
    cur = p;
    changed = true;
}

// upper case of a key (ASCII and the Latin-1 accents)
static void upper(const char *k, char *out)
{
    strcpy(out, k);
    if (k[0] >= 'a' && k[0] <= 'z' && !k[1]) out[0] = k[0] - 32;
    else if ((unsigned char)k[0] == 0xC3 && (unsigned char)k[1] >= 0xA0 && (unsigned char)k[1] <= 0xBE && (unsigned char)k[1] != 0xB7)
        out[1] = k[1] - 0x20;
}

// ------------------------------------------------------------------ layout (wrapping)

static int *starts;
static int nlines;

static int char_w(int i, int *clen)
{
    int l = 1;
    while (i + l < len && ((unsigned char)text[i + l] & 0xC0) == 0x80) l++;
    char c[8];
    memcpy(c, text + i, l);
    c[l] = 0;
    *clen = l;
    return gfx_text_width(c, F_NORMAL);
}

static void layout(void)
{
    nlines = 0;
    int i = 0;
    while (nlines < 2000)
    {
        starts[nlines++] = i;
        if (i >= len) break;
        int w = 0, last_space = -1, j = i;
        while (j < len && text[j] != '\n')
        {
            int cl, cw = char_w(j, &cl);
            if (w + cw > TW && j > i) break;
            if (text[j] == ' ') last_space = j;
            w += cw;
            j += cl;
        }
        if (j >= len) { if (nlines < 2000) starts[nlines] = len + 1; break; }
        if (text[j] == '\n') i = j + 1;
        else if (last_space > i) i = last_space + 1;
        else i = j;
    }
    starts[nlines] = len + 1;   // end marker
}

static int line_of(int pos)
{
    int l = 0;
    while (l + 1 < nlines && starts[l + 1] <= pos) l++;
    return l;
}

static int line_end(int l)   // last byte position on that line (where the cursor can go)
{
    int e = l + 1 < nlines ? starts[l + 1] : len;
    if (e > len) e = len;
    if (l + 1 < nlines && e > starts[l] && (text[e - 1] == '\n' || text[e - 1] == ' ')) e--;
    return e;
}

static int x_of(int l, int pos)
{
    int w = 0;
    for (int i = starts[l]; i < pos && i < len;)
    {
        int cl;
        w += char_w(i, &cl);
        i += cl;
    }
    return w;
}

static int pos_at(int l, int x)
{
    int w = 0, i = starts[l], e = line_end(l);
    while (i < e)
    {
        int cl, cw = char_w(i, &cl);
        if (w + cw / 2 > x) break;
        w += cw;
        i += cl;
    }
    return i;
}

// ------------------------------------------------------------------ files

static int cmp(const void *a, const void *b) { return strcasecmp((const char *)a, (const char *)b); }

static bool save_file(void)
{
    if (!sd_mount()) { ui_message("No SD card", "Put a card in and try again.", C_RED); SFX_HIT(); vTaskDelay(pdMS_TO_TICKS(1600)); return false; }
    mkdir(TEXT_DIR, 0775);
    if (!fname[0])
    {
        struct stat st;
        char p[64];
        for (int n = 1; n < 1000; n++)
        {
            snprintf(fname, sizeof(fname), "mytext%02d.txt", n);
            snprintf(p, sizeof(p), TEXT_DIR "/%s", fname);
            if (stat(p, &st) != 0) break;
        }
    }
    char p[64];
    snprintf(p, sizeof(p), TEXT_DIR "/%s", fname);
    FILE *f = fopen(p, "wb");
    bool ok = f && fwrite(text, 1, len, f) == (size_t)len;
    if (f) ok = fclose(f) == 0 && ok;
    if (ok) { changed = false; char l[64]; snprintf(l, sizeof(l), "/texts/%s", fname); ui_message("Saved!", l, C_GREEN); sfx_play(SFX_LEVEL); }
    else { ui_message("Saving failed", "Is the SD card full?", C_RED); SFX_HIT(); }
    vTaskDelay(pdMS_TO_TICKS(1200));
    return ok;
}

static bool open_file(void)
{
    if (!sd_mount()) { ui_message("No SD card", NULL, C_RED); vTaskDelay(pdMS_TO_TICKS(1400)); return false; }
    typedef char name_t[40];
    name_t *names = heap_caps_malloc(150 * sizeof(name_t), MALLOC_CAP_SPIRAM);
    if (!names) return false;
    int count = 0;
    DIR *d = opendir(TEXT_DIR);
    if (d)
    {
        struct dirent *e;
        while ((e = readdir(d)) && count < 150)
        {
            size_t l = strlen(e->d_name);
            if (l > 4 && l < 39 && !strcasecmp(e->d_name + l - 4, ".txt")) strcpy(names[count++], e->d_name);
        }
        closedir(d);
    }
    qsort(names, count, sizeof(name_t), cmp);
    bool loaded = false;
    if (!count) { ui_message("No texts yet", "Save one first (or put .txt in /texts)", C_YELLOW); vTaskDelay(pdMS_TO_TICKS(1800)); free(names); return false; }
    int sel = count - 1, top = 0, tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        if (sel < top) top = sel;
        if (sel >= top + 8) top = sel - 7;
        gfx_clear(C_BG);
        gfx_rect(0, 0, SCREEN_W, 24, C_HEADER);
        gfx_text(8, 4, "OPEN A TEXT", F_BOLD, C_ACCENT, 0);
        for (int i = 0; i < 8 && top + i < count; i++)
        {
            bool s = top + i == sel;
            gfx_round_rect(8, 30 + i * 23, SCREEN_W - 16, 21, 6, s ? C_WHITE : C_CARD);
            gfx_text(18, 32 + i * 23, names[top + i], F_NORMAL, s ? C_SEL_TEXT : C_WHITE, 0);
        }
        gfx_text_center(SCREEN_W / 2, 222, "Click / tap: open    B: back", F_SMALL, C_DIM);
        lcd_flush();
        int pick = -1;
        input_event_t ev = input_poll();
        if (ev == EV_EXIT) exit_to_bootmenu();
        if (ev == EV_UP && sel > 0) sel--;
        else if (ev == EV_DOWN && sel < count - 1) sel++;
        else if (ev == EV_SELECT) pick = sel;
        else if (ev == EV_STOP) break;
        if (touch_tap(&tx, &ty) && ty >= 30 && ty < 30 + 8 * 23 && top + (ty - 30) / 23 < count) pick = top + (ty - 30) / 23;
        if (pick >= 0)
        {
            char p[64];
            snprintf(p, sizeof(p), TEXT_DIR "/%s", names[pick]);
            FILE *f = fopen(p, "rb");
            if (f)
            {
                int n = fread(text, 1, MAXT - 1, f);
                fclose(f);
                int o = 0;
                for (int i = 0; i < n; i++) if (text[i] != '\r' && text[i] != 0) text[o++] = text[i] == '\t' ? ' ' : text[i];
                text[o] = 0;
                len = o;
                cur = len;
                snprintf(fname, sizeof(fname), "%s", names[pick]);
                changed = false;
                loaded = true;
            }
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
    free(names);
    return loaded;
}

// returns true = leave the Notepad
static bool menu(void)
{
    static EXT_RAM_BSS_ATTR ui_t u;
    ui_clear(&u);
    for (int i = 0; i < 6; i++) ui_add(&u, 40, 30 + i * 32, 240, 28, i);
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        static const char *items[6] = {"Save", "Save as a new file", "Open", "New (empty page)", "", "Exit"};
        gfx_clear(C_BG);
        gfx_text(10, 6, "NOTEPAD MENU", F_BOLD, C_ACCENT, 0);
        for (int i = 0; i < 6; i++)
        {
            const char *l = i == 4 ? (azerty ? "Keyboard: AZERTY" : "Keyboard: QWERTY") : items[i];
            gfx_round_rect(40, 30 + i * 32, 240, 28, 8, i == 5 ? HEX(0x8A3434) : C_CARD2);
            gfx_text_center(SCREEN_W / 2, 35 + i * 32, l, F_NORMAL, C_WHITE);
        }
        ui_focus_frame(&u, C_YELLOW);
        lcd_flush();
        int act = -1;
        input_event_t ev = input_poll();
        if (ev == EV_EXIT) exit_to_bootmenu();
        if (ev == EV_UP || ev == EV_DOWN) ui_nav(&u, ev);
        else if (ev == EV_SELECT) act = ui_focus_id(&u);
        else if (ev == EV_STOP || ev == EV_SELECT_LONG) return false;
        if (touch_tap(&tx, &ty)) act = ui_hit(&u, tx, ty);
        static const char *ans[] = {"Save", "Don't save", "Cancel"};
        switch (act)
        {
        case 0: save_file(); return false;
        case 1: fname[0] = 0; save_file(); return false;
        case 2:
        case 3:
            if (changed)
            {
                int a = ui_ask("Save this text first?", NULL, ans, 3);
                if (a < 0 || a == 2) break;
                if (a == 0 && !save_file()) break;
            }
            if (act == 2) open_file();
            else { len = cur = 0; text[0] = 0; fname[0] = 0; changed = false; }
            return false;
        case 4: azerty = !azerty; score_save("azerty", azerty); break;
        case 5:
            if (changed)
            {
                int a = ui_ask("Save your text?", "Otherwise it's gone.", ans, 3);
                if (a < 0 || a == 2) break;
                if (a == 0 && !save_file()) break;
            }
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

// ------------------------------------------------------------------ screen

static void build(ui_t *u)
{
    ui_clear(u);
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 10; c++) ui_add(u, c * 32, KY + r * KP, 31, KH, r * 10 + c);
    int x = 1;
    for (int i = 0; i < 8; i++) { ui_add(u, x, KY + 3 * KP, ctl_w[i], KH, K_SHIFT + i); x += ctl_w[i] + 1; }
    ui_add(u, 214, 1, 48, 21, K_SAVE);
    ui_add(u, 266, 1, 52, 21, K_MENU);
}

static void draw(ui_t *u, bool focus)
{
    gfx_clear(C_BG);
    gfx_rect(0, 0, SCREEN_W, 23, C_HEADER);
    char t[64];
    snprintf(t, sizeof(t), "%s%s", fname[0] ? fname : "new text", changed ? " *" : "");
    gfx_text(6, 4, t, F_BOLD_S, C_ACCENT, 200);
    gfx_round_rect(214, 1, 48, 21, 6, C_GREEN);
    gfx_text_center(238, 5, "Save", F_BOLD_S, C_SEL_TEXT);
    gfx_round_rect(266, 1, 52, 21, 6, C_CARD2);
    gfx_text_center(292, 5, "Menu", F_BOLD_S, C_WHITE);

    // the text
    int cl = line_of(cur);
    if (cl < top_line) top_line = cl;
    if (cl >= top_line + TLINES) top_line = cl - TLINES + 1;
    gfx_rect(0, TY - 1, SCREEN_W, TLINES * LH + 2, HEX(0xF7F4EA));
    for (int l = 0; l < TLINES && top_line + l < nlines; l++)
    {
        int li = top_line + l, s = starts[li], e = line_end(li);
        if (s > len) break;
        char buf[200];
        int n = e - s < (int)sizeof(buf) - 1 ? e - s : (int)sizeof(buf) - 1;
        if (n < 0) n = 0;
        memcpy(buf, text + s, n);
        buf[n] = 0;
        gfx_text(TX, TY + l * LH, buf, F_NORMAL, HEX(0x1B1B1B), 0);
    }
    if (len == 0) gfx_text(TX, TY, "Start typing...", F_NORMAL, HEX(0xA8A49A), 0);
    gfx_rect(TX + x_of(cl, cur), TY + (cl - top_line) * LH, 2, LH - 1, C_RED);
    if (nlines > TLINES)
    {
        int bh = TLINES * LH * TLINES / nlines;
        gfx_rect(SCREEN_W - 3, TY + (TLINES * LH - bh) * top_line / (nlines - TLINES > 0 ? nlines - TLINES : 1), 2, bh, C_DIM);
    }

    // the keyboard
    gfx_rect(0, KY - 1, SCREEN_W, SCREEN_H - KY + 1, HEX(0x0B1624));
    for (int i = 0; i < u->n; i++)
    {
        ui_btn_t *b = &u->b[i];
        if (b->id >= K_SAVE) continue;
        char lab[8];
        uint16_t bg = C_CARD2, fg = C_WHITE;
        if (b->id < 30)
        {
            const char *k = key_label(b->id);
            if (shift && page != 1 && page != 3) upper(k, lab); else strcpy(lab, k);
        }
        else
        {
            static const char *cl2[8] = {"Shift", "?123", "\xC3\xA0\xC3\xA9", "space", "<", ">", "Del", "Enter"};
            strcpy(lab, cl2[b->id - K_SHIFT]);
            if (b->id == K_PAGE && page == 1) strcpy(lab, "ABC");
            if (b->id == K_ACC && page == 2) strcpy(lab, "😀");   // next: the emoji page
            if (b->id == K_ACC && page == 3) strcpy(lab, "ABC");
            bg = C_DIM;
            if (b->id == K_SHIFT && shift) { bg = C_WHITE; fg = C_SEL_TEXT; }
            if ((b->id == K_PAGE && page == 1) || (b->id == K_ACC && page >= 2)) { bg = C_ACCENT; fg = C_SEL_TEXT; }
            if (b->id == K_ENTER) { bg = C_BLUE; fg = C_SEL_TEXT; }
            if (b->id == K_BACK) bg = HEX(0x8A3434);
        }
        gfx_round_rect(b->x, b->y, b->w, b->h, 5, bg);
        gfx_text_center(b->x + b->w / 2, b->y + (b->h - 15) / 2, lab, b->id < 30 ? F_NORMAL : F_SMALL, fg);
    }
    if (focus) ui_focus_frame(u, C_YELLOW);
    lcd_flush();
}

void app_notes(void)
{
    if (!text) text = heap_caps_malloc(MAXT + 8, MALLOC_CAP_SPIRAM);
    if (!starts) starts = heap_caps_malloc(2002 * sizeof(int), MALLOC_CAP_SPIRAM);
    if (!text || !starts) return;
    static bool first = true;
    if (first) { text[0] = 0; len = cur = 0; first = false; }
    azerty = score_load("azerty", 0);
    static EXT_RAM_BSS_ATTR ui_t u;
    build(&u);
    ui_focus(&u, 0);
    bool focus = !touch_enabled();
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    layout();
    while (1)
    {
        draw(&u, focus);
        int act = -1;
        input_event_t ev = input_poll();
        if (ev == EV_EXIT) exit_to_bootmenu();
        if (ev >= EV_UP && ev <= EV_RIGHT) { ui_nav(&u, ev); focus = true; }
        else if (ev == EV_SELECT) { act = ui_focus_id(&u); focus = true; }
        else if (ev == EV_STOP) act = K_BACK;
        else if (ev == EV_OPTION) act = K_SHIFT;
        else if (ev == EV_SELECT_LONG && !input_click_held()) act = K_MENU;
        if (touch_tap(&tx, &ty))
        {
            focus = false;
            if (ty >= TY && ty < TY + TLINES * LH)   // tap in the text: put the cursor there
            {
                int l = top_line + (ty - TY) / LH;
                if (l >= nlines) l = nlines - 1;
                cur = pos_at(l, tx - TX);
            }
            else act = ui_hit(&u, tx, ty);
        }
        if (act < 0) { vTaskDelay(pdMS_TO_TICKS(8)); continue; }
        if (act < 30)
        {
            char lab[8];
            if (shift && page != 1 && page != 3) upper(key_label(act), lab); else strcpy(lab, key_label(act));
            insert(lab);
            if (shift) shift = false;
        }
        else switch (act)
        {
        case K_SHIFT: shift = !shift; break;
        case K_PAGE: page = page == 1 ? 0 : 1; break;
        case K_ACC: page = page == 2 ? 3 : page == 3 ? 0 : 2; break;   // accents -> emoji -> letters
        case K_SPACE: insert(" "); break;
        case K_LEFT: cur = prev_char(cur); break;
        case K_RIGHT: cur = next_char(cur); break;
        case K_BACK: backspace(); break;
        case K_ENTER: insert("\n"); break;
        case K_SAVE: save_file(); break;
        case K_MENU: if (menu()) return; break;
        }
        layout();
        vTaskDelay(pdMS_TO_TICKS(8));
    }
}
