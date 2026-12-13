// Test mode over the USB cable: see devtest.h
#include "devtest.h"
#include <stdio.h>
#include <string.h>
#include "driver/uart.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#if __has_include("driver/usb_serial_jtag.h") && !CONFIG_IDF_TARGET_ESP32P4   // (on the P4 its pins are buttons)
#include "driver/usb_serial_jtag.h"
#define HAVE_USB_JTAG 1
#endif

// the top bar (common/topbar.c) shows in the screenshots too (NULL in programs without it, like DOOM)
extern bool topbar_overlay_begin(void) __attribute__((weak));
extern void topbar_overlay_end(void) __attribute__((weak));

#define PORT UART_NUM_0

static const uint16_t *scr;
static int scr_w, scr_h;
static bool scr_swapped;
static uint32_t held;
static int64_t held_until;
static volatile bool active;

bool devtest_active(void) { return active; }

void devtest_set_screen(const uint16_t *pixels, int w, int h, bool swapped)
{
    scr = pixels;
    scr_w = w;
    scr_h = h;
    scr_swapped = swapped;
}

// ------------------------------------------------------------------ the picture
// Format (one text line each, so log lines from other tasks can't break it):
//   @SHOT <w> <h>         then lines "@D<base64>" of run-length data: [count][pixel lo][pixel hi]
//   @END <bytes>
static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static uint8_t raw[96];
static int raw_n;
static long total;
static long line_px, next_px;   // pixel number where this line's runs start

// "@D<first pixel>,<checksum>:<base64>": a line that gets damaged by another log line is thrown away
// by the PC, and the next line still lands at the right place (a small gap instead of a shifted picture)
static void flush_raw(void)
{
    if (!raw_n) return;
    char line[40 + 128 + 2];
    unsigned sum = 0;
    for (int i = 0; i < raw_n; i++) sum = (sum * 31 + raw[i]) & 0xFFFF;
    int o = sprintf(line, "@D%ld,%u:", line_px, sum);
    for (int i = 0; i < raw_n; i += 3)
    {
        uint32_t v = raw[i] << 16 | (i + 1 < raw_n ? raw[i + 1] << 8 : 0) | (i + 2 < raw_n ? raw[i + 2] : 0);
        line[o++] = b64[(v >> 18) & 63];
        line[o++] = b64[(v >> 12) & 63];
        line[o++] = i + 1 < raw_n ? b64[(v >> 6) & 63] : '=';
        line[o++] = i + 2 < raw_n ? b64[v & 63] : '=';
    }
    line[o++] = '\n';
    line[o] = 0;
    fputs(line, stdout);
    static int lines;
    if (++lines % 8 == 0) vTaskDelay(1);   // a big picture takes seconds over the serial port: let the others run
    total += raw_n;
    raw_n = 0;
    line_px = next_px;
}

static void put_run(int count, uint16_t px)
{
    next_px += count;
    raw[raw_n++] = count;
    raw[raw_n++] = px & 0xFF;
    raw[raw_n++] = px >> 8;
    if (raw_n >= 96) flush_raw();
}

static void send_screen_inner(int step);
static void send_screen(int step)
{
    bool bar = topbar_overlay_begin && topbar_overlay_begin();
    send_screen_inner(step);
    if (bar && topbar_overlay_end) topbar_overlay_end();
}

static void send_screen_inner(int step)
{
    if (!scr)
    {
        printf("@NOSCREEN\n");
        return;
    }
    int w = scr_w / step, h = scr_h / step;
    total = 0;
    raw_n = 0;
    line_px = next_px = 0;
    printf("\n@SHOT %d %d\n", w, h);
    int run = 0;
    uint16_t last = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
        {
            uint16_t p = scr[(y * step) * scr_w + x * step];
            if (scr_swapped) p = (p >> 8) | (p << 8);
            if (run && (p != last || run == 255))
            {
                put_run(run, last);
                run = 0;
            }
            last = p;
            run++;
        }
    if (run) put_run(run, last);
    flush_raw();
    printf("@END %ld\n", total);
    fflush(stdout);
}

// ------------------------------------------------------------------ the sound ("%")
// Lines: "@WAV <rate> <samples>", "@A<first sample>,<checksum>:<base64 of 16-bit mono>", "@WEND"
#include "esp_heap_caps.h"
#define REC_SECONDS 2
static int16_t *rec;
static volatile int rec_len, rec_max, rec_rate;   // rec_max > 0 = recording
static volatile bool rec_ready;

void devtest_audio(const int16_t *stereo, int frames, int rate)
{
    if (rec_max <= 0 || rec_ready || !rec) return;
    rec_rate = rate / 2;
    for (int i = 0; i + 1 < frames && rec_len < rec_max; i += 2)
        rec[rec_len++] = (int16_t)(((int)stereo[i * 2] + stereo[i * 2 + 2]) / 2);   // left, 2 frames -> 1
    if (rec_len >= rec_max) rec_ready = true;
}

static void start_recording(void)
{
    if (!rec) rec = heap_caps_malloc(24000 * REC_SECONDS * 2, MALLOC_CAP_SPIRAM);
    if (!rec) { printf("@NOAUDIO\n"); return; }
    rec_len = 0;
    rec_ready = false;
    rec_max = 11025 * REC_SECONDS;
    printf("test: recording %d s of sound\n", REC_SECONDS);
}

static void send_recording(void)
{
    printf("\n@WAV %d %d\n", rec_rate, rec_len);
    for (int i = 0; i < rec_len; i += 48)
    {
        int n = rec_len - i > 48 ? 48 : rec_len - i;
        const uint8_t *b = (const uint8_t *)(rec + i);
        int bytes = n * 2;
        unsigned sum = 0;
        for (int k = 0; k < bytes; k++) sum = (sum * 31 + b[k]) & 0xFFFF;
        char line[32 + 132];
        int o = sprintf(line, "@A%d,%u:", i, sum);
        for (int k = 0; k < bytes; k += 3)
        {
            uint32_t v = b[k] << 16 | (k + 1 < bytes ? b[k + 1] << 8 : 0) | (k + 2 < bytes ? b[k + 2] : 0);
            line[o++] = b64[(v >> 18) & 63];
            line[o++] = b64[(v >> 12) & 63];
            line[o++] = k + 1 < bytes ? b64[(v >> 6) & 63] : '=';
            line[o++] = k + 2 < bytes ? b64[v & 63] : '=';
        }
        line[o++] = '\n';
        line[o] = 0;
        fputs(line, stdout);
    }
    printf("@WEND\n");
    fflush(stdout);
    rec_max = 0;
    rec_ready = false;
}

// ------------------------------------------------------------------ the buttons
static void press(uint32_t buttons, int ms)
{
    held = buttons;
    held_until = esp_timer_get_time() + ms * 1000LL;
}

uint32_t devtest_keys(void)
{
    static bool ready;
    static int code = -1;
    if (!ready)
    {
        ready = true;
        if (!uart_is_driver_installed(PORT))
            uart_driver_install(PORT, 256, 0, 0, NULL, 0);
#ifdef HAVE_USB_JTAG
        // the ESP32-S3's own USB port works too (when the cable is in that one)
        usb_serial_jtag_driver_config_t uc = {.rx_buffer_size = 256, .tx_buffer_size = 256};
        usb_serial_jtag_driver_install(&uc);
#endif
    }
    uint8_t c;
    while (uart_read_bytes(PORT, &c, 1, 0) == 1
#ifdef HAVE_USB_JTAG
           || usb_serial_jtag_read_bytes(&c, 1, 0) == 1
#endif
    )
    {
        active = true;
        if (c == '#') { code = 0; continue; }
        if (code >= 0)
        {
            int v = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10
                  : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
            if (v >= 0) { code = (code << 4) | v; continue; }
            press(code, 150);   // end of the code (space, enter...): press those buttons
            printf("test buttons #%04X\n", (unsigned)code);
            code = -1;
            continue;
        }
        if (c == '!' || c == '$') { send_screen(c == '!' ? 2 : 1); continue; }
        if (c == '%') { start_recording(); continue; }
        static const char letters[] = "urdlsmoabxy";
        static const uint32_t bits[] = {TB_UP, TB_RIGHT, TB_DOWN, TB_LEFT, TB_SELECT, TB_START, TB_OPTION,
                                        TB_STOP, TB_B, TB_CLICK, TB_A};
        bool hold = c >= 'A' && c <= 'Z';
        const char *p = c ? strchr(letters, hold ? c + 32 : c) : NULL;
        if (!p) continue;
        press(bits[p - letters], hold ? 1000 : 150);
        printf("test key '%c'\n", c);
    }
    if (rec_ready)
        send_recording();
    if (held && esp_timer_get_time() > held_until)
        held = 0;
    return held;
}

void devtest_real(uint32_t buttons)
{
    static uint32_t last;
    if (buttons != last)
    {
        printf("buttons #%04X\n", (unsigned)buttons);
        last = buttons;
    }
}
