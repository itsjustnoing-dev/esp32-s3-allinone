// Apps that use the microphone of the ESP32-P4 board: Voice Recorder, Sound Show and Tuner.
// (The old ESP32-S3 board has no microphone: this file is empty there, and the apps aren't in the list.)
#include "games.h"
#if CONFIG_IDF_TARGET_ESP32P4
#include "theme.h"
#include "touch.h"
#include "ui.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <math.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "pad.h"
#include "board.h"

#define RATE SFX_RATE        // 22050 samples a second, for the microphone too (it shares the speaker's clock)

static input_event_t mic_input(void)
{
    input_event_t ev = input_poll();
    if (ev == EV_EXIT) exit_to_bootmenu();
    return ev;
}

static void header(const char *title, uint16_t col, const char *right)
{
    gfx_rect(0, 0, SCREEN_W, 24, th.bar);
    gfx_line_glow(24, col);
    gfx_text(8, 4, title, F_BOLD, col, 0);
    if (right) gfx_text(SCREEN_W - 8 - gfx_text_width(right, F_SMALL), 6, right, F_SMALL, th.dim, 0);
}

// ================================================================== the microphone
// A helper task keeps the last 3 seconds in a ring, so a slow screen or SD card never loses sound.

// ---- the amplifier (Voice Recorder, sound of the camera videos): quiet voices come up, loud ones don't crackle
enum { AMP_AUTO, AMP_OFF, AMP_2, AMP_4, AMP_8, AMP_N };
static const char *const AMP[AMP_N] = {"Auto", "Off", "x2", "x4", "x8"};
static volatile int amp = AMP_AUTO;
static volatile bool amp_on;         // (Sound Show and the Tuner want the bare sound)
static volatile float amp_gain = 1;  // what "Auto" does now

static float soft_top(float v)       // the last bit before "too loud" gets squeezed instead of cut off
{
    float a = fabsf(v);
    if (a < 22000) return v;
    a = 22000 + 10700 * (1 - expf(-(a - 22000) / 10700));
    return v < 0 ? -a : a;
}

static volatile int amp_warm;        // samples to go until the microphone has settled
static volatile float amp_hiss;      // how loud the room is when nobody talks
static float amplify(float v)
{
    static float env, g = 4, low, hiss = 600;
    low += (v - low) * 0.027f;                       // take away the rumble under ~95 Hz (a little speaker can't play it)
    v -= low;
    if (amp == AMP_OFF) return soft_top(v);
    if (amp != AMP_AUTO) return soft_top(v * (1 << (amp - AMP_OFF)));
    float a = fabsf(v);
    env += (a - env) * (a > env ? 0.02f : 0.00007f);  // how loud is it: quick up, slowly down (~0.7 s)
    // the hiss of the room = the quietest it has been (it follows quickly down, very slowly up)
    hiss += (env - hiss) * (env < hiss ? 0.0004f : 0.000004f);
    if (amp_warm > 0) { amp_warm--; hiss = env; g = g > 4 ? 4 : g; }
    hiss = hiss < 20 ? 20 : hiss;
    bool talk = env > hiss * 2.2f && env > 60;
    float want = talk ? 15000 / env : 1000 / hiss;    // nobody talks: only so much that the hiss stays soft
    want = want > 24 ? 24 : want < 0.7f ? 0.7f : want;
    if (!talk && want > g) want = g;
    g += (want - g) * (want < g ? (talk ? 0.004f : 0.0002f) : 0.0003f);
    if (g < 1.5f && !talk) g = 1.5f;
    amp_gain = g;
    amp_hiss = hiss;
    return soft_top(v * g);
}

#define RING (RATE * 3)
static int16_t *ring;
static volatile uint32_t ring_w;     // how many samples were ever put in
static volatile bool mic_run, mic_idle = true;

static void mic_task(void *arg)
{
    static EXT_RAM_BSS_ATTR int16_t b[256 * 2];
    float dc = 0;
    int skip = RATE / 8;   // the first bit is a "pop" of the microphone switching on
    while (mic_run)
    {
        int n = sfx_mic_read(b, 256);
        if (n <= 0) { vTaskDelay(pdMS_TO_TICKS(5)); continue; }
        uint32_t w = ring_w;
        for (int i = 0; i < n; i++)
        {
            float v = b[i * 2];              // the left side (the microphone is mono)
            dc += (v - dc) * 0.005f;         // take away everything slower than ~17 Hz
            v = (v - dc) * 2.0f;
            if (amp_on) v = amplify(v);
            if (skip > 0) { skip--; v = 0; }
            ring[w % RING] = v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)v;
            w++;
        }
        ring_w = w;
    }
    mic_idle = true;
    vTaskDelete(NULL);
}

static bool mic_start(void)
{
    if (!ring) ring = heap_caps_calloc(RING, 2, MALLOC_CAP_SPIRAM);
    if (!ring || !sfx_mic_on(true)) return false;
    ring_w = 0;
    amp_warm = RATE * 3 / 4;
    mic_run = true;
    mic_idle = false;
    if (xTaskCreatePinnedToCore(mic_task, "mic", 4096, NULL, 9, NULL, 1) != pdPASS)
    {
        mic_run = false;
        mic_idle = true;
        sfx_mic_on(false);
        return false;
    }
    return true;
}

static void mic_stop(void)
{
    mic_run = false;
    while (!mic_idle) vTaskDelay(pdMS_TO_TICKS(5));
    sfx_mic_on(false);
}

// the newest n samples (false = not that many yet)
static bool mic_latest(int16_t *out, int n)
{
    uint32_t w = ring_w;
    if (w < (uint32_t)n) return false;
    for (int i = 0; i < n; i++) out[i] = ring[(w - n + i) % RING];
    return true;
}

// ---- the sound of a camera video: NAME.wav next to NAME.mjpeg (the Media Player plays them together)
static void wav_header(FILE *f, uint32_t samples);
static FILE *cam_f;
static uint32_t cam_from, cam_n;
bool micrec_start(const char *path)
{
    if (cam_f) return false;
    amp = score_load("rec_amp", AMP_AUTO);
    if (amp < 0 || amp >= AMP_N) amp = AMP_AUTO;
    amp_on = true;
    if (!mic_run && !mic_start()) return false;
    cam_f = fopen(path, "wb");
    if (!cam_f) { mic_stop(); return false; }
    setvbuf(cam_f, NULL, _IOFBF, 16 * 1024);
    wav_header(cam_f, 0);
    cam_from = ring_w;
    cam_n = 0;
    return true;
}
void micrec_poll(void)
{
    static EXT_RAM_BSS_ATTR int16_t b[1024];
    if (!cam_f) return;
    if (ring_w - cam_from > RING)                    // (too late: silence for what is gone, so the sound stays with the picture)
    {
        uint32_t lost = ring_w - cam_from - RING + 2048;
        memset(b, 0, sizeof(b));
        for (uint32_t k = 0; k < lost; k += 1024) { uint32_t m = lost - k > 1024 ? 1024 : lost - k; fwrite(b, 2, m, cam_f); cam_n += m; }
        cam_from += lost;
    }
    while (ring_w - cam_from >= 1024)
    {
        for (int i = 0; i < 1024; i++) b[i] = ring[(cam_from + i) % RING];
        fwrite(b, 2, 1024, cam_f);
        cam_from += 1024;
        cam_n += 1024;
    }
}
void micrec_stop(void)
{
    if (!cam_f) return;
    micrec_poll();
    wav_header(cam_f, cam_n);
    fclose(cam_f);
    cam_f = NULL;
    mic_stop();
    amp_on = false;
}
int micrec_level(void)                               // 0..100, for the little meter
{
    int pk = 0;
    uint32_t w = ring_w;
    for (int i = 1; i < RATE / 20 && w > (uint32_t)i; i++) { int v = abs(ring[(w - i) % RING]); if (v > pk) pk = v; }
    return pk / 328;
}

static void no_mic(void)
{
    ui_message("The microphone doesn't answer", "Restart the device and try again", HEX(0xFF6868));
    vTaskDelay(pdMS_TO_TICKS(2500));
}

// ================================================================== Voice Recorder

#define REC_DIR "/sd/recordings"
#define REC_MAX 200
#define REC_SECONDS 1800             // 30 minutes (about 80 MB)
// no SD card: one recording of 2 minutes in the memory (gone when you leave the app)
#define MEM_SECONDS 120
#define MEM_NAME "In the memory (no SD card)"
static bool mem_only;
static uint8_t *mem;
static size_t mem_len;
static FILE *rec_open(const char *path, bool write)
{
    if (!mem_only) return fopen(path, write ? "wb" : "rb");
    size_t max = 44 + MEM_SECONDS * RATE * 2 + 8192;
    if (!mem) mem = heap_caps_calloc(max, 1, MALLOC_CAP_SPIRAM);
    if (!mem || (!write && mem_len < 46)) return NULL;
    return fmemopen(mem, write ? max : mem_len, write ? "wb+" : "rb");
}
static char (*rec_names)[40];
static int rec_n;

static int cmp_new(const void *a, const void *b) { return strcasecmp((const char *)b, (const char *)a); }   // newest first

static void rec_scan(void)
{
    if (!rec_names) rec_names = heap_caps_malloc(REC_MAX * 40, MALLOC_CAP_SPIRAM);
    rec_n = 0;
    if (mem_only) { if (rec_names && mem_len > 46) strcpy(rec_names[rec_n++], MEM_NAME); return; }
    DIR *d = rec_names ? opendir(REC_DIR) : NULL;
    struct dirent *e;
    while (d && rec_n < REC_MAX && (e = readdir(d)))
    {
        const char *dot = strrchr(e->d_name, '.');
        if (e->d_name[0] != '.' && dot && !strcasecmp(dot, ".wav") && strlen(e->d_name) < 40) strcpy(rec_names[rec_n++], e->d_name);
    }
    if (d) closedir(d);
    if (rec_n) qsort(rec_names, rec_n, 40, cmp_new);
}

static void wav_header(FILE *f, uint32_t samples)
{
    uint8_t h[44] = "RIFF....WAVEfmt ";
    uint32_t riff = 36 + samples * 2, data = samples * 2;
    uint32_t fmt[5] = {16, 1 | 1 << 16, RATE, RATE * 2, 2 | 16 << 16};   // mono, 16 bit
    memcpy(h + 4, &riff, 4);
    memcpy(h + 16, fmt, 20);
    memcpy(h + 36, "data", 4);
    memcpy(h + 40, &data, 4);
    fseek(f, 0, SEEK_SET);
    fwrite(h, 1, 44, f);
    fseek(f, 0, SEEK_END);
}

// ---- playing, with funny voices
enum { FX_NORMAL, FX_CHIPMUNK, FX_GIANT, FX_ROBOT, FX_ECHO, FX_RADIO, FX_N };
static const char *const FX[FX_N] = {"Normal", "Chipmunk", "Giant", "Robot", "Echo", "Old radio"};
#define PLAY_RING (RATE * 2)
#define ECHO_LEN (RATE * 28 / 100)
static int16_t *pring, *echo;
static volatile uint32_t p_w;        // samples read from the file so far
static volatile uint32_t p_r;        // samples played so far
static volatile bool p_eof;
static volatile int p_fx, p_level;
static float p_gain = 1;             // old or quiet recordings are played louder
static float p_frac;

static void play_render(int16_t *buf, int frames)
{
    static float ph, lo1, lo2;
    static int ep;
    int fx = p_fx;
    float step = fx == FX_CHIPMUNK ? 1.6f : fx == FX_GIANT ? 0.68f : 1.0f;
    int peak = 0;
    for (int i = 0; i < frames; i++)
    {
        uint32_t r = p_r;
        float s = 0;
        if (r + 2 < p_w)
        {
            float a = pring[r % PLAY_RING], b = pring[(r + 1) % PLAY_RING];
            s = soft_top((a + (b - a) * p_frac) * p_gain);
            p_frac += step;
            while (p_frac >= 1) { p_frac -= 1; r++; }
            p_r = r;
        }
        else if (p_eof) p_r = p_w;
        if (fx == FX_ROBOT)
        {
            ph += 6.2832f * 55 / RATE;
            if (ph > 6.2832f) ph -= 6.2832f;
            s = s * (sinf(ph) > 0 ? 0.77f : -0.77f) + s * 0.3f;
        }
        else if (fx == FX_ECHO && echo)
        {
            float o = s + echo[ep] * 0.5f;
            o = o > 32767 ? 32767 : o < -32768 ? -32768 : o;
            echo[ep] = (int16_t)o;
            if (++ep >= ECHO_LEN) ep = 0;
            s = o;
        }
        else if (fx == FX_RADIO)
        {
            lo1 += (s - lo1) * 0.45f;           // not too high...
            lo2 += (lo1 - lo2) * 0.12f;         // ...and not too low
            s = (lo1 - lo2) * 3.5f;
            s = s > 9000 ? 9000 : s < -9000 ? -9000 : s;
            s += (rand() & 511) - 256;          // a little hiss
        }
        int v = s > 32767 ? 32767 : s < -32768 ? -32768 : (int)s;
        if (abs(v) > peak) peak = abs(v);
        buf[i * 2] = buf[i * 2 + 1] = (int16_t)v;
    }
    p_level = peak;
}

static FILE *play_f;
static uint32_t play_total;

static void play_fill(void)          // keep the ring full (call often)
{
    static EXT_RAM_BSS_ATTR int16_t b[1024];
    while (play_f && !p_eof && p_w - p_r < PLAY_RING - 1200)
    {
        int n = fread(b, 2, 1024, play_f);
        if (n <= 0) { p_eof = true; break; }
        uint32_t w = p_w;
        for (int i = 0; i < n; i++) pring[(w + i) % PLAY_RING] = b[i];
        p_w = w + n;
    }
}

static void play_stop(void)
{
    if (!play_f) return;
    sfx_set_render(NULL);
    vTaskDelay(pdMS_TO_TICKS(20));   // (the sound task finishes its last block)
    fclose(play_f);
    play_f = NULL;
}

static bool play_start(const char *name)
{
    play_stop();
    if (!pring) pring = heap_caps_malloc(PLAY_RING * 2, MALLOC_CAP_SPIRAM);
    if (!echo) echo = heap_caps_malloc(ECHO_LEN * 2, MALLOC_CAP_SPIRAM);
    if (!pring) return false;
    char path[80];
    snprintf(path, sizeof(path), REC_DIR "/%s", name);
    FILE *f = rec_open(path, false);
    if (!f) return false;
    uint8_t h[44];
    uint32_t rate = 0;
    uint16_t ch = 0, bits = 0;
    bool ok = fread(h, 1, 44, f) == 44 && !memcmp(h, "RIFF", 4) && !memcmp(h + 36, "data", 4);
    if (ok) { memcpy(&rate, h + 24, 4); memcpy(&ch, h + 22, 2); memcpy(&bits, h + 34, 2); }
    if (!ok || rate != RATE || ch != 1 || bits != 16) { fclose(f); return false; }   // not one of ours
    fseek(f, 0, SEEK_END);
    play_total = (ftell(f) - 44) / 2;
    // how loud is it? (a look at pieces of the whole file) Quiet ones get an extra push
    {
        static EXT_RAM_BSS_ATTR int16_t b[1024];
        long long sum = 0;
        int top = 0, n = 0;
        for (int k = 0; k < 60; k++)
        {
            fseek(f, 44 + (long)((uint64_t)play_total * k / 60) * 2, SEEK_SET);
            int m = fread(b, 2, 1024, f), pk = 0;
            for (int i = 0; i < m; i++) if (abs(b[i]) > pk) pk = abs(b[i]);
            if (pk > top) top = pk;
            if (m > 0) { sum += pk; n++; }
        }
        p_gain = amp == AMP_OFF || top < 60 ? 1 : 22000.0f / top;
        p_gain = p_gain < 1 ? 1 : p_gain > 16 ? 16 : p_gain;
        ESP_LOGI("recorder", "play %s: peak %d, average %d, gain %.1f", name, top, n ? (int)(sum / n) : 0, p_gain);
        ESP_LOGI("recorder", "hiss of the room %.0f, amplifier x%.1f", amp_hiss, amp_gain);
    }
    fseek(f, 44, SEEK_SET);
    if (echo) memset(echo, 0, ECHO_LEN * 2);
    p_w = p_r = 0;
    p_frac = 0;
    p_eof = false;
    play_f = f;
    play_fill();
    sfx_set_render(play_render);
    return true;
}

static void mmss(char *o, size_t n, uint32_t s) { snprintf(o, n, "%lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60)); }

void app_recorder(void)
{
    mem_only = !sd_mount();
    mem_len = 0;
    if (!mem_only) mkdir(REC_DIR, 0777);
    rec_scan();
    amp = score_load("rec_amp", AMP_AUTO);
    if (amp < 0 || amp >= AMP_N) amp = AMP_AUTO;
    amp_on = true;
    if (!mic_start()) { no_mic(); return; }
    const uint16_t RED = HEX(0xFF4D5E);
    static uint8_t wave[300];
    memset(wave, 0, sizeof(wave));
    int wave_at = 0, sel = 0, top = 0;       // row 0 = "new recording"
    FILE *rf = NULL;                         // recording now
    char rname[40] = "";
    uint32_t rec_from = 0, rec_done = 0, last_fix = 0, seen = 0;
    static EXT_RAM_BSS_ATTR int16_t chunk[2048];
    int tx, ty;
    char msg[48] = "";
    int64_t msg_until = 0;
    while (touch_tap(&tx, &ty)) {}
    while (pad_char()) {}
    while (1)
    {
        // ---- the recording: everything new from the ring goes to the card
        bool stop_rec = false;
        if (rf)
        {
            if (ring_w - rec_from > RING) rec_from = ring_w - RING + 1024;   // (the card was away for 3 seconds)
            while (ring_w - rec_from >= 2048)
            {
                for (int i = 0; i < 2048; i++) chunk[i] = ring[(rec_from + i) % RING];
                if (fwrite(chunk, 2, 2048, rf) != 2048)
                {
                    snprintf(msg, sizeof(msg), "The SD card is full?");
                    msg_until = millis() + 3000;
                    stop_rec = true;
                    break;
                }
                rec_from += 2048;
                rec_done += 2048;
            }
            if (rec_done - last_fix > RATE * 10)   // every 10 s: finish the file so far (a pulled plug only loses the last bit)
            {
                wav_header(rf, rec_done);
                fflush(rf);
                if (!mem_only) fsync(fileno(rf));
                last_fix = rec_done;
            }
            if (rec_done > (uint32_t)RATE * (mem_only ? MEM_SECONDS : REC_SECONDS)) stop_rec = true;
        }
        bool playing = play_f != NULL;
        if (playing)
        {
            play_fill();
            if (p_eof && p_r + 2 >= p_w) { play_stop(); playing = false; }
        }

        // ---- the wave: one line for every 1/30 s
        int64_t now = millis();
        uint32_t w = ring_w;
        if (w - seen > RATE) seen = w > RATE ? w - RATE : 0;
        while (w - seen >= RATE / 30)
        {
            int pk = 0;
            for (int i = 0; i < RATE / 30; i++) { int v = abs(ring[(seen + i) % RING]); if (v > pk) pk = v; }
            seen += RATE / 30;
            if (playing) pk = p_level;
            float l = pk > 60 ? (log10f(pk / 32768.0f) * 20 + 54) / 54 : 0;   // the ear hears in steps too
            wave[wave_at] = l < 0 ? 0 : l > 1 ? 34 : (uint8_t)(l * 34);
            wave_at = (wave_at + 1) % 300;
        }

        // ---- draw
        gfx_clear(th.bg);
        char s[64], t1[16], t2[16];
        header("RECORDER", RED, NULL);
        {
            // the amplifier (key 1, or tap)
            if (amp == AMP_AUTO) snprintf(s, sizeof(s), "1: Amp auto x%.0f", amp_gain < 1 ? 1 : amp_gain);
            else snprintf(s, sizeof(s), "1: Amp %s", AMP[amp]);
            int aw = gfx_text_width(s, F_SMALL) + 16;
            gfx_round_rect(SCREEN_W - 6 - aw, 2, aw, 19, 9, amp == AMP_OFF ? th.card2 : th.accent);
            gfx_text(SCREEN_W + 2 - aw, 4, s, F_SMALL, amp == AMP_OFF ? th.muted : th.on_accent, 0);
        }
        gfx_round_rect(6, 32, 308, 80, 10, th.card2);
        uint16_t wc = rf ? RED : playing ? th.accent : th.dim;
        for (int i = 0; i < 300; i++)
        {
            int h = wave[(wave_at + i) % 300];
            if (i % 3 != 2) gfx_rect(10 + i, 66 - h, 1, h * 2 + 1, wc);
        }
        if (rf)
        {
            mmss(t1, sizeof(t1), rec_done / RATE);
            if (now / 500 % 2) gfx_circle(20, 102, 4, RED);
            snprintf(s, sizeof(s), "%s   %s", t1, rname);
        }
        else if (playing)
        {
            mmss(t1, sizeof(t1), p_r / RATE);
            mmss(t2, sizeof(t2), play_total / RATE);
            snprintf(s, sizeof(s), "%s / %s   %s", t1, t2, FX[p_fx]);
            gfx_rect(10, 109, 300, 2, th.dim);
            gfx_rect(10, 109, play_total ? (int)(300ULL * p_r / play_total) : 0, 2, th.accent);
        }
        else if (now < msg_until) snprintf(s, sizeof(s), "%s", msg);
        else snprintf(s, sizeof(s), mem_only ? "No SD card: 2 minutes, gone when you leave" : "The microphone is listening");
        gfx_text(30, 94, s, F_SMALL, th.bright, 280);

        const int ROWS = 4, Y0 = 116, RH = 24;
        if (sel < top) top = sel;
        if (sel >= top + ROWS) top = sel - ROWS + 1;
        for (int k = 0; k < ROWS && top + k <= rec_n; k++)
        {
            int i = top + k, y = Y0 + k * RH;
            if (i == sel) gfx_round_rect(6, y, 308, RH - 2, 8, th.card2);
            if (i == 0)
            {
                gfx_circle(22, y + 11, 7, RED);
                if (rf) gfx_rect(19, y + 8, 6, 6, HEX(0xFFFFFF));
                gfx_text(38, y + 4, rf ? "Stop recording" : "New recording", F_BOLD, th.bright, 0);
            }
            else
            {
                gfx_triangle(18, y + 6, 18, y + 16, 27, y + 11, i == sel ? th.accent : th.dim);
                gfx_text(38, y + 4, rec_names[i - 1], F_NORMAL, th.bright, 260);
            }
        }
        // the voices
        for (int k = 0; k < FX_N; k++)
        {
            int x = 4 + k * 52;
            gfx_round_rect(x, 216, 50, 20, 7, k == p_fx ? th.accent : th.card2);
            gfx_text_center(x + 25, 219, k == FX_CHIPMUNK ? "Chip" : k == FX_RADIO ? "Radio" : FX[k], F_SMALL, k == p_fx ? th.on_accent : th.muted);
        }
        lcd_flush();

        // ---- buttons + touch
        input_event_t ev = mic_input();
        bool go = false, next_amp = false;
        for (int c; (c = pad_char());) if (c == '1') next_amp = true;
        if (touch_tap(&tx, &ty))
        {
            if (ty >= 212) { int k = (tx - 4) / 52; if (k >= 0 && k < FX_N) p_fx = k; }
            else if (ty >= Y0)
            {
                int r = (ty - Y0) / RH;
                if (r < ROWS && top + r <= rec_n) { if (!rf) sel = top + r; go = true; }
            }
            else if (ty < 26 && tx > 160) next_amp = true;
            else if (ty < 26) ev = EV_STOP;
            else if (rf || playing) go = true;
        }
        if (next_amp)
        {
            amp = (amp + 1) % AMP_N;
            score_save("rec_amp", amp);
            snprintf(msg, sizeof(msg), amp == AMP_AUTO ? "Amplifier: as much as it needs" : amp == AMP_OFF ? "Amplifier: off" : "Amplifier: %s louder", AMP[amp]);
            msg_until = now + 2000;
        }
        if (ev == EV_SELECT) go = true;
        if (ev == EV_OPTION) p_fx = (p_fx + 1) % FX_N;
        if (!rf && ev == EV_UP) sel = sel ? sel - 1 : rec_n;
        if (!rf && ev == EV_DOWN) sel = sel < rec_n ? sel + 1 : 0;
        if (rf && (go || ev == EV_STOP)) { stop_rec = true; go = false; ev = EV_NONE; }
        if (playing && (go || ev == EV_STOP)) { play_stop(); go = false; ev = EV_NONE; }
        if (stop_rec && rf)
        {
            wav_header(rf, rec_done);
            fclose(rf);
            rf = NULL;
            if (mem_only) mem_len = 44 + rec_done * 2;
            snprintf(msg, sizeof(msg), "Saved: %s", mem_only ? "in the memory" : rname);
            msg_until = now + 3000;
            rec_scan();
            sel = rec_n ? 1 : 0;     // ready to listen to it
        }
        if (go && sel == 0)
        {
            int num = 1;
            for (int i = 0; i < rec_n; i++) { int v; if (sscanf(rec_names[i], "REC_%d", &v) == 1 && v >= num) num = v + 1; }
            char path[80];
            snprintf(rname, sizeof(rname), "REC_%04d.wav", num);
            snprintf(path, sizeof(path), REC_DIR "/%s", rname);
            struct stat st;
            rf = !mem_only && stat(path, &st) == 0 ? NULL : rec_open(path, true);   // (never over an existing file)
            if (rf)
            {
                setvbuf(rf, NULL, _IOFBF, 16 * 1024);
                wav_header(rf, 0);
                rec_from = ring_w;
                rec_done = last_fix = 0;
            }
            else { snprintf(msg, sizeof(msg), mem_only ? "Not enough memory" : "Can't write on the SD card"); msg_until = now + 3000; }
        }
        else if (go && !play_start(rec_names[sel - 1]))
        {
            snprintf(msg, sizeof(msg), "Can't play this one here");
            msg_until = now + 3000;
        }
        if (ev == EV_STOP) break;
    }
    if (rf) { wav_header(rf, rec_done); fclose(rf); }
    play_stop();
    mic_stop();
    amp_on = false;
    free(mem);
    mem = NULL;
}

// ================================================================== Sound Show

#define FFT_N 1024
static float *fr, *fi, *win;

static void fft(void)                // how much of every tone there is in fr (the answer is in fr + fi)
{
    for (int i = 1, j = 0; i < FFT_N; i++)
    {
        int bit = FFT_N >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { float t = fr[i]; fr[i] = fr[j]; fr[j] = t; t = fi[i]; fi[i] = fi[j]; fi[j] = t; }
    }
    for (int len = 2; len <= FFT_N; len <<= 1)
    {
        float ang = -6.2831853f / len, wr = cosf(ang), wi = sinf(ang);
        for (int i = 0; i < FFT_N; i += len)
        {
            float cr = 1, ci = 0;
            for (int k = 0; k < len / 2; k++)
            {
                int a = i + k, b = a + len / 2;
                float xr = fr[b] * cr - fi[b] * ci, xi = fr[b] * ci + fi[b] * cr;
                fr[b] = fr[a] - xr;
                fi[b] = fi[a] - xi;
                fr[a] += xr;
                fi[a] += xi;
                float n = cr * wr - ci * wi;
                ci = cr * wi + ci * wr;
                cr = n;
            }
        }
    }
}

static uint16_t rainbow(float h, float v)   // h 0..1 around the rainbow, v 0..1 brightness
{
    h = (h - floorf(h)) * 6;
    float x = 1 - fabsf(fmodf(h, 2) - 1), r = 0, g = 0, b = 0;
    if (h < 1) { r = 1; g = x; }
    else if (h < 2) { r = x; g = 1; }
    else if (h < 3) { g = 1; b = x; }
    else if (h < 4) { g = x; b = 1; }
    else if (h < 5) { r = x; b = 1; }
    else { r = 1; b = x; }
    if (v > 1) v = 1;
    int R = r * v * 255, G = g * v * 255, B = b * v * 255;
    return HEX(R << 16 | G << 8 | B);
}

#define BARS 40
#define FALL_H 200
void app_soundshow(void)
{
    static const char *const STYLE[] = {"Bars", "Mirror", "Sun", "Waterfall", "Wave", "Stars"};
    enum { S_BARS, S_MIRROR, S_SUN, S_FALL, S_WAVE, S_STARS, S_N };
    if (!fr) fr = heap_caps_malloc(FFT_N * 4, MALLOC_CAP_INTERNAL);
    if (!fi) fi = heap_caps_malloc(FFT_N * 4, MALLOC_CAP_INTERNAL);
    if (!win)
    {
        win = heap_caps_malloc(FFT_N * 4, MALLOC_CAP_INTERNAL);
        if (win) for (int i = 0; i < FFT_N; i++) win[i] = 0.5f - 0.5f * cosf(6.2831853f * i / (FFT_N - 1));
    }
    static EXT_RAM_BSS_ATTR int16_t smp[FFT_N];
    static float bar[BARS], cap[BARS], vy[BARS];
    uint8_t *fall = heap_caps_calloc(SCREEN_W, FALL_H, MALLOC_CAP_SPIRAM);   // the waterfall: the last 200 moments
    static EXT_RAM_BSS_ATTR struct { float x, y, z; } star[90];
    for (int i = 0; i < 90; i++) { star[i].x = rnd(400) - 200; star[i].y = rnd(300) - 150; star[i].z = 20 + rnd(200); }
    if (!fr || !fi || !win || !fall || !mic_start()) { free(fall); no_mic(); return; }
    int style = score_load("show_style", 0), fall_at = 0, tx, ty;
    if (style < 0 || style >= S_N) style = 0;
    float gain = 1, hue = 0, beat = 0, bass_avg = 0;
    int64_t hint = millis() + 3500, t_last = millis();
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        int64_t now = millis();
        float dt = (now - t_last) / 1000.0f;
        t_last = now;
        if (dt > 0.2f) dt = 0.2f;
        hue += dt * 0.04f;
        if (mic_latest(smp, FFT_N))
        {
            for (int i = 0; i < FFT_N; i++) { fr[i] = smp[i] * win[i] / 32768.0f; fi[i] = 0; }
            fft();
            float top = 0;
            for (int b = 0; b < BARS; b++)
            {
                // the bars go up in steps like notes do: from 60 Hz to 9000 Hz
                float f0 = 60 * powf(150, (float)b / BARS), f1 = 60 * powf(150, (float)(b + 1) / BARS);
                int k0 = (int)(f0 * FFT_N / RATE), k1 = (int)(f1 * FFT_N / RATE);
                if (k0 < 1) k0 = 1;
                if (k1 < k0) k1 = k0;
                float m = 0;
                for (int k = k0; k <= k1 && k < FFT_N / 2; k++) { float p = fr[k] * fr[k] + fi[k] * fi[k]; if (p > m) m = p; }
                float db = (10 * log10f(m + 1e-9f) + 22 + b * 0.35f) / 52;   // (high tones are weaker: help them a bit)
                if (db > top) top = db;
                db *= gain;
                db = db < 0 ? 0 : db > 1 ? 1 : db;
                bar[b] = db > bar[b] ? db : bar[b] + (db - bar[b]) * fminf(1, dt * 9);   // fast up, slowly down
                if (bar[b] >= cap[b]) { cap[b] = bar[b]; vy[b] = 0; }
                else { vy[b] += dt * 1.6f; cap[b] -= vy[b] * dt; if (cap[b] < 0) cap[b] = 0; }
            }
            // quiet music: turn it up slowly, loud: down
            if (top > 0.12f) gain += (0.95f / top - gain) * dt * 0.6f;
            gain = gain < 0.7f ? 0.7f : gain > 2.2f ? 2.2f : gain;
            float bass = (bar[1] + bar[2] + bar[3] + bar[4] + bar[5]) / 5;
            if (bass > bass_avg * 1.35f && bass > 0.3f) beat = 1;
            bass_avg += (bass - bass_avg) * dt * 3;
        }
        beat *= expf(-dt * 6);

        gfx_clear(0);
        if (style == S_BARS)
            for (int b = 0; b < BARS; b++)
            {
                int h = (int)(bar[b] * 196), x = b * 8 + 1;
                for (int y = 0; y < h; y += 6) gfx_rect(x, 230 - y, 6, 4, rainbow(0.36f - 0.36f * y / 196, 1));
                gfx_rect(x, 230 - (int)(cap[b] * 196) - 4, 6, 2, HEX(0xFFFFFF));
            }
        else if (style == S_MIRROR)
            for (int b = 0; b < BARS; b++)
            {
                int h = (int)(bar[b] * 108) + 1;
                uint16_t c = rainbow(hue + b * 0.012f, 1);
                gfx_rect(160 + b * 4, 120 - h, 3, h * 2, c);
                gfx_rect(157 - b * 4, 120 - h, 3, h * 2, c);
            }
        else if (style == S_SUN)
        {
            float r0 = 34 + beat * 12;
            for (int b = 0; b < BARS * 2; b++)
            {
                int q = b < BARS ? b : BARS * 2 - 1 - b;
                float a = b * 6.2831853f / (BARS * 2) - 1.5708f + hue * 2;
                float ca = cosf(a), sa = sinf(a), r1 = r0 + 4 + bar[q] * 78;
                uint16_t c = rainbow(hue + q * 0.012f, 1);
                gfx_line(160 + ca * (r0 + 3) * 1.15f, 120 + sa * (r0 + 3), 160 + ca * r1 * 1.15f, 120 + sa * r1, 3, c);
            }
            gfx_circle(160, 120, (int)r0, rainbow(hue + 0.5f, 0.35f + beat * 0.6f));
            gfx_circle(160, 120, (int)r0 - 5, rainbow(hue + 0.55f, 0.2f + beat * 0.5f));
        }
        else if (style == S_FALL)
        {
            for (int x = 0; x < SCREEN_W; x++)
            {
                float p = x * (BARS - 1.001f) / SCREEN_W;
                int b = (int)p;
                fall[fall_at * SCREEN_W + x] = (uint8_t)((bar[b] + (bar[b + 1] - bar[b]) * (p - b)) * 63);
            }
            uint16_t heat[64];
            for (int i = 0; i < 64; i++) heat[i] = rainbow(0.72f - 0.72f * i / 63, i < 20 ? i / 20.0f : 1);
            for (int y = 0; y < FALL_H; y++)
            {
                // neighbors with the same color go in one go
                const uint8_t *l = fall + ((fall_at - y + FALL_H) % FALL_H) * SCREEN_W;
                for (int x = 0; x < SCREEN_W;)
                {
                    int e = x + 1;
                    while (e < SCREEN_W && l[e] == l[x]) e++;
                    if (l[x]) gfx_rect(x, 30 + y, e - x, 1, heat[l[x]]);
                    x = e;
                }
            }
            fall_at = (fall_at + 1) % FALL_H;
        }
        else if (style == S_WAVE)
        {
            int st = 0;   // start where the wave goes up through the middle: the picture stands still
            for (int i = 1; i < FFT_N - SCREEN_W; i++) if (smp[i - 1] < 0 && smp[i] >= 0) { st = i; break; }
            int py = 120;
            for (int x = 0; x < SCREEN_W; x++)
            {
                int v = (int)(smp[st + x] * gain * 100 / 12000);
                int y = 120 - (v > 105 ? 105 : v < -105 ? -105 : v);
                if (!x) py = y;
                gfx_rect(x, y < py ? y : py, 2, abs(y - py) + 2, rainbow(hue + x / 640.0f, 1));
                py = y;
            }
        }
        else
            for (int i = 0; i < 90; i++)
            {
                star[i].z -= dt * (30 + bass_avg * 160 + beat * 260);
                if (star[i].z < 8) { star[i].x = rnd(400) - 200; star[i].y = rnd(300) - 150; star[i].z = 220; }
                int x = 160 + (int)(star[i].x * 60 / star[i].z), y = 120 + (int)(star[i].y * 60 / star[i].z);
                int r = (int)((1 + bar[i % BARS] * 7) * 40 / star[i].z) + 1;
                if (x > 0 && x < 319 && y > 0 && y < 239)
                    gfx_circle(x, y, r > 14 ? 14 : r, rainbow(hue + (i % BARS) * 0.02f, 0.35f + 0.65f * (220 - star[i].z) / 212));
            }
        if (now < hint)
        {
            const char *t = "left / right = other look   B = back";
            gfx_text(8, 6, STYLE[style], F_BOLD, HEX(0xFFFFFF), 0);
            gfx_text(312 - gfx_text_width(t, F_SMALL), 8, t, F_SMALL, HEX(0x9AA8B8), 0);
        }
        lcd_flush();
        input_event_t ev = mic_input();
        int go = ev == EV_RIGHT || ev == EV_SELECT || ev == EV_OPTION ? 1 : ev == EV_LEFT ? S_N - 1 : 0;
        if (touch_tap(&tx, &ty)) go = tx < 100 ? S_N - 1 : 1;
        if (go) { style = (style + go) % S_N; score_save("show_style", style); hint = now + 2500; }
        if (ev == EV_STOP) break;
    }
    mic_stop();
    free(fall);
}

// ================================================================== Tuner

// The tone in d[0..n) in Hz, 0 = no clear tone. It looks for the shift that makes the wave fit on itself best ("YIN").
#define LAG_MAX 900                  // 22050 / 900 = 24 Hz, lower than the lowest bass string
static float find_pitch(const int16_t *d, int n)
{
    const int W = n - LAG_MAX;
    static EXT_RAM_BSS_ATTR float diff[LAG_MAX];
    float run = 0;
    diff[0] = 1;
    for (int lag = 1; lag < LAG_MAX; lag++)
    {
        float s = 0;
        for (int i = 0; i < W; i += 2) { float x = d[i] - d[i + lag]; s += x * x; }
        run += s;
        diff[lag] = run > 0 ? s * lag / run : 1;
    }
    int best = 0;
    for (int lag = 14; lag + 2 < LAG_MAX; lag++)
        if (diff[lag] < 0.14f)
        {
            while (lag + 2 < LAG_MAX && diff[lag + 1] < diff[lag]) lag++;   // to the bottom of the dip
            best = lag;
            break;
        }
    if (!best) return 0;
    float a = diff[best - 1], b = diff[best], c = diff[best + 1], den = a - 2 * b + c;
    return RATE / (best + (den > 0 ? (a - c) / (2 * den) : 0));   // (the real dip is in between two samples)
}

#define TUNE_N 2048
void app_tuner(void)
{
    static const char *const NOTE[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    static const struct { const char *name; int n; uint8_t s[6]; } INS[] = {
        {"All notes", 0, {0}}, {"Guitar", 6, {40, 45, 50, 55, 59, 64}}, {"Ukulele", 4, {67, 60, 64, 69}},
        {"Bass", 4, {28, 33, 38, 43}}, {"Violin", 4, {55, 62, 69, 76}},
    };
    if (!mic_start()) { no_mic(); return; }
    int ins = score_load("tuner_ins", 1), tx, ty;
    if (ins < 0 || ins > 4) ins = 1;
    static EXT_RAM_BSS_ATTR int16_t d[TUNE_N];
    float hist[5] = {0}, cents = 0, shown = 0, hz = 0;
    int hn = 0, note = -1;
    int64_t heard = -10000, good = 0, said = 0;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        int64_t now = millis();
        if (mic_latest(d, TUNE_N))
        {
            int pk = 0;
            for (int i = 0; i < TUNE_N; i += 2) if (abs(d[i]) > pk) pk = abs(d[i]);
            float f = pk > 250 ? find_pitch(d, TUNE_N) : 0;
            if (f > 25 && f < 1500)
            {
                // the middle one of the last 5: one wrong guess doesn't show
                if (now - heard > 500) hn = 0;
                if (hn == 5) { memmove(hist, hist + 1, 4 * sizeof(float)); hn = 4; }
                hist[hn++] = f;
                float so[5];
                memcpy(so, hist, sizeof(so));
                for (int i = 0; i < hn; i++) for (int j = i + 1; j < hn; j++) if (so[j] < so[i]) { float t = so[i]; so[i] = so[j]; so[j] = t; }
                hz = so[hn / 2];
                heard = now;
                float m = 69 + 12 * log2f(hz / 440.0f);
                note = (int)lroundf(m);
                if (INS[ins].n)      // the string that is closest
                {
                    int b = INS[ins].s[0];
                    for (int i = 1; i < INS[ins].n; i++) if (fabsf(m - INS[ins].s[i]) < fabsf(m - b)) b = INS[ins].s[i];
                    note = b;
                }
                cents = (m - note) * 100;
                if (now - said > 500) { printf("tuner: %.1f Hz = %s%d %+.0f cents (loudest %d)\n", hz, NOTE[note % 12], note / 12 - 1, cents, pk); said = now; }
            }
        }
        bool on = now - heard < 1500 && note >= 0;
        float c = cents > 50 ? 50 : cents < -50 ? -50 : cents;
        shown += ((on ? c : 0) - shown) * 0.35f;
        bool ok = on && fabsf(cents) < 5;
        if (!ok) good = now;

        gfx_clear(th.bg);
        const uint16_t GREEN = HEX(0x3DDC84), COL = HEX(0x5AA9FF);
        header("TUNER", COL, "left / right = instrument");
        for (int k = 0; k < 5; k++)
        {
            gfx_round_rect(4 + k * 63, 30, 60, 20, 7, k == ins ? th.accent : th.card2);
            gfx_text_center(34 + k * 63, 33, INS[k].name, F_SMALL, k == ins ? th.on_accent : th.muted);
        }
        // the note, big
        char s[32];
        uint16_t nc = !on ? th.dim : ok ? GREEN : th.bright;
        const char *nn = on ? NOTE[note % 12] : "-";
        gfx_text_big(160 - gfx_text_width(nn, F_BOLD) * 3 / 2, 60, nn, F_BOLD, nc, 3);
        if (on)
        {
            snprintf(s, sizeof(s), "%d", note / 12 - 1);
            gfx_text(160 + gfx_text_width(nn, F_BOLD) * 3 / 2 + 4, 88, s, F_BOLD, th.muted, 0);
            snprintf(s, sizeof(s), "%.1f Hz", hz);
            gfx_text(312 - gfx_text_width(s, F_NORMAL), 62, s, F_NORMAL, th.muted, 0);
        }
        // the needle: 50 cents (half a note) to both sides
        for (int k = -50; k <= 50; k += 5)
        {
            float a = k * 0.0186f;
            int r = k % 25 ? 120 : 112;
            gfx_line(160 + sinf(a) * r, 246 - cosf(a) * r, 160 + sinf(a) * 128, 246 - cosf(a) * 128, 2, abs(k) <= 5 ? GREEN : th.dim);
        }
        float a = shown * 0.0186f;
        gfx_line(160 + sinf(a) * 78, 246 - cosf(a) * 78, 160 + sinf(a) * 109, 246 - cosf(a) * 109, 3, ok ? GREEN : on ? HEX(0xFFB454) : th.dim);
        const char *say = !on ? "Play one note close to the board" : ok ? (now - good > 600 ? "Perfect!" : "Good...")
                        : cents < 0 ? "Too low: tighten the string" : "Too high: loosen the string";
        gfx_text_center(160, INS[ins].n ? 186 : 208, say, F_BOLD_S, !on ? th.muted : ok ? GREEN : HEX(0xFFB454));
        for (int k = 0; k < INS[ins].n; k++)
        {
            int x = 160 - INS[ins].n * 20 + k * 40 + 20;
            bool cur = on && note == INS[ins].s[k];
            gfx_circle(x, 222, 13, cur ? (ok ? GREEN : th.accent) : th.card2);
            gfx_text_center(x, 214, NOTE[INS[ins].s[k] % 12], F_BOLD_S, cur ? th.on_accent : th.muted);
        }
        lcd_flush();

        input_event_t ev = mic_input();
        int was = ins;
        if (ev == EV_RIGHT || ev == EV_SELECT || ev == EV_OPTION) ins = (ins + 1) % 5;
        if (ev == EV_LEFT) ins = (ins + 4) % 5;
        if (touch_tap(&tx, &ty) && ty > 26 && ty < 54 && tx / 64 < 5) ins = tx / 64;
        if (was != ins) score_save("tuner_ins", ins);
        if (ev == EV_STOP) break;
    }
    mic_stop();
}
#endif

// ================================================================== for other apps (Loud Bird, Room Monitor)
#if CONFIG_IDF_TARGET_ESP32P4
bool room_mic_start(void) { return mic_start(); }
void room_mic_stop(void) { mic_stop(); }

float room_mic_db(void)          // how loud the last 1/40 second was, in dB (0 = the loudest the microphone can do)
{
    static EXT_RAM_BSS_ATTR int16_t b[512];
    if (!mic_latest(b, 512)) return -70;
    float e = 0;
    for (int i = 0; i < 512; i++) e += (float)b[i] * b[i];
    return 10 * log10f(e / 512 / (32768.0f * 32768.0f) + 1e-9f);
}
#endif
