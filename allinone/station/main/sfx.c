// Little square-wave beeps through the ES7148 DAC.
#include "sfx.h"
#include "syscfg.h"
#include "board.h"
#include <string.h>
#include "devtest.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "driver/i2s_std.h"

#define RATE 22050
#define BLOCK 128

typedef struct { int freq, ms; } tone_t;

static QueueHandle_t q;
static i2s_chan_handle_t tx;
static volatile int stream_rate;       // the radio plays at this rate (0 = no)
static volatile bool enabled = true;   // (and Settings > Sound must be on: sfx_enabled)

const int SFX_WIN[] = {523, 90, 659, 90, 784, 90, 1046, 220, 0};
const int SFX_LOSE[] = {392, 140, 330, 140, 262, 320, 0};
const int SFX_LEVEL[] = {659, 70, 880, 70, 1175, 140, 0};

static void sfx_task(void *arg)
{
    static int16_t buf[BLOCK * 2];
    tone_t t;
    while (1)
    {
        if (!xQueueReceive(q, &t, portMAX_DELAY))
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
        }
    }
}

void sfx_init(void)
{
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    cc.dma_desc_num = 4;
    cc.dma_frame_num = 256;
    cc.auto_clear = true;
    i2s_new_channel(&cc, &tx, NULL);
    i2s_std_config_t sc = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = PIN_I2S_MCLK, .bclk = PIN_I2S_BCLK, .ws = PIN_I2S_LRCK, .dout = PIN_I2S_DOUT, .din = I2S_GPIO_UNUSED},
    };
    sc.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    i2s_channel_init_std_mode(tx, &sc);
    i2s_channel_enable(tx);
    sys_i2s_soft_pins(PIN_I2S_MCLK, PIN_I2S_BCLK, PIN_I2S_LRCK, PIN_I2S_DOUT);
    q = xQueueCreate(64, sizeof(tone_t));
    xTaskCreatePinnedToCore(sfx_task, "sfx", 3072, NULL, 8, NULL, 1);
}

void sfx_tone(int freq_hz, int ms)
{
    if (!enabled || !q || stream_rate || !sys_on(SYS_SOUND)) return;
    tone_t t = {freq_hz, ms};
    xQueueSend(q, &t, 0);
}

void sfx_stream(int rate)
{
    if (!tx || rate == stream_rate) return;
    if (rate) { stream_rate = rate; xQueueReset(q); }
    i2s_std_clk_config_t ck = I2S_STD_CLK_DEFAULT_CONFIG(rate ? rate : RATE);
    ck.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    i2s_channel_disable(tx);
    i2s_channel_reconfig_std_clock(tx, &ck);
    i2s_channel_enable(tx);
    stream_rate = rate;
}

void sfx_stream_write(const int16_t *stereo, int frames)
{
    size_t w;
    devtest_audio(stereo, frames, stream_rate);
    i2s_channel_write(tx, stereo, frames * 4, &w, pdMS_TO_TICKS(500));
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
