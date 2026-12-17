// DOOM on the ESP32-P4 board: the functions of rg_system.h, made with the same screen, keypad, touch and sound code
// as the other programs.
//
//   stick or 2 4 6 8 = walk and turn     A or 5 = fire           1 / 3 = step left / right
//   C or 0 = open doors                  B = next weapon (back)  stick click = run
//   D = map                              # = menu, held = home   * + 2 / 8 = volume
//   Touch: left side = walk (like a stick where your finger lands), right side = fire, right top = open doors
#include "rg_system.h"
#include "board.h"
#include "lcd.h"
#include "gfx.h"
#include "theme.h"
#include "input.h"
#include "touch.h"
#include "link.h"
#include "syscfg.h"
#include "pad.h"
#include "topbar.h"
#include "transition.h"
#include "devtest.h"
#include "emoji.h"
#include <ctype.h>
#include <strings.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/i2s_std.h"
#include "esp_heap_caps.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "nvs.h"

static const char *TAG = "doom";
static rg_app_t app = {NULL, 1.0f};
static rg_handlers_t handlers;
static i2s_chan_handle_t tx;
static bool sd_ok, muted, zones;

// ------------------------------------------------------------------ system

void rg_system_vlog(int level, const char *tag, const char *format, va_list va) { vprintf(format, va); }
int64_t rg_system_timer(void) { return esp_timer_get_time(); }
void rg_system_set_tick_rate(int hz) {}
void rg_usleep(uint32_t us) { if (us >= 1000) vTaskDelay(pdMS_TO_TICKS(us / 1000)); else vTaskDelay(1); }
void rg_task_delay(int ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }
bool rg_task_create(const char *name, void (*fn)(void *), void *arg, int stack, int prio, int core)
{
    return xTaskCreatePinnedToCore(fn, name, stack + 4096, arg, prio, NULL, core) == pdPASS;
}

static void home(void)
{
    muted = true;
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
    if (p) esp_ota_set_boot_partition(p);
    esp_restart();
}
static void show_wait(void);
void rg_system_exit(void) { show_wait(); trans_home(); home(); }
void topbar_go_home(void) { rg_system_exit(); }
void rg_system_switch_app(const char *part, const char *name, const char *args, uint32_t flags) { esp_restart(); }   // (DOOM starts again)

static void sound_init(int rate)
{
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    cc.dma_desc_num = 6;
    cc.dma_frame_num = 256;
    cc.auto_clear = true;
    if (i2s_new_channel(&cc, &tx, NULL) != ESP_OK) { tx = NULL; return; }
    i2s_std_config_t sc = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(rate),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = PIN_I2S_MCLK, .bclk = PIN_I2S_BCLK, .ws = PIN_I2S_LRCK, .dout = PIN_I2S_DOUT, .din = I2S_GPIO_UNUSED},
    };
    sc.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    i2s_channel_init_std_mode(tx, &sc);
    i2s_channel_enable(tx);
    sys_i2s_soft_pins(PIN_I2S_MCLK, PIN_I2S_BCLK, PIN_I2S_LRCK, PIN_I2S_DOUT);
}

bool shot_sd(void) { return sd_ok; }

rg_app_t *rg_system_init(int sample_rate, const rg_handlers_t *h, void *unused)
{
    if (nvs_flash_init() != ESP_OK) ESP_LOGW(TAG, "no saved settings");
    if (h) handlers = *h;
    // the next start is the home screen again, whatever happens here
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
    if (p) esp_ota_set_boot_partition(p);
    theme_load();
    lcd_init();
    input_init();
    touch_init();
    sd_ok = link_sd(SD_MOUNT, 1200);
    if (sd_ok)
    {
        mkdir("/sd/retro-go", 0777);
        mkdir("/sd/retro-go/saves", 0777);
        mkdir("/sd/retro-go/saves/doom", 0777);
    }
    sound_init(sample_rate);
    topbar_init();
    topbar_suppress(true);
    return &app;
}

// ------------------------------------------------------------------ memory, files, settings

void *rg_alloc(size_t size, uint32_t caps)
{
    void *p = caps & MEM_FAST ? heap_caps_calloc(1, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) : NULL;
    return p ? p : heap_caps_calloc(1, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
bool rg_storage_ready(void) { return sd_ok; }
bool rg_storage_read_file(const char *path, void **data, size_t *len, uint32_t flags)
{
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    size_t n = fread(*data, 1, *len, f);
    fclose(f);
    *len = n;
    return n > 0;
}
bool rg_storage_unzip_file(const char *path, const char *filter, void **data, size_t *len, uint32_t flags) { return false; }
bool rg_extension_match(const char *path, const char *list)
{
    const char *dot = strrchr(path, '.');
    if (!dot || !strcasecmp(dot + 1, "zip")) return false;     // (zipped games: unpack them on the computer)
    size_t l = strlen(dot + 1);
    for (const char *p = list; *p;)
    {
        size_t n = strcspn(p, " ");
        if (n == l && !strncasecmp(p, dot + 1, n)) return true;
        p += n;
        while (*p == ' ') p++;
    }
    return false;
}

double rg_settings_get_number(const char *ns, const char *key, double def)
{
    nvs_handle_t h;
    int32_t v = (int32_t)def;
    if (nvs_open(ns, NVS_READONLY, &h) == ESP_OK) { nvs_get_i32(h, key, &v); nvs_close(h); }
    return v;
}
void rg_settings_set_number(const char *ns, const char *key, double v)
{
    nvs_handle_t h;
    if (nvs_open(ns, NVS_READWRITE, &h) == ESP_OK) { nvs_set_i32(h, key, (int32_t)v); nvs_commit(h); nvs_close(h); }
}
char *rg_settings_get_string(const char *ns, const char *key, const char *def)
{
    nvs_handle_t h;
    char b[RG_PATH_MAX + 1];
    size_t l = sizeof(b);
    bool ok = false;
    if (nvs_open(ns, NVS_READONLY, &h) == ESP_OK) { ok = nvs_get_str(h, key, b, &l) == ESP_OK; nvs_close(h); }
    return ok ? strdup(b) : def ? strdup(def) : NULL;
}
void rg_settings_set_string(const char *ns, const char *key, const char *v)
{
    nvs_handle_t h;
    if (nvs_open(ns, NVS_READWRITE, &h) == ESP_OK) { nvs_set_str(h, key, v); nvs_commit(h); nvs_close(h); }
}
void rg_settings_commit(void) {}

// ------------------------------------------------------------------ screen

rg_surface_t *rg_surface_create(int w, int h, int format, uint32_t caps)
{
    rg_surface_t *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->width = w;
    s->height = h;
    s->stride = w * (format == RG_PIXEL_PAL565_BE ? 1 : 2);
    s->data = rg_alloc(s->stride * h, caps);
    s->palette = rg_alloc(256 * 2, MEM_FAST);
    if (!s->data || !s->palette) { rg_surface_free(s); return NULL; }
    return s;
}
void rg_surface_free(rg_surface_t *s)
{
    if (!s) return;
    heap_caps_free(s->data);
    heap_caps_free(s->palette);
    free(s);
}
bool rg_surface_save_image_file(const rg_surface_t *s, const char *file, int w, int h) { return false; }

// The pictures of the game go to the screen in the background (that takes 33 ms): the game works on the next one.
static SemaphoreHandle_t pic_go, pic_free;
static int64_t pic_us;
static void show_task(void *arg)
{
    while (1)
    {
        xSemaphoreTake(pic_go, portMAX_DELAY);
        int64_t a = esp_timer_get_time();
        lcd_flush();
        pic_us += esp_timer_get_time() - a;
        xSemaphoreGive(pic_free);
    }
}
static void show_wait(void)                  // before anything else is drawn: the last picture must be out
{
    if (!pic_free) return;
    xSemaphoreTake(pic_free, portMAX_DELAY);
    xSemaphoreGive(pic_free);
}

int rg_display_get_width(void) { return SCREEN_W; }
int rg_display_get_height(void) { return SCREEN_H; }
void rg_display_sync(bool wait) {}         // (nothing to wait for: rg_display_submit made a copy)
void rg_display_clear(uint16_t color) { show_wait(); gfx_clear(color); lcd_flush(); }

void rg_display_submit(const rg_surface_t *s, uint32_t flags)
{
    static int frames;
    static int64_t t0;
    if (!pic_go)
    {
        pic_go = xSemaphoreCreateBinary();
        pic_free = xSemaphoreCreateBinary();
        xSemaphoreGive(pic_free);
        xTaskCreatePinnedToCore(show_task, "show", 4096, NULL, 7, NULL, 1);
    }
    static int64_t wait_us, conv_us;
    int64_t w0 = esp_timer_get_time();
    xSemaphoreTake(pic_free, portMAX_DELAY);
    int64_t w1 = esp_timer_get_time();
    uint16_t *fb = lcd_framebuffer();
    const uint8_t *src = s->data;
    const uint16_t *pal = s->palette;
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) fb[i] = pal[src[i]];
    xSemaphoreGive(pic_go);
    int64_t b = esp_timer_get_time();
    wait_us += w1 - w0;
    conv_us += b - w1;
    frames++;
    if (b - t0 > 5000000)
    {
        if (t0) ESP_LOGI(TAG, "%.1f pictures a second, %d ms each to the screen, waited %d ms, colors %d ms, fast memory %u KB", frames * 1e6 / (b - t0), (int)(pic_us / 1000 / frames), (int)(wait_us / 1000 / frames), (int)(conv_us / 1000 / frames),
                         (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
        t0 = b;
        pic_us = wait_us = conv_us = 0;
        frames = 0;
    }
}

void rg_display_write_rect(int x, int y, int w, int h, int stride, const uint16_t *pixels, uint32_t flags)
{
    show_wait();
    uint16_t *fb = lcd_framebuffer();
    for (int j = 0; j < h; j++) memcpy(fb + (y + j) * SCREEN_W + x, (const uint8_t *)pixels + j * stride, w * 2);
    if (w == SCREEN_W && h == SCREEN_H) lcd_flush();
    else lcd_flush_rows(y, y + h);
}

// ------------------------------------------------------------------ text and menus

static rg_surface_t *text_on;
void rg_gui_set_surface(rg_surface_t *s) { text_on = s; }

// words on lines of at most w pixels; returns the height
static int paragraph(int x, int y, int w, const char *t, uint16_t c, bool center, bool draw)
{
    int y0 = y;
    char line[96] = "";
    while (*t)
    {
        bool nl = *t == '\n';
        size_t n = nl ? 0 : strcspn(t, " \n");
        char next[200];
        snprintf(next, sizeof(next), "%s%s%.*s", line, *line ? " " : "", (int)(n > 90 ? 90 : n), t);
        if (nl || (*line && gfx_text_width(next, &font_small) > w))
        {
            if (draw) { if (center) gfx_text_center(x + w / 2, y, line, &font_small, c); else gfx_text(x, y, line, &font_small, c, 0); }
            y += *line ? 16 : 8;
            line[0] = 0;
            if (nl) t++;
            continue;
        }
        strlcpy(line, next, sizeof(line));
        t += n;
        while (*t == ' ') t++;
    }
    if (*line)
    {
        if (draw) { if (center) gfx_text_center(x + w / 2, y, line, &font_small, c); else gfx_text(x, y, line, &font_small, c, 0); }
        y += 16;
    }
    return y - y0;
}

void rg_gui_draw_text(int x, int y, int w, const char *t, uint16_t c, int bg, uint32_t flags)
{
    if (text_on) lcd_set_target(text_on->data);
    y -= 2;                                            // (our letters have a bit of air above them)
    if (flags & RG_TEXT_MULTILINE) paragraph(x, y, w ? w : SCREEN_W - x, t, c, false, true);
    else if (flags & RG_TEXT_BIGGER) gfx_text_big(x, y - 2, t, &font_bold, c, 2);
    else if (flags & RG_TEXT_ALIGN_CENTER) gfx_text_center(x + (w ? w : SCREEN_W) / 2, y, t, &font_small, c);
    else if (flags & RG_TEXT_ALIGN_RIGHT) gfx_text(x + w - gfx_text_width(t, &font_small), y, t, &font_small, c, 0);
    else gfx_text(x, y, t, &font_small, c, w);
    lcd_set_target(NULL);
}

static void wait_release(void) { rg_input_wait_for_key(RG_KEY_ALL, false, 1500); }

void rg_gui_alert(const char *title, const char *msg)
{
    int h = 70 + paragraph(0, 0, 264, msg, 0, false, false), y = (SCREEN_H - h) / 2;
    if (y < 4) y = 4;
    show_wait();
    wait_release();
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        gfx_round_rect(14, y, 292, h, 14, HEX(0x24304A));
        gfx_text_center(160, y + 10, title, &font_bold, HEX(0xFFB454));
        paragraph(28, y + 36, 264, msg, HEX(0xFFFFFF), true, true);
        gfx_text_center(160, y + h - 22, "A = OK", &font_bold_s, HEX(0xA0B0C8));
        lcd_flush();
        if (rg_input_read_gamepad() || touch_tap(&tx, &ty)) break;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    wait_release();
}

// the pause menu (# held a little): go on, louder, brighter, gamma, home
static void menu(void)
{
    static rg_gui_option_t opt[4];
    static char gamma[16];
    memset(opt, 0, sizeof(opt));
    if (handlers.options) handlers.options(opt);
    opt[0].value = gamma;
    if (opt[0].cb) opt[0].cb(&opt[0], RG_DIALOG_VOID);
    int sel = 0;
    uint32_t old = 0xFFFF;
    int tx, ty;
    show_wait();
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        char v[5][24] = {"", "", "", "", ""};
        static const char *const N[5] = {"Go on", "Volume", "Brightness", "Gamma", "Home screen"};
        snprintf(v[1], 24, "%d%%", sys_volume());
        snprintf(v[2], 24, "%d%%", sys_get(SYS_BRIGHT));
        snprintf(v[3], 24, "%s", gamma);
        gfx_round_rect(50, 30, 220, 180, 14, HEX(0x1B2433));
        gfx_text_center(160, 38, "DOOM", &font_bold, HEX(0xFF5C3A));
        for (int i = 0; i < 5; i++)
        {
            int y = 62 + i * 28;
            if (i == sel) gfx_round_rect(58, y, 204, 26, 9, th.accent);
            uint16_t c = i == sel ? th.on_accent : HEX(0xFFFFFF);
            gfx_text(70, y + 5, N[i], &font_normal, c, 0);
            if (v[i][0]) { char t[32]; snprintf(t, sizeof(t), "< %s >", v[i]); gfx_text(252 - gfx_text_width(t, &font_bold_s), y + 6, t, &font_bold_s, c, 0); }
        }
        lcd_flush();
        uint32_t k = rg_input_read_gamepad(), p = k & ~old;
        old = k;
        int d = p & RG_KEY_RIGHT ? 1 : p & RG_KEY_LEFT ? -1 : 0;
        bool go = p & (RG_KEY_A | RG_KEY_X | RG_KEY_Y);
        if (p & RG_KEY_UP) sel = (sel + 4) % 5;
        if (p & RG_KEY_DOWN) sel = (sel + 1) % 5;
        if (p & (RG_KEY_B | RG_KEY_MENU)) break;
        if (touch_tap(&tx, &ty))
        {
            int i = (ty - 62) / 28;
            if (ty < 30 || ty > 210 || tx < 50 || tx > 270) break;
            if (ty >= 62 && i < 5) { sel = i; if (i == 0 || i == 4) go = true; else d = tx < 200 ? -1 : 1; }
        }
        if (go && sel == 0) break;
        if (go && sel == 4) rg_system_exit();
        if (go && !d) d = 1;
        if (d && sel == 1) sys_volume_set(sys_volume() + d * 5);
        if (d && sel == 2) { int b = sys_get(SYS_BRIGHT) + d * 10; sys_set_soon(SYS_BRIGHT, b < 10 ? 10 : b > 100 ? 100 : b); sys_backlight(); }
        if (d && sel == 3 && opt[0].cb) { opt[0].cb(&opt[0], d > 0 ? RG_DIALOG_NEXT : RG_DIALOG_PREV); opt[0].cb(&opt[0], RG_DIALOG_VOID); }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
    wait_release();
}
void rg_gui_options_menu(void) { menu(); }
void rg_gui_game_menu(void) { menu(); }

// ------------------------------------------------------------------ keys and touch

static uint32_t touch_keys(void)
{
    static bool down, left;
    static int x0, y0;
    int x, y;
    if (!zones || !touch_read(&x, &y)) { down = false; return 0; }
    if (!down) { down = true; x0 = x; y0 = y; left = x < SCREEN_W / 2; }
    if (!left) return y0 < 90 ? RG_KEY_Y : RG_KEY_A;
    uint32_t k = 0;
    if (x - x0 > 18) k |= RG_KEY_RIGHT;
    if (x0 - x > 18) k |= RG_KEY_LEFT;
    if (y0 - y > 18) k |= RG_KEY_UP;
    if (y - y0 > 18) k |= RG_KEY_DOWN;
    return k;
}

#define PK(c) (1u << (strchr(PAD_CHARS, c) - PAD_CHARS))
uint32_t rg_input_read_gamepad(void)
{
    // (input_poll reads the PC's test keys too, and notices "# held" = home)
    input_event_t ev = input_poll();
    if (ev == EV_EXIT) rg_system_exit();
    uint32_t k = 0, p = sys_on(SYS_BTNS) ? pad_keys() : 0;
    int sx = input_joy_x(), sy = input_stick_y();
    if (sx < -45) k |= RG_KEY_LEFT;
    if (sx > 45) k |= RG_KEY_RIGHT;
    if (sy < -45) k |= RG_KEY_UP;
    if (sy > 45) k |= RG_KEY_DOWN;
    if (p & PK('*')) p &= ~(PK('2') | PK('4') | PK('6') | PK('8'));   // (* held: volume and brightness)
    if (p & PK('2')) k |= RG_KEY_UP;
    if (p & PK('8')) k |= RG_KEY_DOWN;
    if (p & PK('4')) k |= RG_KEY_LEFT;
    if (p & PK('6')) k |= RG_KEY_RIGHT;
    if (p & PK('1')) k |= RG_KEY_L;
    if (p & PK('3')) k |= RG_KEY_R;
    if ((p & PK('5')) || input_btn(BTN_A)) k |= RG_KEY_A;
    else if (input_btn(BTN_CLICK)) k |= RG_KEY_X;
    if ((p & PK('0')) || input_btn(BTN_GPIO3)) k |= RG_KEY_Y;
    if (input_btn(BTN_B)) k |= RG_KEY_B;
    if ((p & PK('#')) || input_btn(BTN_START)) k |= RG_KEY_MENU;
    if (input_btn(BTN_SELECT)) k |= RG_KEY_SELECT;
    return k | touch_keys();
}
void rg_system_tick(int busy) {}
bool rg_input_wait_for_key(uint32_t mask, bool pressed, int timeout_ms)
{
    int64_t until = esp_timer_get_time() + timeout_ms * 1000LL;
    while (esp_timer_get_time() < until)
    {
        if (((rg_input_read_gamepad() & mask) != 0) == pressed) return true;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return false;
}
bool rg_input_touch_ready(void) { return touch_enabled(); }
bool rg_input_touch_tap(int *x, int *y) { return touch_tap(x, y); }
void rg_input_touch_zones(bool on) { zones = on; }

// ------------------------------------------------------------------ sound

void rg_audio_submit(const rg_audio_sample_t *s, size_t n)
{
    static rg_audio_sample_t quiet[256];
    size_t w;
    if (!tx) { vTaskDelay(pdMS_TO_TICKS(20)); return; }
    if (muted)
    {
        for (size_t d = 0; d < n; d += 256) i2s_channel_write(tx, quiet, (n - d > 256 ? 256 : n - d) * 4, &w, portMAX_DELAY);
        return;
    }
    devtest_audio((const int16_t *)s, n, 22050);       // (the PC can listen: test mode)
    i2s_channel_write(tx, s, n * 4, &w, portMAX_DELAY);
}
void rg_audio_set_mute(bool m) { muted = m; }
int rg_audio_get_volume(void) { return sys_volume(); }
void rg_audio_set_volume(int v) { sys_volume_set(v); }
