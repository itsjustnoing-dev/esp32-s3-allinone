// Little square-wave beeps through the ES7148 DAC.
#include "devtest.h"
#include "sfx.h"
#include "syscfg.h"
#include "board.h"
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "driver/i2s_std.h"

#define RATE 22050
#define BLOCK 128

typedef struct { int freq, ms; } tone_t;

static QueueHandle_t q;
static i2s_chan_handle_t tx, rx;
static volatile bool enabled = true;   // (and Settings > Sound must be on: sfx_enabled)

const int SFX_WIN[] = {523, 90, 659, 90, 784, 90, 1046, 220, 0};
const int SFX_LOSE[] = {392, 140, 330, 140, 262, 320, 0};
const int SFX_LEVEL[] = {659, 70, 880, 70, 1175, 140, 0};

static sfx_render_t render;     // a music engine (drum machine) that fills the sound itself

static void sfx_task(void *arg)
{
    static int16_t buf[BLOCK * 2];
    tone_t t;
    while (1)
    {
        if (render)
        {
            render(buf, BLOCK);
            if (!sys_on(SYS_SOUND)) memset(buf, 0, sizeof(buf));   // speaker switched off in Settings
            devtest_audio(buf, BLOCK, RATE);                       // (the PC can listen: test mode)
            size_t w;
            i2s_channel_write(tx, buf, BLOCK * 4, &w, portMAX_DELAY);
            continue;
        }
        if (!xQueueReceive(q, &t, pdMS_TO_TICKS(20)))
            continue;
        if (t.freq <= 0) { vTaskDelay(pdMS_TO_TICKS(t.ms)); continue; }
        int total = RATE * t.ms / 1000;
        int period = RATE / t.freq;
        if (period < 2) period = 2;
        for (int done = 0; done < total;)
        {
            int n = total - done < BLOCK ? total - done : BLOCK;
            for (int i = 0; i < n; i++)
            {
                int pos = done + i;
                int env = 7000 * (total - pos) / total + 1000;   // fade out to avoid clicks
                int16_t s = ((pos % period) < period / 2) ? env : -env;
                buf[i * 2] = buf[i * 2 + 1] = s;
            }
            size_t w;
            i2s_channel_write(tx, buf, n * 4, &w, portMAX_DELAY);
            done += n;
            if (uxQueueMessagesWaiting(q) > 3 || render) break; // don't fall behind fast games
        }
    }
}

void sfx_set_render(sfx_render_t r)
{
    render = r;
    if (!r) xQueueReset(q);
}

void sfx_init(void)
{
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    cc.dma_desc_num = 4;
    cc.dma_frame_num = 256;
    cc.auto_clear = true;
#if CONFIG_IDF_TARGET_ESP32P4
    i2s_new_channel(&cc, &tx, &rx);   // speaker + microphone, on the same clock
#else
    i2s_new_channel(&cc, &tx, NULL);
#endif
    i2s_std_config_t sc = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = PIN_I2S_MCLK, .bclk = PIN_I2S_BCLK, .ws = PIN_I2S_LRCK, .dout = PIN_I2S_DOUT, .din = I2S_GPIO_UNUSED},
    };
    sc.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
#if CONFIG_IDF_TARGET_ESP32P4
    sc.gpio_cfg.din = PIN_I2S_DIN;
    i2s_channel_init_std_mode(tx, &sc);
    i2s_channel_init_std_mode(rx, &sc);
#else
    i2s_channel_init_std_mode(tx, &sc);
#endif
    i2s_channel_enable(tx);
    sys_i2s_soft_pins(PIN_I2S_MCLK, PIN_I2S_BCLK, PIN_I2S_LRCK, PIN_I2S_DOUT);
    q = xQueueCreate(16, sizeof(tone_t));
    xTaskCreatePinnedToCore(sfx_task, "sfx", 10240, NULL, 8, NULL, 1);   // (big: Math Music works out deep formulas in here)
}

bool sfx_mic_on(bool on)
{
    static bool is_on;
    if (!rx) return false;
    if (on != is_on && (on ? i2s_channel_enable(rx) : i2s_channel_disable(rx)) != ESP_OK) return false;
    is_on = on;
    return true;
}

int sfx_mic_read(int16_t *stereo, int frames)
{
    size_t got = 0;
    if (!rx || (i2s_channel_read(rx, stereo, frames * 4, &got, 100) != ESP_OK && !got)) return 0;
    return got / 4;
}

void sfx_tone(int freq_hz, int ms)
{
    if (!enabled || !q || !sys_on(SYS_SOUND)) return;
    tone_t t = {freq_hz, ms};
    xQueueSend(q, &t, 0);
}

void sfx_play(const int *notes)
{
    for (; notes[0]; notes += 2)
        sfx_tone(notes[0], notes[1]);
}

void sfx_set_enabled(bool on) { enabled = on && sys_on(SYS_SOUND); }   // Settings can switch the speaker off
bool sfx_enabled(void) { return enabled && sys_on(SYS_SOUND); }

// the "time's up" banner of the top bar beeps even when the game sounds are switched off (not when the speaker is off)
void topbar_beep(void)
{
    if (!q || !sys_on(SYS_SOUND)) return;
    static const tone_t b[4] = {{1568, 90}, {0, 60}, {1568, 90}, {0, 60}};
    for (int i = 0; i < 4; i++) xQueueSend(q, &b[i], 0);
}
