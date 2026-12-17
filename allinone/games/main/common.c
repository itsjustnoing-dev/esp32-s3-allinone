// Pause menu, game-over panel, high scores, switching programs.
#include "games.h"
#include <stdlib.h>
#include <math.h>
#include "theme.h"   // menus follow Dark / Light + accent (the games keep their colors)
#include "link.h"
#include "transition.h"
#include "help.h"
#include "touch.h"
#include "topbar.h"
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "nvs.h"
#include "esp_heap_caps.h"
#include "esp_vfs_fat.h"
#include "driver/sdspi_host.h"

int64_t millis(void) { return esp_timer_get_time() / 1000; }
int rnd(int n) { return n > 0 ? (int)(esp_random() % (uint32_t)n) : 0; }

void game_frame(void) { lcd_flush(); }

static void black_message(const char *line1, const char *line2)
{
    gfx_clear(HEX(0x000000));
    gfx_text_center(SCREEN_W / 2, 104, line1, F_BOLD, C_WHITE);
    if (line2) gfx_text_center(SCREEN_W / 2, 128, line2, F_SMALL, HEX(0x7A7A7A));
    lcd_flush();
}

void exit_to_bootmenu(void)
{
    trans_home();   // the game darkens, the "Home" card zooms in
    const esp_partition_t *bm = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
    if (bm) esp_ota_set_boot_partition(bm);
    esp_restart();
}

// the home button of the phone buttons at the bottom (Settings > Phone buttons)
void topbar_go_home(void) { exit_to_bootmenu(); }

void launch_partition(const char *label, const char *name)
{
    char line[48];
    snprintf(line, sizeof(line), "Starting %s...", name);
    black_message("Loading...", line);
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, label);
    if (!p || esp_ota_set_boot_partition(p) != ESP_OK)
    {
        black_message("Not installed", "This game isn't on the flash yet.");
        vTaskDelay(pdMS_TO_TICKS(2000));
        return;
    }
    vTaskDelay(pdMS_TO_TICKS(250));
    esp_restart();
}

input_event_t game_input(void)
{
    input_event_t ev = input_poll();
    if (ev == EV_EXIT)
        exit_to_bootmenu();
    if (ev == EV_OPTION) // SELECT button: sound on/off, anywhere
    {
        sfx_set_enabled(!sfx_enabled());
        score_save("sound", sfx_enabled());
        if (sfx_enabled()) SFX_SELECT();
    }
    return ev;
}

const char *help_current;
uint16_t help_color = C_ACCENT;

pause_result_t game_pause_menu(const char *title)
{
    static const char *items[] = {"Resume", "Restart", "Quit", "How to play"};
    int n = help_current && help_text(help_current) ? 4 : 3;
    int sel = 0;
    // keep a copy of the game picture to draw the menu over it
    static uint16_t *backup;
    if (!backup) backup = heap_caps_malloc(SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);
    if (backup) memcpy(backup, lcd_framebuffer(), SCREEN_W * SCREEN_H * 2);
    SFX_SELECT();
    while (1)
    {
        if (backup) memcpy(lcd_framebuffer(), backup, SCREEN_W * SCREEN_H * 2);
        int ph = 52 + n * 28, py = (SCREEN_H - ph) / 2;
        gfx_shade(0, 0, SCREEN_W, SCREEN_H, 130);
        gfx_popup(70, py, 180, ph, help_color);
        gfx_text_center(SCREEN_W / 2, py + 11, title, F_BOLD, th.bright);
        gfx_text_center(SCREEN_W / 2, py + 28, "PAUSED", F_SMALL, th.muted);
        for (int i = 0; i < n; i++)
        {
            int y = py + 48 + i * 28;
            bool s = i == sel;
            gfx_button(84, y, 152, 23, items[i], s, th.accent);
        }
        lcd_flush();
        input_event_t ev = game_input();
        int tx, ty;
        if (touch_tap(&tx, &ty) && tx >= 84 && tx < 236 && ty >= py + 48 && ty < py + 48 + n * 28) { sel = (ty - py - 48) / 28; ev = EV_SELECT; }
        if (ev == EV_UP) { sel = (sel + n - 1) % n; SFX_MOVE(); }
        else if (ev == EV_DOWN) { sel = (sel + 1) % n; SFX_MOVE(); }
        else if (ev == EV_SELECT && sel == 3)
        {
            if (backup) memcpy(lcd_framebuffer(), backup, SCREEN_W * SCREEN_H * 2);
            help_show(help_current, help_color);
            continue;
        }
        else if (ev == EV_SELECT) { SFX_SELECT(); return (pause_result_t)sel; }
        else if (ev == EV_SELECT_LONG || ev == EV_STOP) return PAUSE_RESUME;
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

bool game_over_panel(const char *title, const char *line1, const char *line2, bool new_best)
{
    int sel = 0;
    int64_t shown = millis();
    uint16_t gold = th.light ? HEX(0xB07800) : C_YELLOW;
    uint16_t *keep = heap_caps_malloc(SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);
    gfx_shade(0, 0, SCREEN_W, SCREEN_H, 110);
    if (keep) memcpy(keep, lcd_framebuffer(), SCREEN_W * SCREEN_H * 2);
    while (1)
    {
        int64_t ms = millis() - shown;
        if (keep) memcpy(lcd_framebuffer(), keep, SCREEN_W * SCREEN_H * 2);
        int drop = ms < 220 ? (int)((220 - ms) * (220 - ms) / 600) : 0;          // it slides in
        int y0 = 34 - drop;
        if (new_best)                                                          // a new record: confetti
            for (int i = 0; i < 46; i++)
            {
                static const uint16_t CC[5] = {HEX(0xFFD84D), HEX(0xFF6FB5), HEX(0x4DA3FF), HEX(0x4ADE80), HEX(0xA78BFA)};
                int fall = (int)((ms / 9 + i * 53) % 270) - 15, sway = (int)(8 * sinf(ms / 260.0f + i));
                gfx_rect((i * 71) % SCREEN_W + sway, fall, 3 + i % 3, 5 - i % 3, CC[i % 5]);
            }
        gfx_popup(46, y0, 228, 172, new_best ? gold : help_color);
        // a cup for a record, otherwise a flag
        gfx_circle(SCREEN_W / 2, y0 + 26, 15, gfx_mix(new_best ? gold : help_color, th.light ? 0xFFFF : 0, 150));
        if (new_best)
        {
            gfx_round_rect(SCREEN_W / 2 - 6, y0 + 17, 13, 11, 5, gold);
            gfx_rect(SCREEN_W / 2 - 6, y0 + 17, 13, 5, gold);
            gfx_ring(SCREEN_W / 2 - 7, y0 + 21, 3, 1, gold); gfx_ring(SCREEN_W / 2 + 7, y0 + 21, 3, 1, gold);
            gfx_rect(SCREEN_W / 2 - 1, y0 + 27, 3, 4, gold); gfx_rect(SCREEN_W / 2 - 5, y0 + 31, 11, 3, gold);
        }
        else
        {
            gfx_rect(SCREEN_W / 2 - 5, y0 + 17, 2, 18, help_color);
            gfx_triangle(SCREEN_W / 2 - 3, y0 + 17, SCREEN_W / 2 + 8, y0 + 22, SCREEN_W / 2 - 3, y0 + 27, help_color);
        }
        gfx_text_center(SCREEN_W / 2, y0 + 45, title, F_BOLD, new_best ? gold : th.bright);
        if (line1) gfx_text_center(SCREEN_W / 2, y0 + 65, line1, F_NORMAL, th.bright);
        if (line2) gfx_text_center(SCREEN_W / 2, y0 + 85, line2, F_SMALL, new_best ? gold : th.muted);
        gfx_button(66, y0 + 108, 188, 24, "Play again", sel == 0, th.accent);
        gfx_button(66, y0 + 138, 188, 24, "Quit", sel == 1, th.accent);
        lcd_flush();
        input_event_t ev = game_input();
        if (millis() - shown < 400) ev = EV_NONE; // don't skip it by accident
        if (ev == EV_UP || ev == EV_DOWN) { sel ^= 1; SFX_MOVE(); }
        else if (ev == EV_SELECT) { SFX_SELECT(); free(keep); return sel == 0; }
        else if (ev == EV_STOP) { free(keep); return false; }
        int tx, ty;
        if (touch_tap(&tx, &ty) && ms > 400 && tx >= 66 && tx < 254 && ty >= y0 + 104)
        {
            SFX_SELECT();
            free(keep);
            return ty < y0 + 135;
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

int score_load(const char *key, int fallback)
{
    nvs_handle_t h;
    int32_t v = fallback;
    if (nvs_open("games", NVS_READONLY, &h) == ESP_OK)
    {
        nvs_get_i32(h, key, &v);
        nvs_close(h);
    }
    return v;
}

void score_save(const char *key, int value)
{
    nvs_handle_t h;
    if (nvs_open("games", NVS_READWRITE, &h) == ESP_OK)
    {
        nvs_set_i32(h, key, value);
        nvs_commit(h);
        nvs_close(h);
    }
}

// ------------------------------------------------------------------ SD card (own SPI3 bus)

bool sd_mount(void)
{
    static bool mounted;
    if (mounted) return true;
    // the SD card sits in the camera board now (talked to over the link wires)
    if (link_sd(SD_MOUNT, 1200)) { mounted = true; return true; }
    // the camera board answered but its SD card doesn't work: keep the link wires for the camera.
    // (An SD module "on the same pins" would talk over the link wires and the camera would be lost.)
#if CONFIG_IDF_TARGET_ESP32P4
    return false;   // (the P4 has its own SD slot, nothing else to try)
#else
    if (link_alive()) return false;
    spi_bus_config_t bus = {
        .mosi_io_num = PIN_SD_MOSI, .miso_io_num = PIN_SD_MISO, .sclk_io_num = PIN_SD_SCK,
        .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = 4096,
    };
    esp_err_t err = spi_bus_initialize(SPI3_HOST, &bus, SPI_DMA_CH_AUTO);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return false;
    gpio_set_pull_mode(PIN_SD_MISO, GPIO_PULLUP_ONLY);
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SPI3_HOST;
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.host_id = SPI3_HOST;
    slot.gpio_cs = PIN_SD_CS;
    esp_vfs_fat_mount_config_t mount = {.format_if_mount_failed = false, .max_files = 4};
    sdmmc_card_t *card;
    mounted = esp_vfs_fat_sdspi_mount(SD_MOUNT, &host, &slot, &mount, &card) == ESP_OK;
    return mounted;
#endif
}

// ------------------------------------------------------------------ who do you play against?

static void robot(int cx, int cy, uint16_t c, int level)
{
    gfx_rect(cx - 1, cy - 17, 2, 5, c);
    gfx_circle(cx, cy - 18, 2, c);
    gfx_round_rect(cx - 12, cy - 12, 24, 20, 5, c);
    uint16_t eye = level == 2 ? C_RED : level == 1 ? C_ORANGE : C_GREEN;
    gfx_circle(cx - 5, cy - 3, 3, eye);
    gfx_circle(cx + 5, cy - 3, 3, eye);
    if (level == 2) { gfx_rect(cx - 9, cy - 9, 7, 2, th.bg); gfx_rect(cx + 2, cy - 9, 7, 2, th.bg); }   // angry eyebrows
    gfx_rect(cx - 5, cy + 3, 10, 2, th.bg);
}

static void two_people(int cx, int cy, uint16_t c1, uint16_t c2)
{
    gfx_circle(cx - 8, cy - 9, 5, c1);
    gfx_round_rect(cx - 15, cy - 2, 14, 12, 5, c1);
    gfx_circle(cx + 8, cy - 9, 5, c2);
    gfx_round_rect(cx + 1, cy - 2, 14, 12, 5, c2);
}

int choose_opponent(const char *title, uint16_t color, int sel, bool two_players)
{
    static const char *name[4] = {"Easy", "Medium", "Hard", "2 players"};
    static const char *sub[4] = {"for warming up", "a fair fight", "good luck!", "with a friend"};
    int n = two_players ? 4 : 3;
    if (sel < 0 || sel >= n) sel = 1;
    int64_t t0 = millis();
    while (1)
    {
        gfx_clear(th.bg);
        gfx_bar(26, color);
        gfx_text(12, 6, title, F_BOLD, th.bright, 0);
        gfx_text_center(SCREEN_W / 2, 36, "Who do you play against?", F_NORMAL, th.bright);
        int w = n == 4 ? 72 : 96, gap = 6, x0 = (SCREEN_W - n * w - (n - 1) * gap) / 2;
        for (int i = 0; i < n; i++)
        {
            int x = x0 + i * (w + gap), y = 62;
            bool s = i == sel;
            int bob = s ? (int)((millis() - t0) / 120 % 4 == 0 ? -2 : 0) : 0;
            if (s) gfx_round_rect(x - 2, y - 2, w + 4, 136, 14, color);
            gfx_round_rect(x, y, w, 132, 12, s ? th.card2 : th.card);
            if (i < 3) robot(x + w / 2, y + 40 + bob, s ? th.bright : th.muted, i);
            else two_people(x + w / 2, y + 40 + bob, C_PINK, C_BLUE);
            // little difficulty bars
            if (i < 3)
                for (int k = 0; k < 3; k++)
                    gfx_round_rect(x + w / 2 - 16 + k * 12, y + 64, 9, 6, 2, k <= i ? (i == 2 ? C_RED : i == 1 ? C_ORANGE : C_GREEN) : th.line);
            gfx_text_center(x + w / 2, y + 80, name[i], F_BOLD_S, s ? th.bright : th.muted);
            gfx_text_center(x + w / 2, y + 95, i < 3 ? "CPU" : "", F_SMALL, th.dim);
            if (w > 80 || s) gfx_text_center(x + w / 2, y + 112, sub[i], F_SMALL, s ? color : th.dim);
        }
        gfx_text_center(SCREEN_W / 2, 216, "Left / right: choose   click: start   B: back", F_SMALL, th.dim);
        lcd_flush();
        input_event_t ev = game_input();
        if (ev == EV_LEFT) { sel = (sel + n - 1) % n; SFX_MOVE(); }
        if (ev == EV_RIGHT) { sel = (sel + 1) % n; SFX_MOVE(); }
        if (ev == EV_SELECT) { SFX_SELECT(); return sel; }
        if (ev == EV_STOP) return -1;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

// ------------------------------------------------------------------ pick a level (Easy / Medium / Hard ...)

// more than 4 choices: a list that scrolls (7 rows on the screen), touch works too
static int choose_long(const char *title, uint16_t color, const char *const *names, int n, int sel)
{
    int top = 0, tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        if (sel < top) top = sel;
        if (sel >= top + 7) top = sel - 6;
        gfx_clear(th.bg);
        gfx_bar(26, color);
        gfx_text(12, 6, title, F_BOLD, th.bright, 0);
        for (int k = 0; k < 7 && top + k < n; k++)
        {
            int i = top + k, y = 34 + k * 25;
            bool s = i == sel;
            gfx_round_rect(12, y, SCREEN_W - 30, 22, 8, s ? color : th.card);
            gfx_text(22, y + 4, names[i], F_BOLD_S, s ? th.on_accent : th.bright, SCREEN_W - 50);
        }
        if (n > 7)
        {
            int bh = 172 * 7 / n, by = 34 + (172 - bh) * top / (n - 7);
            gfx_rect(SCREEN_W - 10, 34, 3, 172, th.card);
            gfx_rect(SCREEN_W - 10, by, 3, bh, color);
        }
        gfx_text_center(SCREEN_W / 2, 216, "Up / down: choose   click or tap: OK   B: back", F_SMALL, th.dim);
        lcd_flush();
        input_event_t ev = game_input();
        if (ev == EV_UP) { sel = (sel + n - 1) % n; SFX_MOVE(); }
        if (ev == EV_DOWN) { sel = (sel + 1) % n; SFX_MOVE(); }
        if (ev == EV_SELECT) { SFX_SELECT(); return sel; }
        if (ev == EV_STOP) return -1;
        if (touch_tap(&tx, &ty))
        {
            if (ty < 26 && tx < 120) return -1;
            int i = top + (ty - 34) / 25;
            if (ty >= 34 && ty < 34 + 7 * 25 && i < n) { SFX_SELECT(); return i; }
            if (tx > SCREEN_W - 30 && ty >= 34) { top += ty < 120 ? -6 : 6; if (top > n - 7) top = n - 7; if (top < 0) top = 0; sel = top; }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

int choose_level(const char *title, uint16_t color, const char *const *names, int n, int sel)
{
    if (sel < 0 || sel >= n) sel = 0;
    if (n > 4) return choose_long(title, color, names, n, sel);
    while (1)
    {
        gfx_clear(th.bg);
        gfx_bar(26, color);
        gfx_text(12, 6, title, F_BOLD, th.bright, 0);
        gfx_text_center(SCREEN_W / 2, 40, "Choose one", F_NORMAL, th.bright);
        for (int i = 0; i < n; i++)
        {
            int y = 70 + i * 40;
            bool s = i == sel;
            if (s) gfx_round_rect(38, y - 2, 244, 36, 13, color);
            gfx_round_rect(40, y, 240, 32, 11, s ? th.card2 : th.card);
            for (int k = 0; k <= i && k < 4; k++) gfx_circle(62 + k * 12, y + 16, 4, s ? color : th.dim);
            gfx_text(122, y + 8, names[i], F_BOLD, s ? th.bright : th.muted, 0);
        }
        gfx_text_center(SCREEN_W / 2, 216, "Up / down: choose   click: start   B: back", F_SMALL, th.dim);
        lcd_flush();
        input_event_t ev = game_input();
        if (ev == EV_UP) { sel = (sel + n - 1) % n; SFX_MOVE(); }
        if (ev == EV_DOWN) { sel = (sel + 1) % n; SFX_MOVE(); }
        if (ev == EV_SELECT) { SFX_SELECT(); return sel; }
        if (ev == EV_STOP) return -1;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

// screenshots (MENU + MODE held): make sure the SD card is there
bool shot_sd(void) { return sd_mount(); }
