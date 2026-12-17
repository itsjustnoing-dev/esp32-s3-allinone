// Background music on the home screen: the song that was playing when you left the Media Player goes on here,
// from the same place (MP3, WAV and MIDI, with the Media Player's own decoders). SELECT = pause / play.
// Opening any program saves the place again: the Media Player continues it, and so does the home screen later.
// Also makes the "time's up" beep of the top bar.
#include "bgmusic.h"
#include "board.h"
#include "topbar.h"
#include "syscfg.h"
#include "../../../music/main/decoders.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/i2s_std.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "nvs.h"

static const char *TAG = "bgmusic";
#define BLOCK 1024

static i2s_chan_handle_t tx;
static int cur_rate;
static SemaphoreHandle_t lock;          // the speaker: music and beeps take turns
static volatile bool active, paused;
static volatile int beeps;
static char path[256], title[64];
static int32_t kind, start_ms;
static volatile uint64_t pos_frames;
static volatile int rate;

static bool speaker(int r)
{
    if (!tx)
    {
        i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
        cc.dma_desc_num = 8;
        cc.dma_frame_num = 512;
        cc.auto_clear = true;
        if (i2s_new_channel(&cc, &tx, NULL) != ESP_OK) { tx = NULL; return false; }
        i2s_std_config_t sc = {
            .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(r),
            .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
            .gpio_cfg = {.mclk = PIN_I2S_MCLK, .bclk = PIN_I2S_BCLK, .ws = PIN_I2S_LRCK, .dout = PIN_I2S_DOUT, .din = I2S_GPIO_UNUSED},
        };
        sc.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
        i2s_channel_init_std_mode(tx, &sc);
        i2s_channel_enable(tx);
        sys_i2s_soft_pins(PIN_I2S_MCLK, PIN_I2S_BCLK, PIN_I2S_LRCK, PIN_I2S_DOUT);
        cur_rate = r;
    }
    else if (r != cur_rate)
    {
        i2s_channel_disable(tx);
        i2s_std_clk_config_t clk = I2S_STD_CLK_DEFAULT_CONFIG(r);
        clk.mclk_multiple = I2S_MCLK_MULTIPLE_256;
        i2s_channel_reconfig_std_clock(tx, &clk);
        i2s_channel_enable(tx);
        cur_rate = r;
    }
    return true;
}

static volatile bool lent;   // a test uses the speaker now (bgm_lend_speaker)

static void beep_now(void)
{
    static int16_t b[441 * 2];
    for (int rep = 0; rep < 2; rep++)
    {
        for (int k = 0; k < 8; k++)
        {
            for (int i = 0; i < 441; i++)
            {
                int16_t v = k < 4 ? (int16_t)((((i * 1568 * 2 / cur_rate) & 1) ? 1 : -1) * 6000) : 0;
                b[i * 2] = b[i * 2 + 1] = v;
            }
            size_t w;
            i2s_channel_write(tx, b, sizeof(b), &w, portMAX_DELAY);
        }
    }
}

void topbar_beep(void)
{
    if (lent) return;
    if (active) { beeps++; return; }   // the music task plays it between two blocks
    if (!lock || xSemaphoreTake(lock, pdMS_TO_TICKS(50)) != pdTRUE) return;
    if (speaker(44100)) beep_now();
    xSemaphoreGive(lock);
}

// a soft "bip": how loud is it now? (the volume slider)
void bgm_blip(void)
{
    if (lent || active || !sys_on(SYS_SOUND)) return;
    if (!lock || xSemaphoreTake(lock, pdMS_TO_TICKS(50)) != pdTRUE) return;
    if (speaker(44100))
    {
        static int16_t b[441 * 2];
        float g = sys_volume_gain();
        for (int k = 0; k < 6; k++)
        {
            for (int i = 0; i < 441; i++)
            {
                int n = k * 441 + i;
                float env = n < 300 ? n / 300.0f : 1 - (n - 300) / 2346.0f;
                b[i * 2] = b[i * 2 + 1] = (int16_t)(sinf(n * 6.2832f * 880 / 44100) * env * env * 14000 * g);
            }
            size_t w;
            i2s_channel_write(tx, b, sizeof(b), &w, portMAX_DELAY);
        }
    }
    xSemaphoreGive(lock);
}

static void save(bool on)
{
    nvs_handle_t h;
    if (nvs_open("bgm", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_i32(h, "on", on);
    if (rate) nvs_set_i32(h, "ms", (int32_t)(pos_frames * 1000 / rate));
    nvs_commit(h);
    nvs_close(h);
}

static void music_task(void *arg)
{
    int16_t *buf = heap_caps_malloc(BLOCK * 4, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    int16_t *up = heap_caps_malloc(BLOCK * 4 * 4, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    decoder_info_t info;
    char err[48];
    if (!buf || !up || !decoder_open_path(path, (song_kind_t)kind, &info, err, sizeof(err)))
    {
        ESP_LOGW(TAG, "can't continue %s", path);
        active = false;
        topbar_music(NULL);
        free(buf);
        free(up);
        vTaskDelete(NULL);
    }
    rate = info.sample_rate;
    if (start_ms) pos_frames = decoder_seek_ms((uint32_t)start_ms);
    int f = (rate == 22050 || rate == 11025) ? 44100 / rate : 1;   // the speaker stays at 44.1 kHz (no pops)
    int q15 = 32768;
    int16_t last[2] = {0, 0};
    int16_t out_last = 0;      // the last sample sent: pausing slides down from it (no pop)
    bool fade_in = true;
    ESP_LOGI(TAG, "continuing %s at %ld ms", title, (long)start_ms);
    while (active)
    {
        xSemaphoreTake(lock, portMAX_DELAY);
        if (lent)
        {
            xSemaphoreGive(lock);
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        speaker(rate * f);
        while (beeps > 0) { beeps--; beep_now(); }
        if (paused)
        {
            if (out_last)
            {
                for (int i = 0; i < 256; i++) buf[i * 2] = buf[i * 2 + 1] = (int16_t)(out_last * (255 - i) / 256);
                size_t w0;
                i2s_channel_write(tx, buf, 256 * 4, &w0, portMAX_DELAY);
                out_last = 0;
                fade_in = true;
            }
            xSemaphoreGive(lock);
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        int n = decoder_read(buf, BLOCK);
        if (n <= 0)
        {
            xSemaphoreGive(lock);
            active = false;   // the song is over
            break;
        }
        pos_frames += n;
        q15 = (int)(32768 * sys_volume_gain());   // (the volume can change while it plays)
        for (int i = 0; i < n; i++)   // volume, both sides together (the device has one speaker)
        {
            int m = ((buf[i * 2] + buf[i * 2 + 1]) / 2 * q15) >> 15;
            buf[i * 2] = buf[i * 2 + 1] = (int16_t)m;
        }
        if (fade_in)
        {
            int k = n < 256 ? n : 256;
            for (int i = 0; i < k; i++) buf[i * 2] = buf[i * 2 + 1] = (int16_t)(buf[i * 2] * i / k);
            fade_in = false;
        }
        out_last = buf[(n - 1) * 2];
        size_t w;
        if (f > 1)
        {
            int o = 0;
            for (int i = 0; i < n; i++)
                for (int k = 1; k <= f; k++, o++)
                {
                    int v = last[0] + (buf[i * 2] - last[0]) * k / f;
                    up[o * 2] = up[o * 2 + 1] = (int16_t)v;
                }
            last[0] = buf[(n - 1) * 2];
            i2s_channel_write(tx, up, o * 4, &w, portMAX_DELAY);
        }
        else i2s_channel_write(tx, buf, n * 4, &w, portMAX_DELAY);
        xSemaphoreGive(lock);
    }
    decoder_close();
    topbar_music(NULL);
    save(false);
    free(buf);
    free(up);
    vTaskDelete(NULL);
}

void bgm_init(void)
{
    if (!lock) lock = xSemaphoreCreateMutex();
}

bool bgm_resume(void)
{
    bgm_init();
    nvs_handle_t h;
    if (nvs_open("bgm", NVS_READONLY, &h) != ESP_OK) return false;
    int32_t on = 0;
    size_t l1 = sizeof(path), l2 = sizeof(title);
    nvs_get_i32(h, "on", &on);
    bool ok = on && nvs_get_str(h, "path", path, &l1) == ESP_OK;
    if (nvs_get_str(h, "title", title, &l2) != ESP_OK) title[0] = 0;
    nvs_get_i32(h, "kind", &kind);
    nvs_get_i32(h, "ms", &start_ms);
    nvs_close(h);
    if (!ok) { topbar_music(NULL); return false; }
    active = true;
    paused = false;
    pos_frames = 0;
    topbar_music(title[0] ? title : "Music");
    xTaskCreatePinnedToCore(music_task, "bgmusic", 12 * 1024, NULL, 9, NULL, 1);
    return true;
}

bool bgm_active(void) { return active; }
bool bgm_paused(void) { return paused; }
const char *bgm_title(void) { return title; }

void bgm_toggle(void)
{
    if (!active) return;
    paused = !paused;
    topbar_music(paused ? NULL : (title[0] ? title : "Music"));
}

void bgm_before_switch(void)
{
    if (!active) return;
    save(!paused);   // the next program (Media Player) or the home screen later goes on from here
}

// Settings > Tests make their own sound: the music waits and lets go of the speaker
void bgm_lend_speaker(void)
{
    bgm_init();
    xSemaphoreTake(lock, portMAX_DELAY);
    lent = true;
    if (tx)
    {
        i2s_channel_disable(tx);
        i2s_del_channel(tx);
        tx = NULL;
    }
    xSemaphoreGive(lock);
}

void bgm_take_back_speaker(void) { lent = false; }
