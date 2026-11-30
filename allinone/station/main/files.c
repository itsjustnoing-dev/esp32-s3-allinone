// File Explorer: browse the SD card (/sd) and the ESP's own flash (/flash), look inside text files,
// see file info and delete things you don't need.
#include "station.h"
#include "sfx.h"
#include "link.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <strings.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_vfs_fat.h"
#include "esp_spiffs.h"
#include "driver/sdspi_host.h"
#include "esp_heap_caps.h"

// ---------------------------------------------------------------- SD card

static bool sd_is_ok;

bool sd_mount(void)
{
    // the SD card sits in the camera board now (talked to over the link wires)
    if (link_sd("/sd", 1200)) { sd_is_ok = true; return true; }
    spi_bus_config_t bus = {
        .mosi_io_num = PIN_SD_MOSI, .miso_io_num = PIN_SD_MISO, .sclk_io_num = PIN_SD_SCK,
        .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = 4096,
    };
    if (spi_bus_initialize(SPI3_HOST, &bus, SPI_DMA_CH_AUTO) != ESP_OK) return false;
    gpio_set_pull_mode(PIN_SD_MISO, GPIO_PULLUP_ONLY);
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SPI3_HOST;
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.host_id = SPI3_HOST;
    slot.gpio_cs = PIN_SD_CS;
    esp_vfs_fat_mount_config_t mount = {.format_if_mount_failed = false, .max_files = 4};
    sdmmc_card_t *card;
    sd_is_ok = esp_vfs_fat_sdspi_mount("/sd", &host, &slot, &mount, &card) == ESP_OK;
    return sd_is_ok;
}

bool sd_ok(void) { return sd_is_ok; }

// ---------------------------------------------------------------- helpers

typedef enum { T_DIR, T_TEXT, T_AUDIO, T_IMAGE, T_VIDEO, T_OTHER } ftype_t;

static ftype_t type_of(const char *name, bool dir)
{
    if (dir) return T_DIR;
    const char *e = strrchr(name, '.');
    if (!e) return T_OTHER;
    e++;
    static const char *text[] = {"txt", "md", "csv", "json", "log", "ini", "cfg", "xml", "html", "htm", "c", "h", "py", "sav", "ps1", "defaults", NULL};
    static const char *audio[] = {"mp3", "wav", "mid", "midi", "ogg", "flac", NULL};
    static const char *image[] = {"jpg", "jpeg", "png", "gif", "bmp", NULL};
    static const char *video[] = {"mjpeg", "mp4", "avi", NULL};
    for (int i = 0; text[i]; i++) if (!strcasecmp(e, text[i])) return T_TEXT;
    for (int i = 0; audio[i]; i++) if (!strcasecmp(e, audio[i])) return T_AUDIO;
    for (int i = 0; image[i]; i++) if (!strcasecmp(e, image[i])) return T_IMAGE;
    for (int i = 0; video[i]; i++) if (!strcasecmp(e, video[i])) return T_VIDEO;
    return T_OTHER;
}

static const char *type_name(ftype_t t)
{
    static const char *n[] = {"Folder", "Text file", "Music / sound", "Picture", "Video", "File"};
    return n[t];
}

static void fmt_size(char *out, int len, uint64_t b)
{
    if (b < 1024) snprintf(out, len, "%u B", (unsigned)b);
    else if (b < 1024 * 1024) snprintf(out, len, "%.1f KB", b / 1024.0);
    else if (b < 1024ULL * 1024 * 1024) snprintf(out, len, "%.1f MB", b / 1048576.0);
    else snprintf(out, len, "%.2f GB", b / 1073741824.0);
}

static void file_icon(int x, int y, ftype_t t, uint16_t bg)
{
    if (t == T_DIR)
    {
        gfx_round_rect(x, y + 1, 7, 4, 1, C_YELLOW);
        gfx_round_rect(x, y + 3, 16, 11, 2, C_YELLOW);
        return;
    }
    static const uint32_t cols[] = {0, 0x5AA9FF, 0xFF7EB6, 0x55DB9A, 0xB98CFF, 0x91A9C2};
    uint16_t c = HEX(cols[t]);
    gfx_rect(x + 2, y, 10, 15, c);
    gfx_triangle(x + 8, y, x + 12, y, x + 12, y + 4, bg);   // folded corner
    gfx_rect(x + 4, y + 6, 6, 1, bg);
    gfx_rect(x + 4, y + 9, 6, 1, bg);
}

static void usage_bar(int x, int y, int w, uint64_t used, uint64_t total, uint16_t c)
{
    gfx_round_rect(x, y, w, 8, 4, C_LINE);
    if (total) gfx_round_rect(x, y, (int)(w * used / total) + 2, 8, 4, c);
}

static bool confirm(const char *title, const char *line)
{
    gfx_round_rect(24, 70, SCREEN_W - 48, 100, 12, C_RED);
    gfx_round_rect(27, 73, SCREEN_W - 54, 94, 10, C_HEADER);
    gfx_text_center(SCREEN_W / 2, 84, title, F_BOLD, C_RED);
    gfx_text(40, 108, line, F_NORMAL, C_TEXT, SCREEN_W - 80);
    gfx_text_center(SCREEN_W / 2, 140, "Click = yes, delete     B = no", F_SMALL, C_MUTED);
    lcd_flush();
    while (1)
    {
        input_event_t ev = get_input();
        if (ev == EV_SELECT) return true;
        if (ev == EV_STOP) return false;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

// ---------------------------------------------------------------- folder listing

typedef struct { char *name; bool dir; uint32_t size; } ent_t;
#define MAX_ENTS 600
static ent_t *ents;
static int nents;

static int ent_cmp(const void *a, const void *b)
{
    const ent_t *x = a, *y = b;
    if (x->dir != y->dir) return x->dir ? -1 : 1;
    return strcasecmp(x->name, y->name);
}

static void free_list(void)
{
    for (int i = 0; i < nents; i++) free(ents[i].name);
    nents = 0;
}

static void load_dir(const char *path)
{
    free_list();
    if (!ents) ents = heap_caps_malloc(MAX_ENTS * sizeof(ent_t), MALLOC_CAP_SPIRAM);
    DIR *d = opendir(path);
    if (!d || !ents) { if (d) closedir(d); return; }
    struct dirent *e;
    char full[300];
    while ((e = readdir(d)) && nents < MAX_ENTS)
    {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        ent_t *x = &ents[nents];
        x->dir = e->d_type == DT_DIR;
        x->size = 0;
        if (!x->dir)
        {
            snprintf(full, sizeof(full), "%s/%s", path, e->d_name);
            struct stat st;
            if (stat(full, &st) == 0) x->size = st.st_size;
        }
        x->name = strdup(e->d_name);
        if (x->name) nents++;
    }
    closedir(d);
    qsort(ents, nents, sizeof(ent_t), ent_cmp);
}

// ---------------------------------------------------------------- viewers

static bool looks_like_text(const uint8_t *b, int n)
{
    int bad = 0;
    for (int i = 0; i < n; i++)
    {
        if (b[i] == 0) return false;
        if (b[i] < 9 || (b[i] > 13 && b[i] < 32)) bad++;
    }
    return bad * 20 < n + 1;
}

#define VIEW_MAX (48 * 1024)
#define TV_LINE_H 14
#define TV_LINES 14

static void text_view(const char *path, const char *name)
{
    FILE *f = fopen(path, "rb");
    if (!f) return;
    char *buf = heap_caps_malloc(VIEW_MAX + 1, MALLOC_CAP_SPIRAM);
    int *starts = heap_caps_malloc(sizeof(int) * 8000, MALLOC_CAP_SPIRAM);
    if (!buf || !starts) { fclose(f); free(buf); free(starts); return; }
    int n = fread(buf, 1, VIEW_MAX, f);
    bool cut = !feof(f) && fgetc(f) != EOF;
    fclose(f);
    buf[n] = 0;
    for (int i = 0; i < n; i++) if (buf[i] == '\t') buf[i] = ' '; else if (buf[i] == '\r') buf[i] = ' ';

    // split into screen lines (wrapping long ones)
    int nl = 0, i = 0;
    const int W = SCREEN_W - 16;
    while (i < n && nl < 8000)
    {
        starts[nl++] = i;
        int width = 0, last_space = -1, j = i;
        while (j < n && buf[j] != '\n')
        {
            int cl = 1;
            while (j + cl < n && ((unsigned char)buf[j + cl] & 0xC0) == 0x80) cl++;
            char ch[8];
            memcpy(ch, buf + j, cl);
            ch[cl] = 0;
            int cw = gfx_text_width(ch, F_SMALL);
            if (width + cw > W && j > i) break;
            if (buf[j] == ' ') last_space = j;
            width += cw;
            j += cl;
        }
        if (j < n && buf[j] != '\n' && last_space > i) j = last_space + 1;
        else if (j < n && buf[j] == '\n') j++;
        i = j;
    }
    if (nl == 0) starts[nl++] = 0;

    int top = 0;
    bool dirty = true;
    while (1)
    {
        if (dirty)
        {
            gfx_clear(C_BG);
            draw_header(name, C_BLUE);
            for (int l = 0; l < TV_LINES && top + l < nl; l++)
            {
                int s = starts[top + l], e = top + l + 1 < nl ? starts[top + l + 1] : n;
                while (e > s && (buf[e - 1] == '\n' || buf[e - 1] == ' ')) e--;
                char line[200];
                int len = e - s < (int)sizeof(line) - 1 ? e - s : (int)sizeof(line) - 1;
                memcpy(line, buf + s, len);
                line[len] = 0;
                gfx_text(8, 27 + l * TV_LINE_H, line, F_SMALL, C_TEXT, 0);
            }
            if (nl > TV_LINES)
            {
                int track = TV_LINES * TV_LINE_H, bh = track * TV_LINES / nl;
                if (bh < 10) bh = 10;
                gfx_round_rect(SCREEN_W - 5, 27, 3, track, 1, C_LINE);
                gfx_round_rect(SCREEN_W - 5, 27 + (track - bh) * top / (nl - TV_LINES), 3, bh, 1, C_BLUE);
            }
            char foot[64];
            snprintf(foot, sizeof(foot), "Line %d of %d%s   Up/Down/Left/Right: scroll   B: back", top + 1, nl,
                     cut ? "+" : "");
            draw_footer(foot);
            lcd_flush();
            dirty = false;
        }
        input_event_t ev = get_input();
        int max_top = nl > TV_LINES ? nl - TV_LINES : 0;
        if (ev == EV_STOP) { snd_back(); break; }
        if (ev == EV_DOWN && top < max_top) { top++; dirty = true; }
        if (ev == EV_UP && top > 0) { top--; dirty = true; }
        if (ev == EV_RIGHT) { top = top + TV_LINES < max_top ? top + TV_LINES : max_top; dirty = true; }
        if (ev == EV_LEFT) { top = top > TV_LINES ? top - TV_LINES : 0; dirty = true; }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    free(buf);
    free(starts);
}

static void hex_view(const char *path, const char *name)
{
    FILE *f = fopen(path, "rb");
    if (!f) return;
    const int MAXB = 4096;
    uint8_t *b = heap_caps_malloc(MAXB, MALLOC_CAP_SPIRAM);
    int n = b ? fread(b, 1, MAXB, f) : 0;
    fclose(f);
    if (!b) return;
    int rows = (n + 7) / 8, top = 0;
    bool dirty = true;
    while (1)
    {
        if (dirty)
        {
            gfx_clear(C_BG);
            draw_header(name, C_PURPLE);
            for (int r = 0; r < TV_LINES && top + r < rows; r++)
            {
                int off = (top + r) * 8, y = 27 + r * TV_LINE_H;
                char t[12];
                snprintf(t, sizeof(t), "%04X", off);
                gfx_text(6, y, t, F_SMALL, C_DIM, 0);
                for (int k = 0; k < 8 && off + k < n; k++)
                {
                    snprintf(t, sizeof(t), "%02X", b[off + k]);
                    gfx_text(46 + k * 22, y, t, F_SMALL, C_TEXT, 0);
                    char c[2] = {b[off + k] >= 32 && b[off + k] < 127 ? (char)b[off + k] : '.', 0};
                    gfx_text(232 + k * 10, y, c, F_SMALL, C_ACCENT, 0);
                }
            }
            draw_footer("Not a text file - showing the raw bytes   B: back");
            lcd_flush();
            dirty = false;
        }
        input_event_t ev = get_input();
        int max_top = rows > TV_LINES ? rows - TV_LINES : 0;
        if (ev == EV_STOP) { snd_back(); break; }
        if (ev == EV_DOWN && top < max_top) { top++; dirty = true; }
        if (ev == EV_UP && top > 0) { top--; dirty = true; }
        if (ev == EV_RIGHT) { top = top + TV_LINES < max_top ? top + TV_LINES : max_top; dirty = true; }
        if (ev == EV_LEFT) { top = top > TV_LINES ? top - TV_LINES : 0; dirty = true; }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    free(b);
}

static void open_file(const char *path, const ent_t *e)
{
    FILE *f = fopen(path, "rb");
    if (!f) { show_message("Can't open it", e->name, NULL, C_RED, 1200); return; }
    uint8_t head[512];
    int n = fread(head, 1, sizeof(head), f);
    fclose(f);
    snd_select();
    if (type_of(e->name, false) == T_TEXT || looks_like_text(head, n)) text_view(path, e->name);
    else hex_view(path, e->name);
}

static void info_screen(const char *path, const ent_t *e)
{
    gfx_clear(C_BG);
    draw_header("FILE INFO", C_ACCENT);
    ftype_t t = type_of(e->name, e->dir);
    file_icon(14, 36, t, C_BG);
    gfx_text(38, 34, e->name, F_BOLD, C_WHITE, SCREEN_W - 50);
    char s[64];
    gfx_text(14, 64, "Type", F_SMALL, C_MUTED, 0);
    gfx_text(90, 62, type_name(t), F_NORMAL, C_TEXT, 0);
    if (!e->dir)
    {
        fmt_size(s, sizeof(s), e->size);
        char bytes[40];
        snprintf(bytes, sizeof(bytes), "%s  (%u bytes)", s, (unsigned)e->size);
        gfx_text(14, 88, "Size", F_SMALL, C_MUTED, 0);
        gfx_text(90, 86, bytes, F_NORMAL, C_TEXT, 0);
    }
    gfx_text(14, 112, "Where", F_SMALL, C_MUTED, 0);
    gfx_text(90, 112, path, F_SMALL, C_TEXT, SCREEN_W - 100);
    const char *hint = NULL;
    if (t == T_AUDIO || t == T_VIDEO || t == T_IMAGE) hint = "Open it in the Media Player!";
    if (!strncmp(path, "/flash/wifi.txt", 15)) hint = "Your saved WiFi (name + password).";
    if (!strncmp(path, "/flash/config.txt", 17)) hint = "Weather Station settings.";
    if (strstr(path, "/flashcards/")) hint = "A Flashcards deck - open it in Games.";
    if (!strncmp(path, "/sd/ai.txt", 10)) hint = "Sparky's API key. Keep it secret!";
    if (!strncmp(path, "/code/", 6)) hint = !strcmp(e->name + strlen(e->name) - 2, ".c") ? "C code: the compiler turned it into the program." : "Part of the source code (read only).";
    if (hint) gfx_text(14, 146, hint, F_NORMAL, C_YELLOW, SCREEN_W - 28);
    draw_footer("B: back");
    lcd_flush();
    while (get_input() != EV_STOP) vTaskDelay(pdMS_TO_TICKS(10));
    snd_back();
}

// little menu for a file: 0 open, 1 info, 2 delete, -1 cancel
static int file_menu(const ent_t *e)
{
    static const char *items[3] = {"Open", "Info", "Delete"};
    int sel = 0, first = e->dir ? 1 : 0;   // folders: open them with a click instead
    if (e->dir) sel = 1;
    while (1)
    {
        gfx_round_rect(70, 60, 180, 120, 12, C_ACCENT);
        gfx_round_rect(72, 62, 176, 116, 10, C_HEADER);
        gfx_text(84, 68, e->name, F_BOLD_S, C_ACCENT, 152);
        for (int i = first; i < 3; i++)
        {
            int y = 90 + (i - first) * 28;
            bool hl = i == sel;
            if (hl) gfx_round_rect(80, y, 160, 24, 8, i == 2 ? C_RED : C_ACCENT);
            else gfx_round_rect(80, y, 160, 24, 8, C_CARD);
            gfx_text_center(160, y + 4, items[i], F_NORMAL, hl ? C_SEL_TEXT : (i == 2 ? C_RED : C_TEXT));
        }
        lcd_flush();
        input_event_t ev;
        while ((ev = get_input()) == EV_NONE) vTaskDelay(pdMS_TO_TICKS(10));
        if (ev == EV_UP && sel > first) { sel--; snd_move(); }
        else if (ev == EV_DOWN && sel < 2) { sel++; snd_move(); }
        else if (ev == EV_STOP) { snd_back(); return -1; }
        else if (ev == EV_SELECT) { snd_select(); return sel; }
    }
}

// Browses one drive; returns when you press B in its top folder.
static void browse(const char *root, const char *drive_name)
{
    char path[256];
    strlcpy(path, root, sizeof(path));
    int sel = 0, top = 0;
    const int ROWS = 8, RH = 22;
    load_dir(path);
    while (1)
    {
        if (sel >= nents) sel = nents ? nents - 1 : 0;
        if (sel < top) top = sel;
        if (sel >= top + ROWS) top = sel - ROWS + 1;
        gfx_clear(C_BG);
        // header: drive + folder (the end of the path if it's long)
        char title[64];
        const char *sub = path + strlen(root);
        snprintf(title, sizeof(title), "%s%s", drive_name, *sub ? sub : "");
        const char *t = title;
        while (gfx_text_width(t, F_BOLD_S) > 270) t++;
        draw_header(t, C_ACCENT);
        if (nents == 0)
        {
            gfx_text_center(SCREEN_W / 2, 90, "This folder is empty", F_BOLD, C_MUTED);
            gfx_text_center(SCREEN_W / 2, 114, "Nothing to see here... *crickets*", F_SMALL, C_DIM);
        }
        for (int r = 0; r < ROWS && top + r < nents; r++)
        {
            int i = top + r, y = 27 + r * RH;
            bool hl = i == sel;
            uint16_t bg = hl ? C_ACCENT : C_BG;
            if (hl) gfx_round_rect(4, y, SCREEN_W - 12, RH - 2, 7, C_ACCENT);
            file_icon(10, y + 3, type_of(ents[i].name, ents[i].dir), bg);
            char sz[20] = "";
            if (!ents[i].dir) fmt_size(sz, sizeof(sz), ents[i].size);
            int sw = gfx_text_width(sz, F_SMALL);
            gfx_text(32, y + 2, ents[i].name, F_NORMAL, hl ? C_SEL_TEXT : C_TEXT, SCREEN_W - 52 - sw - 8);
            if (sz[0]) gfx_text(SCREEN_W - 16 - sw, y + 4, sz, F_SMALL, hl ? C_SEL_TEXT : C_MUTED, 0);
        }
        if (nents > ROWS)
        {
            int track = ROWS * RH - 4, bh = track * ROWS / nents;
            if (bh < 10) bh = 10;
            gfx_round_rect(SCREEN_W - 6, 28, 3, track, 1, C_LINE);
            gfx_round_rect(SCREEN_W - 6, 28 + (track - bh) * sel / (nents - 1), 3, bh, 1, C_ACCENT);
        }
        char foot[64];
        snprintf(foot, sizeof(foot), "%d items   Click: open   Hold: menu   B: up", nents);
        draw_footer(foot);
        lcd_flush();

        input_event_t ev;
        while ((ev = get_input()) == EV_NONE) vTaskDelay(pdMS_TO_TICKS(10));
        if (ev == EV_UP && nents) { sel = (sel + nents - 1) % nents; snd_move(); continue; }
        if (ev == EV_DOWN && nents) { sel = (sel + 1) % nents; snd_move(); continue; }
        if (ev == EV_LEFT) { sel = sel > ROWS ? sel - ROWS : 0; snd_move(); continue; }
        if (ev == EV_RIGHT && nents) { sel = sel + ROWS < nents ? sel + ROWS : nents - 1; snd_move(); continue; }
        if (ev == EV_STOP)
        {
            snd_back();
            if (!strcmp(path, root)) { free_list(); return; }
            // up one folder, and keep the folder we came from selected
            char *slash = strrchr(path, '/');
            char came_from[128];
            strlcpy(came_from, slash + 1, sizeof(came_from));
            *slash = 0;
            load_dir(path);
            sel = top = 0;
            for (int i = 0; i < nents; i++) if (!strcmp(ents[i].name, came_from)) sel = i;
            continue;
        }
        if (!nents || (ev != EV_SELECT && ev != EV_SELECT_LONG && ev != EV_START)) continue;
        ent_t *e = &ents[sel];
        char full[300];
        snprintf(full, sizeof(full), "%s/%s", path, e->name);
        if (ev == EV_SELECT && e->dir)
        {
            if (strlen(full) >= sizeof(path) - 1) continue;
            snd_select();
            strlcpy(path, full, sizeof(path));
            load_dir(path);
            sel = top = 0;
            continue;
        }
        int action = ev == EV_SELECT ? 0 : file_menu(e);
        if (action == 2 && !strncmp(path, "/code", 5)) { tune_wrong(); show_message("Read only", "The code can't be deleted here.", NULL, C_ORANGE, 1400); continue; }
        if (action == 0 && !e->dir) open_file(full, e);
        else if (action == 1) info_screen(full, e);
        else if (action == 2)
        {
            char line[80];
            snprintf(line, sizeof(line), "%s", e->name);
            if (confirm(e->dir ? "Delete this folder?" : "Delete this file?", line))
            {
                int r = e->dir ? rmdir(full) : remove(full);
                if (r == 0) { snd_delete(); show_message("Deleted", e->name, "Gone forever. Bye bye!", C_ORANGE, 1200); }
                else { tune_wrong(); show_message("Couldn't delete", e->name, e->dir ? "Only empty folders can be deleted" : NULL, C_RED, 1600); }
                load_dir(path);
            }
        }
    }
}

// ---------------------------------------------------------------- start screen: pick a drive

bool code_mount(void);
int code_file_count(void);

void files_app(void)
{
    static bool code_ok;
    if (!code_ok) code_ok = code_mount();
    int sel = 0;
    while (1)
    {
        uint64_t sd_total = 0, sd_free = 0;
        size_t fl_total = 0, fl_used = 0;
        if (sd_ok() && esp_vfs_fat_info("/sd", &sd_total, &sd_free) != ESP_OK)
        {
            // the card is in the camera board: ask it how big it is
            lk_info_t li;
            if (link_ping(&li)) { sd_total = (uint64_t)li.sd_total_mb << 20; sd_free = (uint64_t)li.sd_free_mb << 20; }
        }
        esp_spiffs_info("storage", &fl_total, &fl_used);

        gfx_clear(C_BG);
        draw_header("FILE EXPLORER", C_ACCENT);
        for (int i = 0; i < 3; i++)
        {
            int y = 30 + i * 62;
            bool hl = i == sel;
            gfx_round_rect(10, y, SCREEN_W - 20, 58, 12, hl ? C_ACCENT : C_CARD);
            gfx_round_rect(12, y + 2, SCREEN_W - 24, 54, 10, C_CARD);
            char a[64], b[24], c[24];
            if (i == 0)
            {
                // SD card picture
                gfx_round_rect(24, y + 10, 26, 36, 4, C_BLUE);
                gfx_triangle(42, y + 10, 50, y + 10, 50, y + 18, C_CARD);
                for (int k = 0; k < 4; k++) gfx_rect(27 + k * 5, y + 14, 3, 7, C_SEL_TEXT);
                gfx_text(64, y + 6, "SD card", F_BOLD, C_WHITE, 0);
                if (sd_ok())
                {
                    fmt_size(b, sizeof(b), sd_free);
                    fmt_size(c, sizeof(c), sd_total);
                    snprintf(a, sizeof(a), "%s free of %s", b, c);
                    gfx_text(64, y + 26, a, F_SMALL, C_MUTED, 0);
                    usage_bar(64, y + 43, 230, sd_total - sd_free, sd_total, C_BLUE);
                }
                else gfx_text(64, y + 28, "No SD card found", F_NORMAL, C_ORANGE, 0);
            }
            else if (i == 1)
            {
                // chip picture
                gfx_round_rect(24, y + 14, 26, 26, 4, C_GREEN);
                for (int k = 0; k < 4; k++) { gfx_rect(27 + k * 6, y + 9, 2, 5, C_GREEN); gfx_rect(27 + k * 6, y + 40, 2, 5, C_GREEN); }
                gfx_rect(31, y + 21, 12, 12, C_SEL_TEXT);
                gfx_text(64, y + 6, "ESP flash: files", F_BOLD, C_WHITE, 0);
                fmt_size(b, sizeof(b), fl_total - fl_used);
                fmt_size(c, sizeof(c), fl_total);
                snprintf(a, sizeof(a), "%s free of %s  (wifi.txt, config.txt)", b, c);
                gfx_text(64, y + 26, a, F_SMALL, C_MUTED, 0);
                usage_bar(64, y + 43, 230, fl_used, fl_total, C_GREEN);
            }
            else
            {
                // code picture: < / >
                gfx_round_rect(22, y + 12, 32, 32, 6, C_PURPLE);
                gfx_text_center(38, y + 19, "</>", F_BOLD_S, C_SEL_TEXT);
                gfx_text(64, y + 6, "ESP code: the C files", F_BOLD, C_WHITE, 0);
                if (code_ok) snprintf(a, sizeof(a), "%d files the programs were made from", code_file_count());
                else snprintf(a, sizeof(a), "Not available in this build");
                gfx_text(64, y + 26, a, F_SMALL, C_MUTED, 0);
                gfx_text(64, y + 40, "read only - start with README.txt", F_SMALL, C_DIM, 0);
            }
        }
        draw_footer("Click: open   B: back to the Boot Manager");
        lcd_flush();

        input_event_t ev;
        while ((ev = get_input()) == EV_NONE) vTaskDelay(pdMS_TO_TICKS(10));
        if (ev == EV_UP) { sel = (sel + 2) % 3; snd_move(); }
        else if (ev == EV_DOWN) { sel = (sel + 1) % 3; snd_move(); }
        else if (ev == EV_STOP) { snd_back(); vTaskDelay(pdMS_TO_TICKS(60)); exit_to_bootmenu(); }
        else if (ev == EV_SELECT)
        {
            if (sel == 0 && !sd_ok()) { tune_wrong(); show_message("No SD card", "Put the SD card in and restart", NULL, C_ORANGE, 1500); continue; }
            if (sel == 2 && !code_ok) { tune_wrong(); continue; }
            snd_select();
            if (sel == 0) browse("/sd", "SD card");
            else if (sel == 1) browse("/flash", "ESP flash");
            else browse("/code", "ESP code");
        }
    }
}
