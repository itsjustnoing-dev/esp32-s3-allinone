// Text Reader: read the .txt files in /sd/texts (from the Notepad, or copied there from a computer).
// Up/Down: scroll   Left/Right: page   START: text size   B: back   Touch: top = page up, bottom = page down
#include "games.h"
#include "touch.h"
#include "ui.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <dirent.h>
#include <sys/stat.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"

#define TEXT_DIR SD_MOUNT "/texts"
#define MAX_FILES 200
#define MAX_BYTES (256 * 1024)
#define MAX_LINES 12000
#define TOP 26
#define BOT 16

typedef struct { char name[64]; int size; } entry_t;

static const font_t *const fonts[3] = {F_SMALL, F_NORMAL, F_BOLD};
static const int line_h[3] = {14, 18, 34};
static const char *size_name[3] = {"small", "normal", "BIG"};

static bool text_file(const char *n)
{
    size_t l = strlen(n);
    static const char *ext[] = {".txt", ".md", ".csv", ".log", ".ini", NULL};
    for (int i = 0; ext[i]; i++)
    {
        size_t e = strlen(ext[i]);
        if (l > e && !strcasecmp(n + l - e, ext[i])) return true;
    }
    return false;
}

static int cmp_entry(const void *a, const void *b) { return strcasecmp(((const entry_t *)a)->name, ((const entry_t *)b)->name); }

static int text_width(const char *s, int n, int size)
{
    static char tmp[256];
    if (n > 255) n = 255;
    memcpy(tmp, s, n);
    tmp[n] = 0;
    return gfx_text_width(tmp, fonts[size]) * (size == 2 ? 2 : 1);
}

// cut the text into screen lines: starts[i] = where line i begins, lens[i] = its length
static int wrap(const char *t, int len, int size, int *starts, uint16_t *lens, int maxw)
{
    int n = 0, i = 0;
    while (i < len && n < MAX_LINES)
    {
        int ls = i, end = i, j = i;
        bool cut = false;
        while (j < len && t[j] != '\n')
        {
            int k = j;                                 // the end of the word that starts at j
            while (k < len && t[k] != ' ' && t[k] != '\n') k++;
            if (text_width(t + ls, k - ls, size) > maxw)
            {
                if (end == ls)
                {
                    // one very long word: cut it where it stops fitting
                    int c = ls + 1;
                    while (c < k && text_width(t + ls, c + 1 - ls, size) <= maxw) c++;
                    while (c > ls + 1 && (t[c] & 0xC0) == 0x80) c--;
                    while (c < k && (t[c] & 0xC0) == 0x80) c++;
                    end = c;
                }
                cut = true;
                break;
            }
            end = k;
            j = k;
            while (j < len && t[j] == ' ') j++;
        }
        starts[n] = ls;
        lens[n] = (uint16_t)(end - ls);
        n++;
        if (cut) { i = end; while (i < len && t[i] == ' ') i++; }
        else { i = j; if (i < len && t[i] == '\n') i++; }
    }
    if (n == 0) { starts[0] = 0; lens[0] = 0; n = 1; }
    return n;
}

static void read_file(const char *name, int size_bytes)
{
    char path[96];
    snprintf(path, sizeof(path), TEXT_DIR "/%s", name);
    FILE *f = fopen(path, "rb");
    if (!f) { ui_message("Can't open it", name, C_RED); vTaskDelay(pdMS_TO_TICKS(1500)); return; }
    int cap = size_bytes < MAX_BYTES ? size_bytes : MAX_BYTES;
    char *raw = heap_caps_malloc(cap + 1, MALLOC_CAP_SPIRAM);
    int *starts = heap_caps_malloc(MAX_LINES * sizeof(int), MALLOC_CAP_SPIRAM);
    uint16_t *lens = heap_caps_malloc(MAX_LINES * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    if (!raw || !starts || !lens) { fclose(f); free(raw); free(starts); free(lens); return; }
    int len = fread(raw, 1, cap, f);
    fclose(f);
    // clean it up: \r out, tabs to spaces, other control characters out
    int o = 0;
    for (int i = 0; i < len; i++)
    {
        unsigned char c = raw[i];
        if (c == '\r') continue;
        if (c == '\t') c = ' ';
        if (c < 32 && c != '\n') continue;
        raw[o++] = c;
    }
    len = o;
    raw[len] = 0;
    // skip the UTF-8 "BOM" some editors put at the start
    char *t = raw;
    if (len >= 3 && (uint8_t)t[0] == 0xEF && (uint8_t)t[1] == 0xBB && (uint8_t)t[2] == 0xBF) { t += 3; len -= 3; }

    int size = score_load("reader_size", 1);
    if (size < 0 || size > 2) size = 1;
    int maxw = SCREEN_W - 22;
    ui_message("Opening...", name, C_WHITE);
    int nl = wrap(t, len, size, starts, lens, maxw);
    int top = 0;
    bool redraw = true;
    while (1)
    {
        int rows = (SCREEN_H - TOP - BOT) / line_h[size];
        int maxtop = nl - rows > 0 ? nl - rows : 0;
        if (top > maxtop) top = maxtop;
        if (top < 0) top = 0;
        if (redraw)
        {
            gfx_clear(HEX(0xF6F1E4));    // paper
            gfx_rect(0, 0, SCREEN_W, TOP - 2, C_HEADER);
            gfx_text(8, 4, name, F_BOLD, C_WHITE, SCREEN_W - 90);
            char s[32];
            int pct = maxtop ? top * 100 / maxtop : 100;
            snprintf(s, sizeof(s), "%d%%", pct);
            gfx_text(SCREEN_W - 8 - gfx_text_width(s, F_SMALL), 6, s, F_SMALL, C_ACCENT, 0);
            for (int i = 0; i < rows && top + i < nl; i++)
            {
                static char buf[256];
                int l = lens[top + i] < 255 ? lens[top + i] : 255;
                memcpy(buf, t + starts[top + i], l);
                buf[l] = 0;
                int y = TOP + 2 + i * line_h[size];
                if (size == 2) gfx_text_big(10, y, buf, fonts[size], HEX(0x2A2622), 2);
                else gfx_text(10, y, buf, fonts[size], HEX(0x2A2622), 0);
            }
            // scroll bar
            if (maxtop > 0)
            {
                int bh = SCREEN_H - TOP - BOT - 4;
                int kh = bh * rows / nl;
                if (kh < 10) kh = 10;
                int ky = TOP + 2 + (bh - kh) * top / maxtop;
                gfx_rect(SCREEN_W - 5, TOP + 2, 3, bh, HEX(0xDDD5C2));
                gfx_rect(SCREEN_W - 5, ky, 3, kh, HEX(0x9A8E78));
            }
            gfx_rect(0, SCREEN_H - BOT, SCREEN_W, BOT, HEX(0xE8E0CC));
            snprintf(s, sizeof(s), "START: size (%s)", size_name[size]);
            gfx_text(6, SCREEN_H - BOT + 1, "Up/Down: scroll  L/R: page  B: back", F_SMALL, HEX(0x6A604E), 0);
            gfx_text(SCREEN_W - 6 - gfx_text_width(s, F_SMALL), SCREEN_H - BOT + 1, s, F_SMALL, HEX(0x6A604E), 0);
            lcd_flush();
            redraw = false;
        }
        input_event_t ev = game_input();
        int tx, ty;
        if (touch_enabled() && touch_tap(&tx, &ty)) ev = ty < SCREEN_H / 2 ? EV_LEFT : EV_RIGHT;
        int old = top;
        if (ev == EV_UP) top--;
        else if (ev == EV_DOWN) top++;
        else if (ev == EV_LEFT) top -= rows - 1;
        else if (ev == EV_RIGHT) top += rows - 1;
        else if (ev == EV_SELECT_LONG)
        {
            // keep the same place in the text when the size changes
            int pos = nl ? starts[top] : 0;
            size = (size + 1) % 3;
            score_save("reader_size", size);
            ui_message("Text size", size_name[size], C_WHITE);
            nl = wrap(t, len, size, starts, lens, maxw);
            top = 0;
            while (top + 1 < nl && starts[top + 1] <= pos) top++;
            redraw = true;
            SFX_SELECT();
        }
        else if (ev == EV_STOP) break;
        if (top != old) { redraw = true; if (top < 0) top = 0; }
        if (ev == EV_NONE) vTaskDelay(pdMS_TO_TICKS(10));
    }
    free(raw); free(starts); free(lens);
}

void app_reader(void)
{
    if (!sd_mount()) { ui_message("No SD card", "Put the SD card in and try again", C_RED); vTaskDelay(pdMS_TO_TICKS(1800)); return; }
    mkdir(TEXT_DIR, 0775);
    entry_t *files = heap_caps_malloc(MAX_FILES * sizeof(entry_t), MALLOC_CAP_SPIRAM);
    if (!files) return;
    int sel = 0;
    while (1)
    {
        int count = 0;
        DIR *d = opendir(TEXT_DIR);
        if (d)
        {
            struct dirent *e;
            while ((e = readdir(d)) && count < MAX_FILES)
            {
                if (e->d_name[0] == '.' || strlen(e->d_name) >= 64 || !text_file(e->d_name)) continue;
                char path[96];
                snprintf(path, sizeof(path), TEXT_DIR "/%s", e->d_name);
                struct stat st;
                if (stat(path, &st) != 0 || S_ISDIR(st.st_mode)) continue;
                strcpy(files[count].name, e->d_name);
                files[count].size = st.st_size;
                count++;
            }
            closedir(d);
        }
        qsort(files, count, sizeof(entry_t), cmp_entry);
        if (sel >= count) sel = count - 1;
        if (sel < 0) sel = 0;
        int top = 0;
        const int ROWS = 8;
        bool back = false;
        while (1)
        {
            if (sel < top) top = sel;
            if (sel >= top + ROWS) top = sel - ROWS + 1;
            gfx_clear(C_BG);
            gfx_rect(0, 0, SCREEN_W, 26, C_HEADER);
            gfx_text(10, 5, "TEXT READER", F_BOLD, C_ACCENT, 0);
            gfx_text(SCREEN_W - 10 - gfx_text_width("/texts", F_SMALL), 7, "/texts", F_SMALL, C_DIM, 0);
            if (!count)
            {
                gfx_text_center(SCREEN_W / 2, 80, "No texts yet", F_BOLD, C_WHITE);
                gfx_text_center(SCREEN_W / 2, 108, "Write one in the Notepad, or put .txt", F_SMALL, C_MUTED);
                gfx_text_center(SCREEN_W / 2, 124, "files in the \"texts\" folder of the SD card", F_SMALL, C_MUTED);
                gfx_text_center(SCREEN_W / 2, 140, "with a computer.", F_SMALL, C_MUTED);
            }
            for (int i = 0; i < ROWS && top + i < count; i++)
            {
                int y = 32 + i * 23;
                bool s = top + i == sel;
                gfx_round_rect(8, y, SCREEN_W - 16, 21, 6, s ? C_WHITE : C_CARD);
                gfx_text(18, y + 3, files[top + i].name, F_NORMAL, s ? C_SEL_TEXT : C_WHITE, SCREEN_W - 100);
                char sz[16];
                int b = files[top + i].size;
                if (b < 1024) snprintf(sz, sizeof(sz), "%d B", b);
                else snprintf(sz, sizeof(sz), "%d KB", (b + 512) / 1024);
                gfx_text(SCREEN_W - 18 - gfx_text_width(sz, F_SMALL), y + 4, sz, F_SMALL, s ? C_SEL_TEXT : C_MUTED, 0);
            }
            gfx_text_center(SCREEN_W / 2, 222, "Click / tap: read      B: back", F_SMALL, C_DIM);
            lcd_flush();
            input_event_t ev;
            int tx = 0, ty = 0;
            bool tap = false;
            while ((ev = game_input()) == EV_NONE)
            {
                if (touch_enabled() && touch_tap(&tx, &ty)) { tap = true; break; }
                vTaskDelay(pdMS_TO_TICKS(10));
            }
            if (tap)
            {
                int i = (ty - 32) / 23;
                if (ty >= 32 && i < ROWS && top + i < count) { sel = top + i; ev = EV_SELECT; }
            }
            if (ev == EV_UP && sel > 0) { sel--; SFX_MOVE(); }
            else if (ev == EV_DOWN && sel < count - 1) { sel++; SFX_MOVE(); }
            else if (ev == EV_SELECT && count) { SFX_SELECT(); read_file(files[sel].name, files[sel].size); break; }
            else if (ev == EV_STOP) { back = true; break; }
        }
        if (back) break;
    }
    free(files);
}
