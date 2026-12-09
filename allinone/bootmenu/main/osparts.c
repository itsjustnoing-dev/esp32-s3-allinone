// The "operating system" bits of the Boot Manager: the start-up screen (logo + loading dots, like a PC),
// the start-up tune and the factory reset.
#include "osparts.h"
#include "board.h"
#include "lcd.h"
#include "gfx.h"
#include "syscfg.h"
#include "theme.h"
#include "bgmusic.h"
#include "input.h"
#include <math.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "driver/i2s_std.h"

extern const font_t font_VeraBold14, font_VeraBold11, font_DejaVu12;

// ---------------------------------------------------------------- the logo

static uint16_t scaled(unsigned rgb, float k)
{
    if (k > 1) k = 1;
    if (k < 0) k = 0;
    return RGB((int)((rgb >> 16 & 255) * k), (int)((rgb >> 8 & 255) * k), (int)((rgb & 255) * k));
}

// four rounded squares (the same logo as the Start button of the PC look), size = the whole logo
void os_logo(int cx, int cy, int size, float k)
{
    static const unsigned COL[4] = {0xFF5A5F, 0x3DDC97, 0x4AA8FF, 0xFFC23A};
    int s = (size - size / 10) / 2, gap = size / 10;
    for (int q = 0; q < 4; q++)
    {
        int x = cx - size / 2 + (q % 2) * (s + gap), y = cy - size / 2 + (q / 2) * (s + gap);
        gfx_round_rect(x, y, s, s, s / 4, scaled(COL[q], k));
        gfx_round_rect(x + s / 5, y + s / 6, s * 3 / 5, s / 6, s / 12 + 1, scaled(0xFFFFFF, k * 0.35f));   // a shine
    }
}

// ---------------------------------------------------------------- the start-up tune (in its own task)

static volatile bool tune_done;

static void tune_task(void *arg)
{
    const int RATE = 22050;
    static const struct { float hz; int start_ms, len_ms; } N[] = {
        {523.25f, 0, 600}, {659.25f, 110, 600}, {783.99f, 220, 700}, {1046.5f, 340, 1100}, {1318.5f, 460, 900},
    };
    bgm_lend_speaker();
    i2s_chan_handle_t tx = NULL;
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    cc.auto_clear = true;
    if (i2s_new_channel(&cc, &tx, NULL) == ESP_OK)
    {
        i2s_std_config_t sc = {
            .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(RATE),
            .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
            .gpio_cfg = {.mclk = PIN_I2S_MCLK, .bclk = PIN_I2S_BCLK, .ws = PIN_I2S_LRCK, .dout = PIN_I2S_DOUT, .din = I2S_GPIO_UNUSED},
        };
        sc.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
        i2s_channel_init_std_mode(tx, &sc);
        i2s_channel_enable(tx);
        sys_i2s_soft_pins(PIN_I2S_MCLK, PIN_I2S_BCLK, PIN_I2S_LRCK, PIN_I2S_DOUT);
        static int16_t buf[256 * 2];
        int total = RATE * 1700 / 1000;
        for (int done = 0; done < total; done += 256)
        {
            for (int i = 0; i < 256; i++)
            {
                float t = (done + i) / (float)RATE, v = 0;
                for (unsigned n = 0; n < sizeof(N) / sizeof(N[0]); n++)
                {
                    float nt = t - N[n].start_ms / 1000.0f;
                    if (nt < 0 || nt > N[n].len_ms / 1000.0f) continue;
                    float env = (nt < 0.01f ? nt / 0.01f : 1) * expf(-nt * 4.0f);   // soft bell: quick start, slow fade
                    v += env * (sinf(6.2832f * N[n].hz * nt) + 0.3f * sinf(6.2832f * N[n].hz * 2 * nt));
                }
                int16_t s = (int16_t)(v * 2600);
                buf[i * 2] = buf[i * 2 + 1] = s;
            }
            size_t w;
            i2s_channel_write(tx, buf, sizeof(buf), &w, portMAX_DELAY);
        }
        memset(buf, 0, sizeof(buf));
        size_t w;
        for (int i = 0; i < 6; i++) i2s_channel_write(tx, buf, sizeof(buf), &w, portMAX_DELAY);
        i2s_channel_disable(tx);
        i2s_del_channel(tx);
    }
    bgm_take_back_speaker();
    tune_done = true;
    vTaskDelete(NULL);
}

// ---------------------------------------------------------------- the start-up screen

bool os_splash_wanted(void)
{
    esp_reset_reason_t r = esp_reset_reason();
    // only after a real power-on (or the reset button): app switches restart the chip too, they skip it
    return sys_on(SYS_SPLASH) && r != ESP_RST_SW && r != ESP_RST_DEEPSLEEP;
}

void os_splash(void)
{
    int W = lcd_width(), H = lcd_height();
    tune_done = true;
    if (sys_on(SYS_BOOTSOUND) && sys_on(SYS_SOUND))
    {
        tune_done = false;
        if (xTaskCreatePinnedToCore(tune_task, "tune", 4096, NULL, 6, NULL, 1) != pdPASS) tune_done = true;
    }
    int64_t start = esp_timer_get_time();
    while (1)
    {
        float t = (esp_timer_get_time() - start) / 1e6f;
        if (t > 2.6f && tune_done) break;
        if (t > 5) break;
        if (t > 0.5f && input_poll() != EV_NONE) break;   // any button skips it (the tune finishes by itself)
        gfx_clear(HEX(0x000000));
        float k = t < 0.5f ? t / 0.5f : 1;                       // the logo fades in
        os_logo(W / 2, H / 2 - 30, 64, k);
        int tw = gfx_text_width("ESP32", &font_VeraBold14) * 2;
        gfx_text_big(W / 2 - tw / 2, H / 2 + 12, "ESP32", &font_VeraBold14, scaled(0xFFFFFF, k), 2);
        gfx_text_center(W / 2, H / 2 + 44, "all-in-one", &font_DejaVu12, scaled(0x9AA8BC, k));
        // the loading dots: they chase each other around a little circle, faster at the bottom
        if (t > 0.4f)
            for (int d = 0; d < 6; d++)
            {
                float p = (t - 0.4f) * 0.75f - d * 0.075f;
                if (p < 0) continue;
                p -= floorf(p);
                float e = p - sinf(p * 6.2832f) / 6.2832f * 0.85f;   // slow at the top, quick at the bottom
                float a = e * 6.2832f - 1.5708f;
                int x = W / 2 + (int)(cosf(a) * 13), y = H - 36 + (int)(sinf(a) * 13);
                gfx_circle(x, y, 2, HEX(0xFFFFFF));
            }
        lcd_flush();
        vTaskDelay(pdMS_TO_TICKS(16));
    }
    // fade out
    for (int i = 4; i >= 0; i--)
    {
        gfx_clear(HEX(0x000000));
        os_logo(W / 2, H / 2 - 30, 64, i / 5.0f);
        lcd_flush();
        vTaskDelay(pdMS_TO_TICKS(30));
    }
}

// ---------------------------------------------------------------- factory reset

void os_factory_reset(void)
{
    // everything in the ESP's settings memory goes, except the touch calibration (that belongs to this screen,
    // it isn't a choice you made). The SD card and the WiFi password file (/flash/wifi.txt) are not touched.
    uint8_t cal[128];
    size_t cl = sizeof(cal);
    bool have = false;
    nvs_handle_t h;
    if (nvs_open("touch", NVS_READONLY, &h) == ESP_OK) { have = nvs_get_blob(h, "cal", cal, &cl) == ESP_OK; nvs_close(h); }
    nvs_flash_deinit();
    nvs_flash_erase();
    nvs_flash_init();
    if (have && nvs_open("touch", NVS_READWRITE, &h) == ESP_OK) { nvs_set_blob(h, "cal", cal, cl); nvs_commit(h); nvs_close(h); }
}
