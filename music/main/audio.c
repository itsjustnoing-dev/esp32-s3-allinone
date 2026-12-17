// Playback engine: a task on core 1 decodes the song and feeds the ES7148 over I2S.
#include "audio.h"
#include "decoders.h"
#include "enhance.h"
#include "board.h"
#include "syscfg.h"
#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "driver/i2s_std.h"
#include "devtest.h"
#include "stretch.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"

static const char *TAG = "audio";

#define BLOCK_FRAMES 1024

typedef enum { CMD_PLAY, CMD_TOGGLE, CMD_STOP, CMD_BEEP, CMD_SEEK } cmd_type_t;
typedef struct { cmd_type_t type; int index; uint32_t ms; } cmd_t;

static QueueHandle_t queue;
static i2s_chan_handle_t tx;
static int current_rate = 44100;
static volatile int volume_q15;
static volatile float play_speed = 1.0f;   // 0.2 .. 2
static volatile bool loop_on;
static volatile bool finished_flag;
static volatile float level;
static audio_status_t st = {.state = PLAYER_STOPPED, .song_index = -1};
static portMUX_TYPE st_lock = portMUX_INITIALIZER_UNLOCKED;

// counts how often the sound buffer ran empty (an "underrun" = a gap = a crackle)
static volatile int underruns;
static bool IRAM_ATTR on_underrun(i2s_chan_handle_t h, i2s_event_data_t *e, void *ctx)
{
    underruns++;
    return false;
}

static void set_rate(int rate)
{
    if (rate == current_rate || rate <= 0)
        return;
    i2s_channel_disable(tx);
    i2s_std_clk_config_t clk = I2S_STD_CLK_DEFAULT_CONFIG(rate);
    i2s_channel_reconfig_std_clock(tx, &clk);
    i2s_channel_enable(tx);
    current_rate = rate;
}

// Songs / soundtracks at 22050 or 11025 Hz are made 2x / 4x faster-sampled here (smoothly), so the sound chip
// can stay at 44100 Hz: changing its clock makes the ES7148 "pop" (that was the pop at every video start / end).
static int up_factor = 1;
static int16_t up_last[2];
static int16_t *up;   // the longer buffer (NULL = not enough memory: then the chip changes speed like before)

// Pause / stop / next song: the sound slides down to silence in ~6 ms and comes back up the same way.
// (Jumping straight from a loud sample to silence is a "pop" in the speaker.)
#define FADE_FRAMES 256
static int16_t last_l, last_r;
static bool fade_in_next;

static void fade_out(void)
{
    if (!last_l && !last_r) { fade_in_next = true; return; }
    static int16_t f[FADE_FRAMES * 2];
    for (int i = 0; i < FADE_FRAMES; i++)
    {
        int k = FADE_FRAMES - 1 - i;
        f[i * 2] = (int16_t)(last_l * k / FADE_FRAMES);
        f[i * 2 + 1] = (int16_t)(last_r * k / FADE_FRAMES);
    }
    size_t w;
    i2s_channel_write(tx, f, sizeof(f), &w, portMAX_DELAY);
    last_l = last_r = 0;
    fade_in_next = true;
}

static char ext_path[256];        // soundtrack of a video (song_index = AUDIO_EXTERNAL)
static song_kind_t ext_kind;

static bool open_song(int index)
{
    const song_t *song = library_get(index);
    if (!song && index != AUDIO_EXTERNAL)
        return false;
    portENTER_CRITICAL(&st_lock);
    st.state = PLAYER_LOADING;
    st.song_index = index;
    st.pos_frames = 0;
    st.error[0] = 0;
    portEXIT_CRITICAL(&st_lock);

    decoder_info_t info;
    char err[48] = "";
    bool ok = song ? decoder_open(song, &info, err, sizeof(err))
                   : decoder_open_path(ext_path, ext_kind, &info, err, sizeof(err));

    portENTER_CRITICAL(&st_lock);
    if (ok)
    {
        st.total_frames = (uint32_t)info.total_frames;
        st.sample_rate = info.sample_rate;
        st.exact_length = info.exact_length;
        strlcpy(st.info, info.info, sizeof(st.info));
        strlcpy(st.title, info.title, sizeof(st.title));
        strlcpy(st.artist, info.artist, sizeof(st.artist));
        st.state = PLAYER_PLAYING;
    }
    else
    {
        st.total_frames = 0;
        st.info[0] = st.title[0] = st.artist[0] = 0;
        strlcpy(st.error, err, sizeof(st.error));
        st.state = PLAYER_STOPPED;
    }
    portEXIT_CRITICAL(&st_lock);
    if (ok)
    {
        int r = info.sample_rate;
        up_factor = (up && (r == 22050 || r == 11025)) ? 44100 / r : 1;
        set_rate(r * up_factor);
        eq_set_rate(r);
    }
    return ok;
}

static void set_state(player_state_t s)
{
    portENTER_CRITICAL(&st_lock);
    st.state = s;
    portEXIT_CRITICAL(&st_lock);
}

static void handle_cmd(const cmd_t *c)
{
    switch (c->type)
    {
    case CMD_SEEK:
        if (st.state == PLAYER_PLAYING || st.state == PLAYER_PAUSED)
        {
            if (st.state == PLAYER_PLAYING) fade_out();
            uint64_t f = decoder_seek_ms(c->ms);
            stretch_reset();
            portENTER_CRITICAL(&st_lock);
            st.pos_frames = (uint32_t)f;
            portEXIT_CRITICAL(&st_lock);
            fade_in_next = true;
        }
        break;
    case CMD_PLAY:
        if (st.state == PLAYER_PLAYING) fade_out();
        fade_in_next = true;
        stretch_reset();
        if (open_song(c->index) && c->ms)
        {
            // continue where it was (coming back from the home screen)
            uint64_t f = decoder_seek_ms(c->ms);
            portENTER_CRITICAL(&st_lock);
            st.pos_frames = (uint32_t)f;
            portEXIT_CRITICAL(&st_lock);
        }
        break;
    case CMD_TOGGLE:
        if (st.state == PLAYER_PLAYING)
        {
            fade_out();
            set_state(PLAYER_PAUSED);
        }
        else if (st.state == PLAYER_PAUSED)
        {
            fade_in_next = true;
            set_state(PLAYER_PLAYING);
        }
        else if (st.state == PLAYER_STOPPED && st.song_index >= 0)
            open_song(st.song_index);
        break;
    case CMD_BEEP:
    {
        // "time's up" from the top bar: two short beeps (the music waits 0.3 s)
        static int16_t b[441 * 2];
        for (int rep = 0; rep < 2; rep++)
        {
            for (int k = 0; k < 4; k++)   // 4 x 10 ms of tone, then the same of silence
            {
                for (int i = 0; i < 441; i++)
                {
                    int16_t v = (int16_t)((((i * 1568 * 2 / 44100) & 1) ? 1 : -1) * 6000);   // a square wave
                    b[i * 2] = b[i * 2 + 1] = v;
                }
                size_t w;
                i2s_channel_write(tx, b, sizeof(b), &w, portMAX_DELAY);
            }
            memset(b, 0, sizeof(b));
            for (int k = 0; k < 4; k++) { size_t w; i2s_channel_write(tx, b, sizeof(b), &w, portMAX_DELAY); }
        }
        break;
    }
    case CMD_STOP:
        if (st.state == PLAYER_PLAYING) fade_out();
        decoder_close();
        portENTER_CRITICAL(&st_lock);
        st.state = PLAYER_STOPPED;
        st.pos_frames = 0;
        portEXIT_CRITICAL(&st_lock);
        level = 0;
        break;
    }
}

static void audio_task(void *arg)
{
    int16_t *buf = heap_caps_malloc(BLOCK_FRAMES * 4, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    up = heap_caps_malloc(BLOCK_FRAMES * 4 * 4, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);   // up to 4x longer
    if (!up) ESP_LOGW(TAG, "no memory for the 44.1 kHz buffer");
    cmd_t c;
    while (1)
    {
        if (st.state != PLAYER_PLAYING)
        {
            // Idle or paused: sleep until the user does something
            if (xQueueReceive(queue, &c, portMAX_DELAY))
                handle_cmd(&c);
            continue;
        }
        while (xQueueReceive(queue, &c, 0))
            handle_cmd(&c);
        if (st.state != PLAYER_PLAYING)
            continue;

        int64_t t0 = esp_timer_get_time();
        // the speed: MIDI just plays its notes faster / slower; recorded sound goes through stretch.c (same pitch)
        float sp = play_speed;
        static float last_sp = 1.0f;
        if ((sp != 1.0f) != (last_sp != 1.0f))
        {
            // switching into / out of the stretcher. Out: the sound it had read ahead is skipped, so the clock
            // (= where the video is) must skip it too, or the picture slowly falls behind the sound.
            if (last_sp != 1.0f)
            {
                int skip = stretch_unused();
                portENTER_CRITICAL(&st_lock);
                st.pos_frames += skip;
                portEXIT_CRITICAL(&st_lock);
            }
            stretch_reset();
        }
        last_sp = sp;
        bool midi = decoder_is_midi();
        decoder_set_midi_tempo(midi ? sp : 1.0);
        int frames, moved;
        if (sp != 1.0f && !midi)
        {
            stretch_set_speed(sp);
            frames = stretch_process(buf, BLOCK_FRAMES, decoder_read, &moved);
        }
        else
        {
            frames = decoder_read(buf, BLOCK_FRAMES);
            moved = midi ? (int)(frames * sp) : frames;
        }
        {
            // Load meter: decode time vs. how long that audio lasts (>100% = can't keep up)
            static int64_t busy_us, audio_us, peak_pct, next_log;
            int64_t took = esp_timer_get_time() - t0;
            int64_t dur = st.sample_rate ? (int64_t)frames * 1000000 / st.sample_rate : 1;
            busy_us += took;
            audio_us += dur;
            int pct = dur ? (int)(took * 100 / dur) : 0;
            if (pct > peak_pct) peak_pct = pct;
            if (esp_timer_get_time() > next_log && audio_us > 0)
            {
                ESP_LOGI(TAG, "decoder load: avg %d%%, peak %d%%, sound buffer ran empty %d times", (int)(busy_us * 100 / audio_us),
                         (int)peak_pct, underruns);
                underruns = 0;
                busy_us = audio_us = peak_pct = 0;
                next_log = esp_timer_get_time() + 2000000;
            }
        }
        if (frames <= 0)
        {
            // Song finished
            if (loop_on && st.song_index != AUDIO_EXTERNAL && open_song(st.song_index))
                continue;
            decoder_close();
            portENTER_CRITICAL(&st_lock);
            st.state = PLAYER_STOPPED;
            st.pos_frames = 0;
            portEXIT_CRITICAL(&st_lock);
            level = 0;
            finished_flag = true;
            continue;
        }

        // Volume + the sound enhancer (enhance.c), then the loudness meter
        eq_process(buf, frames, volume_q15 / 32768.0f);
        int peak = 0;
        for (int i = 0; i < frames * 2; i += 4)
        {
            int s = buf[i];
            if (s < 0) s = -s;
            if (s > peak) peak = s;
        }
        level = level * 0.6f + (peak / 32768.0f) * 0.4f;

        if (fade_in_next)
        {
            int n = frames < FADE_FRAMES ? frames : FADE_FRAMES;
            for (int i = 0; i < n; i++)
            {
                buf[i * 2] = (int16_t)(buf[i * 2] * i / n);
                buf[i * 2 + 1] = (int16_t)(buf[i * 2 + 1] * i / n);
            }
            fade_in_next = false;
        }
        last_l = buf[(frames - 1) * 2];
        last_r = buf[(frames - 1) * 2 + 1];
        size_t written;
        if (up_factor > 1 && up)
        {
            // straight lines between the samples (no stairs = no extra hiss)
            int f = up_factor, o = 0;
            for (int i = 0; i < frames; i++)
                for (int k = 1; k <= f; k++, o++)
                    for (int ch = 0; ch < 2; ch++)
                    {
                        int a = up_last[ch], b2 = buf[i * 2 + ch];
                        up[o * 2 + ch] = (int16_t)(a + (b2 - a) * k / f);
                        if (k == f) up_last[ch] = (int16_t)b2;
                    }
            devtest_audio(up, o, st.sample_rate * f);   // the PC can "listen" (test mode)
            i2s_channel_write(tx, up, o * 4, &written, portMAX_DELAY);
        }
        else
        {
            devtest_audio(buf, frames, st.sample_rate);
            i2s_channel_write(tx, buf, frames * 4, &written, portMAX_DELAY);
        }
        portENTER_CRITICAL(&st_lock);
        st.pos_frames += moved;
        portEXIT_CRITICAL(&st_lock);
    }
}

void audio_init(int volume)
{
    audio_set_volume(volume);
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = 8;
    chan_cfg.dma_frame_num = 512; // ~90 ms of cushion for busy moments
    chan_cfg.auto_clear = true; // play silence when paused
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, &tx, NULL));
    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(current_rate),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = PIN_I2S_MCLK,
            .bclk = PIN_I2S_BCLK,
            .ws = PIN_I2S_LRCK,
            .dout = PIN_I2S_DOUT,
            .din = I2S_GPIO_UNUSED,
        },
    };
    std_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(tx, &std_cfg));
    i2s_event_callbacks_t cbs = {.on_send_q_ovf = on_underrun};
    i2s_channel_register_event_callback(tx, &cbs, NULL);
    ESP_ERROR_CHECK(i2s_channel_enable(tx));
    sys_i2s_soft_pins(PIN_I2S_MCLK, PIN_I2S_BCLK, PIN_I2S_LRCK, PIN_I2S_DOUT);

    queue = xQueueCreate(8, sizeof(cmd_t));
    xTaskCreatePinnedToCore(audio_task, "audio", 40 * 1024, NULL, 10, NULL, 1);
    ESP_LOGI(TAG, "Audio ready");
}

static void send(cmd_type_t type, int index)
{
    cmd_t c = {.type = type, .index = index};
    xQueueSend(queue, &c, pdMS_TO_TICKS(100));
}

void audio_play(int song_index) { send(CMD_PLAY, song_index); }
void audio_play_at(int song_index, uint32_t ms)
{
    cmd_t c = {.type = CMD_PLAY, .index = song_index, .ms = ms};
    xQueueSend(queue, &c, pdMS_TO_TICKS(100));
}

void audio_play_file(const char *path, song_kind_t kind)
{
    // wait until the audio task isn't using the previous path
    audio_stop();
    for (int i = 0; i < 100 && st.state != PLAYER_STOPPED; i++)
        vTaskDelay(pdMS_TO_TICKS(5));
    strlcpy(ext_path, path, sizeof(ext_path));
    ext_kind = kind;
    send(CMD_PLAY, AUDIO_EXTERNAL);
}
void audio_toggle_pause(void) { send(CMD_TOGGLE, 0); }
void audio_seek_ms(uint32_t ms)
{
    cmd_t c = {.type = CMD_SEEK, .ms = ms};
    xQueueSend(queue, &c, pdMS_TO_TICKS(100));
}
void audio_set_speed(float s) { play_speed = s; }
float audio_get_speed(void) { return play_speed; }
void topbar_beep(void) { if (queue) send(CMD_BEEP, 0); }
void audio_stop(void) { send(CMD_STOP, 0); }
void audio_set_loop(bool loop) { loop_on = loop; }

void audio_set_volume(int volume)
{
    if (volume < 0) volume = 0;
    if (volume > 100) volume = 100;
    sys_volume_set(volume);                              // one volume for the whole device
    volume_q15 = (int)(32768 * sys_volume_gain());
}

void audio_get_status(audio_status_t *out)
{
    portENTER_CRITICAL(&st_lock);
    *out = st;
    portEXIT_CRITICAL(&st_lock);
}

bool audio_take_finished(void)
{
    if (!finished_flag)
        return false;
    finished_flag = false;
    return true;
}

float audio_level(void)
{
    return st.state == PLAYER_PLAYING ? level : 0;
}
