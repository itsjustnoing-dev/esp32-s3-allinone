// Data Music: listen to ANY data. A file on the SD card, a part of the flash (the programs inside the ESP)
// or the RAM (the live memory, it changes while you listen). Every byte becomes sound and a colored square.
//   Sounds:  Raw (the bytes ARE the sound wave, like a speaker cone)   Smooth (the same, softer)
//            Notes (every byte picks a note: a music box)               Chords (two bytes = two notes)
//   Click = play / pause   left / right = jump   up / down = speed   MODE = sound style   MENU = something else
//   C = back. Touch: tap the time bar to jump, tap the buttons.
#include "games.h"
#include "ui.h"
#include "touch.h"
#include "theme.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <dirent.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_partition.h"
#include "soc/soc.h"

enum { SRC_FILE, SRC_FLASH, SRC_RAM };
static int src_kind;
static char src_name[64], src_path[300];
static const esp_partition_t *src_part;
static uint32_t src_size;

// ---------------------------------------------------------------- reading the data (a helper task fills blocks)

#define BLK 4096
#define NBLK 12
static uint8_t *blk_data[NBLK];
static volatile int32_t blk_id[NBLK];   // which block is in the slot (-1 = none)
static volatile uint32_t play_pos_int;  // where the sound is now (bytes)
static volatile bool reader_run, reader_reset;
static FILE *src_file;

static void load_block(int slot, int32_t id)
{
    blk_id[slot] = -1;
    uint32_t off = (uint32_t)id * BLK, n = src_size - off < BLK ? src_size - off : BLK;
    uint8_t *d = blk_data[slot];
    memset(d, 0x80, BLK);
    if (src_kind == SRC_FILE && src_file) { if (fseek(src_file, off, SEEK_SET) == 0) fread(d, 1, n, src_file); }
    else if (src_kind == SRC_FLASH && src_part) esp_partition_read(src_part, off, d, n);
    else if (src_kind == SRC_RAM) memcpy(d, (const void *)(SOC_DRAM_LOW + off), n);
    blk_id[slot] = id;
}

static void reader_task(void *arg)
{
    while (reader_run)
    {
        int32_t want0 = play_pos_int / BLK, last = (src_size + BLK - 1) / BLK;
        bool did = false;
        for (int32_t w = want0; w < want0 + NBLK - 2 && w < last; w++)
        {
            bool have = false;
            for (int s = 0; s < NBLK; s++) if (blk_id[s] == w) have = true;
            if (have && !(src_kind == SRC_RAM && w == want0 + 1)) continue;   // the RAM: read it again, it changes!
            // a free slot: one that is behind us or far ahead
            int slot = -1;
            for (int s = 0; s < NBLK && slot < 0; s++) if (blk_id[s] < 0 || blk_id[s] < want0 || blk_id[s] >= want0 + NBLK) slot = s;
            if (slot < 0 && have) for (int s = 0; s < NBLK; s++) if (blk_id[s] == w) slot = s;
            if (slot < 0) break;
            load_block(slot, w);
            did = true;
        }
        vTaskDelay(pdMS_TO_TICKS(did ? 2 : 15));
    }
    vTaskDelete(NULL);
}

static int byte_at(uint32_t pos)   // -1 = not loaded yet
{
    int32_t id = pos / BLK;
    for (int s = 0; s < NBLK; s++)
        if (blk_id[s] == id) return blk_data[s][pos % BLK];
    return -1;
}

// ---------------------------------------------------------------- the sound

enum { M_RAW, M_SMOOTH, M_NOTES, M_CHORDS, M_COUNT };
static const char *const MODE_NAME[M_COUNT] = {"Raw", "Smooth", "Notes", "Chords"};
static const int RATES[] = {2000, 4000, 8000, 11025, 22050, 44100};
static const char *const RATE_NAME[] = {"x 0.25", "x 0.5", "x 1", "x 1.4", "x 2.8", "x 5.5"};
#define NRATES 6
static volatile int mode = M_RAW, rate_i = 2;
static volatile bool playing;
static double pos;                       // in bytes (fractional)
static float lp, vol = 0.6f;
static int16_t wave[256];                // the last samples (for the picture)
static volatile int wave_w;
static volatile int last_byte;
// notes
static float ph[2], freq[2], env;
static int note_left;
static const float SCALE[15] = {261.6f, 293.7f, 329.6f, 392.0f, 440.0f, 523.3f, 587.3f, 659.3f, 784.0f, 880.0f,
                                1046.5f, 1174.7f, 1318.5f, 1568.0f, 1760.0f};

static void render(int16_t *buf, int frames)
{
    for (int i = 0; i < frames; i++)
    {
        float s = 0;
        if (playing && pos < src_size)
        {
            if (mode == M_RAW || mode == M_SMOOTH)
            {
                int b = byte_at((uint32_t)pos);
                if (b >= 0)
                {
                    float v = (b - 128) / 128.0f;
                    if (mode == M_SMOOTH) { lp += (v - lp) * 0.12f; v = lp * 1.6f; }
                    s = v;
                    last_byte = b;
                    pos += RATES[rate_i] / (double)SFX_RATE;
                }
            }
            else
            {
                // a music box: every note = 1 or 2 bytes, the speed sets how many notes per second
                if (note_left <= 0)
                {
                    int b = byte_at((uint32_t)pos), b2 = byte_at((uint32_t)pos + 1);
                    if (b >= 0 && b2 >= 0)
                    {
                        freq[0] = SCALE[b % 15] * (b > 200 ? 0.5f : 1);
                        freq[1] = mode == M_CHORDS ? SCALE[(b % 15 + 2 + b2 % 3) % 15] * 0.5f : 0;
                        env = 1;
                        last_byte = b;
                        pos += mode == M_CHORDS ? 2 : 1;
                        static const int NOTE_MS[NRATES] = {420, 260, 160, 115, 75, 45};   // faster speed = more notes
                        note_left = SFX_RATE * NOTE_MS[rate_i] / 1000;
                        if (b == 0) env = 0;   // a 0 byte = a rest
                    }
                }
                note_left--;
                for (int k = 0; k < 2; k++)
                {
                    if (!freq[k]) continue;
                    ph[k] += freq[k] / SFX_RATE;
                    if (ph[k] >= 1) ph[k] -= 1;
                    float tri = ph[k] < 0.5f ? ph[k] * 4 - 1 : 3 - ph[k] * 4;
                    s += tri * env * (k ? 0.35f : 0.6f);
                }
                env *= 0.99985f;
            }
            play_pos_int = (uint32_t)pos;
        }
        int v = (int)(s * vol * 12000);
        v = v > 32000 ? 32000 : v < -32000 ? -32000 : v;
        buf[i * 2] = buf[i * 2 + 1] = (int16_t)v;
        if ((i & 7) == 0) { wave[wave_w] = (int16_t)v; wave_w = (wave_w + 1) & 255; }
    }
    if (pos >= src_size && playing) playing = false;   // the end
}

// ---------------------------------------------------------------- the colors

static uint16_t byte_col(int b)
{
    // a rainbow by value; text letters are brighter, 0 and 255 stay black / white (you see the empty parts)
    if (b == 0) return HEX(0x05070C);
    if (b == 255) return HEX(0xF0F4FF);
    float h = b / 255.0f * 6;
    int k = (int)h;
    float f = h - k;
    float r = 0, g = 0, bl = 0;
    switch (k % 6)
    {
    case 0: r = 1; g = f; break;
    case 1: r = 1 - f; g = 1; break;
    case 2: g = 1; bl = f; break;
    case 3: g = 1 - f; bl = 1; break;
    case 4: r = f; bl = 1; break;
    default: r = 1; bl = 1 - f; break;
    }
    float br = (b >= 32 && b < 127) ? 1.0f : 0.6f;
    return RGB((int)(r * 255 * br), (int)(g * 255 * br), (int)(bl * 255 * br));
}

static void fmt_bytes(char *o, int len, uint32_t b)
{
    if (b >= 1048576) snprintf(o, len, "%.1f MB", b / 1048576.0);
    else if (b >= 1024) snprintf(o, len, "%.1f KB", b / 1024.0);
    else snprintf(o, len, "%lu B", (unsigned long)b);
}

#define GX 8
#define GY 26
#define GC 38     // squares across
#define GR 16     // rows
#define SQ 8

static void draw(void)
{
    // the background glows with the sound
    float loud = 0;
    for (int i = 0; i < 256; i += 8) loud += fabsf(wave[i]) / 12000.0f;
    loud /= 32;
    int glow = (int)(loud * 40);
    gfx_clear(RGB(6 + glow / 2, 8 + glow / 3, 16 + glow));
    gfx_rect(0, 0, SCREEN_W, 22, th.bar);
    gfx_text(6, 4, "DATA MUSIC", F_BOLD_S, HEX(0x5AE0FF), 0);
    gfx_text(92, 5, src_name, F_SMALL, th.muted, SCREEN_W - 98);

    // the bytes around the playing spot: one square each, the row being played in the middle
    uint32_t p = play_pos_int;
    uint32_t row0 = p / GC > GR / 2 ? (p / GC - GR / 2) * GC : 0;
    for (int r = 0; r < GR; r++)
        for (int c = 0; c < GC; c++)
        {
            uint32_t at = row0 + r * GC + c;
            if (at >= src_size) continue;
            int b = byte_at(at);
            int x = GX + c * SQ, y = GY + r * SQ;
            if (b < 0) { gfx_rect(x, y, SQ - 1, SQ - 1, HEX(0x1A2030)); continue; }
            gfx_rect(x, y, SQ - 1, SQ - 1, byte_col(b));
        }
    // the square being played now
    {
        uint32_t r = (p - row0) / GC, c = (p - row0) % GC;
        if (r < GR) gfx_frame(GX + c * SQ - 2, GY + r * SQ - 2, SQ + 3, SQ + 3, 2, HEX(0xFFFFFF));
    }
    // the sound wave
    int wy = GY + GR * SQ + 18;
    gfx_rect(GX, wy, SCREEN_W - 16, 1, HEX(0x26364B));
    for (int i = 0; i < 152; i++)
    {
        int v = wave[(wave_w + 104 + i) & 255] * 16 / 12000;
        int x = GX + i * 2, h = abs(v) + 1;
        gfx_rect(x, wy - (v > 0 ? v : 0), 2, h, byte_col(last_byte));
    }
    // the letters of the bytes here (files often have words inside!)
    char txt[40];
    for (int i = 0; i < 38; i++)
    {
        int b = byte_at(p + i);
        txt[i] = b >= 32 && b < 127 ? (char)b : '.';
    }
    txt[38] = 0;
    gfx_text(GX, wy + 12, txt, F_SMALL, th.dim, SCREEN_W - 16);

    // the time bar + buttons, like the Media Player
    int by = 206;
    gfx_rect(0, by - 4, SCREEN_W, SCREEN_H - by + 4, th.bar);
    float frac = src_size ? p / (float)src_size : 0;
    gfx_round_rect(GX, by, SCREEN_W - 16, 5, 2, th.card);
    gfx_round_rect(GX, by, (int)((SCREEN_W - 16) * frac) + 2, 5, 2, HEX(0x5AE0FF));
    gfx_circle(GX + (int)((SCREEN_W - 16) * frac), by + 2, 5, HEX(0xFFFFFF));
    char a[24], b[24], t[64];
    fmt_bytes(a, sizeof(a), p);
    fmt_bytes(b, sizeof(b), src_size);
    snprintf(t, sizeof(t), "%s / %s", a, b);
    gfx_text(GX, by + 10, t, F_SMALL, th.muted, 0);
    // play / pause in the middle
    int cx = SCREEN_W / 2, cy = by + 20;
    gfx_circle(cx, cy, 12, HEX(0xFFFFFF));
    if (playing) { gfx_rect(cx - 5, cy - 6, 4, 12, HEX(0x0A1424)); gfx_rect(cx + 2, cy - 6, 4, 12, HEX(0x0A1424)); }
    else gfx_triangle(cx - 4, cy - 7, cx - 4, cy + 7, cx + 7, cy, HEX(0x0A1424));
    gfx_triangle(cx - 30, cy, cx - 22, cy - 6, cx - 22, cy + 6, th.bright);   // jump back
    gfx_triangle(cx - 38, cy, cx - 30, cy - 6, cx - 30, cy + 6, th.bright);
    gfx_triangle(cx + 30, cy, cx + 22, cy - 6, cx + 22, cy + 6, th.bright);   // jump ahead
    gfx_triangle(cx + 38, cy, cx + 30, cy - 6, cx + 30, cy + 6, th.bright);
    snprintf(t, sizeof(t), "%s  %s", MODE_NAME[mode], RATE_NAME[rate_i]);
    int w = gfx_text_width(t, F_BOLD_S) + 14;
    gfx_round_rect(SCREEN_W - 8 - w, by + 11, w, 18, 9, HEX(0x1E3A50));
    gfx_text(SCREEN_W - 1 - w, by + 13, t, F_BOLD_S, HEX(0x9AE8FF), 0);
    lcd_flush();
}

// ---------------------------------------------------------------- choosing what to listen to

static bool pick_file(void)
{
    if (!sd_mount()) { ui_message("No SD card", NULL, C_ORANGE); vTaskDelay(pdMS_TO_TICKS(1500)); return false; }
    static char dir[256] = "/sd";
    static EXT_RAM_BSS_ATTR char names[120][64];
    static const char *list[121];
    while (1)
    {
        int n = 0;
        if (strcmp(dir, "/sd")) { snprintf(names[n], 64, ".. (back)"); list[n] = names[n]; n++; }
        DIR *d = opendir(dir);
        struct dirent *e;
        while (d && (e = readdir(d)) && n < 120)
        {
            if (e->d_name[0] == '.') continue;
            snprintf(names[n], 64, e->d_type == DT_DIR ? "%s /" : "%s", e->d_name);
            list[n] = names[n];
            n++;
        }
        if (d) closedir(d);
        if (!n) { ui_message("Empty folder", NULL, C_ORANGE); vTaskDelay(pdMS_TO_TICKS(1200)); snprintf(dir, sizeof(dir), "/sd"); return false; }
        int c = choose_level(dir, HEX(0x5AE0FF), list, n, 0);
        if (c < 0) return false;
        if (!strcmp(names[c], ".. (back)")) { char *sl = strrchr(dir, '/'); if (sl && sl != dir) *sl = 0; continue; }
        size_t l = strlen(names[c]);
        bool is_dir = l > 2 && !strcmp(names[c] + l - 2, " /");
        char nm[64];
        snprintf(nm, sizeof(nm), "%s", names[c]);
        if (is_dir) nm[l - 2] = 0;
        char path[300];
        snprintf(path, sizeof(path), "%s/%s", dir, nm);
        if (is_dir) { snprintf(dir, sizeof(dir), "%s", path); continue; }
        struct stat st;
        if (stat(path, &st) != 0 || st.st_size == 0) { ui_message("Can't read that file", NULL, C_ORANGE); vTaskDelay(pdMS_TO_TICKS(1200)); continue; }
        snprintf(src_path, sizeof(src_path), "%s", path);
        snprintf(src_name, sizeof(src_name), "%s", nm);
        src_size = st.st_size;
        src_kind = SRC_FILE;
        return true;
    }
}

static bool pick_flash(void)
{
    static const esp_partition_t *parts[24];
    static EXT_RAM_BSS_ATTR char names[24][48];
    static const char *list[24];
    int n = 0;
    esp_partition_iterator_t it = esp_partition_find(ESP_PARTITION_TYPE_ANY, ESP_PARTITION_SUBTYPE_ANY, NULL);
    for (; it && n < 24; it = esp_partition_next(it))
    {
        const esp_partition_t *p = esp_partition_get(it);
        static const struct { const char *label, *nice; } NICE[] = {
            {"factory", "Boot Manager"}, {"player", "Media Player"}, {"games", "Games + Studio (this!)"}, {"station", "Weather, AI, Files..."},
            {"prboom-go", "DOOM"}, {"soundfont", "Instrument sounds"}, {"nvs", "Settings memory"}, {"launcher", "Source code + emoji"},
            {"retro-core", "Retro Games"}, {"gwenesis", "Sega player"}, {"wolf3d", "Wolfenstein 3D"}, {"storage", "Small files (/flash)"},
            {"otadata", "Which program starts"}, {"phy_init", "Radio settings"}};
        const char *nice = p->label;
        for (unsigned k = 0; k < sizeof(NICE) / sizeof(NICE[0]); k++) if (!strcmp(p->label, NICE[k].label)) nice = NICE[k].nice;
        char sz[16];
        fmt_bytes(sz, sizeof(sz), p->size);
        snprintf(names[n], sizeof(names[n]), "%s  (%s)", nice, sz);
        parts[n] = p;
        list[n] = names[n];
        n++;
    }
    if (it) esp_partition_iterator_release(it);
    int c = choose_level("THE FLASH", HEX(0xFFB454), list, n, 0);
    if (c < 0) return false;
    src_part = parts[c];
    src_size = parts[c]->size;
    src_kind = SRC_FLASH;
    snprintf(src_name, sizeof(src_name), "Flash: %s", names[c]);
    return true;
}

static bool pick_source(void)
{
    static const char *const S[3] = {"A file on the SD card", "The flash (the programs!)", "The RAM (live memory)"};
    int c = choose_level("DATA MUSIC", HEX(0x5AE0FF), S, 3, 0);
    if (c == 0) return pick_file();
    if (c == 1) return pick_flash();
    if (c == 2)
    {
        src_kind = SRC_RAM;
        src_size = SOC_DRAM_HIGH - SOC_DRAM_LOW;
        snprintf(src_name, sizeof(src_name), "RAM (it changes while you listen)");
        return true;
    }
    return false;
}

// ---------------------------------------------------------------- the app

static void stop_source(void)
{
    playing = false;
    reader_run = false;
    vTaskDelay(pdMS_TO_TICKS(60));
    if (src_file) { fclose(src_file); src_file = NULL; }
}

static bool start_source(void)
{
    for (int s = 0; s < NBLK; s++) blk_id[s] = -1;
    pos = 0;
    play_pos_int = 0;
    lp = 0;
    note_left = 0;
    if (src_kind == SRC_FILE) { src_file = fopen(src_path, "rb"); if (!src_file) return false; }
    reader_run = true;
    xTaskCreatePinnedToCore(reader_task, "dmread", 4096, NULL, 5, NULL, 0);
    playing = true;
    return true;
}

void app_datamusic(void)
{
    for (int s = 0; s < NBLK; s++)
        if (!blk_data[s]) { blk_data[s] = heap_caps_malloc(BLK, MALLOC_CAP_SPIRAM); if (!blk_data[s]) return; }
    if (!pick_source()) return;
    if (!start_source()) { ui_message("Can't open it", NULL, C_RED); vTaskDelay(pdMS_TO_TICKS(1500)); return; }
    sfx_set_render(render);
    while (1)
    {
        input_event_t ev = input_poll();   // (MODE = sound style here, not sound on / off)
        if (ev == EV_EXIT) { sfx_set_render(NULL); stop_source(); exit_to_bootmenu(); }
        int tx, ty;
        if (touch_tap(&tx, &ty))
        {
            if (ty >= 198 && ty < 214) { pos = (double)src_size * (tx - GX) / (SCREEN_W - 16); if (pos < 0) pos = 0; play_pos_int = (uint32_t)pos; }
            else if (ty >= 214 && abs(tx - SCREEN_W / 2) < 16) ev = EV_SELECT;
            else if (ty >= 214 && tx < SCREEN_W / 2 && tx > SCREEN_W / 2 - 48) ev = EV_LEFT;
            else if (ty >= 214 && tx > SCREEN_W / 2 && tx < SCREEN_W / 2 + 48) ev = EV_RIGHT;
            else if (ty >= 214 && tx > SCREEN_W - 110) ev = EV_OPTION;
            else if (ty < 22 && tx < 90) ev = EV_STOP;
        }
        if (ev == EV_SELECT) { if (pos >= src_size) pos = 0; playing = !playing; }
        if (ev == EV_LEFT || ev == EV_RIGHT)
        {
            double step = src_size / 20.0;
            if (step < BLK) step = BLK;
            pos += ev == EV_LEFT ? -step : step;
            if (pos < 0) pos = 0;
            if (pos >= src_size) pos = src_size - 1;
            play_pos_int = (uint32_t)pos;
        }
        if (ev == EV_UP && rate_i < NRATES - 1) rate_i++;
        if (ev == EV_DOWN && rate_i > 0) rate_i--;
        if (ev == EV_OPTION) { mode = (mode + 1) % M_COUNT; note_left = 0; }
        if (ev == EV_SELECT_LONG)
        {
            sfx_set_render(NULL);
            stop_source();
            if (!pick_source() || !start_source()) break;
            sfx_set_render(render);
        }
        if (ev == EV_STOP) break;
        draw();
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    sfx_set_render(NULL);
    stop_source();
}
