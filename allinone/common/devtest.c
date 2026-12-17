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
extern void devtest_open(const char *name) __attribute__((weak));   // common/appcat.c (only in some programs)
static void send_screen(int step)
{
    bool bar = topbar_overlay_begin && topbar_overlay_begin();
    // a full picture goes over the cable 13 x faster: the PC switches along when it reads this line
    bool fast = step == 1 && uart_is_driver_installed(PORT) && CONFIG_ESP_CONSOLE_UART_NUM == 0;
    if (fast)
    {
        printf("\n@BAUD 1500000\n");
        fflush(stdout);
        uart_wait_tx_idle_polling(PORT);
        uart_set_baudrate(PORT, 1500000);
        uart_flush_input(PORT);
        uint8_t go;
        uart_read_bytes(PORT, &go, 1, pdMS_TO_TICKS(1000));   // the PC sends a character when it has switched too
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    send_screen_inner(step);
    if (fast)
    {
        printf("@BAUD 115200\n");
        fflush(stdout);
        uart_wait_tx_idle_polling(PORT);
        uart_set_baudrate(PORT, 115200);
        vTaskDelay(pdMS_TO_TICKS(120));
    }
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

// ------------------------------------------------------------------ a file from the PC ("+size|/sd/songs/x.mp3<enter>")
// The PC sends blocks of 4096 bytes + a CRC32; every good one gets "@K", a damaged one "@R" (send it again).
// Only new files: an existing file is never touched. (p4/send.py is the PC side.)
#include <stdlib.h>
#include <unistd.h>
#include <sys/stat.h>
#include "esp_rom_crc.h"
#define BLOCK 4096
static bool read_all(uint8_t *to, int n)
{
    int got = 0;
    while (got < n)
    {
        int r = uart_read_bytes(PORT, to + got, n - got, pdMS_TO_TICKS(1500));
        if (r <= 0) return false;
        got += r;
    }
    return true;
}

static void get_file(char *cmd)
{
    char *path = strchr(cmd, '|');
    int size = atoi(cmd);
    struct stat st;
    if (!path || size <= 0 || strncmp(path + 1, "/sd/", 4) || strstr(path, "..")) { printf("\n@NO wrong command\n"); return; }
    path++;
    if (stat(path, &st) == 0) { printf("\n@NO it is on the SD card already\n"); return; }
    char part[200];
    snprintf(part, sizeof(part), "%s.part", path);
    char *slash = strrchr(part, '/');
    if (slash > part + 3) { *slash = 0; mkdir(part, 0777); *slash = '/'; }
    uint8_t *b = heap_caps_malloc(BLOCK + 4, MALLOC_CAP_8BIT);
    FILE *f = b ? fopen(part, "wb") : NULL;
    if (!f) { free(b); printf("\n@NO the SD card can't be written\n"); return; }
    uart_driver_delete(PORT);                                  // a bigger mailbox for this job
    uart_driver_install(PORT, BLOCK * 2, 0, 0, NULL, 0);
    printf("\n@FILE\n");
    fflush(stdout);
    uart_wait_tx_idle_polling(PORT);
    uart_set_baudrate(PORT, 1500000);
    int pos = 0, bad = 0;
    while (pos < size && bad < 25)
    {
        int n = size - pos > BLOCK ? BLOCK : size - pos;
        uint32_t crc = 0;
        bool ok = read_all(b, n + 4);
        if (ok) { memcpy(&crc, b + n, 4); ok = crc == esp_rom_crc32_le(0, b, n); }
        if (!ok) { bad++; vTaskDelay(pdMS_TO_TICKS(60)); uart_flush_input(PORT); printf("\n@R\n"); fflush(stdout); continue; }
        if (fwrite(b, 1, n, f) != (size_t)n) { printf("\n@NO the SD card is full\n"); break; }
        pos += n;
        printf("\n@K\n");
        fflush(stdout);
    }
    fflush(stdout);
    uart_wait_tx_idle_polling(PORT);
    uart_set_baudrate(PORT, 115200);
    fclose(f);
    if (pos == size) rename(part, path);
    else unlink(part);                                         // (only our own unfinished piece)
    uart_driver_delete(PORT);
    uart_driver_install(PORT, 256, 0, 0, NULL, 0);
    free(b);
    printf("\ntest: file %s\n", pos == size ? "saved" : "not complete");
}

// ------------------------------------------------------------------ the buttons
static void press(uint32_t buttons, int ms)
{
    held = buttons;
    held_until = esp_timer_get_time() + ms * 1000LL;
}

// "@x,y<enter>" = a finger taps there, "@x,y,x2,y2<enter>" = it slides from there to x2, y2
static int ft[4], ft_ms;
static int64_t ft_start;
static void fake_touch(const char *s)
{
    int n = sscanf(s, "%d,%d,%d,%d", &ft[0], &ft[1], &ft[2], &ft[3]);
    if (n < 2) return;
    if (n < 4) { ft[2] = ft[0]; ft[3] = ft[1]; }
    ft_ms = n < 4 ? 150 : 350;
    ft_start = esp_timer_get_time();
}

void devtest_finger(int x, int y, int x2, int y2, int ms)
{
    ft[0] = x; ft[1] = y; ft[2] = x2; ft[3] = y2;
    ft_ms = ms > 0 ? ms : 150;
    ft_start = esp_timer_get_time();
}

extern void pad_press(char key, int ms) __attribute__((weak));       // common/pad.c
bool devtest_touch(int *x, int *y)
{
    if (!ft_start) return false;
    int ms = (int)((esp_timer_get_time() - ft_start) / 1000);
    if (ms > ft_ms) { ft_start = 0; return false; }
    *x = ft[0] + (ft[2] - ft[0]) * ms / ft_ms;
    *y = ft[1] + (ft[3] - ft[1]) * ms / ft_ms;
    return true;
}

uint32_t devtest_keys(void)
{
    static bool ready;
    static int code = -1;
    static char name[180];
    static bool is_file, is_touch;
    static int name_n = -1;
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
        if (name_n < 0 && (c == '=' || c == '+' || c == '@')) { name_n = 0; is_file = c == '+'; is_touch = c == '@'; continue; }            // =Life<enter> = open that game or Studio app
        if (name_n >= 0)
        {
            if (c >= 32) { if (name_n < (int)sizeof(name) - 1) name[name_n++] = c; continue; }
            name[name_n] = 0;
            name_n = -1;
            if (is_file) { get_file(name); continue; }
            if (is_touch) { fake_touch(name); continue; }
            if (devtest_open) devtest_open(name);
            continue;
        }
        static bool is_key;
        if (is_key) { is_key = false; if (pad_press) pad_press(c, 150); continue; }
        if (c == '^' && code < 0) { is_key = true; continue; }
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
