// MP3 (minimp3), WAV (dr_wav) and MIDI (TinySoundFont + TinyMidiLoader) decoders.
// All of them output 16-bit stereo frames.
#include "decoders.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_partition.h"

#define MINIMP3_IMPLEMENTATION
#define MINIMP3_NO_SIMD
#include "minimp3.h"

#define DR_WAV_IMPLEMENTATION
#define DR_WAV_NO_WCHAR
#include "dr_wav.h"

#define TSF_IMPLEMENTATION
#include "tsf.h"
#define TML_IMPLEMENTATION
#include "tml.h"

static const char *TAG = "decoder";

static song_kind_t kind;
static int (*read_fn)(int16_t *out, int max_frames);
static void (*close_fn)(void);

// ======================================================================= MP3

#define MP3_IN_SIZE (16 * 1024)

static long mp3_audio_start, mp3_file_size;   // for jumping to a position
static uint64_t mp3_total;
static int mp3_rate;

static struct {
    FILE *f;
    mp3dec_t *dec;
    uint8_t *in;
    int in_len, in_pos;
    int16_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
    int pcm_frames, pcm_pos, pcm_channels;
    bool eof;
} mp3;

static void mp3_refill(void)
{
    if (mp3.in_pos > 0)
    {
        memmove(mp3.in, mp3.in + mp3.in_pos, mp3.in_len - mp3.in_pos);
        mp3.in_len -= mp3.in_pos;
        mp3.in_pos = 0;
    }
    if (!mp3.eof && mp3.in_len < MP3_IN_SIZE)
    {
        size_t n = fread(mp3.in + mp3.in_len, 1, MP3_IN_SIZE - mp3.in_len, mp3.f);
        if (n == 0) mp3.eof = true;
        mp3.in_len += n;
    }
}

// Decode the next frame into mp3.pcm. Returns false at end of file.
static bool mp3_decode_frame(mp3dec_frame_info_t *fi)
{
    for (int tries = 0; tries < 64; tries++)
    {
        if (mp3.in_len - mp3.in_pos < 4096)
            mp3_refill();
        int avail = mp3.in_len - mp3.in_pos;
        if (avail <= 0)
            return false;
        int samples = mp3dec_decode_frame(mp3.dec, mp3.in + mp3.in_pos, avail, mp3.pcm, fi);
        if (fi->frame_bytes == 0) // need more data, or nothing left
        {
            if (mp3.eof) return false;
            mp3.in_pos = mp3.in_len; // drop garbage
            continue;
        }
        mp3.in_pos += fi->frame_bytes;
        if (samples > 0)
        {
            mp3.pcm_frames = samples;
            mp3.pcm_pos = 0;
            mp3.pcm_channels = fi->channels;
            return true;
        }
    }
    return false;
}

static int mp3_read(int16_t *out, int max_frames)
{
    int done = 0;
    while (done < max_frames)
    {
        if (mp3.pcm_pos >= mp3.pcm_frames)
        {
            mp3dec_frame_info_t fi;
            if (!mp3_decode_frame(&fi))
                break;
        }
        int n = mp3.pcm_frames - mp3.pcm_pos;
        if (n > max_frames - done) n = max_frames - done;
        if (mp3.pcm_channels == 2)
            memcpy(out + done * 2, mp3.pcm + mp3.pcm_pos * 2, n * 4);
        else
            for (int i = 0; i < n; i++)
                out[(done + i) * 2] = out[(done + i) * 2 + 1] = mp3.pcm[mp3.pcm_pos + i];
        mp3.pcm_pos += n;
        done += n;
    }
    return done;
}

static void mp3_close(void)
{
    if (mp3.f) fclose(mp3.f);
    free(mp3.dec);
    free(mp3.in);
    memset(&mp3, 0, sizeof(mp3));
}

// ---- ID3v2 tags: song title (TIT2) and artist (TPE1)
static void utf8_put(char **o, char *end, uint32_t c)
{
    if (c < 0x80) { if (*o + 1 < end) *(*o)++ = c; }
    else if (c < 0x800) { if (*o + 2 < end) { *(*o)++ = 0xC0 | (c >> 6); *(*o)++ = 0x80 | (c & 0x3F); } }
    else if (c < 0x10000) { if (*o + 3 < end) { *(*o)++ = 0xE0 | (c >> 12); *(*o)++ = 0x80 | ((c >> 6) & 0x3F); *(*o)++ = 0x80 | (c & 0x3F); } }
    else if (*o + 4 < end) { *(*o)++ = 0xF0 | (c >> 18); *(*o)++ = 0x80 | ((c >> 12) & 0x3F); *(*o)++ = 0x80 | ((c >> 6) & 0x3F); *(*o)++ = 0x80 | (c & 0x3F); }   // emoji
}

static void id3_text(const uint8_t *d, int len, char *out, int out_len)
{
    char *o = out, *end = out + out_len;
    if (len < 1) { out[0] = 0; return; }
    int enc = d[0];
    d++; len--;
    if (enc == 1 || enc == 2) // UTF-16 (with BOM) / UTF-16BE
    {
        bool le = false;
        if (enc == 1 && len >= 2) { le = (d[0] == 0xFF && d[1] == 0xFE); d += 2; len -= 2; }
        for (int i = 0; i + 1 < len; i += 2)
        {
            uint32_t c = le ? (d[i] | d[i + 1] << 8) : (d[i] << 8 | d[i + 1]);
            if (!c) break;
            if (c >= 0xD800 && c < 0xDC00 && i + 3 < len)   // a pair of halves = one emoji (or other big character)
            {
                uint32_t lo = le ? (d[i + 2] | d[i + 3] << 8) : (d[i + 2] << 8 | d[i + 3]);
                if (lo >= 0xDC00 && lo < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00); i += 2; }
            }
            if (c >= 0xD800 && c < 0xE000) c = '?';
            utf8_put(&o, end, c);
        }
    }
    else if (enc == 3) // UTF-8: copy as-is
    {
        for (int i = 0; i < len && d[i] && o + 1 < end; i++) *o++ = d[i];
    }
    else // Latin-1
    {
        for (int i = 0; i < len && d[i]; i++) utf8_put(&o, end, d[i]);
    }
    *o = 0;
    // trim trailing spaces
    while (o > out && o[-1] == ' ') *--o = 0;
}

static void id3_parse(FILE *f, const uint8_t *hdr, decoder_info_t *info)
{
    int ver = hdr[3];
    uint32_t size = (hdr[6] & 0x7F) << 21 | (hdr[7] & 0x7F) << 14 | (hdr[8] & 0x7F) << 7 | (hdr[9] & 0x7F);
    if (ver < 3 || ver > 4 || (hdr[5] & 0x40)) return; // skip v2.2 and extended headers
    uint32_t pos = 0;
    uint8_t fh[10];
    while (pos + 10 < size && (!info->title[0] || !info->artist[0]))
    {
        if (fread(fh, 1, 10, f) != 10 || fh[0] == 0) break;
        uint32_t fs = ver == 4 ? ((fh[4] & 0x7F) << 21 | (fh[5] & 0x7F) << 14 | (fh[6] & 0x7F) << 7 | (fh[7] & 0x7F))
                               : (uint32_t)(fh[4] << 24 | fh[5] << 16 | fh[6] << 8 | fh[7]);
        pos += 10 + fs;
        if (fs == 0 || pos > size) break;
        char *dst = !memcmp(fh, "TIT2", 4) ? info->title : !memcmp(fh, "TPE1", 4) ? info->artist : NULL;
        if (dst && fs < 512)
        {
            uint8_t buf[512];
            if (fread(buf, 1, fs, f) != fs) break;
            id3_text(buf, fs, dst, 64);
        }
        else
            fseek(f, fs, SEEK_CUR);
    }
}

static uint32_t be32(const uint8_t *p) { return (p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }

static bool mp3_open(const char *path, decoder_info_t *info, char *err, int err_len)
{
    memset(&mp3, 0, sizeof(mp3));
    mp3.f = fopen(path, "rb");
    if (!mp3.f) { snprintf(err, err_len, "Can't open file"); return false; }
    setvbuf(mp3.f, NULL, _IOFBF, 8192);
    mp3.dec = malloc(sizeof(mp3dec_t));
    mp3.in = heap_caps_malloc(MP3_IN_SIZE, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!mp3.in) mp3.in = malloc(MP3_IN_SIZE);
    mp3dec_init(mp3.dec);

    fseek(mp3.f, 0, SEEK_END);
    long file_size = ftell(mp3.f);
    fseek(mp3.f, 0, SEEK_SET);

    // Skip an ID3v2 tag (can be big when it holds album art)
    long audio_start = 0;
    uint8_t hdr[10];
    if (fread(hdr, 1, 10, mp3.f) == 10 && memcmp(hdr, "ID3", 3) == 0)
    {
        audio_start = 10 + ((hdr[6] & 0x7F) << 21 | (hdr[7] & 0x7F) << 14 | (hdr[8] & 0x7F) << 7 | (hdr[9] & 0x7F));
        if (hdr[5] & 0x10) audio_start += 10;
        id3_parse(mp3.f, hdr, info);
    }
    fseek(mp3.f, audio_start, SEEK_SET);

    // Decode the first frame to learn the format; look for a Xing/Info/VBRI header for exact length.
    mp3_refill();
    mp3dec_frame_info_t fi = {0};
    int frame_start = -1;
    if (mp3_decode_frame(&fi))
        frame_start = mp3.in_pos - fi.frame_bytes + fi.frame_offset; // frame_bytes includes skipped junk
    if (frame_start < 0 || fi.hz == 0)
    {
        snprintf(err, err_len, "Not a valid MP3");
        mp3_close();
        return false;
    }

    int spf = mp3.pcm_frames ? mp3.pcm_frames : 1152;
    uint64_t total = 0;
    bool exact = false;
    const uint8_t *frame = mp3.in + frame_start;
    int scan = fi.frame_bytes < 200 ? fi.frame_bytes : 200;
    for (int i = 4; i + 12 < scan && frame_start + i + 12 < mp3.in_len; i++)
    {
        if (!memcmp(frame + i, "Xing", 4) || !memcmp(frame + i, "Info", 4))
        {
            if (be32(frame + i + 4) & 1)
            {
                total = (uint64_t)be32(frame + i + 8) * spf;
                exact = true;
            }
            mp3.pcm_frames = 0; // the info frame is silence
            break;
        }
        if (!memcmp(frame + i, "VBRI", 4) && frame_start + i + 18 < mp3.in_len)
        {
            total = (uint64_t)be32(frame + i + 14) * spf;
            exact = true;
            break;
        }
    }
    if (!total && fi.bitrate_kbps > 0) // constant bitrate estimate
        total = (uint64_t)(file_size - audio_start) * 8 * fi.hz / (fi.bitrate_kbps * 1000ULL);

    mp3_audio_start = audio_start;
    mp3_file_size = file_size;
    mp3_total = total;
    mp3_rate = fi.hz;
    info->sample_rate = fi.hz;
    info->total_frames = total;
    info->exact_length = exact;
    snprintf(info->info, sizeof(info->info), "MP3  %d kbps  %.1f kHz  %s",
             fi.bitrate_kbps, fi.hz / 1000.0f, fi.channels == 2 ? "Stereo" : "Mono");
    read_fn = mp3_read;
    close_fn = mp3_close;
    return true;
}

// ======================================================================= WAV

static drwav wav;
static int16_t *wav_tmp;
#define WAV_CHUNK 1024

static int wav_read(int16_t *out, int max_frames)
{
    int done = 0;
    int ch = wav.channels;
    while (done < max_frames)
    {
        int want = max_frames - done;
        if (want > WAV_CHUNK) want = WAV_CHUNK;
        int got = (int)drwav_read_pcm_frames_s16(&wav, want, wav_tmp);
        if (got <= 0) break;
        for (int i = 0; i < got; i++)
        {
            int16_t l = wav_tmp[i * ch];
            int16_t r = ch > 1 ? wav_tmp[i * ch + 1] : l;
            out[(done + i) * 2] = l;
            out[(done + i) * 2 + 1] = r;
        }
        done += got;
    }
    return done;
}

static void wav_close(void)
{
    drwav_uninit(&wav);
    free(wav_tmp);
    wav_tmp = NULL;
}

static bool wav_open(const char *path, decoder_info_t *info, char *err, int err_len)
{
    if (!drwav_init_file(&wav, path, NULL))
    {
        snprintf(err, err_len, "Not a valid WAV");
        return false;
    }
    wav_tmp = malloc(WAV_CHUNK * wav.channels * sizeof(int16_t));
    info->sample_rate = wav.sampleRate;
    info->total_frames = wav.totalPCMFrameCount;
    info->exact_length = true;
    snprintf(info->info, sizeof(info->info), "WAV  %d-bit  %.1f kHz  %s",
             wav.bitsPerSample, wav.sampleRate / 1000.0f,
             wav.channels == 1 ? "Mono" : wav.channels == 2 ? "Stereo" : "Multi");
    read_fn = wav_read;
    close_fn = wav_close;
    return true;
}

// ======================================================================= MIDI

#define MIDI_RATE 24000  // TimGM6mb samples are mostly ~22 kHz; 32 kHz peaked at 98% CPU
#define MIDI_BLOCK 64
#define MIDI_TAIL_MS 1500

#ifndef NO_EMBEDDED_SOUNDFONT
extern const uint8_t soundfont_start[] asm("_binary_soundfont_sf2_start");
extern const uint8_t soundfont_end[] asm("_binary_soundfont_sf2_end");
#endif

static tsf *synth;
static const char *synth_source = "";
static tml_message *midi_first, *midi_msg;
static double midi_ms;
static double midi_tempo = 1.0;   // playback speed for MIDI: the notes simply come faster / slower
static unsigned int midi_length_ms;

// The full General MIDI SoundFont lives in its own flash partition and is read in place.
static tsf *load_flash_soundfont(void)
{
    const esp_partition_t *part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, "soundfont");
    if (!part)
        return NULL;
    uint8_t hdr[12];
    if (esp_partition_read(part, 0, hdr, sizeof(hdr)) != ESP_OK || memcmp(hdr, "RIFF", 4) || memcmp(hdr + 8, "sfbk", 4))
    {
        ESP_LOGW(TAG, "No SoundFont in the flash partition (run: music.ps1 soundfont)");
        return NULL;
    }
    uint32_t size = (hdr[4] | hdr[5] << 8 | hdr[6] << 16 | (uint32_t)hdr[7] << 24) + 8;
    if (size > part->size)
        return NULL;
    const void *ptr;
    esp_partition_mmap_handle_t handle;
    if (esp_partition_mmap(part, 0, size, ESP_PARTITION_MMAP_DATA, &ptr, &handle) != ESP_OK)
    {
        ESP_LOGE(TAG, "Could not map the SoundFont partition");
        return NULL;
    }
    return tsf_load_memory(ptr, size);
}

static bool midi_load_soundfont(void)
{
    if (synth)
        return true;
    // 1) soundfont.sf2 on the SD card (lets you try other sounds)
    if ((synth = tsf_load_filename("/sd/soundfont.sf2")))
        synth_source = "SD";
    // 2) full GM SoundFont in flash
    else if ((synth = load_flash_soundfont()))
        synth_source = "GM";
    // 3) small built-in fallback
#ifndef NO_EMBEDDED_SOUNDFONT
    else if ((synth = tsf_load_memory(soundfont_start, soundfont_end - soundfont_start)))
        synth_source = "mini";
#endif
    if (!synth)
        return false;
    tsf_set_max_voices(synth, 48);
    ESP_LOGI(TAG, "SoundFont loaded (%s), %d presets, free PSRAM %u KB", synth_source,
             tsf_get_presetcount(synth), (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    return true;
}

static int midi_read(int16_t *out, int max_frames)
{
    int done = 0;
    while (done + MIDI_BLOCK <= max_frames)
    {
        if (!midi_msg && midi_ms > midi_length_ms + MIDI_TAIL_MS)
            break;
        midi_ms += MIDI_BLOCK * 1000.0 / MIDI_RATE * midi_tempo;
        for (; midi_msg && midi_ms >= midi_msg->time; midi_msg = midi_msg->next)
        {
            switch (midi_msg->type)
            {
            case TML_PROGRAM_CHANGE:
                tsf_channel_set_presetnumber(synth, midi_msg->channel, midi_msg->program, midi_msg->channel == 9);
                break;
            case TML_NOTE_ON:
                tsf_channel_note_on(synth, midi_msg->channel, midi_msg->key, midi_msg->velocity / 127.0f);
                break;
            case TML_NOTE_OFF:
                tsf_channel_note_off(synth, midi_msg->channel, midi_msg->key);
                break;
            case TML_PITCH_BEND:
                tsf_channel_set_pitchwheel(synth, midi_msg->channel, midi_msg->pitch_bend);
                break;
            case TML_CONTROL_CHANGE:
                tsf_channel_midi_control(synth, midi_msg->channel, midi_msg->control, midi_msg->control_value);
                break;
            }
        }
        tsf_render_short(synth, out + done * 2, MIDI_BLOCK, 0);
        done += MIDI_BLOCK;
    }
    return done;
}

static void midi_close(void)
{
    if (synth)
        tsf_reset(synth);
    tml_free(midi_first);
    midi_first = midi_msg = NULL;
}

static bool midi_open(const char *path, decoder_info_t *info, char *err, int err_len)
{
    if (!midi_load_soundfont())
    {
        snprintf(err, err_len, "SoundFont failed to load");
        return false;
    }
    midi_first = tml_load_filename(path);
    if (!midi_first)
    {
        snprintf(err, err_len, "Not a valid MIDI");
        return false;
    }
    int channels = 0, programs = 0, notes = 0;
    unsigned int first_note = 0;
    tml_get_info(midi_first, &channels, &programs, &notes, &first_note, &midi_length_ms);

    tsf_reset(synth);
    tsf_set_output(synth, TSF_STEREO_INTERLEAVED, MIDI_RATE, -4.0f);
    for (int ch = 0; ch < 16; ch++)
        tsf_channel_set_presetnumber(synth, ch, 0, ch == 9); // piano, drums on channel 10
    midi_msg = midi_first;
    midi_ms = 0;

    info->sample_rate = MIDI_RATE;
    info->total_frames = (uint64_t)(midi_length_ms + MIDI_TAIL_MS) * MIDI_RATE / 1000;
    info->exact_length = true;
    snprintf(info->info, sizeof(info->info), "MIDI  %d notes  %s SoundFont", notes, synth_source);
    read_fn = midi_read;
    close_fn = midi_close;
    return true;
}

// ======================================================================= common

bool decoder_open_path(const char *path, song_kind_t k, decoder_info_t *info, char *err, int err_len)
{
    decoder_close();
    memset(info, 0, sizeof(*info));
    kind = k;
    bool ok = false;
    if (kind == KIND_MP3) ok = mp3_open(path, info, err, err_len);
    else if (kind == KIND_WAV) ok = wav_open(path, info, err, err_len);
    else ok = midi_open(path, info, err, err_len);
    if (!ok)
    {
        read_fn = NULL;
        close_fn = NULL;
        ESP_LOGE(TAG, "%s: %s", path, err);
    }
    return ok;
}

bool decoder_open(const song_t *song, decoder_info_t *info, char *err, int err_len)
{
    return decoder_open_path(song->path, song->kind, info, err, err_len);
}

int decoder_read(int16_t *out, int max_frames)
{
    return read_fn ? read_fn(out, max_frames) : 0;
}

// jump to a position (to continue a song after switching programs). Returns the frame it landed on.
bool decoder_is_midi(void) { return read_fn == midi_read; }
void decoder_set_midi_tempo(double t) { midi_tempo = t; }

uint64_t decoder_seek_ms(uint32_t ms)
{
    if (read_fn == mp3_read && mp3.f && mp3_total && mp3_rate)
    {
        uint64_t frame = (uint64_t)ms * mp3_rate / 1000;
        if (frame >= mp3_total) frame = mp3_total ? mp3_total - 1 : 0;
        long off = mp3_audio_start + (long)((mp3_file_size - mp3_audio_start) * (double)frame / mp3_total);
        fseek(mp3.f, off, SEEK_SET);
        mp3.in_len = mp3.in_pos = 0;
        mp3.eof = false;
        mp3.pcm_frames = mp3.pcm_pos = 0;
        return frame;   // (about: the decoder finds the next frame by itself)
    }
    if (read_fn == wav_read)
    {
        uint64_t frame = (uint64_t)ms * wav.sampleRate / 1000;
        if (frame >= wav.totalPCMFrameCount) frame = 0;
        return drwav_seek_to_pcm_frame(&wav, frame) ? frame : 0;
    }
    if (read_fn == midi_read && midi_first)
    {
        // run through the song without playing notes, but keep the instruments and controls
        if (ms < midi_ms)
        {
            // back: start from the beginning again
            tsf_note_off_all(synth);
            midi_msg = midi_first;
            for (int ch = 0; ch < 16; ch++) tsf_channel_set_presetnumber(synth, ch, 0, ch == 9);
        }
        else tsf_note_off_all(synth);
        midi_ms = ms;
        for (; midi_msg && midi_msg->time < ms; midi_msg = midi_msg->next)
        {
            if (midi_msg->type == TML_PROGRAM_CHANGE)
                tsf_channel_set_presetnumber(synth, midi_msg->channel, midi_msg->program, midi_msg->channel == 9);
            else if (midi_msg->type == TML_CONTROL_CHANGE)
                tsf_channel_midi_control(synth, midi_msg->channel, midi_msg->control, midi_msg->control_value);
            else if (midi_msg->type == TML_PITCH_BEND)
                tsf_channel_set_pitchwheel(synth, midi_msg->channel, midi_msg->pitch_bend);
        }
        return (uint64_t)ms * MIDI_RATE / 1000;
    }
    return 0;
}

void decoder_close(void)
{
    if (close_fn) close_fn();
    read_fn = NULL;
    close_fn = NULL;
}
