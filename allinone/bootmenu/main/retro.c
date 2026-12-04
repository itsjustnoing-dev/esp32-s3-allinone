// Retro Games: choose a console, then a game from the SD card (roms/<console>/), and it starts in
// retro-go's players: "retro-core" (NES, Game Boy, Sega, PC Engine, SNES, Lynx, Game & Watch)
// or "gwenesis" (Mega Drive / Genesis). Back home: MENU > Quit, or hold A + joystick click.
//
// How the player knows which game: /sd/retro-go/config/boot.json gets {"BootName", "BootArgs" (the file),
// "BootFlags"}, the same file retro-go's own launcher writes. Then the Boot Manager restarts into the player.
#include "retro.h"
#include "board.h"
#include "gfx.h"
#include "input.h"
#include "touch.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_partition.h"
#include "esp_ota_ops.h"

#include "theme.h"
#define C_BG     th.bg       // Dark / Light: see theme.h
#define C_BAR    th.bar
#define C_CARD   th.card
#define C_CARD2  th.card2
#define C_TEXT   th.text
#define C_BRIGHT th.bright
#define C_DIM    th.dim
#define F_SMALL  (&font_DejaVu12)
#define F_TEXT   (&font_DejaVu15)
#define F_BOLD   (&font_VeraBold14)
#define F_BOLDS  (&font_VeraBold11)
#define C_ORANGE_FIX HEX(0xF08A24)

typedef struct {
    const char *name;
    const char *dir;     // roms/<dir> on the SD card, and retro-go's name for it
    const char *part;    // which player
    const char *exts;    // file types (with spaces around each)
    unsigned color;
} console_t;

static const console_t CONSOLES[] = {
    {"NES", "nes", "retro-core", " nes fc fds nsf zip ", 0xC8283A},
    {"Super Nintendo", "snes", "retro-core", " smc sfc zip ", 0x6656B8},
    {"Game Boy", "gb", "retro-core", " gb gbc zip ", 0x7E9A1A},
    {"Game Boy Color", "gbc", "retro-core", " gbc gb zip ", 0xB03AA8},
    {"Master System", "sms", "retro-core", " sms sg zip ", 0x2A5FC8},
    {"Game Gear", "gg", "retro-core", " gg zip ", 0x3A3F4A},
    {"Mega Drive", "md", "gwenesis", " md gen bin zip ", 0x1E1E24},
    {"PC Engine", "pce", "retro-core", " pce zip ", 0xE0702A},
    {"Atari Lynx", "lnx", "retro-core", " lnx zip ", 0xD0A020},
    {"Game & Watch", "gw", "retro-core", " gw ", 0xA89060},
};
#define CON_N (int)(sizeof(CONSOLES) / sizeof(CONSOLES[0]))

#define MAX_GAMES 400
typedef struct { char *name; } game_t;
static game_t *games;
static int game_n;


static bool installed(const char *part)
{
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, part);
    esp_app_desc_t d;
    return p && esp_ota_get_partition_description(p, &d) == ESP_OK;
}

static bool ext_ok(const console_t *c, const char *file)
{
    const char *dot = strrchr(file, '.');
    if (!dot || strlen(dot) > 6) return false;
    char e[10] = " ";
    for (int i = 1; dot[i]; i++) e[i] = tolower((unsigned char)dot[i]);
    strcat(e, " ");
    return strstr(c->exts, e) != NULL;
}

static int cmp_game(const void *a, const void *b) { return strcasecmp(((const game_t *)a)->name, ((const game_t *)b)->name); }

static void free_games(void)
{
    for (int i = 0; i < game_n; i++) free(games[i].name);
    game_n = 0;
}

// count (list = false) or read (list = true) the games of one console
static int scan(const console_t *c, bool list)
{
    char path[64];
    snprintf(path, sizeof(path), "/sd/roms/%s", c->dir);
    DIR *d = opendir(path);
    if (!d) return 0;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)))
    {
        if (e->d_name[0] == '.' || e->d_type == DT_DIR || !ext_ok(c, e->d_name)) continue;
        if (list)
        {
            if (game_n >= MAX_GAMES) break;
            games[game_n++].name = strdup(e->d_name);
        }
        n++;
    }
    closedir(d);
    if (list) qsort(games, game_n, sizeof(game_t), cmp_game);
    return n;
}

// "Super_Mario_Bros (USA).nes" -> "Super Mario Bros (USA)"
static void nice_name(const char *file, char *out, int n)
{
    snprintf(out, n, "%s", file);
    char *dot = strrchr(out, '.');
    if (dot) *dot = 0;
    for (char *p = out; *p; p++) if (*p == '_') *p = ' ';
}

// the newest save state of a game (retro-go: /sd/retro-go/saves/<dir>/<file>[-slot].sav), -1 = none
static int save_slot(const console_t *c, const char *file)
{
    int best = -1;
    time_t best_t = 0;
    for (int s = 0; s < 4; s++)
    {
        char p[300];
        if (s == 0) snprintf(p, sizeof(p), "/sd/retro-go/saves/%s/%s.sav", c->dir, file);
        else snprintf(p, sizeof(p), "/sd/retro-go/saves/%s/%s-%d.sav", c->dir, file, s);
        struct stat st;
        if (stat(p, &st) == 0 && (best < 0 || st.st_mtime > best_t)) { best = s; best_t = st.st_mtime; }
    }
    return best;
}

static void json_str(FILE *f, const char *s)
{
    fputc('"', f);
    for (; *s; s++)
    {
        if (*s == '"' || *s == '\\') fputc('\\', f);
        fputc(*s, f);
    }
    fputc('"', f);
}

// tell retro-go which game to start (resume_slot -1 = from the start)
static bool write_boot(const console_t *c, const char *file, int resume_slot)
{
    mkdir("/sd/retro-go", 0777);
    mkdir("/sd/retro-go/config", 0777);
    FILE *f = fopen("/sd/retro-go/config/boot.json", "w");
    if (!f) return false;
    char path[300];
    snprintf(path, sizeof(path), "/sd/roms/%s/%s", c->dir, file);
    int flags = 0x02;                                    // RG_BOOT_ONCE: next time back to the Boot Manager
    if (resume_slot >= 0) flags |= 0x01 | (resume_slot << 4);   // RG_BOOT_RESUME + the save slot
    fputs("{\"BootName\": \"", f);
    fputs(c->dir, f);
    fputs("\", \"BootArgs\": ", f);
    json_str(f, path);
    fprintf(f, ", \"BootFlags\": %d}\n", flags);
    bool ok = fclose(f) == 0;
    return ok;
}

static void footer(const char *s) { gfx_text_center(SCREEN_W / 2, 224, s, F_SMALL, C_DIM); }

static void top_bar(const char *title, uint16_t col, const char *right)
{
    gfx_rect(0, 0, SCREEN_W, 24, col);
    gfx_text(10, 5, title, F_BOLD, HEX(0xFFFFFF), 220);
    if (right) gfx_text(SCREEN_W - 8 - gfx_text_width(right, F_SMALL), 6, right, F_SMALL, HEX(0xFFFFFF), 0);
}

// a little console picture
static void con_icon(int i, int cx, int cy)
{
    uint16_t W = HEX(0xFFFFFF), K = HEX(0x202020), T = HEX(CONSOLES[i].color);
    const char *d = CONSOLES[i].dir;
    if (!strcmp(d, "gb") || !strcmp(d, "gbc"))   // a handheld standing up
    {
        gfx_round_rect(cx - 7, cy - 10, 14, 20, 3, W);
        gfx_rect(cx - 5, cy - 8, 10, 7, !strcmp(d, "gb") ? HEX(0x9BBC0F) : HEX(0x60C0FF));
        gfx_rect(cx - 5, cy + 3, 4, 1, K); gfx_rect(cx - 4, cy + 2, 1, 3, K);
        gfx_circle(cx + 3, cy + 4, 1, T);
    }
    else if (!strcmp(d, "gg") || !strcmp(d, "lnx") || !strcmp(d, "gw"))   // a wide handheld
    {
        gfx_round_rect(cx - 11, cy - 7, 22, 14, 5, !strcmp(d, "gg") ? HEX(0x303038) : W);
        gfx_rect(cx - 5, cy - 4, 10, 8, !strcmp(d, "gw") ? HEX(0xC8C8A0) : HEX(0x60C0FF));
        gfx_circle(cx - 8, cy, 1, T); gfx_circle(cx + 8, cy, 1, T);
    }
    else   // a controller
    {
        gfx_round_rect(cx - 11, cy - 5, 22, 11, 4, !strcmp(d, "md") ? HEX(0x404048) : W);
        gfx_rect(cx - 8, cy - 1, 5, 2, K); gfx_rect(cx - 6, cy - 3, 1, 6, K);
        gfx_circle(cx + 4, cy, 1, T); gfx_circle(cx + 7, cy - 1, 1, T);
    }
}

static bool tapped(int *x, int *y) { return touch_tap(x, y); }

static void help_screen(uint16_t accent)
{
    static const char *const L[] = {
        "Games go on the SD card, in a folder per console:",
        "  roms/nes   roms/gb   roms/gbc   roms/sms   roms/gg",
        "  roms/md   roms/pce   roms/snes   roms/lnx   roms/gw",
        "Free games: search for \"homebrew\" games (made by fans,",
        "free to download). Only use games you're allowed to have.",
        "",
        "Playing:  A = A    B or C = B    click = START",
        "MODE = SELECT    MENU = save, load, settings, quit",
        "Hold A + click = straight back to the Boot Manager",
    };
    int tx, ty;
    while (1)
    {
        gfx_clear(C_BG);
        top_bar("How to add games", accent, NULL);
        for (int i = 0; i < (int)(sizeof(L) / sizeof(L[0])); i++)
            gfx_text(10, 32 + i * 20, L[i], i == 6 || i == 7 ? F_BOLDS : F_SMALL, i < 3 || i > 5 ? C_BRIGHT : C_TEXT, SCREEN_W - 16);
        footer("any button = back");
        lcd_flush();
        input_event_t ev = input_poll();
        if (ev != EV_NONE || tapped(&tx, &ty)) return;
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

// a small question box: 0 = first answer, 1 = second, -1 = back
static int ask2(const char *title, const char *a, const char *b, uint16_t col)
{
    int sel = 0, tx, ty;
    while (1)
    {
        gfx_round_rect(40, 64, 240, 112, 12, C_BAR);
        gfx_text_center(SCREEN_W / 2, 74, title, F_BOLD, C_BRIGHT);
        const char *opt[2] = {a, b};
        for (int i = 0; i < 2; i++)
        {
            int y = 100 + i * 34;
            gfx_round_rect(56, y, 208, 28, 9, i == sel ? col : C_CARD);
            gfx_text_center(SCREEN_W / 2, y + 7, opt[i], F_BOLDS, i == sel ? HEX(0xFFFFFF) : C_TEXT);
        }
        lcd_flush();
        input_event_t ev = input_poll();
        if (ev == EV_UP || ev == EV_DOWN) sel ^= 1;
        if (ev == EV_SELECT) return sel;
        if (ev == EV_STOP) return -1;
        if (tapped(&tx, &ty))
        {
            if (tx >= 56 && tx < 264 && ty >= 100 && ty < 162) return (ty - 100) / 34;
            if (tx < 40 || tx >= 280 || ty < 64 || ty >= 176) return -1;
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

// the games of one console. Returns true when a game was chosen (boot.json is written).
static bool game_list(const console_t *c, int ci, uint16_t accent)
{
    free_games();
    scan(c, true);
    uint16_t col = HEX(c->color);
    if (!strcmp(c->dir, "md") || !strcmp(c->dir, "gg")) col = accent;   // (too dark for the top bar)
    int sel = 0, top = 0, tx, ty;
    const int ROWS = 7, RH = 27, Y0 = 30;
    while (1)
    {
        char right[24];
        snprintf(right, sizeof(right), "%d game%s", game_n, game_n == 1 ? "" : "s");
        gfx_clear(C_BG);
        top_bar(c->name, col, right);
        if (!game_n)
        {
            con_icon(ci, SCREEN_W / 2, 70);
            gfx_text_center(SCREEN_W / 2, 96, "No games here yet", F_BOLD, C_BRIGHT);
            char t[64];
            snprintf(t, sizeof(t), "Put them on the SD card in:  roms/%s", c->dir);
            gfx_text_center(SCREEN_W / 2, 122, t, F_SMALL, C_TEXT);
            gfx_text_center(SCREEN_W / 2, 140, "(free homebrew games, or games you own)", F_SMALL, C_DIM);
            footer("C: back    MODE: help");
        }
        else
        {
            if (sel < top) top = sel;
            if (sel >= top + ROWS) top = sel - ROWS + 1;
            for (int r = 0; r < ROWS && top + r < game_n; r++)
            {
                int k = top + r, y = Y0 + r * RH;
                bool s = k == sel;
                gfx_round_rect(6, y, SCREEN_W - 18, RH - 3, 7, s ? col : C_CARD);
                char nm[96];
                nice_name(games[k].name, nm, sizeof(nm));
                gfx_text(14, y + 5, nm, s ? F_BOLDS : F_SMALL, s ? HEX(0xFFFFFF) : C_TEXT, SCREEN_W - 80);
                if (save_slot(c, games[k].name) >= 0)
                    gfx_text(SCREEN_W - 66, y + 5, "saved", F_SMALL, s ? HEX(0xFFFFFF) : C_DIM, 0);
            }
            if (game_n > ROWS)   // scroll bar
            {
                int h = ROWS * RH, bh = h * ROWS / game_n;
                gfx_rect(SCREEN_W - 8, Y0, 3, h - 3, C_CARD);
                gfx_rect(SCREEN_W - 8, Y0 + (h - bh) * top / (game_n - ROWS), 3, bh, col);
            }
            footer("click: play    </>: page    MODE: help    C: back");
        }
        lcd_flush();

        input_event_t ev = input_poll();
        int hit = -1;
        if (tapped(&tx, &ty) && ty >= Y0 && ty < Y0 + ROWS * RH && game_n)
        {
            int k = top + (ty - Y0) / RH;
            if (k < game_n) hit = sel = k;
        }
        if (ev == EV_STOP) return false;
        if (ev == EV_OPTION) help_screen(accent);
        if (!game_n) { vTaskDelay(pdMS_TO_TICKS(15)); continue; }
        if (ev == EV_UP) sel = sel ? sel - 1 : game_n - 1;
        if (ev == EV_DOWN) sel = sel < game_n - 1 ? sel + 1 : 0;
        if (ev == EV_LEFT) sel = sel > ROWS ? sel - ROWS : 0;
        if (ev == EV_RIGHT) sel = sel + ROWS < game_n ? sel + ROWS : game_n - 1;
        if (ev == EV_SELECT || hit >= 0)
        {
            int slot = save_slot(c, games[sel].name), from = -1;
            if (slot >= 0)
            {
                int a = ask2("This game has a save", "Continue where I was", "Start from the beginning", col);
                if (a < 0) continue;
                if (a == 0) from = slot;
            }
            if (write_boot(c, games[sel].name, from)) return true;
            gfx_round_rect(40, 90, 240, 60, 12, C_BAR);
            gfx_text_center(SCREEN_W / 2, 100, "Can't write to the SD card", F_BOLD, C_ORANGE_FIX);
            gfx_text_center(SCREEN_W / 2, 122, "Is it locked or full?", F_SMALL, C_TEXT);
            lcd_flush();
            vTaskDelay(pdMS_TO_TICKS(2000));
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

const char *retro_app(uint16_t accent)
{
    if (!games) games = calloc(MAX_GAMES, sizeof(game_t));
    int count[CON_N];
    bool have[CON_N];
    DIR *sd = opendir("/sd");
    bool sd_ok = sd != NULL;
    if (sd) closedir(sd);
    for (int i = 0; i < CON_N; i++)
    {
        have[i] = installed(CONSOLES[i].part);
        count[i] = sd_ok && have[i] ? scan(&CONSOLES[i], false) : 0;
    }
    int sel = 0, tx, ty;
    for (int i = 0; i < CON_N; i++) if (count[i]) { sel = i; break; }   // start on one that has games
    const int CW = 152, CH = 29, X0 = 6, Y0 = 30;
    const char *result = NULL;
    while (!result)
    {
        gfx_clear(C_BG);
        top_bar("Retro Games", accent, NULL);
        for (int i = 0; i < CON_N; i++)
        {
            int x = X0 + (i % 2) * (CW + 4), y = Y0 + (i / 2) * (CH + 3);
            bool s = i == sel;
            uint16_t T = HEX(CONSOLES[i].color);
            if (s) gfx_round_rect(x - 2, y - 2, CW + 4, CH + 4, 9, accent);
            gfx_round_rect(x, y, CW, CH, 8, s ? C_CARD2 : C_CARD);
            gfx_round_rect(x + 3, y + 3, 30, CH - 6, 6, T);
            con_icon(i, x + 18, y + CH / 2);
            gfx_text(x + 38, y + 3, CONSOLES[i].name, F_BOLDS, have[i] ? C_BRIGHT : C_DIM, CW - 42);
            char t[24];
            if (!have[i]) snprintf(t, sizeof(t), "not installed");
            else if (!count[i]) snprintf(t, sizeof(t), "no games yet");
            else snprintf(t, sizeof(t), "%d game%s", count[i], count[i] == 1 ? "" : "s");
            gfx_text(x + 38, y + 16, t, F_SMALL, count[i] ? accent : C_DIM, CW - 42);
        }
        if (!sd_ok) gfx_text_center(SCREEN_W / 2, 196, "No SD card found!", F_BOLD, C_ORANGE_FIX);
        footer("click: open    MODE: how to add games    C: back");
        lcd_flush();

        input_event_t ev = input_poll();
        int hit = -1;
        if (tapped(&tx, &ty) && ty >= Y0 && ty < Y0 + 5 * (CH + 3))
        {
            int c = (tx - X0) / (CW + 4), r = (ty - Y0) / (CH + 3), k = r * 2 + c;
            if (c >= 0 && c < 2 && k < CON_N) hit = sel = k;
        }
        if (ev == EV_STOP) break;
        if (ev == EV_OPTION) help_screen(accent);
        if (ev == EV_LEFT || ev == EV_RIGHT) sel ^= 1;
        if (sel >= CON_N) sel = CON_N - 1;
        if (ev == EV_UP) sel = sel >= 2 ? sel - 2 : sel;
        if (ev == EV_DOWN) sel = sel + 2 < CON_N ? sel + 2 : sel;
        if (ev == EV_SELECT || hit >= 0)
        {
            const console_t *c = &CONSOLES[sel];
            if (!have[sel])
            {
                gfx_round_rect(30, 90, 260, 60, 12, C_BAR);
                gfx_text_center(SCREEN_W / 2, 100, "This player isn't on the flash", F_BOLD, C_ORANGE_FIX);
                gfx_text_center(SCREEN_W / 2, 122, "PC: allinone.ps1 flash COMx retro", F_SMALL, C_TEXT);
                lcd_flush();
                vTaskDelay(pdMS_TO_TICKS(2500));
            }
            else if (game_list(c, sel, accent)) result = c->part;
            else count[sel] = scan(c, false);   // (maybe changed)
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
    free_games();
    return result;
}
