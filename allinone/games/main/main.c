// Games: a menu of small games, plus a shortcut to DOOM.
#include "games.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "mpu.h"
#include "touch.h"
#include "topbar.h"
#include "help.h"
#include "theme.h"
#include "appcat.h"

typedef struct {
    const char *name;
    const char *about;
    const char *best_key;   // NULL = no score
    const char *best_fmt;   // printf format for the best score
    void (*run)(void);
    int icon;
    unsigned color;         // the tile color
    uint8_t cat;            // which tabs it shows in
    bool fresh;             // "NEW" badge
    const char *label;      // shorter name under the tile (NULL = name)
} game_t;

static const char *const GAME_TABS[] = {"All", "Action", "Puzzle", "Board", "2 Players", "Tilt", "Fun"};   // (must fit in 320 px)
static const char *const STUDIO_TABS[] = {"All", "Make", "Music", "Camera", "Tools"};

// the lists are in common/appcat.h (the App Store in the Boot Manager uses them too)
#define ROW(name, label, about, best_key, best_fmt, run, icon, color, cat, fresh) {name, about, best_key, best_fmt, run, icon, color, cat, fresh, label},
static const game_t games[] = { GAME_LIST(ROW) };
#define GAME_COUNT_INIT (int)(sizeof(games) / sizeof(games[0]))

static void run_beatlab(void) { app_drums(0); }
static void run_band(void) { app_drums(1); }
static void run_voice(void) { app_drums(2); }
static void run_chip(void) { app_drums(3); }

// Studio: the "make things" apps (opened from the Boot Manager)
static const game_t studio[] = { STUDIO_LIST(ROW) };
#define STUDIO_COUNT (int)(sizeof(studio) / sizeof(studio[0]))

// the menu on screen: the games or the studio
static const game_t *list = games;
static int list_n = GAME_COUNT_INIT;
static const char *list_title = "GAMES";
static const char *last_key = "last";
static const char *const *tabs = GAME_TABS;
static int tab_n = 7;

// ------------------------------------------------------------------ tile icons

// ------------------------------------------------------------------ the menu
// A header, a row of tabs (All, Action, Puzzle...), a grid of colored tiles (4 across, it scrolls)
// and an info bar about the chosen game. START = how to play. Tap a tile = play it.

#define HDR_H 22
#define TAB_Y 25
#define TAB_H 18
#define GRID_Y 48
#define COLS 4
#define CELL_W 78
#define CELL_H 54
#define VIS_ROWS 3
#define TILE 38
#define INFO_Y 210

static int vis[64], vis_n;   // the games of the chosen tab (numbers in list[])
static int tab, sel, top_row;
static bool tab_focus;       // the joystick is on the tabs
static int tab_x[8], tab_w[8];

static void filter(void)
{
    vis_n = 0;
    int bit = tab == 0 ? 0xFF : 1 << (tab - 1);
    for (int i = 0; i < list_n; i++)
        if ((list[i].cat & bit) && !app_removed(list[i].name)) vis[vis_n++] = i;   // (removed in the App Store: hidden)
}

static uint16_t mix(unsigned rgb, int f)   // f 0..256: 0 = black, 256 = the color, more = lighter
{
    int r = rgb >> 16 & 255, g = rgb >> 8 & 255, b = rgb & 255;
    if (f <= 256) { r = r * f >> 8; g = g * f >> 8; b = b * f >> 8; }
    else { int k = f - 256; r += (255 - r) * k >> 8; g += (255 - g) * k >> 8; b += (255 - b) * k >> 8; }
    return HEX(r << 16 | g << 8 | b);
}

static void draw_tile(int i, int x, int y, bool s)
{
    const game_t *g = &list[i];
    uint16_t bg = HEX(g->color);
    if (s) gfx_round_rect(x - 3, y - 3, TILE + 6, TILE + 6, 13, th.bright);
    gfx_round_rect(x + 1, y + 3, TILE, TILE, 11, th.light ? HEX(0xC3CCD8) : HEX(0x03070D));      // shadow
    gfx_round_rect(x, y, TILE, TILE, 11, bg);
    gfx_round_rect(x + 3, y + 2, TILE - 6, TILE / 2 - 2, 9, mix(g->color, 300));   // a soft shine on the top half
    gfx_rect(x + 3, y + TILE / 2 - 6, TILE - 6, 6, mix(g->color, 300));
    gfx_rect(x + 2, y + TILE / 2, TILE - 4, TILE / 2 - 4, bg);
    gfx_round_rect(x + 2, y + TILE / 2, TILE - 4, TILE / 2 - 2, 9, bg);
    game_icon(g->icon, x + TILE / 2, y + TILE / 2, HEX(0xFFFFFF), bg);
    if (g->fresh)
    {
        gfx_round_rect(x + TILE - 22, y - 5, 26, 11, 5, HEX(0xFF3B5C));
        gfx_text(x + TILE - 19, y - 6, "NEW", F_BOLD_S, HEX(0xFFFFFF), 0);
    }
}

static void draw_menu(void)
{
    bool studio_list = list != games;
    uint16_t theme = studio_list ? C_PURPLE : th.accent;   // (Dark / Light + accent: Boot Manager > Settings)
    uint16_t gold = th.light ? HEX(0xB07800) : C_YELLOW;
    gfx_clear(th.bg);
    // a soft glow behind the header
    for (int k = 0; k < 4; k++) gfx_circle(40 + k * 90, -30, 70 - k * 6, th.light ? (k % 2 ? HEX(0xE4EAF2) : HEX(0xE9EEF5)) : (k % 2 ? HEX(0x0C1A2C) : HEX(0x0E1D31)));
    gfx_text(10, 3, list_title, F_BOLD, th.bright, 0);
    char t[48];
    int idx = vis_n ? sel : 0;
    snprintf(t, sizeof(t), "%d / %d", vis_n ? idx + 1 : 0, vis_n);
    gfx_text(16 + gfx_text_width(list_title, F_BOLD), 5, t, F_SMALL, th.dim, 0);
    const char *snd = sfx_enabled() ? "Sound on" : "Sound off";
    int sw = gfx_text_width(snd, F_SMALL) + 14;
    gfx_round_rect(SCREEN_W - 6 - sw, 3, sw, 16, 8, sfx_enabled() ? (th.light ? HEX(0xD3F2E2) : HEX(0x1E4A36)) : th.card);
    gfx_text(SCREEN_W + 1 - sw, 4, snd, F_SMALL, sfx_enabled() ? C_GREEN : th.muted, 0);
    gfx_text(SCREEN_W - 14 - sw - gfx_text_width("MENU: help", F_SMALL), 5, "MENU: help", F_SMALL, th.dim, 0);

    // tabs
    int x = 6;
    for (int i = 0; i < tab_n; i++)
    {
        int w = gfx_text_width(tabs[i], F_BOLD_S) + 9;
        tab_x[i] = x; tab_w[i] = w;
        bool on = i == tab;
        if (on && tab_focus) gfx_round_rect(x - 2, TAB_Y - 2, w + 4, TAB_H + 4, 11, th.bright);
        gfx_round_rect(x, TAB_Y, w, TAB_H, 9, on ? theme : th.card);
        gfx_text(x + 5, TAB_Y + 2, tabs[i], F_BOLD_S, on ? (studio_list ? HEX(0x0B0F17) : th.on_accent) : th.muted, 0);
        x += w + 3;
    }

    // the tiles (the grid scrolls so the chosen one is always on the screen)
    int rows = (vis_n + COLS - 1) / COLS;
    if (sel / COLS < top_row) top_row = sel / COLS;
    if (sel / COLS > top_row + VIS_ROWS - 1) top_row = sel / COLS - VIS_ROWS + 1;
    if (top_row > rows - VIS_ROWS) top_row = rows - VIS_ROWS > 0 ? rows - VIS_ROWS : 0;
    for (int k = top_row * COLS; k < vis_n && k < (top_row + VIS_ROWS) * COLS; k++)
    {
        int i = vis[k];
        int cx = 4 + (k % COLS) * CELL_W + CELL_W / 2, y = GRID_Y + (k / COLS - top_row) * CELL_H + 2;
        bool s = k == sel && !tab_focus;
        draw_tile(i, cx - TILE / 2, y - (s ? 1 : 0), s);
        const char *lab = list[i].label ? list[i].label : list[i].name;
        gfx_text_center(cx, y + TILE + 1, lab, s ? F_BOLD_S : F_SMALL, s ? th.bright : th.muted);
    }
    if (rows > VIS_ROWS)
    {
        int track = VIS_ROWS * CELL_H - 6, bh = track * VIS_ROWS / rows;
        gfx_round_rect(SCREEN_W - 4, GRID_Y + 2, 3, track, 1, th.card2);
        gfx_round_rect(SCREEN_W - 4, GRID_Y + 2 + (track - bh) * top_row / (rows - VIS_ROWS), 3, bh, 1, theme);
    }

    // the info bar
    gfx_rect(0, INFO_Y, SCREEN_W, SCREEN_H - INFO_Y, th.bar);
    gfx_rect(0, INFO_Y, SCREEN_W, 1, th.line);
    if (vis_n)
    {
        const game_t *g = &list[vis[sel]];
        gfx_round_rect(6, INFO_Y + 5, 4, 22, 2, HEX(g->color) == 0 ? theme : mix(g->color, 380));
        gfx_text(16, INFO_Y + 2, g->name, F_BOLD_S, th.bright, 150);
        gfx_text(16, INFO_Y + 16, g->about, F_SMALL, th.muted, 296);
        if (g->best_key)
        {
            int v = score_load(g->best_key, -1);
            if (v >= 0)
            {
                snprintf(t, sizeof(t), g->best_fmt, v);
                int tw = gfx_text_width(t, F_BOLD_S);
                gfx_triangle(SCREEN_W - 18 - tw, INFO_Y + 12, SCREEN_W - 14 - tw, INFO_Y + 4, SCREEN_W - 10 - tw, INFO_Y + 12, gold);
                gfx_text(SCREEN_W - 6 - tw, INFO_Y + 2, t, F_BOLD_S, gold, 0);
            }
        }
    }
    lcd_flush();
}

// start a game; the motion sensor is only switched on for the games that use it
static void run_game(const game_t *g)
{
    score_save(last_key, (int)(g - list));
    app_recent_add(g->name);   // for "recent apps" (the phone buttons / the Boot Manager)
    if (!g->run)   // these are other programs on the flash
    {
        if (!strcmp(g->name, "Wolfenstein 3D")) launch_partition("wolf3d", "Wolfenstein 3D");
        else if (!strcmp(g->name, "Retro Games"))
        {
            // the console + game picker is in the Boot Manager: it opens it right away
            nvs_handle_t h;
            if (nvs_open("bootmenu", NVS_READWRITE, &h) == ESP_OK) { nvs_set_i32(h, "goto_retro", 1); nvs_commit(h); nvs_close(h); }
            exit_to_bootmenu();
        }
        else launch_partition("prboom-go", "DOOM");
        return;
    }
    help_current = g->name;
    help_color = mix(g->color, 420);
    help_first_time(g->name, help_color);
    if (g->run == game_marble || g->run == game_ragdoll || g->run == game_spin || g->run == game_fizz ||
        g->run == app_dice || g->run == game_racer || g->run == game_pet) mpu_on();
    g->run();
    mpu_off();
    tilt_steer = false;
    help_current = NULL;
    // throw away anything pressed while leaving the game
    for (int i = 0; i < 20; i++) { input_poll(); vTaskDelay(pdMS_TO_TICKS(5)); }
}

static void set_tab(int t, int keep)
{
    tab = (t + tab_n) % tab_n;
    filter();
    sel = 0;
    for (int k = 0; k < vis_n; k++) if (vis[k] == keep) sel = k;
    top_row = 0;
}

void app_main(void)
{
    // Next power-on goes back to the Boot Manager
    const esp_partition_t *bm = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
    if (bm && esp_ota_get_boot_partition() != bm)
        esp_ota_set_boot_partition(bm);

    if (nvs_flash_init() != ESP_OK) { nvs_flash_erase(); nvs_flash_init(); }
    topbar_init();
    lcd_init();
    input_init();
    sfx_init();
    sfx_set_enabled(score_load("sound", 1));
    mpu_init();   // motion sensor (optional): tilt + shake
    touch_init(); // touch screen (optional)

    // one time (2026-12-02): forget what the tests on the build PC left behind (scores, the test pet,
    // "how to play" already seen, the camera left in slow-mo), so everything starts fresh
    if (!score_load("cln1202", 0))
    {
        static const char *const keys[] = {"runner", "racer", "codelab", "hockey", "quickms", "px_slot", "booth_f",
                                           "cam_mode", "ctl_racer", "hk_opp", "tug_opp", "qd_mode", "last", "last_s", "tab", "tab_s"};
        static const char *const seen[] = {"Sorcery Clash", "Circuit Lab", "Runner", "Tilt Racer", "Pet", "Pixel Art",
                                           "Code Lab", "Photo Booth", "Beat Lab", "Camera", "Air Hockey", "Tug of War", "Quick Draw"};
        nvs_handle_t c;
        if (nvs_open("games", NVS_READWRITE, &c) == ESP_OK)
        {
            for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) nvs_erase_key(c, keys[i]);
            for (unsigned i = 0; i < sizeof(seen) / sizeof(seen[0]); i++)
            {
                uint32_t hh = 5381;
                for (const char *q = seen[i]; *q; q++) hh = hh * 33 + (unsigned char)*q;
                char k[12];
                snprintf(k, sizeof(k), "h%08lx", (unsigned long)(hh & 0x0FFFFFFF));
                nvs_erase_key(c, k);
            }
            nvs_set_i32(c, "cln1202", 1);
            nvs_commit(c);
            nvs_close(c);
        }
        if (nvs_open("pet", NVS_READWRITE, &c) == ESP_OK) { nvs_erase_key(c, "st"); nvs_commit(c); nvs_close(c); }
    }

    // which menu? The Boot Manager tells us: 0 = Games, 1 = Studio
    nvs_handle_t h;
    int32_t mode = 0;
    if (nvs_open("bootmenu", NVS_READWRITE, &h) == ESP_OK)
    {
        nvs_get_i32(h, "mode", &mode);
        nvs_erase_key(h, "mode");
        nvs_commit(h);
        nvs_close(h);
    }
    // straight into one app (from the Boot Manager home screen): 2 = Camera, 3 = touch screen setup
    if (mode == 2) { sd_mount(); app_camera(); exit_to_bootmenu(); }
    if (mode == 3) { touch_setup(); exit_to_bootmenu(); }
    if (mode == 4)
    {
        // straight into one game or Studio app (recent apps in the Boot Manager): its name is in "gopen"
        char want[32] = "";
        size_t len = sizeof(want);
        if (nvs_open("bootmenu", NVS_READWRITE, &h) == ESP_OK)
        {
            if (nvs_get_str(h, "gopen", want, &len) != ESP_OK) want[0] = 0;
            nvs_erase_key(h, "gopen");
            nvs_commit(h);
            nvs_close(h);
        }
        for (int k = 0; k < 2; k++)
        {
            const game_t *l = k ? studio : games;
            int n = k ? STUDIO_COUNT : GAME_COUNT_INIT;
            for (int i = 0; i < n; i++)
                if (!strcmp(l[i].name, want))
                {
                    list = l;
                    list_n = n;
                    if (k) last_key = "last_s";
                    sd_mount();
                    run_game(&l[i]);
                    exit_to_bootmenu();   // back where you came from
                }
        }
    }
    if (mode == 1) { list = studio; list_n = STUDIO_COUNT; list_title = "STUDIO"; last_key = "last_s"; tabs = STUDIO_TABS; tab_n = 5; }

    int last = score_load(last_key, 0);
    if (last < 0 || last >= list_n) last = 0;
    set_tab(score_load(mode == 1 ? "tab_s" : "tab", 0), last);
    bool dirty = true;
    while (1)
    {
        input_event_t ev = game_input();
        int old = sel, old_tab = tab;
        bool old_focus = tab_focus;
        if (tab_focus)
        {
            if (ev == EV_LEFT) set_tab(tab - 1, vis_n ? vis[sel] : 0);
            else if (ev == EV_RIGHT) set_tab(tab + 1, vis_n ? vis[sel] : 0);
            else if ((ev == EV_DOWN || ev == EV_SELECT) && vis_n) tab_focus = false;
            else if (ev == EV_STOP) exit_to_bootmenu();
        }
        else
        {
            if (ev == EV_LEFT && vis_n) sel = (sel + vis_n - 1) % vis_n;
            else if (ev == EV_RIGHT && vis_n) sel = (sel + 1) % vis_n;
            else if (ev == EV_UP) { if (sel >= COLS) sel -= COLS; else tab_focus = true; }
            else if (ev == EV_DOWN) sel = sel + COLS < vis_n ? sel + COLS : (sel / COLS < (vis_n - 1) / COLS ? vis_n - 1 : sel);
            else if (ev == EV_STOP) exit_to_bootmenu();   // GPIO3 or B = back to the Boot Manager
            else if (ev == EV_SELECT_LONG && vis_n) { help_show(list[vis[sel]].name, mix(list[vis[sel]].color, 420)); dirty = true; }
            else if (ev == EV_SELECT && vis_n) { SFX_SELECT(); run_game(&list[vis[sel]]); dirty = true; }
        }
        if (ev == EV_OPTION) dirty = true;   // SELECT already switched the sound in game_input()

        // touch: tap a tab, tap a tile = play it, tap the info bar = how to play
        int tx, ty;
        if (touch_tap(&tx, &ty))
        {
            if (ty >= TAB_Y - 3 && ty < TAB_Y + TAB_H + 3)
            {
                for (int i = 0; i < tab_n; i++)
                    if (tx >= tab_x[i] && tx < tab_x[i] + tab_w[i]) set_tab(i, vis_n ? vis[sel] : 0);
            }
            else if (ty >= GRID_Y && ty < GRID_Y + VIS_ROWS * CELL_H)
            {
                int c = (tx - 4) / CELL_W, r = (ty - GRID_Y) / CELL_H, k = (top_row + r) * COLS + c;
                if (c >= 0 && c < COLS && k < vis_n)
                {
                    sel = k;
                    tab_focus = false;
                    draw_menu();
                    SFX_SELECT();
                    run_game(&list[vis[sel]]);
                    dirty = true;
                }
            }
            else if (ty >= INFO_Y && vis_n) { help_show(list[vis[sel]].name, mix(list[vis[sel]].color, 420)); dirty = true; }
            else if (ty < TAB_Y - 3 && top_row > 0) { sel -= COLS; if (sel < 0) sel = 0; }
        }
        if (tab != old_tab) score_save(mode == 1 ? "tab_s" : "tab", tab);
        if (sel != old || tab != old_tab || tab_focus != old_focus) { SFX_MOVE(); dirty = true; }
        if (dirty) { draw_menu(); dirty = false; }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
