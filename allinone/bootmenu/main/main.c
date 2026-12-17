// Boot Manager: the home screen of the device. A phone-style grid of apps, a status bar,
// Settings (switch modules on/off and more) and System Information.
//
// Locked out (joystick, buttons and touch switched off)? Two rescues that always work:
//   - hold the keys A + B while the device starts, or
//   - press the key C 5 times fast on the home screen.
// Both switch every module back on.
#include <stdio.h>
#include <string.h>
#include <dirent.h>
#include <strings.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <math.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "driver/sdspi_host.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "board.h"
#include "lcd.h"
#include "gfx.h"
#include "input.h"
#include "tests.h"
#include "quick.h"
#include "lock.h"
#include "topbar.h"
#include "bgmusic.h"
#include "transition.h"
#include "wallpaper.h"
#include "jokes.h"
#include "retro.h"
#include "touch.h"
#include "link.h"
#include "syscfg.h"
#include "calevents.h"
#include "appcat.h"
#include "osparts.h"
#include "online.h"
#include "pad.h"
#if HAVE_ONLINE
#include "wlan.h"
#include "webui.h"
void draw_weather_icon(int code, bool day, int cx, int cy, int size, uint16_t bg);   // station/main/icons.c
#endif

#include "theme.h"
// the colors follow Settings > Look & Colors (Dark / Light + accent, see theme.h)
void dht_start(void);                               // station/main/dht.c
bool dht_get(float *temp_c, float *hum);
#define C_BG     th.bg
#define C_BAR    th.bar
#define C_CARD   th.card
#define C_TEXT   th.text
#define C_BRIGHT th.bright
#define C_DIM    th.dim
#define C_ONACC  th.on_accent
#define C_GREEN  HEX(0x40D060)
#define C_RED    HEX(0xFF5C5C)
#define C_ORANGE HEX(0xFFB454)

#define F_TEXT  (&font_normal)
#define F_SMALL (&font_small)
#define F_BOLD  (&font_bold)
#define F_BOLDS (&font_bold_s)

static uint16_t accent, accent_dark;

// ---------------------------------------------------------------- the apps on the home screen

enum { K_APP, K_SETTINGS, K_INFO, K_RESTART, K_JOKES, K_RETRO, K_STORE, K_REMOTE, K_GAME };   // K_GAME: an app of the Games program (its name there = the title, mode = its icon)
typedef struct {
    const char *title;
    const char *subtitle;
    const char *partition;   // which program in the flash
    int mode;                // which part of it to open
    int kind;
    unsigned color;          // tile color
} entry_t;

static const entry_t entries[] = {
    {"Games", "Runner, Tilt Racer, Pet, Chess and 30 more", "games", 0, K_APP, 0x3A6FE6},
    {"Studio", "Pixel Art, Code Lab, Photo Booth, music makers...", "games", 1, K_APP, 0xB05CE0},
    {"Camera", "Photos, video, slow-mo and time-lapse", "games", 2, K_APP, 0x2C3440},
    {"Media", "Music, videos and pictures", "player", 0, K_APP, 0xF0505A},
    {"Weather", "Clock, weather and forecast", "station", 0, K_APP, 0x2E9BE8},
    {"AI Chat", "Talk with Sparky the AI (WiFi + ai.txt)", "station", 1, K_APP, 0x24B38A},
    {"Timer", "Stopwatch, timer, focus mode, alarm clock", "station", 2, K_APP, 0xF08A24},
    {"Files", "Look inside the SD card and the flash", "station", 3, K_APP, 0xE0B43A},
    {"DOOM", "Straight into DOOM", "prboom-go", 0, K_APP, 0x8A1A1A},
    {"Settings", "Modules on/off, start-up, theme, camera board", NULL, 0, K_SETTINGS, 0x5A6478},
    {"About", "System information", NULL, 0, K_INFO, 0x3A4A60},
    {"Restart", "Start the device again", NULL, 0, K_RESTART, 0x303846},
    // new apps go at the end (the number of an app is saved for "Start automatically")
    {"Browser", "Search and read the web (WiFi)", "station", 4, K_APP, 0x2A7FD4},
    {"Terminal", "Commands: ls, cd, ping, wget, calc...", "station", 5, K_APP, 0x1E2A22},
    {"Jokes", "Jokes, riddles and fun facts to make you laugh", NULL, 0, K_JOKES, 0xE8A21C},
    {"Calendar", "Birthdays, events, school tests and holidays", "station", 6, K_APP, 0xE84A5F},
    {"PC Transfer", "Send songs, videos and pictures over WiFi", "station", 7, K_APP, 0x16A394},
    {"Retro Games", "NES, Game Boy, Sega, SNES... games from the SD card", "retro-core", 0, K_RETRO, 0x7A2FD0},
    {"Wolfenstein 3D", "The classic 3D maze shooter (free episode, SD card)", "wolf3d", 0, K_APP, 0x4A5A3A},
    {"App Store", "Add or remove apps and games", NULL, 0, K_STORE, 0x1E88E5},
    {"Radio", "Radio stations from every country (WiFi)", "station", 9, K_APP, 0xE8407A},
    {"World Clock", "What time is it in Tokyo? Day and night on the map", "station", 10, K_APP, 0x2B4C9B},
    {"Money", "What is 10 euro in dollars? Today's rates (WiFi)", "station", 11, K_APP, 0x2E9E5B},
    {"Remote", "This screen on your phone or computer (WiFi)", NULL, 0, K_REMOTE, 0x6A4AE0},
    {"Voice Recorder", "Record your voice or a talk, with an amplifier", "games", 63, K_GAME, 0xB02A3A},
    {"Calculator", "Type with the keypad: + - x and divide", "games", 25, K_GAME, 0xE07A1A},
    {"Flashlight", "The screen or the light of the camera board", "games", 57, K_GAME, 0xC89A20},
    {"Notepad", "Type texts and keep them on the SD card", "games", 19, K_GAME, 0x3A6AC0},
    {"Paint", "Draw with your finger, save the picture", "games", 17, K_GAME, 0x2AA08A},
    {"Piano", "Play 16 instruments, or learn a song", "games", 24, K_GAME, 0x3A3A48},
};
// the order on the home screen
static const int8_t ORDER[] = {0, 1, 3, 20, 4, 2, 24, 25, 26, 8, 5, 12, 23, 27, 28, 29, 6, 21, 22, 15, 14, 16, 7, 13, 17, 18, 19, 9, 10, 11};
#define RETRO_ENTRY 17
#define ENTRY_COUNT (int)(sizeof(entries) / sizeof(entries[0]))
#define STORE_ENTRY 19
// the name under the tile (the long ones have a short one)
static const char *tile_name(int i) { return i == 24 ? "Recorder" : entries[i].title; }

// apps you removed in the App Store don't show on the home screen. These always stay:
static bool core_entry(int i)
{
    static const char *const keep[] = {"Games", "Studio", "Media", "Settings", "About", "Restart", "Browser", "App Store"};
    for (unsigned k = 0; k < sizeof(keep) / sizeof(keep[0]); k++) if (!strcmp(entries[i].title, keep[k])) return true;
    return false;
}
static bool hidden[ENTRY_COUNT];
static int vis[ENTRY_COUNT], vis_n;   // the apps on the home screen, in order
static void refresh_hidden(void)
{
    vis_n = 0;
    _Static_assert(sizeof(ORDER) == ENTRY_COUNT, "every app needs a place in ORDER");
    for (int k = 0; k < ENTRY_COUNT; k++)
    {
        int i = ORDER[k];
        hidden[i] = !core_entry(i) && app_removed(entries[i].title);
#if CONFIG_IDF_TARGET_ESP32P4
        // these programs are not on the ESP32-P4 board yet
        if (entries[i].partition && (!strcmp(entries[i].partition, "retro-core") ||
                                     !strcmp(entries[i].partition, "wolf3d"))) hidden[i] = true;
#else
        if (i >= 20) hidden[i] = true;       // Radio, World Clock, Money, Phone Remote: only on the ESP32-P4 board
#endif
        if (!hidden[i]) vis[vis_n++] = i;
    }
}
static int pos_of(int e) { for (int k = 0; k < vis_n; k++) if (vis[k] == e) return k; return 0; }
#define COLS 3
#define GRID_X 112
#define CELL_W 67
#define CELL_H 68
#define GRID_Y 30
#define VIS_ROWS 3      // 3 rows of apps on the screen, the grid scrolls for more
static int top_row = 0;

static int sel = 0;
static int sel_home(void) { return sel >= 0 && sel < ENTRY_COUNT ? sel : 0; }
static void set_sel_home(int e) { sel = e; }
static int countdown = -1;
static bool sd_ok;
static bool sd_module;     // an old SD card module on the SPI3 pins (instead of the camera board)
static bool cam_link;      // the camera board answers on the link wires
static lk_info_t cam_info;

// ---------------------------------------------------------------- helpers

static int nvs_get(const char *ns, const char *key, int def)
{
    nvs_handle_t h;
    int32_t v = def;
    if (nvs_open(ns, NVS_READONLY, &h) == ESP_OK) { nvs_get_i32(h, key, &v); nvs_close(h); }
    return v;
}

static void nvs_put(const char *ns, const char *key, int v)
{
    nvs_handle_t h;
    if (nvs_open(ns, NVS_READWRITE, &h) == ESP_OK) { nvs_set_i32(h, key, v); nvs_commit(h); nvs_close(h); }
}

static bool app_installed(const char *label)
{
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, label);
    esp_app_desc_t desc;
    return p && esp_ota_get_partition_description(p, &desc) == ESP_OK;
}

static void apply_theme(void)
{
    theme_load();
    accent = th.accent;
    accent_dark = th.accent_soft;
}

static void message_screen(const char *line1, const char *line2)
{
    gfx_clear(C_BG);
    gfx_text_center(SCREEN_W / 2, 100, line1, F_BOLD, C_BRIGHT);
    if (line2) gfx_text_center(SCREEN_W / 2, 126, line2, F_SMALL, C_DIM);
    lcd_flush();
}

static void draw_glyph(int i, int cx, int cy);
static void app_store(void);
static void recents_screen(void);
static int sel_home(void);
static void set_sel_home(int e);
static void draw_home(void);
static void open_entry(int i);
static int launch_i;
static void launch_glyph(int cx, int cy) { draw_glyph(launch_i, cx, cy); }

static void start_part(int i, const char *part)
{
    const entry_t *e = &entries[i];
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, part);
    launch_i = i;
    if (p) trans_launch(e->title, e->color, launch_glyph);   // the tile grows to the full screen
    if (!p || esp_ota_set_boot_partition(p) != ESP_OK)
    {
        message_screen("Not installed", "This program isn't on the flash yet.");
        vTaskDelay(pdMS_TO_TICKS(2000));
        countdown = -1;
        return;
    }
    nvs_put("bootmenu", "last", i);
    nvs_put("bootmenu", "mode", e->mode);   // tell the program which part to open
    bgm_before_switch();                    // the music goes on from here (in the Media Player / back home)
    vTaskDelay(pdMS_TO_TICKS(150));
    esp_restart(); // fresh RAM for the next program
}

static void start_entry(int i) { start_part(i, entries[i].partition); }

static bool mount_sd(void)
{
#if CONFIG_IDF_TARGET_ESP32P4
    return link_mount_sd(SD_MOUNT);   // the SD slot on the board
#else
    spi_bus_config_t bus = {
        .mosi_io_num = PIN_SD_MOSI, .miso_io_num = PIN_SD_MISO, .sclk_io_num = PIN_SD_SCK,
        .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = 4096,
    };
    if (spi_bus_initialize(SPI3_HOST, &bus, SPI_DMA_CH_AUTO) != ESP_OK)
        return false;
    gpio_set_pull_mode(PIN_SD_MISO, GPIO_PULLUP_ONLY);
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SPI3_HOST;
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.host_id = SPI3_HOST;
    slot.gpio_cs = PIN_SD_CS;
    esp_vfs_fat_mount_config_t mount = {.format_if_mount_failed = false, .max_files = 2};
    sdmmc_card_t *card;
    if (esp_vfs_fat_sdspi_mount(SD_MOUNT, &host, &slot, &mount, &card) == ESP_OK) return true;
    spi_bus_free(SPI3_HOST);   // give the pins back (for the camera board link)
    return false;
#endif
}

// Look for the camera board (it has the SD card now). If it isn't there, try an old SD module.
static void start_storage(void)
{
#if CONFIG_IDF_TARGET_ESP32P4
    // the ESP32-P4: the SD card sits in the board itself, the camera board is only a camera
    sd_ok = mount_sd();
    cam_link = link_start(300);
    if (cam_link) link_ping(&cam_info);
#else
    cam_link = link_start(800);
    if (cam_link)
    {
        link_ping(&cam_info);
        sd_ok = link_mount_sd(SD_MOUNT) && cam_info.sd_ok;
        return;
    }
    link_stop();
    sd_module = sd_ok = mount_sd();
    if (!sd_module && sys_on(SYS_CAM)) link_start(0);   // keep listening: the camera board may come later
#endif
}

// every 2 seconds: is the camera board (still) there? true = something changed on screen
static bool check_link(void)
{
    if (sd_module || !sys_on(SYS_CAM)) return false;
    lk_info_t info;
    bool now = link_ping(&info);
    bool changed = now != cam_link || (now && (info.sd_ok != cam_info.sd_ok || info.cam_ok != cam_info.cam_ok));
    if (now)
    {
        if (!cam_link) link_call(LK_RESET, 0, NULL, 0, NULL, 0, NULL, NULL, 300);
        cam_info = info;
#if !CONFIG_IDF_TARGET_ESP32P4
        sd_ok = link_mount_sd(SD_MOUNT) && info.sd_ok;
#endif
    }
#if !CONFIG_IDF_TARGET_ESP32P4
    else sd_ok = false;
#endif
    cam_link = now;
    return changed;
}

#if CONFIG_IDF_TARGET_ESP32P4   // (only the P4 board plays these)
#define SONG_M4A ".m4a"
#define VIDEO_MP4 ".mp4"
#else
#define SONG_M4A NULL
#define VIDEO_MP4 NULL
#endif
static int count_files(const char *dir, const char *ext1, const char *ext2)
{
    DIR *d = opendir(dir);
    if (!d) return 0;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)))
    {
        const char *dot = strrchr(e->d_name, '.');
        if (dot && e->d_name[0] != '.' && (!strcasecmp(dot, ext1) || (ext2 && !strcasecmp(dot, ext2))))
            n++;
    }
    closedir(d);
    return n;
}

// the rescue: every module back on
static void rescue(const char *why)
{
    sys_reset();
    touch_reload();
    apply_theme();
    gfx_clear(C_BG);
    gfx_round_rect(20, 60, SCREEN_W - 40, 110, 14, C_CARD);
    gfx_text_center(SCREEN_W / 2, 74, "RESCUE", F_BOLD, C_ORANGE);
    gfx_text_center(SCREEN_W / 2, 100, why, F_SMALL, C_TEXT);
    gfx_text_center(SCREEN_W / 2, 120, "All settings are back to normal:", F_SMALL, C_TEXT);
    gfx_text_center(SCREEN_W / 2, 138, "every module is switched on again.", F_SMALL, C_TEXT);
    lcd_flush();
    vTaskDelay(pdMS_TO_TICKS(2500));
}

// ---------------------------------------------------------------- drawing

static void draw_status_bar(const char *title)
{
    gfx_rect(0, 0, SCREEN_W, 20, C_BAR);
    // left: the clock (once the Weather Station set it from the internet) or the name
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    char s[32];
    if (tm.tm_year + 1900 >= 2024)
    {
        if (sys_get(SYS_CLOCK24)) strftime(s, sizeof(s), "%H:%M", &tm);
        else strftime(s, sizeof(s), "%I:%M %p", &tm);
    }
    else snprintf(s, sizeof(s), BOARD_NAME);
    gfx_text(8, 3, s, F_BOLDS, C_BRIGHT, 0);
    if (title) gfx_text_center(SCREEN_W / 2, 3, title, F_BOLDS, C_TEXT);
    if (sys_get(SYS_STATUSBAR) == 1) return;
    // right: SD card, camera board, automatic start
    int x = SCREEN_W - 8;
#if HAVE_ONLINE
    if (net_ready()) { x -= 20; wifi_icon(x, 2, net_level(), net_conn_state() == CONN_BUSY, C_BRIGHT, C_DIM); x -= 6; }
#endif
    if (sd_ok)
    {
        x -= 11;
        gfx_rect(x, 5, 9, 11, C_TEXT); gfx_triangle(x + 6, 5, x + 9, 5, x + 9, 8, C_BAR);
        gfx_rect(x + 2, 7, 1, 3, C_BAR); gfx_rect(x + 4, 7, 1, 3, C_BAR);
        x -= 6;
    }
    if (cam_link)
    {
        x -= 16;
        gfx_round_rect(x, 6, 15, 10, 2, C_GREEN); gfx_rect(x + 4, 4, 6, 3, C_GREEN);
        gfx_circle(x + 7, 11, 3, C_BAR); gfx_circle(x + 7, 11, 1, C_GREEN);
        x -= 6;
    }
    if (countdown >= 0)
    {
        snprintf(s, sizeof(s), "auto %ds", countdown);
        x -= gfx_text_width(s, F_SMALL);
        gfx_text(x, 4, s, F_SMALL, C_ORANGE, 0);
    }
}

// a little picture for every app (inside a 44x44 tile centered on cx, cy)
static void draw_glyph(int i, int cx, int cy)
{
    uint16_t W = HEX(0xFFFFFF), K = HEX(0x101010), T = HEX(entries[i].color);
    if (entries[i].kind == K_GAME) { game_icon(entries[i].mode, cx, cy - 1, W, T); return; }
    switch (i)
    {
    case 0: // Games: a controller
        gfx_round_rect(cx - 15, cy - 7, 30, 15, 7, W);
        gfx_rect(cx - 10, cy - 1, 7, 2, K); gfx_rect(cx - 7, cy - 4, 2, 7, K);
        gfx_circle(cx + 6, cy - 2, 2, HEX(0xFF5050)); gfx_circle(cx + 10, cy + 2, 2, HEX(0x40C0FF));
        break;
    case 1: // Studio: a paint palette
        gfx_circle(cx, cy, 14, HEX(0xF4E2C4)); gfx_circle(cx + 7, cy + 6, 4, T);
        gfx_circle(cx - 6, cy - 6, 3, HEX(0xFF4A4A)); gfx_circle(cx + 2, cy - 8, 3, HEX(0x3AA0FF));
        gfx_circle(cx + 8, cy - 2, 3, HEX(0x40D060)); gfx_circle(cx - 8, cy + 3, 3, HEX(0xFFD040));
        break;
    case 2: // Camera
        gfx_round_rect(cx - 15, cy - 8, 30, 20, 5, HEX(0xD0D6DE)); gfx_rect(cx - 6, cy - 12, 12, 5, HEX(0xD0D6DE));
        gfx_circle(cx, cy + 2, 8, K); gfx_circle(cx, cy + 2, 5, HEX(0x2050A0)); gfx_circle(cx - 2, cy, 2, HEX(0x9CC8FF));
        gfx_circle(cx + 10, cy - 4, 2, HEX(0xFF4040));
        break;
    case 3: // Media: a music note
        gfx_circle(cx - 6, cy + 8, 5, W); gfx_circle(cx + 8, cy + 5, 5, W);
        gfx_rect(cx - 2, cy - 12, 3, 20, W); gfx_rect(cx + 12, cy - 15, 3, 20, W);
        gfx_triangle(cx - 2, cy - 12, cx + 15, cy - 15, cx + 15, cy - 9, W); gfx_triangle(cx - 2, cy - 12, cx - 2, cy - 6, cx + 15, cy - 9, W);
        break;
    case 4: // Weather: sun and a cloud
        gfx_circle(cx - 5, cy - 5, 8, HEX(0xFFD23A));
        gfx_circle(cx + 2, cy + 6, 7, W); gfx_circle(cx + 10, cy + 7, 6, W); gfx_circle(cx - 6, cy + 8, 5, W); gfx_rect(cx - 6, cy + 8, 16, 6, W);
        break;
    case 5: // AI chat: a speech bubble with dots
        gfx_round_rect(cx - 15, cy - 11, 30, 20, 8, W); gfx_triangle(cx - 8, cy + 8, cx - 1, cy + 8, cx - 11, cy + 14, W);
        for (int k = -1; k <= 1; k++) gfx_circle(cx + k * 8, cy - 1, 2, T);
        break;
    case 6: // Timer: a stopwatch
        gfx_circle(cx, cy + 2, 13, W); gfx_circle(cx, cy + 2, 10, T); gfx_rect(cx - 3, cy - 15, 6, 4, W);
        gfx_rect(cx - 1, cy - 5, 2, 8, W); gfx_rect(cx, cy + 1, 6, 2, W);
        break;
    case 7: // Files: a folder
        gfx_round_rect(cx - 15, cy - 10, 13, 6, 2, HEX(0xFFF0C0)); gfx_round_rect(cx - 15, cy - 6, 30, 19, 3, HEX(0xFFF0C0));
        gfx_rect(cx - 15, cy - 2, 30, 1, T);
        break;
    case 8: // DOOM: a skull
        gfx_circle(cx, cy - 2, 12, HEX(0xE8D8C8)); gfx_rect(cx - 7, cy + 6, 14, 7, HEX(0xE8D8C8));
        gfx_circle(cx - 5, cy - 3, 4, K); gfx_circle(cx + 5, cy - 3, 4, K); gfx_triangle(cx, cy + 1, cx - 2, cy + 5, cx + 2, cy + 5, K);
        for (int k = -1; k <= 1; k++) gfx_rect(cx + k * 4 - 1, cy + 8, 2, 4, K);
        break;
    case 9: // Settings: a gear
        for (int k = 0; k < 8; k++)
        {
            static const int dx[8] = {0, 9, 13, 9, 0, -9, -13, -9}, dy[8] = {-13, -9, 0, 9, 13, 9, 0, -9};
            gfx_circle(cx + dx[k], cy + dy[k], 4, W);
        }
        gfx_circle(cx, cy, 11, W); gfx_circle(cx, cy, 5, T);
        break;
    case 10: // About: an "i"
        gfx_circle(cx, cy, 14, W); gfx_circle(cx, cy - 7, 2, T); gfx_rect(cx - 2, cy - 2, 4, 11, T);
        break;
    case 11: // Restart: a circle with a gap
        gfx_circle(cx, cy, 13, W); gfx_circle(cx, cy, 9, T);
        gfx_rect(cx - 2, cy - 15, 5, 9, T); gfx_rect(cx - 1, cy - 14, 3, 10, W);
        break;
    case 12: // Browser: a globe
        gfx_circle(cx, cy, 14, W); gfx_circle(cx, cy, 12, HEX(0x3A9BE8));
        gfx_circle(cx - 4, cy - 4, 5, HEX(0x5BC86A)); gfx_circle(cx + 5, cy + 4, 4, HEX(0x5BC86A)); gfx_circle(cx - 6, cy + 6, 2, HEX(0x5BC86A));
        gfx_rect(cx - 12, cy, 24, 1, HEX(0xBFE3FF)); gfx_rect(cx, cy - 12, 1, 24, HEX(0xBFE3FF));
        break;
    case 14: // Jokes: a laughing face
        gfx_circle(cx, cy, 14, HEX(0xFFE066));
        gfx_triangle(cx - 8, cy - 2, cx - 5, cy - 7, cx - 2, cy - 2, K);
        gfx_triangle(cx + 2, cy - 2, cx + 5, cy - 7, cx + 8, cy - 2, K);
        gfx_circle(cx, cy + 5, 6, K); gfx_rect(cx - 6, cy - 1, 13, 6, HEX(0xFFE066));
        gfx_circle(cx + 13, cy - 8, 3, HEX(0x6FC3FF));
        break;
    case 15: // Calendar: a page with a red top and today's number
    {
        gfx_round_rect(cx - 14, cy - 13, 28, 27, 5, W);
        gfx_round_rect(cx - 14, cy - 13, 28, 9, 4, HEX(0xFF4A4A)); gfx_rect(cx - 14, cy - 8, 28, 4, HEX(0xFF4A4A));
        gfx_rect(cx - 8, cy - 16, 2, 6, HEX(0x505050)); gfx_rect(cx + 6, cy - 16, 2, 6, HEX(0x505050));
        time_t t = time(NULL);
        struct tm tm;
        localtime_r(&t, &tm);
        char d[4];
        snprintf(d, sizeof(d), "%d", tm.tm_year + 1900 >= 2024 ? tm.tm_mday : 17);
        gfx_text_center(cx, cy - 4, d, F_BOLDS, HEX(0x202020));
        break;
    }
    case 16: // PC Transfer: a screen and an arrow down into a card
        gfx_round_rect(cx - 15, cy - 13, 26, 18, 3, W); gfx_rect(cx - 12, cy - 10, 20, 12, HEX(0x0E3C38));
        gfx_rect(cx - 5, cy + 5, 6, 3, W); gfx_rect(cx - 9, cy + 8, 14, 2, W);
        gfx_round_rect(cx + 4, cy - 2, 12, 15, 2, HEX(0x2A2A30)); gfx_rect(cx + 6, cy - 2, 8, 3, HEX(0xE0B43A));
        gfx_rect(cx + 9, cy - 16, 2, 8, HEX(0xFFE066)); gfx_triangle(cx + 6, cy - 9, cx + 14, cy - 9, cx + 10, cy - 4, HEX(0xFFE066));
        break;
    case 17: // Retro Games: an old game controller with a cable
        gfx_rect(cx - 1, cy - 16, 2, 8, HEX(0x303030));
        gfx_round_rect(cx - 16, cy - 8, 32, 17, 4, HEX(0xD8D8DC));
        gfx_rect(cx - 16, cy - 8, 32, 4, HEX(0x9A9AA4));
        gfx_rect(cx - 12, cy, 8, 2, K); gfx_rect(cx - 9, cy - 3, 2, 8, K);
        gfx_circle(cx + 6, cy + 2, 3, HEX(0xE02030)); gfx_circle(cx + 12, cy + 1, 3, HEX(0xE02030));
        gfx_rect(cx - 3, cy + 3, 5, 2, HEX(0x505050));
        break;
    case 19: // App Store: a shopping bag
        gfx_round_rect(cx - 13, cy - 8, 26, 22, 5, W);
        gfx_frame(cx - 7, cy - 15, 14, 10, 2, W);
        for (int q = 0; q < 4; q++) gfx_rect(cx - 6 + (q % 2) * 7, cy - 3 + (q / 2) * 7, 5, 5, q == 0 ? HEX(0xFF5A5F) : q == 1 ? HEX(0x3DDC97) : q == 2 ? HEX(0x4AA8FF) : HEX(0xFFC23A));
        break;
    case 18: // Wolfenstein 3D: a stone wall with a door in 3D
        gfx_rect(cx - 16, cy - 12, 32, 24, HEX(0x6E6E78));
        for (int r = 0; r < 4; r++)
            for (int k = 0; k < 4; k++)
                gfx_rect(cx - 16 + k * 8 + (r & 1) * 4, cy - 12 + r * 6, 7, 5, HEX(((r * 3 + k) & 1) ? 0x8A8A96 : 0x7A7A86));
        gfx_rect(cx - 6, cy - 8, 12, 20, HEX(0x2A8A9A)); gfx_rect(cx - 1, cy - 8, 2, 20, HEX(0x1A6070));
        gfx_triangle(cx - 16, cy + 12, cx + 16, cy + 12, cx, cy + 4, HEX(0x40404A));
        break;
    case 20: // Radio: an old radio with an antenna
        gfx_line(cx + 2, cy - 7, cx + 12, cy - 16, 2, W);
        gfx_round_rect(cx - 16, cy - 8, 32, 21, 5, W);
        gfx_circle(cx - 6, cy + 3, 7, T); gfx_circle(cx - 6, cy + 3, 4, W); gfx_circle(cx - 6, cy + 3, 2, T);
        gfx_rect(cx + 4, cy - 4, 9, 4, T); gfx_circle(cx + 6, cy + 7, 2, T); gfx_circle(cx + 12, cy + 7, 2, T);
        break;
    case 21: // World Clock: a globe with clock hands
        gfx_circle(cx, cy, 15, HEX(0x8FC6FF)); gfx_circle(cx - 5, cy - 5, 5, HEX(0x58C07A)); gfx_circle(cx + 6, cy + 5, 6, HEX(0x58C07A)); gfx_circle(cx + 8, cy - 8, 3, HEX(0x58C07A));
        gfx_line(cx, cy, cx, cy - 10, 3, W); gfx_line(cx, cy, cx + 7, cy + 3, 3, W); gfx_circle(cx, cy, 2, K);
        break;
    case 22: // Money: two coins
        gfx_circle(cx + 5, cy + 4, 11, HEX(0xC89018)); gfx_circle(cx + 5, cy + 4, 9, HEX(0xFFC93A));
        gfx_circle(cx - 5, cy - 4, 11, HEX(0x9AA4B0)); gfx_circle(cx - 5, cy - 4, 9, HEX(0xE4E9EF));
        gfx_text_center(cx - 5, cy - 11, "$", F_BOLDS, HEX(0x3A4450));
        break;
    case 23: // Phone Remote: a phone with waves
        gfx_round_rect(cx - 11, cy - 15, 18, 30, 4, W); gfx_rect(cx - 8, cy - 11, 12, 20, T); gfx_circle(cx - 2, cy + 12, 1, K);
        gfx_arc(cx + 4, cy - 1, 8, 2, 50, 130, W); gfx_arc(cx + 4, cy - 1, 12, 2, 50, 130, W);
        break;
    case 13: // Terminal: a screen with ">_"
        gfx_round_rect(cx - 16, cy - 12, 32, 24, 4, HEX(0xC8D0DA)); gfx_rect(cx - 13, cy - 9, 26, 18, HEX(0x0A0F0A));
        gfx_triangle(cx - 10, cy - 5, cx - 10, cy + 1, cx - 5, cy - 2, HEX(0x40E070));
        gfx_rect(cx - 3, cy + 3, 8, 2, HEX(0x40E070));
        break;
    }
}

// ---------------------------------------------------------------- "Today: ..." from the Calendar
static const char *today_note(void)
{
    static char note[64];
    static int64_t next;
    int64_t now = esp_timer_get_time();
    if (now < next) return note[0] ? note : NULL;
    next = now + 30000000;
    note[0] = 0;
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    if (tm.tm_year + 1900 < 2024) return NULL;
    static cal_event_t ev[CAL_MAX];
    int n = cal_load(ev), found = 0;
    for (int i = 0; i < n; i++)
        if (cal_on_day(&ev[i], tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday))
        {
            if (!found) snprintf(note, sizeof(note), ev[i].kind == CAL_BIRTHDAY ? "Today: %s's birthday!" : "Today: %s", ev[i].name);
            found++;
        }
    if (found > 1) { size_t l = strlen(note); snprintf(note + l, sizeof(note) - l, " (+%d)", found - 1); }
    return note[0] ? note : NULL;
}

// ---------------------------------------------------------------- the home screen in 3 looks
// Classic: the grid of apps (wide screen). Phone: the screen stands tall, a clock widget, 4 columns and a dock.
// PC: a desktop with icons and a taskbar with a Start button. All of them on the wallpaper.

enum { LOOK_CLASSIC = 0, LOOK_PHONE, LOOK_PHONE2, LOOK_PC };
static int look(void) { int l = sys_get(SYS_LOOK); return l >= 0 && l <= 3 ? l : 0; }
static bool phone(void) { return look() == LOOK_PHONE || look() == LOOK_PHONE2; }

typedef struct { int16_t x, y, w, h; int8_t entry; } cell_t;   // entry -1 = the PC Start button
static cell_t cells[ENTRY_COUNT + 6];
static int ncells;
static const int8_t DOCK[4] = {0, 3, 12, 9};   // phone dock: Games, Media, Browser, Settings
static bool start_open;                        // PC: the Start menu is open
static int start_sel;

static bool in_dock(int e) { for (int i = 0; i < 4; i++) if (DOCK[i] == e) return true; return false; }
// phone: 3 rows of apps fit above the dock, the rows scroll (cells keep their "virtual" place for the joystick)
static int ptop, prows;
#define P_ROW0 96
#define P_ROWH 58
static bool cell_shown(int k) { if (!phone() || k >= ncells - 4) return true; int r = (cells[k].y - P_ROW0) / P_ROWH; return r >= ptop && r < ptop + 3; }
static int cell_y(int k) { return !phone() ? cells[k].y : k >= ncells - 4 ? 270 : cells[k].y - ptop * P_ROWH; }

static void make_cells(void)
{
    ncells = 0;
    if (phone())
    {
        int k = 0;
        for (int q = 0; q < ENTRY_COUNT; q++)
        {
            int e = ORDER[q];
            if (in_dock(e) || hidden[e]) continue;
            int c = k % 4, r = k / 4;
            cells[ncells++] = (cell_t){c * 60 + 8, P_ROW0 + r * P_ROWH, 44, 44, e};
            k++;
        }
        prows = (k + 3) / 4;
        // the dock sits below the last row (for the joystick); it's drawn at the bottom of the screen
        for (int i = 0; i < 4; i++) cells[ncells++] = (cell_t){i * 60 + 8, P_ROW0 + prows * P_ROWH, 44, 44, DOCK[i]};
    }
    else if (look() == LOOK_PC)
    {
        for (int k = 0; k < vis_n; k++)
        {
            int e = vis[k], c = k / 4, r = k % 4;   // columns from the top left, like a desktop
            if (c > 4) break;
            cells[ncells++] = (cell_t){c * 64 + 14, 6 + r * 52, 36, 36, e};
        }
        cells[ncells++] = (cell_t){4, 218, 54, 20, -1};
    }
}

static int cell_of(int e) { for (int i = 0; i < ncells; i++) if (cells[i].entry == e) return i; return 0; }

// the nearest app in that direction
static int nav(int from, int dx, int dy)
{
    int best = -1, bestd = 1 << 30;
    int fx = cells[from].x + cells[from].w / 2, fy = cells[from].y + cells[from].h / 2;
    for (int i = 0; i < ncells; i++)
    {
        if (i == from) continue;
        int cx = cells[i].x + cells[i].w / 2, cy = cells[i].y + cells[i].h / 2;
        int ax = cx - fx, ay = cy - fy;
        if (dx && (ax * dx <= 0)) continue;
        if (dy && (ay * dy <= 0)) continue;
        int d = dx ? abs(ax) + 3 * abs(ay) : abs(ay) + 3 * abs(ax);
        if (d < bestd) { bestd = d; best = i; }
    }
    return best < 0 ? from : best;
}

// the WiFi sign: 4 bars (grey with a red \ = no WiFi). A tap on it opens the list of networks
static int wifi_x = -100, wifi_y, wifi_w = 20;
static void home_wifi(int x, int y)
{
#if HAVE_ONLINE
    wifi_x = x; wifi_y = y;
    if (net_ready()) wifi_icon(x, y, net_level(), net_conn_state() == CONN_BUSY, HEX(0xFFFFFF), HEX(0xB4BAC6));
    else wifi_icon(x, y, 0, false, HEX(0xFFFFFF), HEX(0xB4BAC6));
#endif
}
static bool wifi_tapped(int x, int y) { return x >= wifi_x - 14 && x < wifi_x + wifi_w + 14 && y >= wifi_y - 10 && y < wifi_y + 24; }

static void open_wifi(void)
{
#if HAVE_ONLINE
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, "station");
    if (!sys_on(SYS_WIFI)) sys_set(SYS_WIFI, 1);   // (it was switched off: you want it now)
    if (!p) return;
    trans_launch("WiFi", 0x2E9BE8, NULL);
    if (esp_ota_set_boot_partition(p) != ESP_OK) return;
    nvs_put("bootmenu", "mode", 8);               // the WiFi list lives in the Station program
    bgm_before_switch();
    vTaskDelay(pdMS_TO_TICKS(150));
    esp_restart();
#endif
}

static void glass_status_bar(void)
{
    int W = lcd_width();
    wp_shade(0, 0, W, 20, 120);
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    char s[32];
    if (tm.tm_year + 1900 >= 2024)
    {
        if (sys_get(SYS_CLOCK24)) strftime(s, sizeof(s), "%H:%M", &tm);
        else strftime(s, sizeof(s), "%I:%M %p", &tm);
    }
    else snprintf(s, sizeof(s), BOARD_NAME);
    if (!phone()) gfx_text(8, 3, s, F_BOLDS, C_BRIGHT, 0);
    int x = W - 8;
    if (HAVE_ONLINE) { x -= 20; home_wifi(x, 1); x -= 7; }
    if (sd_ok) { x -= 11; gfx_rect(x, 5, 9, 11, C_TEXT); gfx_rect(x + 2, 7, 1, 3, HEX(0x202020)); gfx_rect(x + 4, 7, 1, 3, HEX(0x202020)); x -= 6; }
    if (cam_link) { x -= 16; gfx_round_rect(x, 6, 15, 10, 2, C_GREEN); gfx_rect(x + 4, 4, 6, 3, C_GREEN); gfx_circle(x + 7, 11, 2, HEX(0x202020)); x -= 6; }
    if (phone()) quick_levels(6, 2, C_BRIGHT);
}

static void tile(int i, int x, int y, int size, bool hl, int radius)
{
    bool missing = entries[i].partition && !app_installed(entries[i].partition);
    if (hl) gfx_round_rect(x - 3, y - 3, size + 6, size + 6, radius + 3, HEX(0xFFFFFF));
    gfx_round_rect(x, y, size, size, radius, missing ? HEX(0x30343C) : HEX(entries[i].color));
    draw_glyph(i, x + size / 2, y + size / 2 + 1);
}

// frosted glass with round corners, over any wallpaper
static void glass_card(int x, int y, int w, int h)
{
    const int R = 13;
    for (int i = 0; i < h; i++)
    {
        int d = i < R ? R - i : i >= h - R ? i - (h - R - 1) : 0, in = 0;
        while (d && in < R && (R - in) * (R - in) + d * d > R * R + R) in++;
        wp_shade(x + in, y + i, w - 2 * in, 1, 110);
        gfx_tint(x + in, y + i, w - 2 * in, 1, HEX(0xFFFFFF), i == 0 ? 70 : i == 1 ? 24 : 16);
    }
}

// small text in a narrow box, broken between words
static void wrap_small(int x, int y, int w, const char *t, int lines, uint16_t col)
{
    char line[64] = "";
    while (*t && lines > 0)
    {
        const char *e = strchr(t, ' ');
        int l = e ? (int)(e - t) : (int)strlen(t);
        char next[128];
        snprintf(next, sizeof(next), "%s%s%.*s", line, *line ? " " : "", l > 60 ? 60 : l, t);
        if (*line && gfx_text_width(next, F_SMALL) > w)
        {
            if (--lines == 0) strlcat(line, "...", sizeof(line));
            gfx_text(x, y, line, F_SMALL, col, w);
            y += 16;
            line[0] = 0;
            continue;
        }
        strlcpy(line, next, sizeof(line));
        t += l;
        while (*t == ' ') t++;
    }
    if (*line && lines > 0) gfx_text(x, y, line, F_SMALL, col, w);
}

static void draw_home_phone(void)
{
    int W = lcd_width();
    glass_status_bar();
    // the clock widget
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    char s[32];
    if (tm.tm_year + 1900 >= 2024)
    {
        if (sys_get(SYS_CLOCK24)) strftime(s, sizeof(s), "%H:%M", &tm);
        else strftime(s, sizeof(s), "%I:%M", &tm);
        int tw = gfx_text_width(s, F_BOLD) * 2;
        gfx_text_big(W / 2 - tw / 2, 28, s, F_BOLD, C_BRIGHT, 2);
        strftime(s, sizeof(s), "%A %d %B", &tm);
        const char *tn = today_note();
        wp_text_center(W / 2, 64, tn && (esp_timer_get_time() / 3000000) % 2 ? tn : s, F_SMALL, tn ? HEX(0xFFE066) : C_BRIGHT);
    }
    else
    {
        wp_text_center(W / 2, 34, "Hello!", F_BOLD, C_BRIGHT);
        wp_text_center(W / 2, 58, "(the clock comes with WiFi)", F_SMALL, C_TEXT);
    }
    // the apps (the rows scroll so the chosen app is always on the screen)
    int sk = cell_of(sel);
    if (sel >= 0 && sk < ncells - 4)
    {
        int r = (cells[sk].y - P_ROW0) / P_ROWH;
        if (r < ptop) ptop = r;
        if (r > ptop + 2) ptop = r - 2;
    }
    for (int k = 0; k < ncells; k++)
    {
        cell_t *c = &cells[k];
        bool dock = k >= ncells - 4;
        if (dock && k == ncells - 4) wp_shade(4, 262, W - 8, 56, 150);
        if (!cell_shown(k)) continue;
        int y = cell_y(k);
        tile(c->entry, c->x, y, 44, c->entry == sel, 13);
        if (!dock) wp_text_center(c->x + 22, y + 45, tile_name(c->entry), F_SMALL, c->entry == sel ? C_BRIGHT : C_TEXT);
    }
    if (prows > 3)   // a little scroll bar
    {
        int track = 3 * P_ROWH - 8, bh = track * 3 / prows;
        gfx_rect(W - 3, P_ROW0, 2, track, C_BAR);
        gfx_rect(W - 3, P_ROW0 + (track - bh) * ptop / (prows - 3), 2, bh, accent);
    }
    // the name of the chosen app above the dock
    wp_text_center(W / 2, 246, entries[sel].title, F_BOLDS, accent);
}

static void draw_home_pc(void)
{
    int W = lcd_width(), H = lcd_height();
    for (int k = 0; k < ncells; k++)
    {
        cell_t *c = &cells[k];
        if (c->entry < 0) continue;
        bool hl = c->entry == sel && !start_open;
        if (hl) wp_shade(c->x - 12, c->y - 4, 60, 64, 170);
        tile(c->entry, c->x, c->y, 36, false, 7);
        wp_text_center(c->x + 18, c->y + 40, tile_name(c->entry), F_SMALL, C_BRIGHT);
    }
    // the taskbar
    wp_shade(0, H - 24, W, 24, 70);
    gfx_rect(0, H - 24, W, 1, th.line);
    bool st = cells[ncells - 1].entry == -1 && (start_open || sel == -1);
    gfx_round_rect(4, H - 21, 54, 18, 6, st ? accent : th.card2);
    for (int q = 0; q < 4; q++) gfx_rect(10 + (q % 2) * 6, H - 17 + (q / 2) * 6, 5, 5, st ? C_ONACC : accent);   // the logo
    gfx_text(24, H - 20, "Start", F_BOLDS, st ? C_ONACC : C_BRIGHT, 0);
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    char s[24];
    if (tm.tm_year + 1900 >= 2024) strftime(s, sizeof(s), sys_get(SYS_CLOCK24) ? "%H:%M" : "%I:%M %p", &tm);
    else snprintf(s, sizeof(s), BOARD_NAME);
    gfx_text(W - 8 - gfx_text_width(s, F_BOLDS), H - 19, s, F_BOLDS, C_BRIGHT, 0);
    if (HAVE_ONLINE) home_wifi(W - 36 - gfx_text_width(s, F_BOLDS), H - 20);
    if (sel >= 0 && !start_open) gfx_text(66, H - 18, entries[sel].subtitle, F_SMALL, C_TEXT, W - 166);
    if (start_open)
    {
        // the Start menu: every app in a list
        int mh = 196;
        wp_shade(4, H - 28 - mh, 170, mh, 60);
        gfx_rect(4, H - 28 - mh, 170, 2, accent);
        gfx_text(12, H - 24 - mh, BOARD_NAME " all-in-one", F_BOLDS, accent, 0);
        int per = 11, top = start_sel >= per ? start_sel - per + 1 : 0;
        for (int i = 0; i < per && top + i < vis_n; i++)
        {
            int e = vis[top + i], y = H - 8 - mh + i * 16;
            bool on = top + i == start_sel;
            if (on) gfx_round_rect(8, y - 1, 162, 16, 4, accent);
            gfx_round_rect(12, y + 2, 10, 10, 3, HEX(entries[e].color));
            gfx_text(28, y, entries[e].title, F_SMALL, on ? C_ONACC : C_BRIGHT, 140);
        }
    }
}

static void draw_home(void)
{
    if (look() != LOOK_CLASSIC)
    {
        make_cells();
        wp_draw();
        if (phone()) draw_home_phone();
        else draw_home_pc();
        static bool first = true;
        if (first) { first = false; trans_fade_in(); }
        else lcd_flush();
        return;
    }
    wp_draw();
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    bool clock_ok = tm.tm_year + 1900 >= 2024;
    char t[96];

    // ---- the clock card
    glass_card(8, 8, 100, 86);
    if (clock_ok)
    {
        strftime(t, sizeof(t), sys_get(SYS_CLOCK24) ? "%H:%M" : "%I:%M", &tm);
        int tw = gfx_text_width(t, F_BOLD) * 2;
        gfx_text_big(58 - tw / 2, 14, t, F_BOLD, C_BRIGHT, 2);
        strftime(t, sizeof(t), "%A", &tm);
        gfx_text_center(58, 51, t, F_BOLDS, accent);
        strftime(t, sizeof(t), "%d %B", &tm);
        gfx_text_center(58, 69, t, F_SMALL, C_TEXT);
    }
    else
    {
        // no clock yet (it comes with WiFi): how long the device is on
        int up = (int)(esp_timer_get_time() / 60000000);
        gfx_text_center(58, 17, "Hello!", F_BOLD, C_BRIGHT);
        snprintf(t, sizeof(t), "on for %d:%02d", up / 60, up % 60);
        gfx_text_center(58, 41, t, F_SMALL, C_TEXT);
        gfx_text_center(58, 60, "The clock", F_SMALL, C_DIM);
        gfx_text_center(58, 74, "needs WiFi", F_SMALL, C_DIM);
    }

    // ---- the room card: the temperature sensor, or the parts that are connected
    glass_card(8, 100, 100, 52);
    float tc, hum;
#if HAVE_ONLINE
    home_wx_t wx;
    if (home_weather(&wx))                       // the weather outside (a tap opens the Weather app)
    {
        draw_weather_icon(wx.code, wx.day, 32, 121, 14, C_CARD);
        snprintf(t, sizeof(t), "%d\xC2\xB0", (int)lroundf(wx.fahrenheit ? wx.temp * 9 / 5 + 32 : wx.temp));
        gfx_text(58, 111, t, F_BOLD, C_BRIGHT, 0);
        gfx_text(16, 135, wx.town, F_SMALL, C_TEXT, 88);
    }
    else
#endif
    if (dht_get(&tc, &hum))
    {
        snprintf(t, sizeof(t), "%.0f\xC2\xB0", tc);
        uint16_t hot = tc < 18 ? HEX(0x4DA3FF) : tc < 25 ? HEX(0x4ADE80) : HEX(0xFF9F43);
        gfx_arc(33, 126, 17, 4, -130, 130, th.line);
        int deg = -130 + (int)((tc < 0 ? 0 : tc > 40 ? 40 : tc) * 260 / 40);
        gfx_arc(33, 126, 17, 4, -130, deg, hot);
        gfx_text_center(34, 119, t, F_BOLDS, C_BRIGHT);
        gfx_text(58, 108, "Room", F_SMALL, C_DIM, 0);
        snprintf(t, sizeof(t), "%.0f%%", hum);
        gfx_circle(62, 134, 3, HEX(0x4DA3FF));
        gfx_triangle(59, 133, 65, 133, 62, 126, HEX(0x4DA3FF));
        gfx_text(70, 125, t, F_BOLDS, C_BRIGHT, 0);
    }
    else
    {
        gfx_text(18, 106, "SD card", F_SMALL, C_TEXT, 0);
        gfx_circle(96, 114, 4, sd_ok ? C_GREEN : th.line);
        gfx_text(18, 127, "Camera", F_SMALL, C_TEXT, 0);
        gfx_circle(96, 135, 4, cam_link ? C_GREEN : th.line);
    }

    // ---- what's chosen / the music / today
    glass_card(8, 158, 100, 74);
    const entry_t *e = &entries[sel];
    bool missing = e->partition && !app_installed(e->partition);
    int phase = (int)(esp_timer_get_time() / 4000000) % 2;
    const char *head = e->title, *body = missing ? "Not installed yet" : e->subtitle;
    uint16_t hc = accent;
    if (bgm_active() && phase) { head = bgm_paused() ? "Music (paused)" : "Now playing"; body = bgm_title()[0] ? bgm_title() : "Music"; hc = HEX(0xFF7EB6); }
    else if (today_note() && phase) { head = "Today"; body = today_note(); hc = HEX(0xFFD84D); }
    gfx_text(16, 164, head, F_BOLDS, hc, 88);
    wrap_small(16, 181, 86, body, 3, C_TEXT);

    // ---- the top line: name, SD, camera
    int bx = SCREEN_W - 10;
    if (HAVE_ONLINE) { bx -= 20; home_wifi(bx, 7); bx -= 8; }
    if (sd_ok) { bx -= 10; gfx_round_rect(bx, 10, 10, 12, 2, C_TEXT); gfx_rect(bx + 2, 11, 1, 3, HEX(0x202020)); gfx_rect(bx + 4, 11, 1, 3, HEX(0x202020)); gfx_rect(bx + 6, 11, 1, 3, HEX(0x202020)); bx -= 6; }
    if (cam_link) { bx -= 15; gfx_round_rect(bx, 12, 15, 10, 2, C_GREEN); gfx_rect(bx + 4, 10, 6, 3, C_GREEN); gfx_circle(bx + 7, 17, 2, HEX(0x202020)); }
    quick_levels(GRID_X + 4, 8, C_BRIGHT);       // the volume and the brightness (a tap opens the sliders)

    // ---- the apps (the grid scrolls by one row to keep the chosen one on the screen)
    int rows = (vis_n + COLS - 1) / COLS, sp = pos_of(sel);
    if (sp / COLS < top_row) top_row = sp / COLS;
    if (sp / COLS >= top_row + VIS_ROWS) top_row = sp / COLS - VIS_ROWS + 1;
    for (int k = top_row * COLS; k < vis_n && k < (top_row + VIS_ROWS) * COLS; k++)
    {
        int i = vis[k], c = k % COLS, r = k / COLS - top_row;
        int cx = GRID_X + c * CELL_W + CELL_W / 2, y = GRID_Y + r * CELL_H;
        bool hl = i == sel;
        tile(i, cx - 23, y + 2, 46, hl, 14);
        wp_text_center(cx, y + 51, tile_name(i), hl ? F_BOLDS : F_SMALL, hl ? C_BRIGHT : C_TEXT);
    }
    if (rows > VIS_ROWS)
    {
        int track = VIS_ROWS * CELL_H - 12, bh = track * VIS_ROWS / rows;
        gfx_rect(SCREEN_W - 4, GRID_Y + 4, 2, track, th.line);
        gfx_round_rect(SCREEN_W - 5, GRID_Y + 4 + (track - bh) * top_row / (rows - VIS_ROWS), 4, bh, 2, accent);
    }
    static bool first = true;
    if (first) { first = false; trans_fade_in(); }   // the home screen fades in
    else lcd_flush();
}

// Phone / PC: a joystick direction or a tap. Returns the app to open (-1 = none).
static int home_move(input_event_t ev, bool tap, int tx, int ty)
{
    make_cells();
    if (start_open)
    {
        if (ev == EV_UP && start_sel > 0) start_sel--;
        if (ev == EV_DOWN && start_sel < vis_n - 1) start_sel++;
        if (ev == EV_STOP || ev == EV_SELECT_LONG || ev == EV_LEFT) { start_open = false; return -1; }
        if (ev == EV_SELECT) { start_open = false; sel = vis[start_sel]; return sel; }
        if (tap)
        {
            start_open = false;
            int H = lcd_height(), i = (ty - (H - 8 - 196)) / 16;
            int per = 11, top = start_sel >= per ? start_sel - per + 1 : 0;
            if (tx < 174 && i >= 0 && top + i < vis_n) { sel = vis[top + i]; return sel; }
        }
        return -1;
    }
    int cur = sel >= 0 ? cell_of(sel) : ncells - 1;
    if (ev == EV_LEFT) cur = nav(cur, -1, 0);
    if (ev == EV_RIGHT) cur = nav(cur, 1, 0);
    if (ev == EV_UP) cur = nav(cur, 0, -1);
    if (ev == EV_DOWN) cur = nav(cur, 0, 1);
    sel = cells[cur].entry;
    if (look() == LOOK_PC && ev == EV_SELECT_LONG) { start_open = true; start_sel = sel >= 0 ? pos_of(sel) : 0; return -1; }
    if (tap)
    {
        for (int i = 0; i < ncells; i++)
            if (cell_shown(i) && tx >= cells[i].x - 8 && tx < cells[i].x + cells[i].w + 8 && ty >= cell_y(i) - 6 && ty < cell_y(i) + cells[i].h + 16)
            {
                sel = cells[i].entry;
                if (sel < 0) { start_open = true; start_sel = 0; return -1; }
                return sel;
            }
        return -1;
    }
    if (ev == EV_SELECT)
    {
        if (sel < 0) { start_open = true; start_sel = 0; return -1; }
        return sel;
    }
    return -1;
}

// the screen turns with the look (Phone stands tall); landscape screens (Settings...) turn it back
static void apply_look_rotation(void)
{
    int l = look();
    if (sel < 0 && l != LOOK_PC) sel = 0;
    lcd_set_rotation(l == LOOK_PHONE ? 1 : l == LOOK_PHONE2 ? 2 : 0);
}

// ---------------------------------------------------------------- System Information

#if CONFIG_IDF_TARGET_ESP32P4
#define SD_WHERE "OK (slot on the board, 4 wires)"
#else
#define SD_WHERE "OK (in the camera board)"
#endif
static void show_system_info(void)
{
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    uint32_t flash = 0;
    esp_flash_get_size(NULL, &flash);
    char l[10][64];
    snprintf(l[0], 64, "Chip:  " BOARD_NAME " rev %d.%d, %d cores, " BOARD_MHZ, chip.revision / 100, chip.revision % 100, chip.cores);
    snprintf(l[1], 64, "Flash: %lu MB    PSRAM: %u KB free", (unsigned long)(flash / (1024 * 1024)),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    snprintf(l[2], 64, "SD card: %s", !sd_ok ? "not found" : sd_module ? "OK (SD module)" : SD_WHERE);
    int wads = sd_ok ? count_files("/sd/roms/doom", ".wad", NULL) : 0;
    int songs = sd_ok ? count_files("/sd/songs", ".mp3", ".wav") + count_files("/sd/songs", ".mid", ".midi") + count_files("/sd/songs", ".flac", SONG_M4A) : 0;
    int vids = sd_ok ? count_files("/sd/videos", ".mjpeg", VIDEO_MP4) : 0;
    int pics = sd_ok ? count_files("/sd/pictures/camera", ".jpg", NULL) : 0;
    snprintf(l[3], 64, "Songs %d   Videos %d   Photos %d   WADs %d", songs, vids, pics, wads);
    if (cam_link)
        snprintf(l[4], 64, "Camera board: %s, SD %lu MB (%lu free)", cam_info.cam_ok ? cam_info.cam_name : "no camera",
                 (unsigned long)cam_info.sd_total_mb, (unsigned long)cam_info.sd_free_mb);
    else
        snprintf(l[4], 64, "Camera board: %s", !sys_on(SYS_CAM) ? "switched off" : sd_module ? "- (SD module)" : "not connected");
    snprintf(l[5], 64, "Wires: %.1f MHz, camera board on for %lu min", link_get_hz() / 1e6, (unsigned long)(cam_info.uptime_s / 60));
    snprintf(l[6], 64, "Games %s  DOOM %s  Retro %s  Wolf3D %s", app_installed("games") ? "OK" : "missing",
             app_installed("prboom-go") ? "OK" : "missing", app_installed("retro-core") ? "OK" : "missing",
             app_installed("wolf3d") ? "OK" : "missing");
    snprintf(l[7], 64, "Media: %s   Weather: %s", app_installed("player") ? "OK" : "missing", app_installed("station") ? "OK" : "missing");
    int64_t up = esp_timer_get_time() / 1000000;
    snprintf(l[8], 64, "Running for %lld min %lld s", up / 60, up % 60);
    snprintf(l[9], 64, "Boot Manager built %s", __DATE__);

    gfx_clear(C_BG);
    draw_status_bar("About");
    for (int i = 0; i < 10; i++)
        gfx_text(12, 26 + i * 19, l[i], F_SMALL, i == 9 ? C_DIM : (i == 4 && cam_link) ? C_GREEN : C_BRIGHT, 0);
    gfx_rect(0, 222, SCREEN_W, 18, C_BAR);
    gfx_text_center(SCREEN_W / 2, 224, "C, click or tap = back", F_SMALL, C_TEXT);
    lcd_flush();
    while (1)
    {
        input_event_t ev = input_poll();
        int tx, ty;
        if (ev == EV_SELECT || ev == EV_LEFT || ev == EV_STOP || touch_tap(&tx, &ty)) return;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

// ---------------------------------------------------------------- Settings

enum { R_HEAD, R_TOGGLE, R_CHOICE, R_ACTION, R_TEXT };
enum { A_WIRE_TEST = 1, A_TOUCH_SETUP, A_RESET, A_ERASE, A_TESTS, A_LOCK, A_WALLPAPER, A_STORE, A_RECENTS, A_FACTORY, A_WIFI, A_REMOTE, A_JOYDIR };
typedef struct { int type; const char *label; int id; } row_t;
// every R_HEAD starts a group: a card on the first Settings page (its id = the card's color)
static const row_t rows[] = {
    {R_HEAD, "Look & colors", 0x7A5AE0},
    {R_CHOICE, "Dark or Light", SYS_MODE},
    {R_CHOICE, "Accent color", SYS_THEME},
    {R_ACTION, "Wallpaper (styles, your photos)", A_WALLPAPER},
    {R_CHOICE, "Device look", SYS_LOOK},
    {R_TOGGLE, "Turn the screen half around", SYS_FLIP},
#if CONFIG_IDF_TARGET_ESP32P4
    {R_CHOICE, "Brightness (also the * key)", SYS_BRIGHT},
#endif
    {R_CHOICE, "Clock", SYS_CLOCK24},
    {R_CHOICE, "Status bar", SYS_STATUSBAR},
    {R_CHOICE, "Top bar in every app", SYS_TOPBAR},
    {R_HEAD, "Touch & keys", 0x2E9BE8},
    {R_TOGGLE, "Touch screen", SYS_TOUCH},
    {R_TOGGLE, "Touch helper (easier taps)", SYS_BIGTOUCH},
    {R_CHOICE, "Phone buttons  < O |||", SYS_NAVBAR},
    {R_ACTION, "Calibrate the touch screen", A_TOUCH_SETUP},
    {R_TOGGLE, "Joystick", SYS_JOY},
#if CONFIG_IDF_TARGET_ESP32P4
    {R_ACTION, "Joystick directions (set up)", A_JOYDIR},
#endif
    {R_TOGGLE, TXT_KEYS, SYS_BTNS},
    {R_HEAD, "Start & lock", 0xF08A24},
    {R_TOGGLE, "Start-up screen (logo)", SYS_SPLASH},
    {R_TOGGLE, "Start-up sound", SYS_BOOTSOUND},
    {R_ACTION, "Password lock (code / pattern)", A_LOCK},
    {R_CHOICE, "Start an app by itself", SYS_AUTOSTART},
    {R_CHOICE, "Wait before starting", SYS_AUTODELAY},
    {R_HEAD, "Sound", 0xF0505A},
    {R_TOGGLE, "Speaker", SYS_SOUND},
    {R_CHOICE, "Volume (every app)", SYS_VOLUME},
    {R_HEAD, "Apps", 0x1E88E5},
    {R_ACTION, "App Store (add / remove apps)", A_STORE},
    {R_ACTION, "Recent apps", A_RECENTS},
#if CONFIG_IDF_TARGET_ESP32P4
    {R_HEAD, "Phone & WiFi", 0x24B38A},
    {R_ACTION, "WiFi networks", A_WIFI},
    {R_TOGGLE, "WiFi", SYS_WIFI},
    {R_ACTION, "Phone Remote (this screen on a phone)", A_REMOTE},
    {R_TOGGLE, "Phone Remote allowed", SYS_WEBUI},
#else
    {R_HEAD, "Sensors", 0x24B38A},
    {R_TOGGLE, "Motion sensor (tilt, shake)", SYS_MPU},
    {R_TOGGLE, "Temperature sensor", SYS_DHT},
    {R_TOGGLE, "WiFi", SYS_WIFI},
#endif
    {R_TOGGLE, "Camera board", SYS_CAM},
    {R_CHOICE, "Camera board wire speed", SYS_LINK_SPEED},
    {R_ACTION, "Test the wires", A_WIRE_TEST},
    {R_HEAD, "System", 0x5A6478},
    {R_ACTION, "Test the hardware (screen, buttons...)", A_TESTS},
    {R_ACTION, "Reset the settings only", A_RESET},
    {R_ACTION, "Erase saves + high scores", A_ERASE},
    {R_ACTION, "Factory reset (like new)", A_FACTORY},
    {R_TEXT, "Locked out? Hold A + B while starting,", 0},
    {R_TEXT, "or press C 5x fast on the home screen.", 0},
};
#define ROW_COUNT (int)(sizeof(rows) / sizeof(rows[0]))
#define ROW_H 24
#define LIST_Y 24
#define LIST_ROWS 8

static const int delays[] = {2, 3, 5, 10, 20, 30};
#define DELAY_N 6
#define AUTO_N 9   // the first 9 home screen apps can start by themselves

static void choice_text(int id, char *out, int size)
{
    int v = sys_get(id);
    switch (id)
    {
    case SYS_AUTOSTART: snprintf(out, size, "%s", v <= 0 || v > AUTO_N ? "Off" : entries[v - 1].title); break;
    case SYS_AUTODELAY: snprintf(out, size, "%d seconds", v); break;
    case SYS_THEME: snprintf(out, size, "%s", sys_theme_name[v >= 0 && v < SYS_THEMES ? v : 0]); break;
    case SYS_MODE: snprintf(out, size, "%s", v == 1 ? "☀ Light" : "🌙 Dark"); break;
    case SYS_CLOCK24: snprintf(out, size, "%s", v ? "24 hours" : "12 hours"); break;
    case SYS_STATUSBAR: snprintf(out, size, "%s", v ? "Only the clock" : "Clock + icons"); break;
    case SYS_TOPBAR: snprintf(out, size, "%s", v == 1 ? "Always (+ clock)" : v == 2 ? "Off" : "When a timer runs"); break;
    case SYS_LOOK: { static const char *n[4] = {"Classic", "Phone (tall)", "Phone (other way)", "PC desktop"}; snprintf(out, size, "%s", n[v & 3]); break; }
    case SYS_VOLUME: snprintf(out, size, "%d%%", sys_volume()); break;
    case SYS_LINK_SPEED: { static const char *n[] = {"8 MHz (safe)", "20 MHz", "26.7 MHz", "40 MHz (fast)"}; snprintf(out, size, "%s", n[v >= 0 && v < 4 ? v : 2]); break; }
    case SYS_BRIGHT: snprintf(out, size, "%d%%", v); break;
    case SYS_NAVBAR: snprintf(out, size, "%s", v == 1 ? "Always" : v == 2 ? "Pop up (tap the bottom)" : "Off"); break;
    default: snprintf(out, size, "%d", v);
    }
}

static int choice_step(int id, int v, int dir)
{
    switch (id)
    {
    case SYS_AUTOSTART: return (v + dir + AUTO_N + 1) % (AUTO_N + 1);
    case SYS_AUTODELAY:
    {
        int k = 0;
        for (int i = 0; i < DELAY_N; i++) if (delays[i] == v) k = i;
        return delays[(k + dir + DELAY_N) % DELAY_N];
    }
    case SYS_THEME: return (v + dir + SYS_THEMES) % SYS_THEMES;
    case SYS_CLOCK24: case SYS_STATUSBAR: case SYS_MODE: return !v;
    case SYS_VOLUME:
    {
        int n = (sys_volume() + 2) / 5 * 5 + dir * 5;
        return n < 0 ? 0 : n > 100 ? 100 : n;
    }
    case SYS_LINK_SPEED: return (v + dir + 4) % 4;
    case SYS_BRIGHT: { int n = (v + 5) / 10 * 10 + dir * 10; return n < 10 ? 100 : n > 100 ? 10 : n; }
    case SYS_TOPBAR: return (v + dir + 3) % 3;
    case SYS_LOOK: return (v + dir + 4) % 4;
    case SYS_NAVBAR: return (v + dir + 3) % 3;
    }
    return v;
}

static const char *row_help(const row_t *r)
{
    if (r->type == R_TOGGLE || r->type == R_CHOICE)
        switch (r->id)
        {
        case SYS_BIGTOUCH: return "A tap just next to a button still hits it";
        case SYS_FLIP: return "The picture is upside down? Then switch this";
        case SYS_VOLUME: return "Home screen, Radio, Media Player and games";
        case SYS_WEBUI: return "Works after a restart";
        case SYS_NAVBAR: return "Back, home and recent apps at the bottom (touch)";
        case SYS_SPLASH: return "The logo and loading dots after you switch it on";
        case SYS_BOOTSOUND: return "A little tune with the start-up screen";
        case SYS_TOPBAR: return "The timer / music pill at the top of every app";
        case SYS_LOOK: return "Classic, phone (tall) or a PC desktop";
        case SYS_AUTOSTART: return "Opens that app by itself after the start";
        case SYS_LINK_SPEED: return "Slower = safer if the camera board has errors";
        case SYS_MODE: return "Dark or light screens in every app";
        }
    if (r->type == R_ACTION)
        switch (r->id)
        {
        case A_FACTORY: return "Everything back like new (not the SD card)";
        case A_ERASE: return "Scores, pets, saved games in the ESP";
        case A_RESET: return "Only these settings go back to normal";
        case A_STORE: return "Remove the apps you don't use, add them back";
        case A_JOYDIR: return "Up goes left? Push up, push right: fixed";
        case A_TOUCH_SETUP: return "Tap 3 crosses: taps land where you touch";
        }
    return NULL;
}

static bool is_input(int id) { return id == SYS_TOUCH || id == SYS_JOY || id == SYS_BTNS || id == SYS_STOP; }

static bool selectable(int i) { return rows[i].type != R_HEAD && rows[i].type != R_TEXT; }

// a yes / no question. true = yes
static bool confirm(const char *q, const char *q2)
{
    int choice = 1;   // 0 yes, 1 no
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        gfx_round_rect(24, 60, SCREEN_W - 48, 120, 14, C_CARD);
        gfx_text_center(SCREEN_W / 2, 74, q, F_BOLD, C_BRIGHT);
        if (q2) gfx_text_center(SCREEN_W / 2, 98, q2, F_SMALL, C_TEXT);
        for (int i = 0; i < 2; i++)
        {
            int x = 60 + i * 110;
            gfx_round_rect(x, 130, 90, 32, 10, i == choice ? accent : C_BAR);
            gfx_text_center(x + 45, 137, i == 0 ? "Yes" : "No", F_BOLD, C_BRIGHT);
        }
        lcd_flush();
        input_event_t ev = input_poll();
        if (ev == EV_LEFT || ev == EV_RIGHT || ev == EV_UP || ev == EV_DOWN) choice ^= 1;
        if (ev == EV_SELECT) return choice == 0;
        if (ev == EV_STOP) return false;
        if (touch_tap(&tx, &ty) && ty >= 125 && ty < 170)
        {
            if (tx >= 60 && tx < 150) return true;
            if (tx >= 170 && tx < 260) return false;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

static void popup(const char *a, const char *b, uint16_t col, int ms)
{
    gfx_round_rect(20, 80, SCREEN_W - 40, 70, 14, C_CARD);
    gfx_text_center(SCREEN_W / 2, 94, a, F_BOLD, col);
    if (b) gfx_text_center(SCREEN_W / 2, 120, b, F_SMALL, C_TEXT);
    lcd_flush();
    vTaskDelay(pdMS_TO_TICKS(ms));
}

static void wire_test(void)
{
    popup("Testing the wires...", "reading 512 KB from the SD card", C_BRIGHT, 10);
    if (!cam_link) check_link();
    if (!cam_link) { popup("No answer", "the camera board doesn't answer", C_RED, 2200); return; }
    char path[300] = "";
    DIR *d = opendir("/sd/videos");
    struct dirent *e;
    while (d && (e = readdir(d))) if (strstr(e->d_name, ".mjpeg")) { snprintf(path, sizeof(path), "/sd/videos/%s", e->d_name); break; }
    if (d) closedir(d);
    static uint8_t buf[16384];
    size_t total = 0;
    int64_t t = esp_timer_get_time();
    int fd = path[0] ? open(path, O_RDONLY) : -1;
    if (fd >= 0)
    {
        while (total < 512 * 1024) { int n = read(fd, buf, sizeof(buf)); if (n <= 0) break; total += n; }
        close(fd);
    }
    int64_t us = esp_timer_get_time() - t;
    int pings = 0;
    for (int i = 0; i < 20; i++) pings += link_ping(NULL);
    char a[48], b[64];
    if (total) snprintf(a, sizeof(a), "%lld KB per second", us ? (long long)total * 1000000 / 1024 / us : 0);
    else snprintf(a, sizeof(a), "No video file to read");
    snprintf(b, sizeof(b), "%.1f MHz, %d of 20 messages OK", link_get_hz() / 1e6, pings);
    popup(a, b, pings == 20 ? C_GREEN : C_ORANGE, 3000);
}

static void run_action(int id)
{
    switch (id)
    {
    case A_WIRE_TEST: wire_test(); break;
    case A_TESTS: tests_menu(accent); break;
    case A_LOCK: lock_settings(accent); break;
    case A_WALLPAPER: wp_picker(accent); break;
    case A_STORE: app_store(); break;
    case A_RECENTS: recents_screen(); break;
    case A_WIFI: open_wifi(); break;
#if HAVE_ONLINE
    case A_REMOTE: remote_screen(accent); break;
    case A_JOYDIR: joystick_setup(accent); break;
#endif
    case A_FACTORY:
        if (confirm("Factory reset?", "All settings, saves, pets, lock... like new") &&
            confirm("Are you really sure?", "It can't be undone (the SD card stays)"))
        {
            message_screen("Resetting...", "like a brand new device");
            os_factory_reset();
            nvs_put("boot", "fr1209", 1);
            vTaskDelay(pdMS_TO_TICKS(800));
            esp_restart();
        }
        break;
    case A_TOUCH_SETUP:
    {
        // the setup screen lives in the Games program: open it there
        const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, "games");
        if (p && esp_ota_set_boot_partition(p) == ESP_OK)
        {
            nvs_put("bootmenu", "mode", 3);
            message_screen("Touch setup...", "tap the crosses");
            vTaskDelay(pdMS_TO_TICKS(150));
            esp_restart();
        }
        break;
    }
    case A_RESET:
        if (confirm("Reset all settings?", "Every module on, theme and start-up normal"))
        {
            sys_reset();
            touch_reload();
            apply_theme();
            link_set_hz(sys_link_hz());
            lcd_set_rotation(0);
            sys_backlight();
            popup("Done", "Everything is back to normal", C_GREEN, 1300);
        }
        break;
    case A_ERASE:
        if (confirm("Erase all saves?", "Scores, settings, WiFi... (not the SD card)"))
        {
            message_screen("Erasing...", NULL);
            nvs_flash_deinit();
            nvs_flash_erase();
            nvs_flash_init();
            message_screen("Erased", "Restarting...");
            vTaskDelay(pdMS_TO_TICKS(1000));
            esp_restart();
        }
        break;
    }
}


// the little picture on a Settings card
static void cat_glyph(int g, int cx, int cy)
{
    uint16_t W = HEX(0xFFFFFF);
    switch (g)
    {
    case 0: gfx_circle(cx, cy, 9, W); gfx_circle(cx + 4, cy + 4, 3, HEX(0x7A5AE0)); gfx_circle(cx - 4, cy - 3, 2, HEX(0xFF5A5F)); gfx_circle(cx + 2, cy - 5, 2, HEX(0x4AA8FF)); gfx_circle(cx - 4, cy + 3, 2, HEX(0x3DDC97)); break;   // palette
    case 1: gfx_round_rect(cx - 4, cy - 10, 7, 14, 3, W); gfx_round_rect(cx - 8, cy - 1, 16, 11, 5, W); break;   // a finger
    case 2: gfx_circle(cx, cy + 1, 8, W); gfx_circle(cx, cy + 1, 5, HEX(0xF08A24)); gfx_rect(cx - 1, cy - 10, 3, 9, W); break;   // power
    case 3: gfx_rect(cx - 8, cy - 3, 5, 7, W); gfx_triangle(cx - 4, cy - 3, cx + 3, cy - 9, cx + 3, cy + 10, W); gfx_triangle(cx - 4, cy + 4, cx + 3, cy - 9, cx + 3, cy + 10, W); gfx_rect(cx + 6, cy - 4, 2, 9, W); break;   // speaker
    case 4: for (int q = 0; q < 4; q++) gfx_round_rect(cx - 9 + (q % 2) * 10, cy - 9 + (q / 2) * 10, 8, 8, 2, W); break;   // apps
    case 5: gfx_round_rect(cx - 9, cy - 6, 18, 13, 3, W); gfx_circle(cx, cy, 4, HEX(0x24B38A)); gfx_rect(cx - 3, cy - 9, 6, 3, W); break;   // camera
    case 6: gfx_circle(cx, cy, 9, W); gfx_circle(cx, cy, 4, HEX(0x5A6478)); for (int k = 0; k < 8; k++) gfx_rect(cx + (int)(10 * cosf(k * 0.785f)) - 2, cy + (int)(10 * sinf(k * 0.785f)) - 2, 4, 4, W); break;   // gear
    }
}

static const char *cat_sub(int g)
{
    static const char *const S[7] = {"Theme, wallpaper", "Phone buttons...", "Logo, password", "Speaker, volume",
                                     "App Store, recents", HAVE_ONLINE ? "WiFi, remote, camera" : "Camera, WiFi...", "Tests, reset"};
    return g >= 0 && g < 7 ? S[g] : "";
}

static void settings_list(int first, int last, const char *title);
static void settings_screen(void)
{
    int heads[12], n = 0;
    for (int i = 0; i < ROW_COUNT && n < 12; i++) if (rows[i].type == R_HEAD) heads[n++] = i;
    static int sel = 0;
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        gfx_clear(C_BG);
        draw_status_bar("Settings");
        for (int g = 0; g < n; g++)
        {
            int x = 6 + (g % 2) * 156, y = 25 + (g / 2) * 48;
            bool hl = g == sel;
            if (hl) gfx_round_rect(x - 2, y - 2, 152, 46, 12, accent);
            gfx_round_rect(x, y, 148, 42, 10, C_CARD);
            gfx_round_rect(x + 6, y + 6, 30, 30, 9, HEX(rows[heads[g]].id));
            cat_glyph(g, x + 21, y + 21);
            gfx_text(x + 42, y + 6, rows[heads[g]].label, F_BOLDS, C_BRIGHT, 104);
            gfx_text(x + 42, y + 22, cat_sub(g), F_SMALL, C_DIM, 104);
        }
        gfx_rect(0, 220, SCREEN_W, 20, C_BAR);
        gfx_text_center(SCREEN_W / 2, 223, "Click or tap = open    B = back", F_SMALL, C_TEXT);
        lcd_flush();
        input_event_t ev = input_poll();
        int open = -1;
        if (ev == EV_STOP || ev == EV_OPTION) return;
        if (ev == EV_LEFT && sel % 2) sel--;
        if (ev == EV_RIGHT && sel % 2 == 0 && sel + 1 < n) sel++;
        if (ev == EV_UP) sel = sel >= 2 ? sel - 2 : sel;
        if (ev == EV_DOWN) sel = sel + 2 < n ? sel + 2 : sel;
        if (ev == EV_SELECT) open = sel;
        if (touch_tap(&tx, &ty))
        {
            if (ty < 20 && tx < 100) return;
            int g = (ty - 25) / 48 * 2 + (tx >= 160);
            if (ty >= 25 && g >= 0 && g < n) { sel = g; open = g; }
        }
        if (open >= 0)
        {
            int first = heads[open] + 1, last = open + 1 < n ? heads[open + 1] : ROW_COUNT;
            settings_list(first, last, rows[heads[open]].label);
            while (touch_tap(&tx, &ty)) {}
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

static void settings_list(int first, int last, const char *title)
{
    int sel_row = first, top = first;
    while (sel_row < last && !selectable(sel_row)) sel_row++;
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        if (sel_row < top) top = sel_row;
        if (sel_row >= top + LIST_ROWS) top = sel_row - LIST_ROWS + 1;
        if (top > last - LIST_ROWS) top = last - LIST_ROWS;
        if (top < first) top = first;

        gfx_clear(C_BG);
        draw_status_bar(NULL);
        gfx_text_center(SCREEN_W / 2, 3, title, F_BOLDS, C_BRIGHT);
        for (int k = 0; k < LIST_ROWS && top + k < last; k++)
        {
            int i = top + k;
            const row_t *r = &rows[i];
            int y = LIST_Y + k * ROW_H;
            bool hl = i == sel_row;
            if (r->type == R_HEAD) { gfx_text(10, y + 5, r->label, F_BOLDS, accent, 0); continue; }
            if (r->type == R_TEXT) { gfx_text(14, y + 3, r->label, F_SMALL, C_DIM, 0); continue; }
            if (hl) gfx_round_rect(4, y, SCREEN_W - 16, ROW_H - 2, 8, C_CARD);
            gfx_text(14, y + 5, r->label, F_SMALL, hl ? C_BRIGHT : C_TEXT, 0);
            int rx = SCREEN_W - 20;
            if (r->type == R_TOGGLE)
            {
                bool on = sys_on(r->id);
                gfx_round_rect(rx - 34, y + 4, 34, 16, 8, on ? accent : th.line);
                gfx_circle(on ? rx - 9 : rx - 25, y + 12, 6, HEX(0xFFFFFF));
            }
            else if (r->type == R_CHOICE)
            {
                char v[40];
                choice_text(r->id, v, sizeof(v));
                int w = gfx_text_width(v, F_BOLDS);
                gfx_text(rx - w - 6, y + 6, v, F_BOLDS, hl ? accent : C_BRIGHT, 0);
                if (r->id == SYS_THEME) gfx_circle(rx - w - (hl ? 26 : 16), y + 12, 5, accent);   // a dot in the color
                if (hl) { gfx_triangle(rx - w - 12, y + 7, rx - w - 12, y + 17, rx - w - 17, y + 12, accent); gfx_triangle(rx - 2, y + 7, rx - 2, y + 17, rx + 3, y + 12, accent); }
            }
            else gfx_text(rx - 10, y + 4, ">", F_BOLD, hl ? accent : C_DIM, 0);
        }
        int count = last - first;
        if (count > LIST_ROWS)
        {
            // scroll bar (tap its top / bottom half to scroll)
            int bar_h = 190 * LIST_ROWS / count;
            int bar_y = LIST_Y + (190 - bar_h) * (top - first) / (count - LIST_ROWS);
            gfx_rect(SCREEN_W - 7, LIST_Y, 4, 190, C_BAR);
            gfx_rect(SCREEN_W - 7, bar_y, 4, bar_h, accent);
        }
        gfx_rect(0, 220, SCREEN_W, 20, C_BAR);
        const char *help = row_help(&rows[sel_row]);
        gfx_text_center(SCREEN_W / 2, 223, help ? help : "< > or click = change    B = back", F_SMALL, help ? accent : C_TEXT);
        lcd_flush();

        int change = 0;
        input_event_t ev = input_poll();
        if (ev == EV_STOP || ev == EV_OPTION) return;
        if (ev == EV_UP) { do sel_row = sel_row > first ? sel_row - 1 : last - 1; while (!selectable(sel_row)); }
        if (ev == EV_DOWN) { do sel_row = sel_row < last - 1 ? sel_row + 1 : first; while (!selectable(sel_row)); }
        if (ev == EV_LEFT) change = -1;
        if (ev == EV_RIGHT || ev == EV_SELECT) change = 1;
        if (touch_tap(&tx, &ty))
        {
            if (ty < 20 && tx < 100) return;   // tap the clock corner = back
            if (tx >= SCREEN_W - 24 && ty >= LIST_Y && ty < 220 && last - first > LIST_ROWS)
            {
                // scroll a page and pick the first row there
                top += ty < 122 ? -LIST_ROWS + 1 : LIST_ROWS - 1;
                if (top > last - LIST_ROWS) top = last - LIST_ROWS;
                if (top < first) top = first;
                sel_row = top;
                while (sel_row < last - 1 && !selectable(sel_row)) sel_row++;
                continue;
            }
            if (ty >= LIST_Y && ty < LIST_Y + LIST_ROWS * ROW_H)
            {
                int i = top + (ty - LIST_Y) / ROW_H;
                if (i < last && selectable(i))
                {
                    // switches change at once; the rest: first tap picks, the next one changes
                    if (i == sel_row || rows[i].type == R_TOGGLE) change = (rows[i].type == R_CHOICE && tx < 160) ? -1 : 1;
                    sel_row = i;
                }
            }
        }
        if (!change) { vTaskDelay(pdMS_TO_TICKS(10)); continue; }

        const row_t *r = &rows[sel_row];
        if (r->type == R_TOGGLE)
        {
            bool on = sys_on(r->id);
            if (on && is_input(r->id))
            {
                int others = 0;
                for (int id = 0; id < SYS_COUNT; id++) if (id != r->id && is_input(id) && sys_on(id)) others++;
                if (!others) { popup("Keep one way to control it!", "At least one input has to stay on.", C_ORANGE, 2200); continue; }
            }
            sys_set(r->id, !on);
            if (r->id == SYS_TOUCH) touch_reload();
            if (r->id == SYS_FLIP) lcd_set_rotation(0);       // (writes the direction to the screen again)
            if (HAVE_ONLINE && r->id == SYS_WIFI) popup(on ? "WiFi goes off" : "WiFi comes on", "after a restart", C_BRIGHT, 1200);
            if (r->id == SYS_CAM)
            {
                if (on) { link_stop(); cam_link = false; sd_ok = false; }
                else { link_start(300); check_link(); }
            }
            if (on && is_input(r->id)) popup("Switched off", "Undo: hold A + B while starting", C_ORANGE, 1400);
        }
        else if (r->type == R_CHOICE)
        {
            sys_set(r->id, choice_step(r->id, sys_get(r->id), change));
            if (r->id == SYS_THEME || r->id == SYS_MODE) apply_theme();   // the screen changes right away (a live preview)
            if (r->id == SYS_VOLUME) { sys_volume_set(sys_volume()); bgm_blip(); }
            if (r->id == SYS_BRIGHT) sys_backlight();
            if (r->id == SYS_LINK_SPEED) link_set_hz(sys_link_hz());
        }
        else if (r->type == R_ACTION && change > 0) run_action(r->id);
    }
}


// ---------------------------------------------------------------- App Store
// Every app with an Install / Remove button. Removed apps are hidden (home screen, Games, Studio, recent apps).
typedef struct { const char *name, *about; int icon; unsigned color; } cat_t;
#define CAT_ROW(n, l, a, k, f, fn, ic, col, t, fr) {n, a, ic, col},
static const cat_t cat_games[] = { GAME_LIST(CAT_ROW) };
static const cat_t cat_studio[] = { STUDIO_LIST(CAT_ROW) };
#define CAT_G (int)(sizeof(cat_games) / sizeof(cat_games[0]))
#define CAT_S (int)(sizeof(cat_studio) / sizeof(cat_studio[0]))

static const cat_t *cat_find(const char *name)
{
    for (int i = 0; i < CAT_G; i++) if (!strcmp(cat_games[i].name, name)) return &cat_games[i];
    for (int i = 0; i < CAT_S; i++) if (!strcmp(cat_studio[i].name, name)) return &cat_studio[i];
    return NULL;
}

static int entry_find(const char *name)
{
    for (int i = 0; i < ENTRY_COUNT; i++) if (!strcmp(entries[i].title, name)) return i;
    return -1;
}

// an app icon in a tile: home apps with their glyph, games / Studio apps with theirs
static void any_icon(const char *name, int x, int y, int size)
{
    int e = entry_find(name);
    const cat_t *c = cat_find(name);
    unsigned col = e >= 0 ? entries[e].color : c ? c->color : 0x445566;
    gfx_round_rect(x, y, size, size, size / 4, HEX(col));
    if (e >= 0 && (!c || c->icon == 0)) draw_glyph(e, x + size / 2, y + size / 2 + 1);
    else if (c) game_icon(c->icon, x + size / 2, y + size / 2, HEX(0xFFFFFF), HEX(col));
}

static void app_store(void)
{
    static int tab = 0;
    int sel = 0, top = 0;
    const char *names[64], *abouts[64];
    bool core[64];
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        // the list of this tab
        int n = 0;
        if (tab == 0)
            for (int i = 0; i < ENTRY_COUNT && n < 64; i++)
            {
                if (entries[i].kind == K_STORE || entries[i].kind == K_GAME) continue;   // (K_GAME: in the Games / Studio tab)
                names[n] = entries[i].title; abouts[n] = entries[i].subtitle; core[n] = core_entry(i); n++;
            }
        else
        {
            const cat_t *l = tab == 1 ? cat_games : cat_studio;
            int m = tab == 1 ? CAT_G : CAT_S;
            for (int i = 0; i < m && n < 64; i++) { names[n] = l[i].name; abouts[n] = l[i].about; core[n] = false; n++; }
        }
        if (sel >= n) sel = n - 1;
        if (sel < 0) sel = 0;
        if (sel < top) top = sel;
        if (sel >= top + 5) top = sel - 4;
        int installed = 0;
        for (int i = 0; i < n; i++) installed += core[i] || !app_removed(names[i]);

        gfx_clear(C_BG);
        draw_status_bar("App Store");
        static const char *const TABS[3] = {"Home apps", "Games", "Studio"};
        int x = 8;
        for (int t = 0; t < 3; t++)
        {
            int w = gfx_text_width(TABS[t], F_BOLDS) + 18;
            gfx_round_rect(x, 24, w, 18, 9, t == tab ? accent : C_CARD);
            gfx_text(x + 9, 26, TABS[t], F_BOLDS, t == tab ? C_ONACC : C_TEXT, 0);
            x += w + 6;
        }
        char t[40];
        snprintf(t, sizeof(t), "%d/%d", installed, n);
        gfx_text(SCREEN_W - 8 - gfx_text_width(t, F_SMALL), 27, t, F_SMALL, C_DIM, 0);
        for (int k = 0; k < 5 && top + k < n; k++)
        {
            int i = top + k, y = 46 + k * 34;
            bool hl = i == sel, on = core[i] || !app_removed(names[i]);
            if (hl) gfx_round_rect(4, y, SCREEN_W - 8, 32, 9, C_CARD);
            any_icon(names[i], 10, y + 2, 28);
            gfx_text(46, y + 2, names[i], F_BOLDS, on ? C_BRIGHT : C_DIM, 170);
            gfx_text(46, y + 17, abouts[i], F_SMALL, C_DIM, 180);
            const char *b = core[i] ? "Always" : on ? "Remove" : "Install";
            int bw = 62, bx = SCREEN_W - 10 - bw;
            if (core[i]) gfx_text(bx + 10, y + 9, b, F_SMALL, C_DIM, 0);
            else if (on) { gfx_round_rect(bx, y + 6, bw, 20, 10, C_RED); gfx_round_rect(bx + 1, y + 7, bw - 2, 18, 9, hl ? C_CARD : C_BG); gfx_text_center(bx + bw / 2, y + 9, b, F_BOLDS, C_RED); }
            else { gfx_round_rect(bx, y + 6, bw, 20, 10, accent); gfx_text_center(bx + bw / 2, y + 9, b, F_BOLDS, C_ONACC); }
        }
        gfx_rect(0, 220, SCREEN_W, 20, C_BAR);
        gfx_text_center(SCREEN_W / 2, 223, "< > tabs   click = install / remove   B = back", F_SMALL, C_TEXT);
        lcd_flush();

        input_event_t ev = input_poll();
        int act = -1;
        if (ev == EV_STOP) break;
        if (ev == EV_UP && sel > 0) sel--;
        if (ev == EV_DOWN && sel < n - 1) sel++;
        if (ev == EV_LEFT) { tab = (tab + 2) % 3; sel = top = 0; }
        if (ev == EV_RIGHT) { tab = (tab + 1) % 3; sel = top = 0; }
        if (ev == EV_SELECT) act = sel;
        if (touch_tap(&tx, &ty))
        {
            if (ty < 20 && tx < 100) break;
            if (ty >= 22 && ty < 44)
            {
                int xx = 8;
                for (int t2 = 0; t2 < 3; t2++) { int w = gfx_text_width(TABS[t2], F_BOLDS) + 18; if (tx >= xx && tx < xx + w) { tab = t2; sel = top = 0; } xx += w + 6; }
            }
            else if (ty >= 46 && ty < 216) { int i = top + (ty - 46) / 34; if (i < n) { sel = i; if (tx > SCREEN_W - 80) act = i; } }
        }
        if (act >= 0 && !core[act])
        {
            const char *nm = names[act];
            if (!app_removed(nm))
            {
                char q[48];
                snprintf(q, sizeof(q), "Remove %s?", nm);
                if (confirm(q, "Install brings it back (saved games stay)")) { app_set_removed(nm, true); popup("Removed", nm, C_ORANGE, 700); }
            }
            else
            {
                // a little "download" (it is already in the flash: it only comes back)
                for (int pct = 0; pct <= 100; pct += 5)
                {
                    gfx_round_rect(40, 90, SCREEN_W - 80, 60, 12, C_CARD);
                    any_icon(nm, 50, 100, 28);
                    snprintf(t, sizeof(t), pct < 100 ? "Installing %s..." : "%s installed!", nm);
                    gfx_text(86, 100, t, F_BOLDS, C_BRIGHT, 180);
                    gfx_round_rect(86, 120, 180, 8, 4, C_BAR);
                    gfx_round_rect(86, 120, 180 * pct / 100 + 1, 8, 4, accent);
                    lcd_flush();
                    vTaskDelay(pdMS_TO_TICKS(25));
                }
                app_set_removed(nm, false);
                vTaskDelay(pdMS_TO_TICKS(500));
            }
            refresh_hidden();
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    refresh_hidden();
    if (hidden[sel_home()]) set_sel_home(vis[0]);
}

// ---------------------------------------------------------------- recent apps (the ||| phone button)

static void start_game_app(const char *name, unsigned color, int entry);
static void open_by_name(const char *name)
{
    int e = entry_find(name);
    if (e >= 0) { set_sel_home(e); draw_home(); open_entry(e); return; }
    const cat_t *c = cat_find(name);
    if (c) start_game_app(name, c->color, -1);
}

// a game or Studio app: the Games program opens it straight away (mode 4 + its name). entry = its tile, -1 = none
static void start_game_app(const char *name, unsigned color, int entry)
{
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, "games");
    nvs_handle_t h;
    if (!p || nvs_open("bootmenu", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_str(h, "gopen", name);
    nvs_set_i32(h, "mode", 4);
    nvs_commit(h);
    nvs_close(h);
    launch_i = entry;
    trans_launch(name, color, entry >= 0 ? launch_glyph : NULL);
    if (esp_ota_set_boot_partition(p) != ESP_OK) return;
    if (entry >= 0) nvs_put("bootmenu", "last", entry);
    bgm_before_switch();
    vTaskDelay(pdMS_TO_TICKS(150));
    esp_restart();
}

static void recents_screen(void)
{
    char names[8][28];
    int n = app_recent_list(names, 8), cur = 0;
    // forget apps that were removed
    for (int i = 0; i < n; i++) if (app_removed(names[i]) && !(entry_find(names[i]) >= 0 && core_entry(entry_find(names[i])))) { app_recent_forget(names[i]); }
    n = app_recent_list(names, 8);
    lcd_set_rotation(0);
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        gfx_clear(HEX(0x0A0E16));
        draw_status_bar("Recent apps");
        if (!n)
        {
            gfx_text_center(SCREEN_W / 2, 100, "No recent apps", F_BOLD, C_BRIGHT);
            gfx_text_center(SCREEN_W / 2, 124, "The apps you open show up here", F_SMALL, C_DIM);
        }
        for (int d = -1; d <= 1; d++)
        {
            int i = cur + d;
            if (i < 0 || i >= n) continue;
            int w = d ? 90 : 130, h = d ? 120 : 160, cx = SCREEN_W / 2 + d * 125, y = d ? 60 : 32;
            const cat_t *c = cat_find(names[i]);
            int e = entry_find(names[i]);
            unsigned col = e >= 0 ? entries[e].color : c ? c->color : 0x445566;
            gfx_round_rect(cx - w / 2, y, w, h, 14, d ? HEX(0x1A2232) : HEX(0x243046));
            gfx_round_rect(cx - w / 2, y, w, 26, 14, HEX(col));
            gfx_rect(cx - w / 2, y + 14, w, 12, HEX(col));
            gfx_text_center(cx, y + 6, names[i], F_BOLDS, HEX(0xFFFFFF));
            any_icon(names[i], cx - 22, y + h / 2 - 12, 44);
        }
        if (n)
        {
            for (int i = 0; i < n; i++) gfx_circle(SCREEN_W / 2 - (n - 1) * 6 + i * 12, 202, 3, i == cur ? accent : C_DIM);
        }
        gfx_rect(0, 220, SCREEN_W, 20, C_BAR);
        gfx_text_center(SCREEN_W / 2, 223, n ? "< > choose   click = open   up = close it   B = back" : "B = back", F_SMALL, C_TEXT);
        lcd_flush();
        input_event_t ev = input_poll();
        if (ev == EV_STOP) return;
        if (ev == EV_LEFT && cur > 0) cur--;
        if (ev == EV_RIGHT && cur < n - 1) cur++;
        if (ev == EV_UP && n)
        {
            // swipe it away
            app_recent_forget(names[cur]);
            n = app_recent_list(names, 8);
            if (cur >= n) cur = n - 1;
            if (cur < 0) cur = 0;
        }
        if (ev == EV_SELECT && n) { open_by_name(names[cur]); return; }
        if (touch_tap(&tx, &ty))
        {
            if (ty < 20 && tx < 100) return;
            if (tx < 95 && cur > 0) cur--;
            else if (tx > SCREEN_W - 95 && cur < n - 1) cur++;
            else if (n && ty > 30 && ty < 195) { open_by_name(names[cur]); return; }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

// ---------------------------------------------------------------- main

static void open_entry(int i)
{
    if (entries[i].kind != K_APP && entries[i].kind != K_RESTART && entries[i].kind != K_GAME) lcd_set_rotation(0);   // (Retro Games too)   // these screens are wide
    if (entries[i].kind == K_APP || entries[i].kind == K_GAME || entries[i].kind == K_JOKES || entries[i].kind == K_RETRO) app_recent_add(entries[i].title);
    switch (entries[i].kind)
    {
    case K_STORE: app_store(); break;
#if HAVE_ONLINE
    case K_REMOTE: remote_screen(accent); break;
#endif
    case K_APP: start_entry(i); break;
    case K_GAME: start_game_app(entries[i].title, entries[i].color, i); break;
    case K_SETTINGS: settings_screen(); break;
    case K_INFO: show_system_info(); break;
    case K_JOKES: jokes_app(accent); break;
    case K_RETRO:
    {
        const char *part = retro_app(accent);   // a console and a game: then the right player starts
        if (part) start_part(i, part);
        break;
    }
    case K_RESTART: message_screen("Restarting...", NULL); vTaskDelay(pdMS_TO_TICKS(300)); esp_restart(); break;
    }
    apply_look_rotation();
}

static volatile char web_open_name[32];
// the panel from the top: volume, brightness, WiFi, light, recorder, settings
static void open_quick(void)
{
    static bool light;
    if (!cam_link) light = false;
    while (1)
    {
        int r = quick_panel(accent, &light);
        if (r == QP_LIGHT && cam_link)               // the white light of the camera board, on / off right here
        {
            if (link_cam_set(LKC_FLASH, light ? 0 : 2)) light = !light;
            draw_home();
            continue;
        }
        draw_home();
        if (r == QP_WIFI) open_wifi();
        if (r == QP_LIGHT) open_by_name("Flashlight");
        if (r == QP_RECORD) open_by_name(HAVE_ONLINE ? "Voice Recorder" : "Studio");
        if (r == QP_SETTINGS) { lcd_set_rotation(0); settings_screen(); }
        apply_look_rotation();
        return;
    }
}
#if HAVE_ONLINE
void webui_open(const char *name)        // (from the web server task: the main loop opens it)
{
    if (name[0]) strlcpy((char *)web_open_name, name, sizeof(web_open_name));
    else pad_press('B', 150);
}
#endif

void app_main(void)
{
    lcd_init();
    if (nvs_flash_init() != ESP_OK)
    {
        nvs_flash_erase();
        nvs_flash_init();
    }
    // one time (2026-12-09): everything back like new, as asked (keeps the touch calibration, WiFi file, SD card)
    if (!nvs_get("boot", "fr1209", 0))
    {
        os_factory_reset();
        nvs_put("boot", "fr1209", 1);
        esp_restart();   // start again with the new (empty) settings
    }
    apply_theme();
    topbar_init();
    topbar_hide_clock(true);   // the home screen shows the clock itself
    bgm_init();
    gfx_clear(C_BG);
    lcd_flush();
    input_init();
#if HAVE_ONLINE
    online_start();          // WiFi from the first moment: it connects while the logo shows
#endif
    wp_load();               // the wallpaper you chose
    apply_look_rotation();   // Phone look: the screen stands tall
    // the time zone of the Weather Station (it saves it), so the clock shows local time
    {
        nvs_handle_t h;
        char tz[48];
        size_t len = sizeof(tz);
        if (nvs_open("sys", NVS_READONLY, &h) == ESP_OK)
        {
            if (nvs_get_str(h, "tz", tz, &len) == ESP_OK) { setenv("TZ", tz, 1); tzset(); }
            nvs_close(h);
        }
    }
    // rescue 1: A + B held while starting
    if (input_raw_ab())
    {
        int64_t until = esp_timer_get_time() + 600000;
        while (input_raw_ab() && esp_timer_get_time() < until) vTaskDelay(pdMS_TO_TICKS(20));
        if (input_raw_ab()) rescue("You held A + B while starting.");
    }
    if (os_splash_wanted()) os_splash();   // the logo + loading dots (Settings > Start-up)
    refresh_hidden();
    start_storage();
    dht_start();             // the room card on the home screen
    touch_init();
    lock_at_start(accent);   // the password (only after a real power-on)
    bgm_resume();            // the song from the Media Player goes on
    sel = nvs_get("bootmenu", "last", 0);
    if (sel < 0 || sel >= ENTRY_COUNT || hidden[sel]) sel = 0;
    if (nvs_get("bootmenu", "recents", 0))   // the ||| phone button in another app
    {
        nvs_put("bootmenu", "recents", 0);
        recents_screen();
        apply_look_rotation();
    }
    bool go_retro = nvs_get("bootmenu", "goto_retro", 0);   // the Retro Games tile in the Games app
    if (go_retro) nvs_put("bootmenu", "goto_retro", 0);

    // start by itself after a few seconds (Settings > Start automatically). Holding the click skips it.
    int autostart = sys_get(SYS_AUTOSTART);
    if (!go_retro && autostart > 0 && autostart <= AUTO_N && pad_level(PIN_JOY_SW) != 0 && !pad_raw())
    {
        sel = autostart - 1;
        countdown = sys_get(SYS_AUTODELAY);
    }
    if (go_retro) { sel = RETRO_ENTRY; draw_home(); open_entry(RETRO_ENTRY); }

#if HAVE_ONLINE
    char want[32];
    if (webui_wanted(want, sizeof(want))) open_by_name(want);   // a button on the web page in another program
    apply_look_rotation();
#endif
    int64_t next_tick = esp_timer_get_time() + 1000000;
    int64_t next_link = esp_timer_get_time() + 2000000;
    int64_t next_clock = 0;
    int stop_presses = 0;
    int64_t stop_first = 0;
    bool stop_was = false;
    bool dirty = true;
    while (1)
    {
        // rescue 2: GPIO3 pressed 5 times fast (read straight from the pin)
        bool stop_now = input_raw_stop();
        if (stop_now && !stop_was)
        {
            int64_t now = esp_timer_get_time();
            if (!stop_presses || now - stop_first > 3000000) { stop_presses = 0; stop_first = now; }
            if (++stop_presses >= 5) { rescue("You pressed C 5 times."); stop_presses = 0; dirty = true; }
        }
        stop_was = stop_now;

        if (touch_wants_setup() && !nvs_get("touch", "asked", 0))   // a finger on a screen that was never set up
        {
            nvs_put("touch", "asked", 1);
            lcd_set_rotation(0);
            if (confirm("Set up the touch screen?", "Tap 3 crosses. A = yes, B = later (Settings)")) run_action(A_TOUCH_SETUP);
            apply_look_rotation();
            dirty = true;
        }
#if HAVE_ONLINE
        {
            static int net_was = -1;
            int st = net_level() | (net_conn_state() == CONN_BUSY ? 8 + (int)(esp_timer_get_time() / 250000) % 5 * 16 : 0);
            static home_wx_t wx_was;
            home_wx_t w;
            home_weather(&w);
            if (st != net_was || w.ok != wx_was.ok || w.temp != wx_was.temp || w.code != wx_was.code) { net_was = st; wx_was = w; dirty = true; }
            if (web_open_name[0])                      // a button on the web page
            {
                char nm[32];
                strlcpy(nm, (char *)web_open_name, sizeof(nm));
                web_open_name[0] = 0;
                open_by_name(nm);
                apply_look_rotation();
                dirty = true;
            }
            static bool sign;
            if ((pad_bright_show() >= 0 || pad_volume_show() >= 0) != sign) { sign = !sign; dirty = true; }   // the brightness / volume sign comes and goes
            static int lv;
            int l2 = sys_volume() * 128 + sys_get(SYS_BRIGHT);
            if (l2 != lv) { lv = l2; dirty = true; }
        }
#endif
        if (pad_star() || quick_pull()) { countdown = -1; open_quick(); dirty = true; }
        input_event_t ev = input_poll();
        if (ev != EV_NONE) { countdown = -1; dirty = true; }   // any input stops the automatic start
        if (look() != LOOK_CLASSIC)
        {
            // Phone / PC: move to the nearest app, the dock, the Start button...
            int tx, ty;
            bool tapped = touch_tap(&tx, &ty);
            if (tapped && wifi_tapped(tx, ty)) { open_wifi(); tapped = false; }
            else if (tapped && (phone() ? ty < 22 : tx > lcd_width() - 80 && ty > lcd_height() - 24)) { open_quick(); tapped = false; dirty = true; }   // (the top line, or the clock on the PC look)
            if (ev == EV_OPTION && bgm_active()) bgm_toggle();
            else if (ev == EV_OPTION) { lcd_set_rotation(0); settings_screen(); apply_look_rotation(); }
            else if (ev == EV_SELECT_LONG && phone()) { lcd_set_rotation(0); settings_screen(); apply_look_rotation(); }
            else
            {
                int o = home_move(ev, tapped, tx, ty);
                if (tapped) { countdown = -1; dirty = true; }
                if (o >= 0) { draw_home(); open_entry(o); }
            }
        }
        else
        {
            int sp = pos_of(sel);
            if (ev == EV_LEFT) sel = vis[(sp + vis_n - 1) % vis_n];
            else if (ev == EV_RIGHT) sel = vis[(sp + 1) % vis_n];
            else if (ev == EV_UP)
            {
                // one row up; from the top row to the last row (same column if there's an app there)
                if (sp >= COLS) sel = vis[sp - COLS];
                else
                {
                    int last = ((vis_n - 1) / COLS) * COLS + sp;
                    sel = vis[last < vis_n ? last : vis_n - 1];
                }
            }
            else if (ev == EV_DOWN) sel = vis[sp + COLS < vis_n ? sp + COLS : sp % COLS];
            else if (ev == EV_SELECT) open_entry(sel);
            else if (ev == EV_OPTION && bgm_active()) bgm_toggle();   // SELECT: pause / play the music
            else if (ev == EV_OPTION || (ev == EV_SELECT_LONG && look() != LOOK_PC)) { lcd_set_rotation(0); settings_screen(); apply_look_rotation(); }

            // touch: tap an app to open it
            int tx, ty;
            if (touch_tap(&tx, &ty))
            {
                countdown = -1;
                int c = (tx - GRID_X) / CELL_W, r = (ty - GRID_Y) / CELL_H + top_row;
                if (wifi_tapped(tx, ty)) open_wifi();
                else if (tx >= GRID_X && ty < GRID_Y) open_quick();                   // the little speaker and sun
                else if (HAVE_ONLINE && tx < GRID_X && ty >= 8 && ty < 156) { sel = 4; draw_home(); open_entry(4); }   // the clock and the weather
                else if (tx < GRID_X && ty >= 158 && bgm_active()) bgm_toggle();     // the music card
                else if (tx >= GRID_X && ty >= GRID_Y && c < COLS && r * COLS + c < vis_n)
                {
                    sel = vis[r * COLS + c];
                    draw_home();
                    open_entry(sel);
                }
                dirty = true;
            }
        }

        int64_t now = esp_timer_get_time();
        if (countdown >= 0 && now >= next_tick)
        {
            next_tick = now + 1000000;
            if (--countdown <= 0) { countdown = -1; if (sel >= 0) open_entry(sel); }
            dirty = true;
        }
        if (now >= next_link)
        {
            next_link = now + 2000000;
            if (check_link()) dirty = true;
        }
        bool live = bgm_active() || topbar_alarm_on() || topbar_timer_left_ms() >= 0 || topbar_stopwatch_ms() >= 0 || today_note();   // the top bar ticks (or "Today: ..." blinks)
        if (now >= next_clock) { next_clock = now + (live ? 1000000 : 15000000); dirty = true; }   // the clock in the status bar
        if (dirty)
        {
            draw_home();
            dirty = false;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

// screenshots (MENU + MODE held): the SD card found at the start
bool shot_sd(void) { return sd_ok; }
