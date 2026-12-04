// The sound for Wolfenstein 3D: a small mixer in place of SDL_mixer.
// Every 256 samples: the AdLib music (the game's OPL "hook" fills a mono buffer), plus up to 8 sound
// effects (mono, each with its own left / right loudness), out to the speaker chip (I2S, stereo 16-bit).
#include "SDL_mixer.h"
#include "board.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/i2s_std.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"

#define BLOCK SAMPLECOUNT

typedef struct {
    const int16_t *data;
    int len, pos;          // in samples
    bool playing;
    uint8_t left, right;   // 0..255
    int group;
    int64_t started;
} chan_t;

static chan_t ch[MIX_CHANNELS];
static int reserved;
static void (*finished_cb)(int);
static void (*music_cb)(void *, Uint8 *, int);
static void *music_arg;
static SemaphoreHandle_t lock;
static i2s_chan_handle_t tx;
static bool open_ok;
static int master = 150;   // loudness of everything (256 = full)

static void IRAM_ATTR audio_task(void *arg)
{
    static int16_t music[BLOCK];
    static int16_t out[BLOCK * 2];
    static int32_t L[BLOCK], R[BLOCK];
    int ended[MIX_CHANNELS];
    while (1)
    {
        int n_ended = 0;
        xSemaphoreTake(lock, portMAX_DELAY);
        if (music_cb) music_cb(music_arg, (Uint8 *)music, BLOCK * 2);
        else memset(music, 0, sizeof(music));
        for (int i = 0; i < BLOCK; i++) L[i] = R[i] = music[i];
        for (int c = 0; c < MIX_CHANNELS; c++)
        {
            chan_t *h = &ch[c];
            if (!h->playing) continue;
            int n = h->len - h->pos;
            if (n > BLOCK) n = BLOCK;
            const int16_t *s = h->data + h->pos;
            int l = h->left, r = h->right;
            for (int i = 0; i < n; i++)
            {
                L[i] += s[i] * l >> 8;
                R[i] += s[i] * r >> 8;
            }
            h->pos += n;
            if (h->pos >= h->len) { h->playing = false; ended[n_ended++] = c; }
        }
        xSemaphoreGive(lock);
        for (int i = 0; i < n_ended; i++)
            if (finished_cb) finished_cb(ended[i]);
        for (int i = 0; i < BLOCK; i++)
        {
            int32_t l = L[i] * master >> 8, r = R[i] * master >> 8;
            out[i * 2] = l > 32767 ? 32767 : l < -32768 ? -32768 : l;
            out[i * 2 + 1] = r > 32767 ? 32767 : r < -32768 ? -32768 : r;
        }
        size_t w;
        i2s_channel_write(tx, out, sizeof(out), &w, portMAX_DELAY);
    }
}

int Mix_OpenAudio(int frequency, Uint16 format, int channels, int chunksize)
{
    if (open_ok) return 0;
    lock = xSemaphoreCreateMutex();
    for (int c = 0; c < MIX_CHANNELS; c++) ch[c].left = ch[c].right = 255;
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    cc.dma_desc_num = 4;
    cc.dma_frame_num = BLOCK;
    if (i2s_new_channel(&cc, &tx, NULL) != ESP_OK) return -1;
    i2s_std_config_t sc = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLERATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = PIN_I2S_MCLK, .bclk = PIN_I2S_BCLK, .ws = PIN_I2S_LRCK, .dout = PIN_I2S_DOUT, .din = I2S_GPIO_UNUSED},
    };
    sc.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    if (i2s_channel_init_std_mode(tx, &sc) != ESP_OK || i2s_channel_enable(tx) != ESP_OK) return -1;
    xTaskCreatePinnedToCore(audio_task, "wolf_audio", 4096, NULL, 6, NULL, 1);
    open_ok = true;
    return 0;
}

void Mix_CloseAudio(void) {}
const char *Mix_GetError(void) { return "no sound"; }

// the game builds a small WAV file in memory for every sound (16-bit mono at SAMPLERATE)
Mix_Chunk *Mix_LoadWAV_RW(SDL_RWops *src, int freesrc)
{
    if (!src) return NULL;
    const Uint8 *p = src->data, *end = src->data + src->size;
    Mix_Chunk *chunk = NULL;
    if (src->size > 12 && !memcmp(p, "RIFF", 4) && !memcmp(p + 8, "WAVE", 4))
    {
        p += 12;
        while (p + 8 <= end)
        {
            uint32_t len = p[4] | p[5] << 8 | p[6] << 16 | (uint32_t)p[7] << 24;
            if (!memcmp(p, "data", 4))
            {
                if (p + 8 + len > end) len = end - p - 8;
                chunk = calloc(1, sizeof(Mix_Chunk));
                if (chunk)
                {
                    chunk->abuf = heap_caps_malloc(len ? len : 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
                    if (!chunk->abuf) chunk->abuf = malloc(len ? len : 2);
                    if (chunk->abuf) memcpy(chunk->abuf, p + 8, len);
                    chunk->alen = chunk->abuf ? len : 0;
                    chunk->allocated = 1;
                    chunk->volume = MIX_MAX_VOLUME;
                }
                break;
            }
            p += 8 + len + (len & 1);
        }
    }
    if (freesrc) free(src);
    return chunk;
}

void Mix_FreeChunk(Mix_Chunk *chunk)
{
    if (!chunk) return;
    if (lock) xSemaphoreTake(lock, portMAX_DELAY);
    for (int c = 0; c < MIX_CHANNELS; c++)
        if (ch[c].data == (const int16_t *)chunk->abuf) ch[c].playing = false;
    if (lock) xSemaphoreGive(lock);
    free(chunk->abuf);
    free(chunk);
}

int Mix_PlayChannel(int channel, Mix_Chunk *chunk, int loops)
{
    if (!open_ok || !chunk) return -1;
    xSemaphoreTake(lock, portMAX_DELAY);
    if (channel < 0)
        for (int c = reserved; c < MIX_CHANNELS; c++)
            if (!ch[c].playing) { channel = c; break; }
    if (channel >= 0 && channel < MIX_CHANNELS)
    {
        chan_t *h = &ch[channel];
        h->data = (const int16_t *)chunk->abuf;
        h->len = chunk->alen / 2;
        h->pos = 0;
        h->started = esp_timer_get_time();
        h->playing = h->len > 0;
    }
    else channel = -1;
    xSemaphoreGive(lock);
    return channel;
}

int Mix_HaltChannel(int channel)
{
    if (!open_ok) return 0;
    bool stopped[MIX_CHANNELS] = {0};
    xSemaphoreTake(lock, portMAX_DELAY);
    for (int c = 0; c < MIX_CHANNELS; c++)
        if ((channel < 0 || c == channel) && ch[c].playing) { ch[c].playing = false; stopped[c] = true; }
    xSemaphoreGive(lock);
    for (int c = 0; c < MIX_CHANNELS; c++)
        if (stopped[c] && finished_cb) finished_cb(c);
    return 0;
}

int Mix_Playing(int channel)
{
    if (channel >= 0 && channel < MIX_CHANNELS) return ch[channel].playing;
    int n = 0;
    for (int c = 0; c < MIX_CHANNELS; c++) n += ch[c].playing;
    return n;
}

int Mix_SetPanning(int channel, Uint8 left, Uint8 right)
{
    if (channel < 0 || channel >= MIX_CHANNELS) return 0;
    ch[channel].left = left;
    ch[channel].right = right;
    return 1;
}

void Mix_ChannelFinished(void (*cb)(int)) { finished_cb = cb; }

void Mix_HookMusic(void (*mix_func)(void *, Uint8 *, int), void *arg)
{
    if (lock) xSemaphoreTake(lock, portMAX_DELAY);
    music_cb = mix_func;
    music_arg = arg;
    if (lock) xSemaphoreGive(lock);
}

int Mix_ReserveChannels(int num) { reserved = num < 0 ? 0 : num > MIX_CHANNELS ? MIX_CHANNELS : num; return reserved; }

int Mix_GroupChannels(int from, int to, int tag)
{
    int n = 0;
    for (int c = from; c <= to && c < MIX_CHANNELS; c++, n++) ch[c].group = tag;
    return n;
}

int Mix_GroupAvailable(int tag)
{
    for (int c = 0; c < MIX_CHANNELS; c++)
        if ((tag == -1 || ch[c].group == tag) && !ch[c].playing) return c;
    return -1;
}

int Mix_GroupOldest(int tag)
{
    int best = -1;
    for (int c = 0; c < MIX_CHANNELS; c++)
        if ((tag == -1 || ch[c].group == tag) && ch[c].playing && (best < 0 || ch[c].started < ch[best].started)) best = c;
    return best;
}

int Mix_Volume(int channel, int volume) { return MIX_MAX_VOLUME; }

SDL_RWops *SDL_RWFromMem(void *mem, int size)
{
    SDL_RWops *rw = malloc(sizeof(SDL_RWops));
    if (rw) { rw->data = mem; rw->size = size; }
    return rw;
}
