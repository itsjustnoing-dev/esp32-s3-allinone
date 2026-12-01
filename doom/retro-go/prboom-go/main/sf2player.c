// DOOM music with real instrument sounds: the General MIDI SoundFont (TimGM6mb) that the Media Player
// uses, read straight from its flash partition ("soundfont"). DOOM turns its music into MIDI (mus2mid),
// TinySoundFont plays it. If the SoundFont isn't there, main.c falls back to the old OPL (FM) sound.
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_partition.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include <oplplayer.h>   // music_player_t

#define TSF_IMPLEMENTATION
#include "tsf.h"
#define TML_IMPLEMENTATION
#include "tml.h"

#include "sf2player.h"

#define BLOCK 32          // frames rendered between MIDI time steps
// DOOM music runs at 140 steps a second, but mus2mid writes tempo 631066 us with 64 steps per beat
// (= 9.86 ms a step instead of 7.14 ms): played as written it's 72% too slow. 631066*140/64/1e6:
#define SPEED_MUS 1.38045
// ...but only for DOOM's own MUS music! Mods often have real MIDI songs: those play at normal speed.
bool sf2_next_is_mus;
static struct { const void *h; double speed; } speeds[16];
static double speed = 1.0;


static tsf *synth;
static SemaphoreHandle_t lock;
static int rate = 22050;
static tml_message *playing_first, *msg;
static double now_ms;
static bool looping, paused, active;

static const char *sf2_name(void) { return "SoundFont (General MIDI)"; }

static int sf2_init(int samplerate)
{
    rate = samplerate;
    if (synth)
        return 1;
    const esp_partition_t *part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, "soundfont");
    if (!part)
        return 0;
    uint8_t hdr[12];
    if (esp_partition_read(part, 0, hdr, sizeof(hdr)) != ESP_OK || memcmp(hdr, "RIFF", 4) || memcmp(hdr + 8, "sfbk", 4))
    {
        printf("[sf2music] no SoundFont in the flash partition\n");
        return 0;
    }
    uint32_t size = (hdr[4] | hdr[5] << 8 | hdr[6] << 16 | (uint32_t)hdr[7] << 24) + 8;
    if (size > part->size)
        return 0;
    const void *ptr;
    esp_partition_mmap_handle_t handle;
    if (esp_partition_mmap(part, 0, size, ESP_PARTITION_MMAP_DATA, &ptr, &handle) != ESP_OK)
        return 0;
    synth = tsf_load_memory(ptr, size);   // the samples stay in flash (no copy)
    if (!synth)
        return 0;
    tsf_set_output(synth, TSF_STEREO_INTERLEAVED, rate, -11.0f);   // quieter: -2 dB clipped (too loud)
    tsf_set_max_voices(synth, 20);
    lock = xSemaphoreCreateMutex();
    printf("[sf2music] SoundFont ready: %d instruments, free PSRAM %u KB\n", tsf_get_presetcount(synth),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    return 1;
}

static void sf2_shutdown(void)
{
    // the SoundFont stays loaded (it's only read from flash)
}

static void sf2_setvolume(int v)
{
    if (!synth) return;
    if (v < 0) v = 0;
    if (v > 15) v = 15;
    xSemaphoreTake(lock, portMAX_DELAY);
    // (tsf_set_volume replaces the gain of tsf_set_output, so the quieting has to be here)
    // 0.9 was much too loud: the music clipped (distorted) at 32768. 0.28 = about -11 dB
    tsf_set_volume(synth, v / 15.0f * 0.28f);
    xSemaphoreGive(lock);
}

static void sf2_pause(void) { paused = true; }
static void sf2_resume(void) { paused = false; }

static void reset_channels(void)
{
    tsf_reset(synth);
    for (int ch = 0; ch < 16; ch++)
        tsf_channel_set_presetnumber(synth, ch, 0, ch == 9);   // piano, drums on channel 10
}

static const void *sf2_registersong(const void *data, unsigned len)
{
    // the data is freed right after this call: tml makes its own list of notes
    tml_message *m = tml_load_memory(data, (int)len);
    int ch = 0, prog = 0, notes = 0;
    unsigned first = 0, length = 0;
    if (m) tml_get_info(m, &ch, &prog, &notes, &first, &length);
    double sp = sf2_next_is_mus ? SPEED_MUS : 1.0;
    printf("[sf2music] song: %u bytes of %s -> %s, %d notes, %u s, speed %.2f\n", len, sf2_next_is_mus ? "MUS" : "MIDI",
           m ? "OK" : "FAILED", notes, (unsigned)(length / 1000 / sp), sp);
    if (m)
    {
        int k = 0;
        for (int i = 0; i < 16; i++) if (!speeds[i].h) { k = i; break; }
        speeds[k].h = m;
        speeds[k].speed = sp;
    }
    return m;
}

static void sf2_unregistersong(const void *handle)
{
    if (!handle) return;
    xSemaphoreTake(lock, portMAX_DELAY);
    if (playing_first == handle)
    {
        active = false;
        playing_first = msg = NULL;
        reset_channels();
    }
    xSemaphoreGive(lock);
    for (int i = 0; i < 16; i++) if (speeds[i].h == handle) speeds[i].h = NULL;
    tml_free((tml_message *)handle);
}

static void sf2_play(const void *handle, int loop)
{
    if (!synth) return;
    xSemaphoreTake(lock, portMAX_DELAY);
    reset_channels();
    playing_first = msg = (tml_message *)handle;
    speed = 1.0;
    for (int i = 0; i < 16; i++) if (handle && speeds[i].h == handle) speed = speeds[i].speed;
    now_ms = 0;
    looping = loop;
    paused = false;
    active = handle != NULL;
    xSemaphoreGive(lock);
    printf("[sf2music] play %p (loop %d)\n", handle, loop);
}

static void sf2_stop(void)
{
    if (!synth) return;
    xSemaphoreTake(lock, portMAX_DELAY);
    active = false;
    msg = NULL;
    tsf_note_off_all(synth);   // let the notes fade out
    xSemaphoreGive(lock);
}

static void sf2_render(void *dest, unsigned nsamp)
{
    short *out = dest;
    if (!synth)
    {
        memset(dest, 0, nsamp * 4);
        return;
    }
    static int64_t t_next, busy_us;
    static int peak;
    int64_t t0 = esp_timer_get_time();
    xSemaphoreTake(lock, portMAX_DELAY);
    unsigned done = 0;
    while (done < nsamp)
    {
        unsigned n = nsamp - done > BLOCK ? BLOCK : nsamp - done;
        if (active && !paused)
        {
            now_ms += n * 1000.0 / rate * speed;
            for (; msg && now_ms >= msg->time; msg = msg->next)
            {
                switch (msg->type)
                {
                case TML_PROGRAM_CHANGE: tsf_channel_set_presetnumber(synth, msg->channel, msg->program, msg->channel == 9); break;
                case TML_NOTE_ON: tsf_channel_note_on(synth, msg->channel, msg->key, msg->velocity / 127.0f); break;
                case TML_NOTE_OFF: tsf_channel_note_off(synth, msg->channel, msg->key); break;
                case TML_PITCH_BEND: tsf_channel_set_pitchwheel(synth, msg->channel, msg->pitch_bend); break;
                case TML_CONTROL_CHANGE: tsf_channel_midi_control(synth, msg->channel, msg->control, msg->control_value); break;
                }
            }
            if (!msg)
            {
                if (looping && playing_first)
                {
                    // start again from the beginning (the last notes ring out)
                    msg = playing_first;
                    now_ms = 0;
                }
                else
                    active = false;
            }
        }
        if (paused)
            memset(out + done * 2, 0, n * 4);
        else
            tsf_render_short(synth, out + done * 2, n, 0);
        done += n;
    }
    for (unsigned i = 0; i < nsamp * 2; i += 8)
        if (abs(out[i]) > peak) peak = abs(out[i]);
    xSemaphoreGive(lock);
    int64_t t1 = esp_timer_get_time();
    busy_us += t1 - t0;
    if (t1 >= t_next)
    {
        // every 5 s: is it playing, how many notes sound, how loud, how much time it takes
        printf("[sf2music] playing %d paused %d, %d voices, loudest %d, busy %d%%\n", active, paused,
                 tsf_active_voice_count(synth), peak, (int)(busy_us / 50000));
        t_next = t1 + 5000000;
        busy_us = 0;
        peak = 0;
    }
}

const music_player_t sf2_player = {
    sf2_name, sf2_init, sf2_shutdown, sf2_setvolume, sf2_pause, sf2_resume,
    sf2_registersong, sf2_unregistersong, sf2_play, sf2_stop, sf2_render,
};
