// Games: a menu of small games, plus a shortcut to DOOM.
#include "games.h"
#if CONFIG_IDF_TARGET_ESP32P4
#include "wlan.h"
#include "webui.h"
#endif
#include "esp_heap_caps.h"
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
static const char *last_key = "last";
static const char *const *tabs = GAME_TABS;
static int tab_n = 7;

// ------------------------------------------------------------------ tile icons

// ------------------------------------------------------------------ the menu
// A header, a row of tabs (All, Action, Puzzle...), a "spotlight" card with the chosen game on the left and a grid of
// tiles (3 across, it scrolls) on the right. The background glows in the color of the chosen game.
// START = how to play. Tap a tile = choose it, tap it again (or the Play button) = play it.

#define HDR_H 24
#define TAB_Y 28
#define TAB_H 18
#define GRID_X 116
#define GRID_Y 52
#define COLS 3
#define CELL_W 66
#define CELL_H 62
#define VIS_ROWS 3
#define TILE 42
#define HERO_X 8
#define HERO_Y 52
#define HERO_W 102
#define HERO_H 182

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

static unsigned lighter(unsigned rgb)   // an app color that is never too dark to glow
{
    int r = rgb >> 16 & 255, g = rgb >> 8 & 255, b = rgb & 255, m = r > g ? r : g;
    if (b > m) m = b;
    if (m < 1) return 0x39D6C2;
    if (m < 210) { r = r * 210 / m; g = g * 210 / m; b = b * 210 / m; }
    return r << 16 | g << 8 | b;
}

static void draw_tile(int i, int x, int y, bool s)
{
    const game_t *g = &list[i];
    if (s) gfx_round_rect(x - 3, y - 3, TILE + 6, TILE + 6, 15, th.bright);
    gfx_round_rect(x, y, TILE, TILE, 12, HEX(g->color));
    game_icon(g->icon, x + TILE / 2, y + TILE / 2, HEX(0xFFFFFF), HEX(g->color));
    if (g->fresh)
    {
        gfx_circle(x + TILE - 3, y + 3, 6, th.light ? HEX(0xFFFFFF) : HEX(TH_BG));
        gfx_circle(x + TILE - 3, y + 3, 4, HEX(0xFF4D7A));
    }
}

// the big icon of the spotlight card: the small one, drawn twice as big with smooth steps
static void big_tile(int i, int cx, int cy)
{
    static uint16_t *t;
    if (!t) t = heap_caps_malloc(TILE * TILE * 2, MALLOC_CAP_SPIRAM);
    const game_t *g = &list[i];
    int S = 72, x0 = cx - S / 2, y0 = cy - S / 2;
    gfx_round_rect(x0 - 1, y0 + 3, S + 2, S, 18, gfx_mix(HEX(lighter(g->color)), th.light ? 0xFFFF : 0, 170));
    if (!t) { gfx_round_rect(x0, y0, S, S, 18, HEX(g->color)); return; }
    uint16_t *fb = lcd_framebuffer();
    int ax = cx - TILE / 2, ay = cy - TILE / 2;
    gfx_rect(ax, ay, TILE, TILE, HEX(g->color));
    game_icon(g->icon, cx, cy, HEX(0xFFFFFF), HEX(g->color));
    for (int y = 0; y < TILE; y++) memcpy(t + y * TILE, fb + (ay + y) * SCREEN_W + ax, TILE * 2);
    gfx_round_rect(x0, y0, S, S, 18, HEX(g->color));
    int in = 5;
    for (int y = in; y < S - in; y++)
        for (int x = in; x < S - in; x++)
        {
            int u = x * (TILE - 1) * 256 / (S - 1), v = y * (TILE - 1) * 256 / (S - 1);
            int ux = u >> 8, vy = v >> 8, fu = u & 255, fv = v & 255;
            int ux1 = ux < TILE - 1 ? ux + 1 : ux, vy1 = vy < TILE - 1 ? vy + 1 : vy;
            uint16_t a = gfx_mix(t[vy * TILE + ux], t[vy * TILE + ux1], fu), b = gfx_mix(t[vy1 * TILE + ux], t[vy1 * TILE + ux1], fu);
            uint16_t q = gfx_mix(a, b, fv);
            if (q != HEX(g->color)) fb[(y0 + y) * SCREEN_W + x0 + x] = q;
        }
}

// text in a narrow column: breaks between words, at most max lines. Returns the y below it.
static int column(int cx, int y, int w, const char *t, const font_t *f, uint16_t col, int max)
{
    char line[64] = "";
    while (*t && max > 0)
    {
        const char *e = strchr(t, ' ');
        int l = e ? (int)(e - t) : (int)strlen(t);
        char tryit[128];
        snprintf(tryit, sizeof(tryit), "%s%s%.*s", line, *line ? " " : "", l, t);
        if (*line && gfx_text_width(tryit, f) > w)
        {
            max--;
            if (!max) strlcat(line, "...", sizeof(line));
            int tw = gfx_text_width(line, f);
            gfx_text(cx - (tw > w ? w : tw) / 2, y, line, f, col, w);
            y += f->height;
            line[0] = 0;
            continue;
        }
        strlcpy(line, tryit, sizeof(line));
        t += l;
        while (*t == ' ') t++;
    }
    if (*line && max > 0)
    {
        int tw = gfx_text_width(line, f);
        gfx_text(cx - (tw > w ? w : tw) / 2, y, line, f, col, w);
        y += f->height;
    }
    return y;
}

static void draw_menu(void)
{
    bool studio_list = list != games;
    uint16_t theme = studio_list ? C_PURPLE : th.accent;   // (Dark / Light + accent: Boot Manager > Settings)
    uint16_t gold = th.light ? HEX(0xB07800) : C_YELLOW;
#if CONFIG_IDF_TARGET_ESP32P4
    gfx_glow(vis_n ? lighter(list[vis[sel]].color) : 0);   // (painting a new glow takes the older board too long)
#endif
    gfx_clear(th.bg);
    char t[48];
    gfx_text(12, 5, studio_list ? "Studio" : "Games", F_BOLD, th.bright, 0);
    snprintf(t, sizeof(t), "%d / %d", vis_n ? sel + 1 : 0, vis_n);
    gfx_text(22 + gfx_text_width(studio_list ? "Studio" : "Games", F_BOLD), 6, t, F_SMALL, th.dim, 0);
    const char *snd = sfx_enabled() ? "Sound on" : "Sound off";
    int sw = gfx_text_width(snd, F_SMALL) + 16;
    gfx_round_rect(SCREEN_W - 8 - sw, 4, sw, 18, 9, th.card);
    gfx_text(SCREEN_W - sw, 5, snd, F_SMALL, sfx_enabled() ? (th.light ? HEX(0x12804A) : C_GREEN) : th.muted, 0);

    // tabs
    int x = 8, room = SCREEN_W - 16 - 2 * (tab_n - 1);
    for (int i = 0; i < tab_n; i++) room -= gfx_text_width(tabs[i], F_BOLD_S);
    int pad = room / tab_n > 20 ? 20 : room / tab_n;       // the tabs share the room that's left
    for (int i = 0; i < tab_n; i++)
    {
        int w = gfx_text_width(tabs[i], F_BOLD_S) + pad;
        tab_x[i] = x; tab_w[i] = w;
        bool on = i == tab;
        if (on && tab_focus) gfx_round_rect(x - 2, TAB_Y - 2, w + 4, TAB_H + 4, 11, th.bright);
        if (on) gfx_round_rect(x, TAB_Y, w, TAB_H, 9, theme);
        gfx_text_center(x + w / 2, TAB_Y + 2, tabs[i], F_BOLD_S, on ? (studio_list ? HEX(0x0B0F17) : th.on_accent) : th.muted);
        x += w + 2;
    }

    // the tiles (the grid scrolls so the chosen one is always on the screen)
    int rows = (vis_n + COLS - 1) / COLS;
    if (sel / COLS < top_row) top_row = sel / COLS;
    if (sel / COLS > top_row + VIS_ROWS - 1) top_row = sel / COLS - VIS_ROWS + 1;
    if (top_row > rows - VIS_ROWS) top_row = rows - VIS_ROWS > 0 ? rows - VIS_ROWS : 0;
    for (int k = top_row * COLS; k < vis_n && k < (top_row + VIS_ROWS) * COLS; k++)
    {
        int i = vis[k];
        int cx = GRID_X + (k % COLS) * CELL_W + CELL_W / 2, y = GRID_Y + (k / COLS - top_row) * CELL_H + 3;
        bool s = k == sel && !tab_focus;
        draw_tile(i, cx - TILE / 2, y, s);
        const char *lab = list[i].label ? list[i].label : list[i].name;
        const font_t *f = s ? F_BOLD_S : F_SMALL;
        int tw = gfx_text_width(lab, f);
        if (tw > CELL_W) { f = F_BOLD_S; tw = gfx_text_width(lab, f); }
        gfx_text(cx - (tw > CELL_W ? CELL_W : tw) / 2, y + TILE + 3, lab, f, s ? th.bright : th.muted, CELL_W);
    }
    if (rows > VIS_ROWS)
    {
        int track = VIS_ROWS * CELL_H - 10, bh = track * VIS_ROWS / rows;
        gfx_rect(SCREEN_W - 4, GRID_Y + 4, 2, track, th.line);
        gfx_round_rect(SCREEN_W - 5, GRID_Y + 4 + (track - bh) * top_row / (rows - VIS_ROWS), 4, bh, 2, theme);
    }

    // the spotlight card
    gfx_round_rect(HERO_X, HERO_Y, HERO_W, HERO_H, 14, th.card);
    if (vis_n)
    {
        int i = vis[sel], cx = HERO_X + HERO_W / 2;
        const game_t *g = &list[i];
        big_tile(i, cx, HERO_Y + 46);
        int y = column(cx, HERO_Y + 89, HERO_W - 8, g->name, F_BOLD_S, th.bright, 1) + 1;
        int v = g->best_key ? score_load(g->best_key, -1) : -1;
        if (v >= 0)
        {
            snprintf(t, sizeof(t), g->best_fmt, v);
            column(cx, HERO_Y + 141, HERO_W - 8, t, F_BOLD_S, gold, 1);
        }
        column(cx, y, HERO_W - 10, g->about, F_SMALL, th.muted, v >= 0 ? 2 : 3);
        gfx_button(HERO_X + 10, HERO_Y + 157, HERO_W - 20, 19, studio_list ? "Open" : "Play", true, theme);
        gfx_text(SCREEN_W - 18 - sw - gfx_text_width("#: help", F_SMALL), 6, "#: help", F_SMALL, th.dim, 0);
    }
    else gfx_text_center(HERO_X + HERO_W / 2, HERO_Y + 80, "Nothing here", F_SMALL, th.muted);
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
    help_color = HEX(lighter(g->color));
    gfx_glow(lighter(g->color));                   // every app has its own glow
    gfx_clear(C_BG);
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
#if CONFIG_IDF_TARGET_ESP32P4
    wlan_start();   // for the web page (Remote): it connects in the background
    webui_init();
#endif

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
    if (mode == 1) { list = studio; list_n = STUDIO_COUNT; last_key = "last_s"; tabs = STUDIO_TABS; tab_n = 5; }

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
            else if (ev == EV_SELECT_LONG && vis_n) { help_show(list[vis[sel]].name, HEX(lighter(list[vis[sel]].color))); dirty = true; }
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
            else if (tx >= GRID_X && ty >= GRID_Y)
            {
                int c = (tx - GRID_X) / CELL_W, r = (ty - GRID_Y) / CELL_H, k = (top_row + r) * COLS + c;
                if (c < COLS && k < vis_n)
                {
                    bool again = k == sel && !tab_focus;
                    sel = k;
                    tab_focus = false;
                    if (again) { SFX_SELECT(); run_game(&list[vis[sel]]); dirty = true; }
                }
            }
            else if (ty >= HERO_Y + 150 && vis_n) { SFX_SELECT(); run_game(&list[vis[sel]]); dirty = true; }
            else if (ty >= HERO_Y && vis_n) { help_show(list[vis[sel]].name, HEX(lighter(list[vis[sel]].color))); dirty = true; }
            else if (ty < TAB_Y - 3 && top_row > 0) { sel -= COLS; if (sel < 0) sel = 0; }
        }
        if (tab != old_tab) score_save(mode == 1 ? "tab_s" : "tab", tab);
        if (sel != old || tab != old_tab || tab_focus != old_focus) { SFX_MOVE(); dirty = true; }
        if (dirty) { draw_menu(); dirty = false; }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
