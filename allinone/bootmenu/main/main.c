// Boot Manager: the home screen of the device. A phone-style grid of apps, a status bar,
// Settings (switch modules on/off and more) and System Information.
//
// Locked out (joystick, buttons and touch switched off)? Two rescues that always work:
//   - hold A + B while the device starts, or
//   - press the GPIO3 button 5 times fast on the home screen.
// Both switch every module back on.
#include <stdio.h>
#include <string.h>
#include <dirent.h>
#include <strings.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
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

#include "theme.h"
// the colors follow Settings > Look & Colors (Dark / Light + accent, see theme.h)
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

#define F_TEXT  (&font_DejaVu15)
#define F_SMALL (&font_DejaVu12)
#define F_BOLD  (&font_VeraBold14)
#define F_BOLDS (&font_VeraBold11)

static uint16_t accent, accent_dark;

// ---------------------------------------------------------------- the apps on the home screen

enum { K_APP, K_SETTINGS, K_INFO, K_RESTART, K_JOKES, K_RETRO };
typedef struct {
    const char *title;
    const char *subtitle;
    const char *partition;   // which program in the flash
    int mode;                // which part of it to open
    int kind;
    unsigned color;          // tile color
} entry_t;

static const entry_t entries[] = {
    {"Games", "Runner, Tilt Racer, Pet, Chess, DOOM and 30 more", "games", 0, K_APP, 0x3A6FE6},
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
};
#define RETRO_ENTRY 17
#define ENTRY_COUNT (int)(sizeof(entries) / sizeof(entries[0]))
#define COLS 4
#define CELL_W 80
#define CELL_H 66
#define GRID_Y 22
#define VIS_ROWS 3      // 3 rows of apps on the screen, the grid scrolls for more
static int top_row = 0;

static int sel = 0;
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
}

// Look for the camera board (it has the SD card now). If it isn't there, try an old SD module.
static void start_storage(void)
{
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
        sd_ok = link_mount_sd(SD_MOUNT) && info.sd_ok;
    }
    else sd_ok = false;
    cam_link = now;
    return changed;
}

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
    else snprintf(s, sizeof(s), "ESP32-S3");
    gfx_text(8, 3, s, F_BOLDS, C_BRIGHT, 0);
    if (title) gfx_text_center(SCREEN_W / 2, 3, title, F_BOLDS, C_TEXT);
    if (sys_get(SYS_STATUSBAR) == 1) return;
    // right: SD card, camera board, automatic start
    int x = SCREEN_W - 8;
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
    case 18: // Wolfenstein 3D: a stone wall with a door in 3D
        gfx_rect(cx - 16, cy - 12, 32, 24, HEX(0x6E6E78));
        for (int r = 0; r < 4; r++)
            for (int k = 0; k < 4; k++)
                gfx_rect(cx - 16 + k * 8 + (r & 1) * 4, cy - 12 + r * 6, 7, 5, HEX(((r * 3 + k) & 1) ? 0x8A8A96 : 0x7A7A86));
        gfx_rect(cx - 6, cy - 8, 12, 20, HEX(0x2A8A9A)); gfx_rect(cx - 1, cy - 8, 2, 20, HEX(0x1A6070));
        gfx_triangle(cx - 16, cy + 12, cx + 16, cy + 12, cx, cy + 4, HEX(0x40404A));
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
        for (int e = 0; e < ENTRY_COUNT; e++)
        {
            if (in_dock(e)) continue;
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
        for (int e = 0; e < ENTRY_COUNT; e++)
        {
            int c = e / 4, r = e % 4;   // columns from the top left, like a desktop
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
    else snprintf(s, sizeof(s), "ESP32-S3");
    if (!phone()) gfx_text(8, 3, s, F_BOLDS, C_BRIGHT, 0);
    int x = W - 8;
    if (sd_ok) { x -= 11; gfx_rect(x, 5, 9, 11, C_TEXT); gfx_rect(x + 2, 7, 1, 3, HEX(0x202020)); gfx_rect(x + 4, 7, 1, 3, HEX(0x202020)); x -= 6; }
    if (cam_link) { x -= 16; gfx_round_rect(x, 6, 15, 10, 2, C_GREEN); gfx_rect(x + 4, 4, 6, 3, C_GREEN); gfx_circle(x + 7, 11, 2, HEX(0x202020)); x -= 6; }
    if (phone()) gfx_text(8, 3, "ESP32-S3", F_BOLDS, C_BRIGHT, 0);
}

static void tile(int i, int x, int y, int size, bool hl, int radius)
{
    bool missing = entries[i].partition && !app_installed(entries[i].partition);
    if (hl) gfx_round_rect(x - 4, y - 4, size + 8, size + 8, radius + 3, accent);
    gfx_round_rect(x + 1, y + 2, size, size, radius, HEX(0x000000));   // shadow
    gfx_round_rect(x, y, size, size, radius, missing ? HEX(0x30343C) : HEX(entries[i].color));
    draw_glyph(i, x + size / 2, y + size / 2 + 1);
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
        gfx_text_big(W / 2 - tw / 2 + 1, 29, s, F_BOLD, th.light ? HEX(0xFFFFFF) : HEX(0x000000), 2);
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
        if (!dock) wp_text_center(c->x + 22, y + 45, entries[c->entry].title, F_SMALL, c->entry == sel ? C_BRIGHT : C_TEXT);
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
        wp_text_center(c->x + 18, c->y + 40, entries[c->entry].title, F_SMALL, C_BRIGHT);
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
    else snprintf(s, sizeof(s), "ESP32-S3");
    gfx_text(W - 8 - gfx_text_width(s, F_BOLDS), H - 19, s, F_BOLDS, C_BRIGHT, 0);
    if (sel >= 0 && !start_open) gfx_text(66, H - 18, entries[sel].subtitle, F_SMALL, C_TEXT, W - 140);
    if (start_open)
    {
        // the Start menu: every app in a list
        int mh = 196;
        wp_shade(4, H - 28 - mh, 170, mh, 60);
        gfx_rect(4, H - 28 - mh, 170, 2, accent);
        gfx_text(12, H - 24 - mh, "ESP32-S3 all-in-one", F_BOLDS, accent, 0);
        int per = 11, top = start_sel >= per ? start_sel - per + 1 : 0;
        for (int i = 0; i < per && top + i < ENTRY_COUNT; i++)
        {
            int e = top + i, y = H - 8 - mh + i * 16;
            if (e == start_sel) gfx_round_rect(8, y - 1, 162, 16, 4, accent);
            gfx_round_rect(12, y + 2, 10, 10, 3, HEX(entries[e].color));
            gfx_text(28, y, entries[e].title, F_SMALL, e == start_sel ? C_ONACC : C_BRIGHT, 140);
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
    glass_status_bar();
    // keep the selected app on the screen (the grid scrolls by one row)
    int rows = (ENTRY_COUNT + COLS - 1) / COLS;
    if (sel / COLS < top_row) top_row = sel / COLS;
    if (sel / COLS >= top_row + VIS_ROWS) top_row = sel / COLS - VIS_ROWS + 1;
    for (int i = top_row * COLS; i < ENTRY_COUNT && i < (top_row + VIS_ROWS) * COLS; i++)
    {
        int c = i % COLS, r = i / COLS - top_row;
        int cx = c * CELL_W + CELL_W / 2, cy = GRID_Y + r * CELL_H + 25;
        bool hl = i == sel;
        if (hl) wp_shade(cx - 37, cy - 25, 74, 62, 150);
        tile(i, cx - 22, cy - 20, 44, hl, 12);
        wp_text_center(cx, cy + 25, entries[i].title, F_BOLDS, hl ? C_BRIGHT : C_TEXT);
    }
    if (rows > VIS_ROWS)
    {
        int track = VIS_ROWS * CELL_H - 4, bh = track * VIS_ROWS / rows;
        gfx_rect(SCREEN_W - 3, GRID_Y + 2, 2, track, C_BAR);
        gfx_rect(SCREEN_W - 3, GRID_Y + 2 + (track - bh) * top_row / (rows - VIS_ROWS), 2, bh, accent);
    }
    wp_shade(0, 222, SCREEN_W, 18, 110);
    const entry_t *e = &entries[sel];
    bool missing = e->partition && !app_installed(e->partition);
    if (bgm_active() && (esp_timer_get_time() / 4000000) % 2)
    {
        char t[96];
        snprintf(t, sizeof(t), "%s  %s   (MODE: %s)", bgm_paused() ? "||" : "~", bgm_title()[0] ? bgm_title() : "Music",
                 bgm_paused() ? "play" : "pause");
        wp_text_center(SCREEN_W / 2, 224, t, F_SMALL, HEX(0xFF7EB6));
    }
    else if (today_note() && (esp_timer_get_time() / 4000000) % 2) wp_text_center(SCREEN_W / 2, 224, today_note(), F_SMALL, HEX(0xFFE066));
    else wp_text_center(SCREEN_W / 2, 224, missing ? "(not installed yet)" : e->subtitle, F_SMALL, missing ? C_DIM : C_TEXT);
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
        if (ev == EV_DOWN && start_sel < ENTRY_COUNT - 1) start_sel++;
        if (ev == EV_STOP || ev == EV_SELECT_LONG || ev == EV_LEFT) { start_open = false; return -1; }
        if (ev == EV_SELECT) { start_open = false; sel = start_sel; return start_sel; }
        if (tap)
        {
            start_open = false;
            int H = lcd_height(), i = (ty - (H - 8 - 196)) / 16;
            if (tx < 174 && i >= 0 && i < ENTRY_COUNT) { sel = i; return i; }
        }
        return -1;
    }
    int cur = sel >= 0 ? cell_of(sel) : ncells - 1;
    if (ev == EV_LEFT) cur = nav(cur, -1, 0);
    if (ev == EV_RIGHT) cur = nav(cur, 1, 0);
    if (ev == EV_UP) cur = nav(cur, 0, -1);
    if (ev == EV_DOWN) cur = nav(cur, 0, 1);
    sel = cells[cur].entry;
    if (look() == LOOK_PC && ev == EV_SELECT_LONG) { start_open = true; start_sel = sel >= 0 ? sel : 0; return -1; }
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

static void show_system_info(void)
{
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    uint32_t flash = 0;
    esp_flash_get_size(NULL, &flash);
    char l[10][64];
    snprintf(l[0], 64, "Chip:  ESP32-S3 rev %d.%d, %d cores, 240 MHz", chip.revision / 100, chip.revision % 100, chip.cores);
    snprintf(l[1], 64, "Flash: %lu MB    PSRAM: %u KB free", (unsigned long)(flash / (1024 * 1024)),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    snprintf(l[2], 64, "SD card: %s", !sd_ok ? "not found" : sd_module ? "OK (SD module)" : "OK (in the camera board)");
    int wads = sd_ok ? count_files("/sd/roms/doom", ".wad", NULL) : 0;
    int songs = sd_ok ? count_files("/sd/songs", ".mp3", ".wav") + count_files("/sd/songs", ".mid", ".midi") : 0;
    int vids = sd_ok ? count_files("/sd/videos", ".mjpeg", NULL) : 0;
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
enum { A_WIRE_TEST = 1, A_TOUCH_SETUP, A_RESET, A_ERASE, A_TESTS, A_LOCK, A_WALLPAPER };
typedef struct { int type; const char *label; int id; } row_t;
static const row_t rows[] = {
    {R_HEAD, "TESTS", 0},
    {R_ACTION, "Test the hardware (screen, buttons...)", A_TESTS},
    {R_HEAD, "SECURITY", 0},
    {R_ACTION, "Password lock (code + secret pattern)", A_LOCK},
    {R_HEAD, "MODULES (the screen always stays on)", 0},
    {R_TOGGLE, "Touch screen", SYS_TOUCH},
    {R_TOGGLE, "Joystick", SYS_JOY},
    {R_TOGGLE, "Buttons B, C, MENU, MODE", SYS_BTNS},
    {R_TOGGLE, "A button (GPIO3)", SYS_STOP},
    {R_TOGGLE, "IR remote", SYS_IR},
    {R_TOGGLE, "Motion sensor (tilt, shake)", SYS_MPU},
    {R_TOGGLE, "Temperature sensor", SYS_DHT},
    {R_TOGGLE, "Speaker (sound effects)", SYS_SOUND},
    {R_TOGGLE, "Camera board", SYS_CAM},
    {R_TOGGLE, "WiFi", SYS_WIFI},
    {R_HEAD, "START-UP", 0},
    {R_CHOICE, "Start automatically", SYS_AUTOSTART},
    {R_CHOICE, "Wait before starting", SYS_AUTODELAY},
    {R_HEAD, "LOOK & COLORS (every app)", 0},
    {R_CHOICE, "Dark or Light", SYS_MODE},
    {R_CHOICE, "Accent color", SYS_THEME},
    {R_CHOICE, "Clock", SYS_CLOCK24},
    {R_CHOICE, "Status bar", SYS_STATUSBAR},
    {R_CHOICE, "Top bar in every app", SYS_TOPBAR},
    {R_CHOICE, "Device look", SYS_LOOK},
    {R_ACTION, "Wallpaper (styles, your photos)", A_WALLPAPER},
    {R_HEAD, "MEDIA PLAYER", 0},
    {R_CHOICE, "Start volume", SYS_VOLUME},
    {R_HEAD, "CAMERA BOARD WIRES", 0},
    {R_CHOICE, "Wire speed", SYS_LINK_SPEED},
    {R_ACTION, "Test the wires", A_WIRE_TEST},
    {R_HEAD, "TOUCH SCREEN", 0},
    {R_ACTION, "Calibrate the touch screen", A_TOUCH_SETUP},
    {R_HEAD, "RESET", 0},
    {R_ACTION, "Reset all settings", A_RESET},
    {R_ACTION, "Erase saves + high scores (flash)", A_ERASE},
    {R_HEAD, "LOCKED OUT? (always works)", 0},
    {R_TEXT, "Hold B + C while the device starts,", 0},
    {R_TEXT, "or press A 5x fast on the home screen.", 0},
};
#define ROW_COUNT (int)(sizeof(rows) / sizeof(rows[0]))
#define ROW_H 20
#define LIST_Y 22
#define LIST_ROWS 10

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
    case SYS_VOLUME: if (v < 0) snprintf(out, size, "Like last time"); else snprintf(out, size, "%d%%", v); break;
    case SYS_LINK_SPEED: { static const char *n[] = {"8 MHz (safe)", "20 MHz", "26.7 MHz", "40 MHz (fast)"}; snprintf(out, size, "%s", n[v >= 0 && v < 4 ? v : 2]); break; }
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
        // like last time, 10%, 20% ... 100%
        int n = v < 0 ? (dir > 0 ? 10 : 100) : v + dir * 10;
        if (n > 100 || n < 10) n = -1;
        return n;
    }
    case SYS_LINK_SPEED: return (v + dir + 4) % 4;
    case SYS_TOPBAR: return (v + dir + 3) % 3;
    case SYS_LOOK: return (v + dir + 4) % 4;
    }
    return v;
}

static bool is_input(int id) { return id == SYS_TOUCH || id == SYS_JOY || id == SYS_BTNS || id == SYS_STOP || id == SYS_IR; }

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

static void settings_screen(void)
{
    int sel_row = 1, top = 0;
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        if (sel_row < top + 1) top = sel_row - 1;
        if (sel_row >= top + LIST_ROWS) top = sel_row - LIST_ROWS + 1;
        if (top < 0) top = 0;
        if (top > ROW_COUNT - LIST_ROWS) top = ROW_COUNT - LIST_ROWS;

        gfx_clear(C_BG);
        draw_status_bar("Settings");
        for (int k = 0; k < LIST_ROWS && top + k < ROW_COUNT; k++)
        {
            int i = top + k;
            const row_t *r = &rows[i];
            int y = LIST_Y + k * ROW_H;
            bool hl = i == sel_row;
            if (r->type == R_HEAD) { gfx_text(10, y + 5, r->label, F_BOLDS, accent, 0); continue; }
            if (r->type == R_TEXT) { gfx_text(14, y + 3, r->label, F_SMALL, C_DIM, 0); continue; }
            if (hl) gfx_round_rect(4, y, SCREEN_W - 16, ROW_H - 1, 6, C_CARD);
            gfx_text(14, y + 3, r->label, F_SMALL, hl ? C_BRIGHT : C_TEXT, 0);
            int rx = SCREEN_W - 20;
            if (r->type == R_TOGGLE)
            {
                bool on = sys_on(r->id);
                gfx_round_rect(rx - 30, y + 3, 30, 14, 7, on ? accent : th.line);
                gfx_circle(on ? rx - 8 : rx - 22, y + 10, 5, HEX(0xFFFFFF));
            }
            else if (r->type == R_CHOICE)
            {
                char v[40];
                choice_text(r->id, v, sizeof(v));
                int w = gfx_text_width(v, F_BOLDS);
                gfx_text(rx - w - 6, y + 4, v, F_BOLDS, hl ? accent : C_BRIGHT, 0);
                if (r->id == SYS_THEME) gfx_circle(rx - w - (hl ? 26 : 16), y + 10, 5, accent);   // a dot in the color
                if (hl) { gfx_triangle(rx - w - 12, y + 5, rx - w - 12, y + 15, rx - w - 17, y + 10, accent); gfx_triangle(rx - 2, y + 5, rx - 2, y + 15, rx + 3, y + 10, accent); }
            }
            else gfx_text(rx - 10, y + 2, ">", F_BOLD, hl ? accent : C_DIM, 0);
        }
        // scroll bar (tap its top / bottom half to scroll)
        int bar_h = 200 * LIST_ROWS / ROW_COUNT;
        int bar_y = LIST_Y + (200 - bar_h) * top / (ROW_COUNT - LIST_ROWS);
        gfx_rect(SCREEN_W - 7, LIST_Y, 4, 200, C_BAR);
        gfx_rect(SCREEN_W - 7, bar_y, 4, bar_h, accent);
        gfx_rect(0, 222, SCREEN_W, 18, C_BAR);
        gfx_text_center(SCREEN_W / 2, 224, "< > or click = change    C = back", F_SMALL, C_TEXT);
        lcd_flush();

        int change = 0;
        input_event_t ev = input_poll();
        if (ev == EV_STOP || ev == EV_OPTION) return;
        if (ev == EV_UP) { do sel_row = (sel_row + ROW_COUNT - 1) % ROW_COUNT; while (!selectable(sel_row)); }
        if (ev == EV_DOWN) { do sel_row = (sel_row + 1) % ROW_COUNT; while (!selectable(sel_row)); }
        if (ev == EV_LEFT) change = -1;
        if (ev == EV_RIGHT || ev == EV_SELECT) change = 1;
        if (touch_tap(&tx, &ty))
        {
            if (ty < 20 && tx < 100) return;   // tap the clock corner = back
            if (tx >= SCREEN_W - 24 && ty >= LIST_Y && ty < 222)
            {
                // scroll a page and pick the first row there
                top += ty < 122 ? -LIST_ROWS + 1 : LIST_ROWS - 1;
                if (top < 0) top = 0;
                if (top > ROW_COUNT - LIST_ROWS) top = ROW_COUNT - LIST_ROWS;
                sel_row = top + 1;
                while (sel_row < ROW_COUNT - 1 && !selectable(sel_row)) sel_row++;
                continue;
            }
            if (ty >= LIST_Y && ty < LIST_Y + LIST_ROWS * ROW_H)
            {
                int i = top + (ty - LIST_Y) / ROW_H;
                if (i < ROW_COUNT && selectable(i))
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
            if (r->id == SYS_CAM)
            {
                if (on) { link_stop(); cam_link = false; sd_ok = false; }
                else { link_start(300); check_link(); }
            }
            if (on && is_input(r->id)) popup("Switched off", "Undo: hold B + C while starting", C_ORANGE, 1400);
        }
        else if (r->type == R_CHOICE)
        {
            sys_set(r->id, choice_step(r->id, sys_get(r->id), change));
            if (r->id == SYS_THEME || r->id == SYS_MODE) apply_theme();   // the screen changes right away (a live preview)
            if (r->id == SYS_LINK_SPEED) link_set_hz(sys_link_hz());
        }
        else if (r->type == R_ACTION && change > 0) run_action(r->id);
    }
}

// ---------------------------------------------------------------- main

static void open_entry(int i)
{
    if (entries[i].kind != K_APP && entries[i].kind != K_RESTART) lcd_set_rotation(0);   // (Retro Games too)   // these screens are wide
    switch (entries[i].kind)
    {
    case K_APP: start_entry(i); break;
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

void app_main(void)
{
    lcd_init();
    if (nvs_flash_init() != ESP_OK)
    {
        nvs_flash_erase();
        nvs_flash_init();
    }
    apply_theme();
    topbar_init();
    topbar_hide_clock(true);   // the home screen shows the clock itself
    bgm_init();
    gfx_clear(C_BG);
    lcd_flush();
    input_init();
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
        if (input_raw_ab()) rescue("You held B + C while starting.");
    }
    start_storage();
    touch_init();
    lock_at_start(accent);   // the password (only after a real power-on)
    bgm_resume();            // the song from the Media Player goes on
    sel = nvs_get("bootmenu", "last", 0);
    if (sel < 0 || sel >= ENTRY_COUNT) sel = 0;
    bool go_retro = nvs_get("bootmenu", "goto_retro", 0);   // the Retro Games tile in the Games app
    if (go_retro) nvs_put("bootmenu", "goto_retro", 0);

    // start by itself after a few seconds (Settings > Start automatically). Holding the click skips it.
    int autostart = sys_get(SYS_AUTOSTART);
    if (!go_retro && autostart > 0 && autostart <= AUTO_N && gpio_get_level(PIN_JOY_SW) != 0)
    {
        sel = autostart - 1;
        countdown = sys_get(SYS_AUTODELAY);
    }
    if (go_retro) { sel = RETRO_ENTRY; draw_home(); open_entry(RETRO_ENTRY); }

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
            if (++stop_presses >= 5) { rescue("You pressed A 5 times."); stop_presses = 0; dirty = true; }
        }
        stop_was = stop_now;

        input_event_t ev = input_poll();
        if (ev != EV_NONE) { countdown = -1; dirty = true; }   // any input stops the automatic start
        if (look() != LOOK_CLASSIC)
        {
            // Phone / PC: move to the nearest app, the dock, the Start button...
            int tx, ty;
            bool tapped = touch_tap(&tx, &ty);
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
            if (ev == EV_LEFT) sel = (sel + ENTRY_COUNT - 1) % ENTRY_COUNT;
            else if (ev == EV_RIGHT) sel = (sel + 1) % ENTRY_COUNT;
            else if (ev == EV_UP)
            {
                // one row up; from the top row to the last row (same column if there's an app there)
                if (sel >= COLS) sel -= COLS;
                else
                {
                    int last = ((ENTRY_COUNT - 1) / COLS) * COLS + sel;
                    sel = last < ENTRY_COUNT ? last : ENTRY_COUNT - 1;
                }
            }
            else if (ev == EV_DOWN) sel = sel + COLS < ENTRY_COUNT ? sel + COLS : sel % COLS;
            else if (ev == EV_SELECT) open_entry(sel);
            else if (ev == EV_OPTION && bgm_active()) bgm_toggle();   // SELECT: pause / play the music
            else if (ev == EV_OPTION || (ev == EV_SELECT_LONG && look() != LOOK_PC)) { lcd_set_rotation(0); settings_screen(); apply_look_rotation(); }

            // touch: tap an app to open it
            int tx, ty;
            if (touch_tap(&tx, &ty))
            {
                countdown = -1;
                int c = tx / CELL_W, r = (ty - GRID_Y) / CELL_H + top_row;
                if (ty >= GRID_Y && ty < 222 && c < COLS && r * COLS + c < ENTRY_COUNT)
                {
                    sel = r * COLS + c;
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
