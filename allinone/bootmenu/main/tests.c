// Settings > Tests: little programs that check every part of the device.
//   Pin check (which wires are connected), Screen colors, Buttons, Joystick, Touch screen (draw / tap the dots), Sound,
//   Sound lab (a tone you choose + sound effects), Emoji, SD card, Camera,
//   Motion sensor, Temperature sensor
// Inside a test: B = back (in the button test: tap the top left corner, it checks B too).
#include "tests.h"
#include "board.h"
#include "gfx.h"
#include "theme.h"
#include "input.h"
#include "touch.h"
#include "link.h"
#include "syscfg.h"
#include "devtest.h"
#include "emoji.h"
#include "bgmusic.h"
#include "nvs.h"
#include "../../games/main/mpu.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <stdarg.h>
#include <errno.h>
#include "esp_log.h"
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "esp_heap_caps.h"
#include "driver/i2s_std.h"
#include "esp_jpeg_dec.h"
#include "esp_system.h"
#include "esp_cpu.h"
#include "esp_rom_sys.h"
#include "hal/gpio_ll.h"
#include "driver/dedic_gpio.h"
#include "pad.h"
#include "hal/dedic_gpio_cpu_ll.h"
#include "sdkconfig.h"
#if CONFIG_IDF_TARGET_ESP32P4
#include "p4.h"
#include "wlan.h"
#include "lwip/sockets.h"
#include "lwip/netdb.h"
#endif

// the temperature sensor code of the Weather Station (station/main/dht.c)
void dht_start(void);
bool dht_get(float *temp_c, float *hum);
bool dht_missing(void);

#define C_BG     HEX(TH_BG)
#define C_BAR    HEX(TH_BAR)
#define C_CARD   HEX(TH_CARD)
#define C_CARD2  HEX(TH_CARD2)
#define C_TEXT   HEX(TH_TEXT)
#define C_BRIGHT HEX(0xFFFFFF)
#define C_DIM    HEX(TH_DIM)
#define C_GREEN  HEX(0x40D060)
#define C_RED    HEX(0xFF5C5C)
#define C_ORANGE HEX(0xFFB454)
#define F_TEXT   (&font_normal)
#define F_SMALL  (&font_small)
#define F_BOLD   (&font_bold)
#define F_BOLDS  (&font_bold_s)

static uint16_t acc;

static int64_t ms(void) { return esp_timer_get_time() / 1000; }
static void pause_ms(int t) { vTaskDelay(pdMS_TO_TICKS(t)); }

static void wait_release(void)
{
    int64_t until = ms() + 3000;
    while (input_buttons_raw() && ms() < until) pause_ms(10);
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
}

// B, or a tap on the "<" in the top left corner
static bool want_back(void)
{
    static bool b_was;
    bool b = input_buttons_raw() & TB_B;
    bool pressed = b && !b_was;
    b_was = b;
    int tx, ty;
    if (touch_tap(&tx, &ty) && ty < 24 && tx < 90) return true;
    return pressed;
}

static void header(const char *title, const char *help)
{
    gfx_rect(0, 0, SCREEN_W, 22, C_BAR);
    gfx_triangle(12, 5, 12, 17, 5, 11, C_TEXT);
    gfx_text(20, 3, title, F_BOLD, C_BRIGHT, 0);
    gfx_text(SCREEN_W - 8 - gfx_text_width("TEST", F_BOLDS), 6, "TEST", F_BOLDS, acc, 0);
    if (help)
    {
        gfx_rect(0, 222, SCREEN_W, 18, C_BAR);
        gfx_text_center(SCREEN_W / 2, 224, help, F_SMALL, C_TEXT);
    }
}

static void result_line(int y, const char *label, const char *value, uint16_t col)
{
    gfx_text(16, y, label, F_SMALL, C_TEXT, 0);
    gfx_text(SCREEN_W - 16 - gfx_text_width(value, F_BOLDS), y + 1, value, F_BOLDS, col, 0);
}

// ------------------------------------------------------------------ screen colors

static void test_screen(void)
{
    static const struct { unsigned c; const char *name; } plain[] = {
        {0xFF0000, "Red"}, {0x00FF00, "Green"}, {0x0000FF, "Blue"}, {0xFFFFFF, "White"}, {0x000000, "Black"},
    };
    wait_release();
    // 1) plain colors: look for dead (always black / always lit) dots
    for (size_t i = 0; i < sizeof(plain) / sizeof(plain[0]); i++)
    {
        gfx_clear(HEX(plain[i].c));
        uint16_t t = plain[i].c == 0xFFFFFF || plain[i].c == 0x00FF00 ? HEX(0x000000) : C_BRIGHT;
        gfx_text_center(SCREEN_W / 2, 110, plain[i].name, F_BOLD, t);
        lcd_flush();
        for (int64_t until = ms() + 1300; ms() < until;)
        {
            if (want_back()) return;
            pause_ms(10);
        }
    }
    // 2) smooth color bars: steps or stripes = a color wire problem
    for (int y = 0; y < SCREEN_H; y++)
        for (int x = 0; x < SCREEN_W; x += 4)
        {
            int band = y * 6 / SCREEN_H, v = x * 255 / SCREEN_W;
            int r = band == 0 || band == 3 || band == 5 ? v : 0;
            int g = band == 1 || band == 3 || band == 4 || band == 5 ? v : 0;
            int b = band == 2 || band == 4 || band == 5 ? v : 0;
            gfx_rect(x, y, 4, 1, RGB(r, g, b));
        }
    gfx_text_center(SCREEN_W / 2, 4, "Smooth colors? (no stripes)", F_BOLDS, C_BRIGHT);
    lcd_flush();
    for (int64_t until = ms() + 2500; ms() < until;)
    {
        if (want_back()) return;
        pause_ms(10);
    }
    // 3) random colors until B
    while (!want_back())
    {
        if ((esp_random() & 15) == 0)
            gfx_clear(RGB(esp_random() & 255, esp_random() & 255, esp_random() & 255));
        for (int i = 0; i < 6; i++)
        {
            int w = 10 + esp_random() % 120, h = 10 + esp_random() % 90;
            int x = esp_random() % (SCREEN_W - w), y = esp_random() % (SCREEN_H - h);
            uint16_t c = RGB(esp_random() & 255, esp_random() & 255, esp_random() & 255);
            if (esp_random() & 1) gfx_round_rect(x, y, w, h, 8, c);
            else gfx_circle(x + w / 2, y + h / 2, (w < h ? w : h) / 2, c);
        }
        gfx_round_rect(70, 214, 180, 22, 11, HEX(0x000000));
        gfx_text_center(SCREEN_W / 2, 217, "Random colors - B = stop", F_SMALL, C_BRIGHT);
        lcd_flush();
        pause_ms(60);
    }
}

// ------------------------------------------------------------------ buttons

#if CONFIG_IDF_TARGET_ESP32P4
#include "pad.h"
// the keypad: press every key once, they turn green. Two keys light up for one press = two wires swapped or touching.
static void test_keypad(void)
{
    uint32_t done = 0, prev = 0;
    int64_t star = 0;
    wait_release();
    while (1)
    {
        input_buttons_raw();
        pad_typing();
        uint32_t k = pad_keys();
        done |= k;
        if ((k & ~prev) && done != 0xFFFF) star = 0;
        prev = k;
        gfx_clear(C_BG);
        header("Keypad", "tap < (top left) or click the stick = back");
        for (int i = 0; i < 16; i++)
        {
            int x = 14 + (i % 4) * 44, y = 32 + (i / 4) * 46;
            bool dn = k >> i & 1;
            gfx_round_rect(x, y, 40, 42, 10, dn ? acc : done >> i & 1 ? HEX(0x1E6A3C) : i % 4 == 3 ? C_CARD2 : C_CARD);
            char t[2] = {PAD_CHARS[i], 0};
            gfx_text_center(x + 20, y + 13, t, F_BOLD, dn ? HEX(0xFFFFFF) : C_BRIGHT);
        }
        int n = 0;
        for (int i = 0; i < 16; i++) n += done >> i & 1;
        char t[40];
        snprintf(t, sizeof(t), "%d of 16", n);
        gfx_text(204, 36, t, F_BOLD, n == 16 ? C_GREEN : C_BRIGHT, 0);
        gfx_text(204, 58, n == 16 ? "Every key works!" : "Press every key", F_SMALL, C_TEXT, 112);
        // a whole row or column that never came = one wire
        static const uint8_t RP[4] = {25, 36, 6, 1};
        int cp[4] = {7, 8, PIN_LCD_CS == 22 ? 24 : 22, 0}, y = 84;
        for (int r = 0; r < 4 && n >= 4; r++)
            if (!(done >> (r * 4) & 15)) { snprintf(t, sizeof(t), "Row %d: GPIO%d?", r + 1, RP[r]); gfx_text(204, y, t, F_SMALL, C_ORANGE, 0); y += 16; }
        for (int c = 0; c < 4 && n >= 4; c++)
            if (!(done & 0x1111u << c)) { snprintf(t, sizeof(t), "Column %d: GPIO%d?", c + 1, cp[c]); gfx_text(204, y, t, F_SMALL, C_ORANGE, 0); y += 16; }
        if (n == 16 && !star) star = ms();
        lcd_flush();
        int tx, ty;
        if (touch_tap(&tx, &ty) && ty < 24 && tx < 90) return;
        if (gpio_get_level(PIN_JOY_SW) == 0) { wait_release(); return; }
        if (star && ms() - star > 2500) return;
        pause_ms(10);
    }
}
#endif

static const struct { uint32_t bit; const char *name; } btns[] = {
#if CONFIG_IDF_TARGET_ESP32P4
    {TB_A, "A"}, {TB_B, "B"}, {TB_START, "#"}, {TB_SELECT, "D"},
    {TB_STOP, "C"}, {TB_CLICK, "Joystick click"},
    {TB_UP, "Joystick UP"}, {TB_DOWN, "Joystick DOWN"}, {TB_LEFT, "Joystick LEFT"}, {TB_RIGHT, "Joystick RIGHT"},
#else
    {TB_A, "B"}, {TB_B, "C"}, {TB_START, "MENU"}, {TB_SELECT, "MODE"},
    {TB_STOP, "A button"}, {TB_CLICK, "Joystick click"},
    {TB_UP, "Joystick UP"}, {TB_DOWN, "Joystick DOWN"}, {TB_LEFT, "Joystick LEFT"}, {TB_RIGHT, "Joystick RIGHT"},
#endif
};
#define BTN_N (int)(sizeof(btns) / sizeof(btns[0]))

static const char *btn_name(uint32_t bits)
{
    for (int i = 0; i < BTN_N; i++)
        if (bits & btns[i].bit) return btns[i].name;
    return "?";
}

static void draw_button_panel(uint32_t now, const int *state)
{
    // every button as a little card: lit while pressed, green = passed, red = failed
    for (int i = 0; i < BTN_N; i++)
    {
        int x = 8 + (i % 5) * 62, y = 150 + (i / 5) * 34;
        uint16_t bg = (now & btns[i].bit) ? acc : state[i] == 1 ? HEX(0x1E4A2C) : state[i] == 2 ? HEX(0x4A1E24) : C_CARD;
        gfx_round_rect(x, y, 58, 30, 7, bg);
        const char *n = btns[i].name;
        if (!strncmp(n, "Joystick ", 9)) n += 9;
        if (!strcmp(n, "A button")) n = "A";
        if (!strcmp(n, "click")) n = "CLICK";
        gfx_text_center(x + 29, y + 8, n, F_BOLDS, C_BRIGHT);
    }
}

static void test_buttons(void)
{
    int state[BTN_N] = {0};   // 0 = not yet, 1 = OK, 2 = wrong / skipped
    wait_release();
    for (int i = 0; i < BTN_N; i++)
    {
        int64_t start = ms();
        const char *msg = NULL;
        uint16_t msg_col = C_TEXT;
        int64_t msg_until = 0;
        uint32_t prev = 0;
        while (1)
        {
            uint32_t now = input_buttons_raw();
            uint32_t pressed = now & ~prev;
            prev = now;
            int tx, ty;
            if (touch_tap(&tx, &ty) && ty < 24 && tx < 90) return;
            int left = 10 - (int)((ms() - start) / 1000);
            if (pressed & btns[i].bit) { state[i] = 1; break; }
            if (pressed)
            {
                static char wrong[64];
                snprintf(wrong, sizeof(wrong), "That was %s, not %s", btn_name(pressed), btns[i].name);
                msg = wrong, msg_col = C_RED, msg_until = ms() + 1200;
            }
            if (left <= 0) { state[i] = 2; break; }   // no answer: skip it

            gfx_clear(C_BG);
            header("Button test", "tap < (top left) = stop");
            char step[24];
            snprintf(step, sizeof(step), "%d of %d", i + 1, BTN_N);
            gfx_text_center(SCREEN_W / 2, 30, step, F_SMALL, C_DIM);
            gfx_text_center(SCREEN_W / 2, 50, "Press:", F_TEXT, C_TEXT);
            gfx_text_big(SCREEN_W / 2 - gfx_text_width(btns[i].name, F_BOLD), 72, btns[i].name, F_BOLD, acc, 2);
            if (msg && ms() < msg_until) gfx_text_center(SCREEN_W / 2, 118, msg, F_BOLDS, msg_col);
            else
            {
                char t[32];
                snprintf(t, sizeof(t), "skipped in %d s", left);
                gfx_text_center(SCREEN_W / 2, 118, t, F_SMALL, C_DIM);
            }
            draw_button_panel(now, state);
            lcd_flush();
            pause_ms(15);
        }
        // a short "correct!"
        gfx_round_rect(60, 100, 200, 34, 12, state[i] == 1 ? C_GREEN : C_ORANGE);
        gfx_text_center(SCREEN_W / 2, 108, state[i] == 1 ? "Correct!" : "Skipped", F_BOLD, HEX(0x000000));
        lcd_flush();
        pause_ms(450);
        wait_release();
    }
    int ok = 0;
    for (int i = 0; i < BTN_N; i++) ok += state[i] == 1;
    gfx_clear(C_BG);
    header("Button test", "any button = back");
    char t[48];
    snprintf(t, sizeof(t), "%d of %d buttons work", ok, BTN_N);
    gfx_text_center(SCREEN_W / 2, 60, t, F_BOLD, ok == BTN_N ? C_GREEN : C_ORANGE);
    gfx_text_center(SCREEN_W / 2, 90, ok == BTN_N ? "Everything OK!" : "Red = didn't react (check its wire)", F_SMALL, C_TEXT);
    draw_button_panel(0, state);
    lcd_flush();
    pause_ms(500);
    wait_release();
    while (!input_buttons_raw())
    {
        int tx, ty;
        if (touch_tap(&tx, &ty)) break;
        pause_ms(10);
    }
    wait_release();
}

// ------------------------------------------------------------------ joystick

static void test_joystick(void)
{
    wait_release();
    int minx = 4095, maxx = 0, miny = 4095, maxy = 0;
    while (!want_back())
    {
        int x, y;
        input_joy_raw(&x, &y);
        uint32_t b = input_buttons_raw();
        if (x < minx) minx = x;
        if (x > maxx) maxx = x;
        if (y < miny) miny = y;
        if (y > maxy) maxy = y;
        gfx_clear(C_BG);
        header("Joystick test", "move it around, click it    B = back");
        // the stick: X high = left, Y low = up (like the real directions)
        int cx = 100, cy = 120, r = 80;
        gfx_circle(cx, cy, r + 3, C_CARD2);
        gfx_circle(cx, cy, r, C_CARD);
        gfx_rect(cx - r, cy, r * 2, 1, C_DIM);
        gfx_rect(cx, cy - r, 1, r * 2, C_DIM);
        gfx_frame(cx - r * 1048 / 2048, cy - r * 1048 / 2048, r * 2096 / 2048, r * 2096 / 2048, 1, HEX(0x34405A));
        int dx = (2048 - x) * r / 2048, dy = (y - 2048) * r / 2048;
        bool click = b & TB_CLICK;
        gfx_circle(cx + dx, cy + dy, click ? 16 : 12, click ? C_GREEN : acc);
        // the numbers + which way the apps see it
        char t[40];
        snprintf(t, sizeof(t), "X  %4d", x);
        gfx_text(200, 40, t, F_BOLD, C_BRIGHT, 0);
        snprintf(t, sizeof(t), "Y  %4d", y);
        gfx_text(200, 62, t, F_BOLD, C_BRIGHT, 0);
        snprintf(t, sizeof(t), "X %d..%d", minx, maxx);
        gfx_text(200, 88, t, F_SMALL, C_DIM, 0);
        snprintf(t, sizeof(t), "Y %d..%d", miny, maxy);
        gfx_text(200, 104, t, F_SMALL, C_DIM, 0);
        const char *dir = (b & TB_UP) ? "UP" : (b & TB_DOWN) ? "DOWN" : (b & TB_LEFT) ? "LEFT" : (b & TB_RIGHT) ? "RIGHT" : "middle";
        gfx_text(200, 130, "Apps see:", F_SMALL, C_TEXT, 0);
        gfx_text(200, 146, dir, F_BOLD, strcmp(dir, "middle") ? acc : C_DIM, 0);
        gfx_text(200, 176, click ? "CLICK!" : "click: -", F_BOLD, click ? C_GREEN : C_DIM, 0);
        lcd_flush();
        pause_ms(20);
    }
}

#if CONFIG_IDF_TARGET_ESP32P4
// Which way does the stick sit? Push it up, push it right: then every program knows (SYS_JOYDIR).
void joystick_setup(uint16_t accent)
{
    acc = accent;
    int old = sys_get(SYS_JOYDIR), cx, cy, axis[2] = {0, 0}, high[2] = {0, 0}, step = 0, hold = 0, rest = 0;
    sys_set_soon(SYS_JOYDIR, 0);                        // the bare wires for a moment
    wait_release();
    input_joy_raw(&cx, &cy);
    pause_ms(30);
    input_joy_raw(&cx, &cy);
    while (step < 2)
    {
        if (want_back()) { sys_set_soon(SYS_JOYDIR, old); return; }
        int x, y;
        input_joy_raw(&x, &y);
        int dx = x - cx, dy = y - cy, ax = abs(dx), ay = abs(dy), a = ay > ax, v = a ? dy : dx;
        bool far = (ax > ay ? ax : ay) > 1000;
        if (!far) { rest++; hold = 0; }
        else if (rest > 8 && !(step == 1 && a == axis[0]))   // (right has to be the other direction than up)
        {
            if (++hold > 12) { axis[step] = a; high[step] = v > 0; step++; hold = rest = 0; }
        }
        gfx_clear(C_BG);
        header("Joystick directions", "B = stop");
        gfx_text_center(SCREEN_W / 2, 34, step == 0 ? "Push the stick UP" : "Push the stick to the RIGHT", F_BOLD, C_BRIGHT);
        gfx_text_center(SCREEN_W / 2, 56, "and hold it for a moment", F_SMALL, C_TEXT);
        gfx_circle(160, 140, 58, C_CARD);
        if (step == 0) { gfx_triangle(160, 92, 140, 122, 180, 122, acc); gfx_rect(153, 120, 14, 50, acc); }
        else { gfx_triangle(208, 140, 178, 120, 178, 160, acc); gfx_rect(130, 133, 50, 14, acc); }
        gfx_rect(100, 206, hold * 10, 4, C_GREEN);
        lcd_flush();
        pause_ms(20);
    }
    // the programs want: up = Y low, right = X low
    sys_set(SYS_JOYDIR, (axis[0] == 0 ? 1 : 0) | (high[1] ? 2 : 0) | (high[0] ? 4 : 0));
    wait_release();
    test_joystick();                                    // look: does it go the right way?
}

// ------------------------------------------------------------------ WiFi

// opens a connection within 3 seconds. Returns the socket, *took = milliseconds
static int net_open(const struct sockaddr_in *to, int *took)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    int fl = fcntl(s, F_GETFL, 0);
    fcntl(s, F_SETFL, fl | O_NONBLOCK);
    int64_t t = esp_timer_get_time();
    int r = connect(s, (const struct sockaddr *)to, sizeof(*to));
    if (r != 0 && errno == EINPROGRESS)
    {
        fd_set w;
        FD_ZERO(&w);
        FD_SET(s, &w);
        struct timeval tv = {3, 0};
        int e = 1;
        socklen_t l = sizeof(e);
        if (select(s + 1, NULL, &w, NULL, &tv) == 1 && getsockopt(s, SOL_SOCKET, SO_ERROR, &e, &l) == 0 && !e) r = 0;
    }
    if (r != 0) { close(s); return -1; }
    if (took) *took = (int)((esp_timer_get_time() - t) / 1000);
    fcntl(s, F_SETFL, fl);
    struct timeval tv = {3, 0};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    return s;
}

#define SPEED_HOST "speed.cloudflare.com"
enum { WT_WIFI, WT_SIGNAL, WT_ADDRESS, WT_NAMES, WT_REACT, WT_DOWN, WT_UP, WT_N };
static char w_val[WT_N][40];
static int8_t w_ok[WT_N];             // 0 not yet, 1 good, 2 so-so, 3 bad, 4 busy
static float w_meter;                // Mbit/s now
static void wifi_draw(void)
{
    static const char *const NAME[WT_N] = {"Network", "Signal", "Address", "Internet", "Reaction time", "Download", "Upload"};
    gfx_clear(C_BG);
    header("WiFi test", "A = again    B = back");
    wifi_icon(SCREEN_W - 84, 3, net_level(), net_conn_state() == CONN_BUSY, C_BRIGHT, C_DIM);
    for (int i = 0; i < WT_N; i++)
    {
        int y = 28 + i * 22;
        uint16_t c = w_ok[i] == 1 ? C_GREEN : w_ok[i] == 2 ? C_ORANGE : w_ok[i] == 3 ? C_RED : w_ok[i] == 4 ? acc : C_DIM;
        gfx_circle(16, y + 9, 5, c);
        gfx_text(30, y + 1, NAME[i], F_TEXT, w_ok[i] ? C_BRIGHT : C_DIM, 0);
        gfx_text(SCREEN_W - 12 - gfx_text_width(w_val[i], F_BOLDS), y + 2, w_val[i], F_BOLDS, c, 0);
    }
    // the speed: every mark is twice as fast (0.5 ... 32 Mbit/s)
    float k = w_meter > 0.25f ? log2f(w_meter / 0.25f) / 7 : 0;
    gfx_round_rect(12, 194, SCREEN_W - 24, 14, 7, C_CARD);
    if (k > 0) gfx_round_rect(12, 194, 14 + (int)((k > 1 ? 1 : k) * (SCREEN_W - 38)), 14, 7, acc);
    lcd_flush();
}
static void wset(int i, int ok, const char *f, ...)
{
    va_list a;
    va_start(a, f);
    vsnprintf(w_val[i], sizeof(w_val[i]), f, a);
    va_end(a);
    w_ok[i] = ok;
    wifi_draw();
}

// sends or gets data for at most 6 seconds. Mbit/s, < 0 = failed, -2 = you pressed back
static float net_speed(const struct sockaddr_in *to, bool up, int row)
{
    int s = net_open(to, NULL);
    if (s < 0) return -1;
    static uint8_t b[4096];
    const int size = up ? 400000 : 3000000;
    int n = snprintf((char *)b, sizeof(b), up ? "POST /__up HTTP/1.1\r\nHost: " SPEED_HOST "\r\nUser-Agent: Mozilla/5.0\r\nContent-Type: text/plain\r\nContent-Length: %d\r\nConnection: close\r\n\r\n"
                                              : "GET /__down?bytes=%d HTTP/1.1\r\nHost: " SPEED_HOST "\r\nUser-Agent: Mozilla/5.0\r\nConnection: close\r\n\r\n", size);
    if (send(s, b, n, 0) != n) { close(s); return -1; }
    int64_t t0 = esp_timer_get_time(), draw = t0, t = t0;
    int total = 0;
    bool first = true;
    float mbit = -1;
    memset(b, 'x', up ? sizeof(b) : 0);
    while (total < size && t - t0 < 6000000)
    {
        n = up ? send(s, b, size - total < (int)sizeof(b) ? size - total : (int)sizeof(b), 0) : recv(s, b, sizeof(b), 0);
        if (n <= 0) break;
        t = esp_timer_get_time();
        if (first && !up)
        {
            first = false;
            if (n < 12 || memcmp(b + 9, "200", 3)) { close(s); return -1; }
            t0 = t;                                       // the clock starts with the first piece
            continue;
        }
        total += n;
        if (t - draw > 200000)
        {
            draw = t;
            w_meter = total * 8.0f / (t - t0);
            wset(row, 4, "%.1f Mbit/s", w_meter);
            if (want_back()) { close(s); return -2; }
        }
    }
    if (up && total == size && recv(s, b, sizeof(b), 0) > 0) t = esp_timer_get_time();   // (it answers when it has everything)
    if (total > 20000 && t > t0) mbit = total * 8.0f / (t - t0);
    close(s);
    return mbit;
}

// true = back, false = again
static bool wifi_run(void)
{
    memset(w_val, 0, sizeof(w_val));
    memset(w_ok, 0, sizeof(w_ok));
    w_meter = 0;
    if (!net_ready()) { wset(WT_WIFI, 3, "WiFi is switched off (Settings)"); return false; }
    for (int i = 0; i < 120 && !net_connected(); i++)     // just started? it gets 12 seconds
    {
        wset(WT_WIFI, 4, "connecting...");
        if (want_back()) return true;
        pause_ms(100);
    }
    if (!net_connected()) { wset(WT_WIFI, 3, wifi_known_count() ? "no known WiFi near" : "tap the WiFi sign at home"); return false; }
    wset(WT_WIFI, 1, "%s", net_ssid());
    int r = net_rssi();
    wset(WT_SIGNAL, r > -67 ? 1 : r > -78 ? 2 : 3, "%s  %d dBm", r > -55 ? "very strong" : r > -67 ? "strong" : r > -78 ? "okay" : "weak", r);
    wset(WT_ADDRESS, 1, "%s", net_ip());
    wset(WT_NAMES, 4, "looking...");
    struct addrinfo hint = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM}, *ai = NULL;
    if (getaddrinfo(SPEED_HOST, "80", &hint, &ai) != 0 || !ai) { wset(WT_NAMES, 3, "no internet behind it"); return false; }
    struct sockaddr_in to;
    memcpy(&to, ai->ai_addr, sizeof(to));
    freeaddrinfo(ai);
    int sum = 0, good = 0;
    for (int i = 0; i < 4; i++)
    {
        int took, s = net_open(&to, &took);
        if (s >= 0) { close(s); sum += took; good++; wset(WT_NAMES, 1, "works"); wset(WT_REACT, 4, "%d ms", sum / good); }
        if (want_back()) return true;
    }
    if (!good) { wset(WT_NAMES, 3, "no answer"); return false; }
    wset(WT_REACT, good < 4 || sum / good > 150 ? 2 : 1, good < 4 ? "%d ms, %d of 4 lost" : "%d ms", sum / good, 4 - good);
    for (int up = 0; up < 2; up++)
    {
        int row = up ? WT_UP : WT_DOWN;
        wset(row, 4, "...");
        float v = net_speed(&to, up, row);
        if (v < -1.5f) return true;
        if (v < 0) wset(row, 3, "failed");
        else { w_meter = v; wset(row, v >= 2 ? 1 : v >= 0.4f ? 2 : 3, "%.1f Mbit/s", v); }
        ESP_LOGI("wifitest", "%s %s", up ? "upload" : "download", w_val[row]);
    }
    return false;
}

static void test_wifi(void)
{
    wait_release();
    while (!wifi_run())
    {
        bool again = false, held = true;
        while (!again)
        {
            if (want_back()) return;
            bool a = input_buttons_raw() & (TB_A | TB_CLICK);
            if (a && !held) again = true;
            held = a;
            if (w_ok[WT_SIGNAL] && net_connected()) { int r = net_rssi(); snprintf(w_val[WT_SIGNAL], sizeof(w_val[0]), "%s  %d dBm", r > -55 ? "very strong" : r > -67 ? "strong" : r > -78 ? "okay" : "weak", r); }
            wifi_draw();
            pause_ms(100);
        }
    }
}
#endif

// ------------------------------------------------------------------ touch

static void touch_draw(void);
static void touch_dots(void);

static void test_touch(void)
{
    wait_release();
    if (touch_ready())
    {
        int sel = 0;
        while (1)
        {
            gfx_clear(C_BG);
            header("Touch test", "click / tap: start    B = back");
            static const char *const T[2] = {"Draw", "Tap the dots"};
            static const char *const I[2] = {"draw with your finger", "dots in random places: how close are you?"};
            for (int i = 0; i < 2; i++)
            {
                int y = 60 + i * 64;
                if (i == sel) gfx_round_rect(18, y - 2, SCREEN_W - 36, 56, 10, acc);
                gfx_round_rect(20, y, SCREEN_W - 40, 52, 9, i == sel ? C_CARD2 : C_CARD);
                gfx_text(34, y + 8, T[i], F_BOLD, C_BRIGHT, 0);
                gfx_text(34, y + 28, I[i], F_SMALL, C_DIM, 250);
            }
            lcd_flush();
            input_event_t ev = input_poll();
            if (want_back() || ev == EV_STOP) return;
            if (ev == EV_UP || ev == EV_DOWN) sel ^= 1;
            int tx, ty, hit = -1;
            if (touch_tap(&tx, &ty) && ty >= 58 && ty < 186) hit = sel = (ty - 58) / 64;
            if (ev == EV_SELECT || hit >= 0)
            {
                if (sel == 0) touch_draw(); else touch_dots();
                wait_release();
            }
            pause_ms(15);
        }
    }
    touch_draw();
}

static void touch_draw(void)
{
    wait_release();
    if (!touch_ready())
    {
        gfx_clear(C_BG);
        header("Touch test", "any button = back");
        gfx_text_center(SCREEN_W / 2, 80, "The touch screen is off", F_BOLD, C_ORANGE);
        gfx_text_center(SCREEN_W / 2, 106, "or not calibrated yet.", F_TEXT, C_TEXT);
        gfx_text_center(SCREEN_W / 2, 134, "Settings > Calibrate the touch screen", F_SMALL, C_DIM);
        lcd_flush();
        while (!input_buttons_raw()) pause_ms(10);
        wait_release();
        return;
    }
    gfx_clear(C_BG);
    int last_x = -1, last_y = -1;
    while (1)
    {
        if (input_buttons_raw() & TB_B) break;
        int x, y;
        bool down = touch_read(&x, &y);
        header("Touch test", "draw with your finger   B = back   D = clear");
        if (input_buttons_raw() & TB_SELECT) gfx_rect(0, 22, SCREEN_W, 200, C_BG);
        gfx_rect(SCREEN_W - 110, 24, 106, 16, C_BG);
        if (down)
        {
            if (y > 24 && y < 220)
            {
                if (last_x >= 0)
                {
                    int n = abs(x - last_x) > abs(y - last_y) ? abs(x - last_x) : abs(y - last_y);
                    for (int i = 0; i <= n; i++)
                        gfx_circle(last_x + (x - last_x) * i / (n ? n : 1), last_y + (y - last_y) * i / (n ? n : 1), 3, acc);
                }
                gfx_circle(x, y, 3, acc);
                last_x = x, last_y = y;
            }
            char t[24];
            snprintf(t, sizeof(t), "x %d  y %d", x, y);
            gfx_text(SCREEN_W - 106, 25, t, F_SMALL, C_BRIGHT, 0);
        }
        else
            last_x = last_y = -1;
        lcd_flush();
        pause_ms(15);
    }
    wait_release();
}

// ------------------------------------------------------------------ sound

#define RATE 44100
static i2s_chan_handle_t tx;

static bool sound_open(void)
{
    if (tx) return true;
    bgm_lend_speaker();   // the background music lets go of the speaker
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    cc.auto_clear = true;
    if (i2s_new_channel(&cc, &tx, NULL) != ESP_OK) { tx = NULL; return false; }
    i2s_std_config_t sc = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = PIN_I2S_MCLK, .bclk = PIN_I2S_BCLK, .ws = PIN_I2S_LRCK, .dout = PIN_I2S_DOUT, .din = I2S_GPIO_UNUSED},
    };
    sc.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    i2s_channel_init_std_mode(tx, &sc);
    i2s_channel_enable(tx);
    sys_i2s_soft_pins(PIN_I2S_MCLK, PIN_I2S_BCLK, PIN_I2S_LRCK, PIN_I2S_DOUT);
#if CONFIG_IDF_TARGET_ESP32P4
    if (sys_volume() < 60) p4_volume(60);   // (a test you can't hear is no test)
#endif
    return true;
}

static void sound_close(void)
{
    if (tx)
    {
        i2s_channel_disable(tx);
        i2s_del_channel(tx);
        tx = NULL;
#if CONFIG_IDF_TARGET_ESP32P4
        p4_volume(sys_volume());
#endif
    }
    bgm_take_back_speaker();
}

// a soft tone (fades in and out so it doesn't click). left / right: 0..1 loudness per side
static void tone(float hz, int duration_ms, float left, float right)
{
    static int16_t buf[256 * 2];
    int total = RATE * duration_ms / 1000, done = 0;
    float phase = 0, step = 2 * (float)M_PI * hz / RATE;
    while (done < total)
    {
        int n = total - done > 256 ? 256 : total - done;
        for (int i = 0; i < n; i++)
        {
            int k = done + i;
            float env = k < 400 ? k / 400.f : (total - k < 400 ? (total - k) / 400.f : 1.f);
            float v = sinf(phase) * 9000 * env;
            phase += step;
            if (phase > 2 * (float)M_PI) phase -= 2 * (float)M_PI;
            buf[i * 2] = (int16_t)(v * left);
            buf[i * 2 + 1] = (int16_t)(v * right);
        }
        size_t w;
        i2s_channel_write(tx, buf, n * 4, &w, portMAX_DELAY);
        done += n;
    }
}

static void sound_screen(const char *line, const char *line2)
{
    gfx_clear(C_BG);
    header("Sound test", "A = I heard it    B = I didn't");
    gfx_circle(SCREEN_W / 2, 80, 30, C_CARD2);
    gfx_rect(SCREEN_W / 2 - 14, 72, 8, 16, acc);
    gfx_triangle(SCREEN_W / 2 - 7, 80, SCREEN_W / 2 + 6, 66, SCREEN_W / 2 + 6, 94, acc);
    gfx_rect(SCREEN_W / 2 + 10, 74, 2, 12, acc);
    gfx_rect(SCREEN_W / 2 + 15, 70, 2, 20, acc);
    gfx_text_center(SCREEN_W / 2, 124, line, F_BOLD, C_BRIGHT);
    if (line2) gfx_text_center(SCREEN_W / 2, 150, line2, F_SMALL, C_TEXT);
    lcd_flush();
}

static void test_sound(void)
{
    wait_release();
    if (!sound_open())
    {
        bgm_take_back_speaker();
        sound_screen("Sound chip didn't start", NULL);
        pause_ms(2000);
        return;
    }
    static const float melody[] = {523.3f, 659.3f, 784.0f, 1046.5f};
    int heard = -1;
    while (heard < 0)
    {
        sound_screen("Playing 4 notes...", "do - mi - sol - do");
        for (int i = 0; i < 4; i++) { tone(melody[i], 260, 1, 1); tone(1, 40, 0, 0); }
        sound_screen("Low and high sounds...", NULL);
        tone(110, 500, 1, 1);
        tone(3000, 300, 0.6f, 0.6f);
        sound_screen("Did you hear it?", "A = yes   B = no   click = play again");
        uint32_t prev = input_buttons_raw();
        for (int64_t until = ms() + 15000; ms() < until && heard < 0;)
        {
            uint32_t now = input_buttons_raw(), p = now & ~prev;
            prev = now;
            if (p & TB_A) heard = 1;
            else if (p & TB_B) heard = 0;
            else if (p & TB_CLICK) break;   // again
            pause_ms(10);
        }
        if (heard < 0 && !(prev & TB_CLICK)) heard = 2;   // no answer
    }
    sound_close();
    gfx_clear(C_BG);
    header("Sound test", NULL);
    if (heard == 1) gfx_text_center(SCREEN_W / 2, 100, "Sound works!", F_BOLD, C_GREEN);
    else
    {
        gfx_text_center(SCREEN_W / 2, 80, heard == 0 ? "No sound..." : "No answer", F_BOLD, C_ORANGE);
        gfx_text_center(SCREEN_W / 2, 108, "Check: Settings > Speaker is on,", F_SMALL, C_TEXT);
        gfx_text_center(SCREEN_W / 2, 124, TXT_SOUND_CHECK, F_SMALL, C_TEXT);
        gfx_text_center(SCREEN_W / 2, 140, "the amplifier power and the speaker.", F_SMALL, C_TEXT);
    }
    lcd_flush();
    wait_release();
    pause_ms(1800);
}

// ------------------------------------------------------------------ Sound lab: a tone you choose + sound effects
// A little audio task plays what the screen asks for: a tone (Hz, wave, volume, side) or a sound effect.

typedef struct { float f0, f1, curve, dur, attack, vib_depth, vib_rate, arp_t, arp_mul, repeat; uint8_t wave; } snd_fx_t;
enum { W_SINE, W_SQUARE, W_SAW, W_TRIANGLE, W_NOISE, W_N };
static const char *const WAVE_NAME[W_N] = {"Smooth (sine)", "Buzzy (square)", "Sharp (saw)", "Soft buzz (triangle)", "Noise"};

static volatile int lab_mode;            // 0 quiet, 1 tone, 2 sound effect
static volatile bool lab_quit, lab_done;
static volatile float lab_hz = 440, lab_vol = 0.5f;
static volatile int lab_wave, lab_side;  // side: 0 both, 1 left, 2 right
static snd_fx_t lab_fx;
static volatile int lab_fx_seq;
static int16_t lab_scope[160];           // the last samples (drawn on the screen)

static float wave_at(int w, float ph, uint32_t *rng)
{
    switch (w)
    {
    case W_SQUARE: return ph < 0.5f ? 0.7f : -0.7f;
    case W_SAW: return (ph * 2 - 1) * 0.8f;
    case W_TRIANGLE: return ph < 0.5f ? ph * 4 - 1 : 3 - ph * 4;
    case W_NOISE: *rng = *rng * 1664525u + 1013904223u; return ((int)(*rng >> 16) - 32768) / 32768.0f * 0.8f;
    default: return sinf(ph * 2 * (float)M_PI);
    }
}

static void lab_task(void *arg)
{
    static int16_t buf[256 * 2];
    float ph = 0, amp = 0, t = 0, noise_v = 0, noise_ph = 0;
    uint32_t rng = 12345;
    int seq = -1;
    while (!lab_quit)
    {
        int mode = lab_mode;
        if (mode == 2 && seq != lab_fx_seq) { seq = lab_fx_seq; t = 0; ph = 0; }
        for (int i = 0; i < 256; i++)
        {
            float v = 0;
            if (mode == 1)
            {
                amp += (lab_vol - amp) * 0.002f;   // glide: no clicks
                ph += lab_hz / RATE;
                if (ph >= 1) ph -= 1;
                v = wave_at(lab_wave, ph, &rng) * amp;
            }
            else if (mode == 2)
            {
                const snd_fx_t *e = &lab_fx;
                if (t >= e->dur) { mode = 0; lab_mode = 0; v = 0; }
                else
                {
                    float tt = e->repeat > 0 ? fmodf(t, e->repeat) : t, len = e->repeat > 0 ? e->repeat : e->dur;
                    float k = tt / len;
                    float f = e->f0 + (e->f1 - e->f0) * powf(k, e->curve);
                    if (e->arp_t > 0 && t > e->arp_t) f *= e->arp_mul;
                    if (e->vib_depth > 0) f *= 1 + e->vib_depth * sinf(2 * (float)M_PI * e->vib_rate * t);
                    if (f < 10) f = 10;
                    float env = t < e->attack ? t / e->attack : 1 - (t - e->attack) / (e->dur - e->attack + 0.0001f);
                    if (env < 0) env = 0;
                    if (e->wave == W_NOISE)
                    {
                        noise_ph += f / RATE;   // noise "pitch": how often it changes
                        if (noise_ph >= 1) { noise_ph -= 1; rng = rng * 1664525u + 1013904223u; noise_v = ((int)(rng >> 16) - 32768) / 32768.0f; }
                        v = noise_v * 0.8f;
                    }
                    else
                    {
                        ph += f / RATE;
                        if (ph >= 1) ph -= 1;
                        v = wave_at(e->wave, ph, &rng);
                    }
                    v *= env * lab_vol;
                    t += 1.0f / RATE;
                }
            }
            else amp = 0;
            int s16 = (int)(v * 14000);
            buf[i * 2] = lab_side == 2 ? 0 : s16;
            buf[i * 2 + 1] = lab_side == 1 ? 0 : s16;
            if (i < 160) lab_scope[i] = s16;
        }
        size_t w;
        i2s_channel_write(tx, buf, sizeof(buf), &w, portMAX_DELAY);
    }
    lab_done = true;
    vTaskDelete(NULL);
}

static bool lab_start(void)
{
    if (!sound_open()) return false;
    lab_quit = lab_done = false;
    lab_mode = 0;
    if (xTaskCreatePinnedToCore(lab_task, "soundlab", 4096, NULL, 6, NULL, 1) != pdPASS) { sound_close(); return false; }
    return true;
}

static void lab_stop(void)
{
    lab_mode = 0;
    lab_quit = true;
    for (int i = 0; i < 100 && !lab_done; i++) pause_ms(10);
    sound_close();
}

// "A4", "C#5"... and how far off (cents)
static void note_name(float hz, char *out, int n)
{
    static const char *const N[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    float m = 12 * log2f(hz / 440.0f) + 69;
    int k = (int)lroundf(m);
    int cents = (int)lroundf((m - k) * 100);
    if (k < 0) k = 0;
    snprintf(out, n, "%s%d  %+d cents", N[k % 12], k / 12 - 1, cents);
}

static float hz_step(float hz, int dir, int held)
{
    float s = hz < 100 ? 1 : hz < 1000 ? 5 : hz < 5000 ? 10 : 50;
    if (held > 12) s *= 5;
    else if (held > 5) s *= 2;
    hz += dir * s;
    return hz < 20 ? 20 : hz > 20000 ? 20000 : hz;
}

// the Hz bar: 20 .. 20000 on a log scale
#define BAR_X 20
#define BAR_W 280
static int hz_to_x(float hz) { return BAR_X + (int)(log10f(hz / 20.0f) / 3.0f * BAR_W); }
static float x_to_hz(int x) { float k = (x - BAR_X) / (float)BAR_W; if (k < 0) k = 0; if (k > 1) k = 1; return 20.0f * powf(10, k * 3); }

static void tone_maker(void)
{
    static const float NICE[] = {20, 30, 50, 60, 100, 200, 261.63f, 440, 500, 1000, 2000, 4000, 8000, 10000, 12000, 15000, 17000, 20000};
    int row = 0, held = 0;
    input_event_t last_ev = EV_NONE;
    bool playing = false;
    lab_mode = 0;
    wait_release();
    while (1)
    {
        lab_mode = playing ? 1 : 0;
        gfx_clear(C_BG);
        header("Tone maker", "^v: choose  </>: change  click: play/stop  D: jump  B: back");
        // the big number
        char t[48];
        snprintf(t, sizeof(t), "%.0f Hz", lab_hz);
        gfx_text_big(SCREEN_W / 2 - gfx_text_width(t, F_BOLD), 28, t, F_BOLD, playing ? acc : C_BRIGHT, 2);
        note_name(lab_hz, t, sizeof(t));
        gfx_text_center(SCREEN_W / 2, 60, t, F_SMALL, C_DIM);
        // the Hz bar
        gfx_round_rect(BAR_X, 80, BAR_W, 8, 4, C_CARD2);
        gfx_round_rect(BAR_X, 80, hz_to_x(lab_hz) - BAR_X + 4, 8, 4, acc);
        gfx_circle(hz_to_x(lab_hz), 84, 7, row == 0 ? C_BRIGHT : C_TEXT);
        static const int MARK[] = {20, 100, 1000, 10000, 20000};
        static const char *const MARKT[] = {"20", "100", "1k", "10k", "20k"};
        for (int i = 0; i < 5; i++) gfx_text_center(hz_to_x(MARK[i]), 92, MARKT[i], F_SMALL, C_DIM);
        // the settings
        static const char *const SIDE[3] = {"Both sides", "Left only", "Right only"};
        const char *val[4];
        char vol[16];
        snprintf(vol, sizeof(vol), "%d %%", (int)lroundf(lab_vol * 100));
        snprintf(t, sizeof(t), "%.0f Hz", lab_hz);
        val[0] = t; val[1] = WAVE_NAME[lab_wave]; val[2] = vol; val[3] = SIDE[lab_side];
        static const char *const LABEL[4] = {"Pitch", "Wave", "Volume", "Speaker"};
        for (int i = 0; i < 4; i++)
        {
            int y = 110 + i * 22;
            if (i == row) gfx_round_rect(8, y - 2, 196, 20, 6, C_CARD2);
            gfx_text(16, y, LABEL[i], F_BOLDS, i == row ? acc : C_TEXT, 0);
            gfx_text(80, y, val[i], F_SMALL, i == row ? C_BRIGHT : C_TEXT, 120);
            if (i == row) { gfx_text(190, y, ">", F_SMALL, C_DIM, 0); gfx_text(70, y, "<", F_SMALL, C_DIM, 0); }
        }
        // what the speaker sends (live)
        gfx_round_rect(212, 106, 100, 88, 8, C_CARD);
        gfx_rect(216, 150, 92, 1, C_CARD2);
        for (int i = 0; i < 91; i++)
        {
            int v = playing ? lab_scope[i] * 38 / 14000 : 0;
            if (v > 40) v = 40;
            if (v < -40) v = -40;
            gfx_rect(216 + i, 150 - v, 2, 2, acc);
        }
        gfx_text_center(262, 196, playing ? "playing" : "click = play", F_SMALL, playing ? acc : C_DIM);
        gfx_text_center(SCREEN_W / 2, 204, lab_hz > 16000 ? "Most grown-ups can't hear this high!" : lab_hz < 60 ? "Small speakers can hardly play this low" : "",
                        F_SMALL, C_ORANGE);
        lcd_flush();

        input_event_t ev = input_poll();
        held = ev != EV_NONE && ev == last_ev ? held + 1 : 0;
        if (ev != EV_NONE) last_ev = ev;
        if (want_back() || ev == EV_STOP) break;
        if (ev == EV_UP) row = (row + 3) % 4;
        if (ev == EV_DOWN) row = (row + 1) % 4;
        if (ev == EV_LEFT || ev == EV_RIGHT)
        {
            int d = ev == EV_RIGHT ? 1 : -1;
            if (row == 0) lab_hz = hz_step(lab_hz, d, held);
            if (row == 1) lab_wave = (lab_wave + W_N + d) % W_N;
            if (row == 2) { float v = lab_vol + d * 0.05f; lab_vol = v < 0.05f ? 0.05f : v > 1 ? 1 : v; }
            if (row == 3) lab_side = (lab_side + 3 + d) % 3;
        }
        if (ev == EV_SELECT) playing = !playing;
        if (ev == EV_OPTION)   // the next "nice" pitch
        {
            int k = 0;
            while (k < (int)(sizeof(NICE) / sizeof(NICE[0])) && NICE[k] <= lab_hz + 0.5f) k++;
            lab_hz = k < (int)(sizeof(NICE) / sizeof(NICE[0])) ? NICE[k] : NICE[0];
            row = 0;
        }
        int tx, ty;
        if (touch_read(&tx, &ty) && ty >= 72 && ty < 104) { lab_hz = x_to_hz(tx); row = 0; }
        pause_ms(15);
    }
    lab_mode = 0;
}

// the ready-made sound effects
static const struct { const char *name; snd_fx_t fx; } PRESET[] = {
    {"Pop",       {900, 200, 0.5f, 0.09f, 0.002f, 0, 0, 0, 1, 0, W_SINE}},
    {"Boing",     {140, 420, 0.7f, 0.55f, 0.005f, 0.25f, 16, 0, 1, 0, W_SINE}},
    {"Laser",     {1800, 180, 0.6f, 0.25f, 0.002f, 0, 0, 0, 1, 0, W_SQUARE}},
    {"Coin",      {988, 988, 1, 0.4f, 0.002f, 0, 0, 0.07f, 1.335f, 0, W_SQUARE}},
    {"Jump",      {300, 760, 0.8f, 0.2f, 0.003f, 0, 0, 0, 1, 0, W_SQUARE}},
    {"Explosion", {1400, 60, 0.5f, 1.0f, 0.004f, 0, 0, 0, 1, 0, W_NOISE}},
    {"Bubbles",   {300, 1400, 2.0f, 0.5f, 0.004f, 0, 0, 0, 1, 0.1f, W_SINE}},
    {"Whoosh",    {500, 4000, 1.0f, 0.5f, 0.22f, 0, 0, 0, 1, 0, W_NOISE}},
    {"Siren",     {720, 720, 1, 1.8f, 0.05f, 0.28f, 1.6f, 0, 1, 0, W_TRIANGLE}},
    {"Robot",     {180, 240, 1, 0.7f, 0.01f, 0.5f, 28, 0, 1, 0.175f, W_SQUARE}},
    {"Power-up",  {260, 1100, 0.7f, 0.75f, 0.003f, 0.04f, 22, 0, 1, 0.19f, W_SQUARE}},
    {"Ouch",      {650, 150, 0.6f, 0.25f, 0.002f, 0, 0, 0, 1, 0, W_SAW}},
    {"Blip",      {1500, 1500, 1, 0.06f, 0.002f, 0, 0, 0, 1, 0, W_SQUARE}},
    {"Zap",       {2600, 90, 0.4f, 0.14f, 0.001f, 0, 0, 0, 1, 0, W_SAW}},
    {"Ding",      {1320, 1320, 1, 0.9f, 0.002f, 0.004f, 6, 0, 1, 0, W_SINE}},
};
#define PRESET_N (int)(sizeof(PRESET) / sizeof(PRESET[0]))
#define MY_N 6

typedef struct { char name[24]; snd_fx_t fx; } my_snd_t;

static void random_fx(snd_fx_t *e, char *name, int n)
{
    static const char *const ADJ[] = {"Wobbly", "Sparkly", "Spooky", "Bouncy", "Tiny", "Mega", "Slimy", "Zippy", "Grumpy", "Cosmic", "Fizzy", "Crunchy", "Silly", "Turbo"};
    static const char *const NOUN[] = {"Zap", "Boing", "Blip", "Whoosh", "Bloop", "Beep", "Ping", "Splat", "Wobble", "Zoom", "Plonk", "Twang", "Fizz", "Honk"};
    uint32_t r = esp_random();
    e->wave = r % W_N;
    e->f0 = 80 + esp_random() % 2400;
    e->f1 = (esp_random() % 3 == 0) ? e->f0 : 60 + esp_random() % 2600;
    e->curve = 0.3f + (esp_random() % 250) / 100.0f;
    e->dur = 0.06f + (esp_random() % 90) / 100.0f;
    e->attack = (esp_random() % 4 == 0) ? e->dur * 0.3f : 0.002f;
    e->vib_depth = (esp_random() % 3 == 0) ? (esp_random() % 40) / 100.0f : 0;
    e->vib_rate = 2 + esp_random() % 30;
    e->arp_t = (esp_random() % 4 == 0) ? e->dur * 0.3f : 0;
    e->arp_mul = 0.5f + (esp_random() % 150) / 100.0f;
    e->repeat = (esp_random() % 4 == 0) ? e->dur / (2 + esp_random() % 4) : 0;
    if (e->wave == W_NOISE) { e->f0 = 200 + esp_random() % 4000; e->f1 = 100 + esp_random() % 4000; }
    snprintf(name, n, "%s %s", ADJ[esp_random() % 14], NOUN[esp_random() % 14]);
}

static void play_fx(const snd_fx_t *e)
{
    lab_mode = 0;
    pause_ms(15);
    lab_fx = *e;
    lab_fx_seq++;
    lab_mode = 2;
}

static void sound_effects(void)
{
    my_snd_t my[MY_N];
    int my_n = 0;
    nvs_handle_t h;
    size_t sz = sizeof(my);
    if (nvs_open("soundlab", NVS_READONLY, &h) == ESP_OK)
    {
        if (nvs_get_blob(h, "my", my, &sz) == ESP_OK) my_n = sz / sizeof(my_snd_t);
        nvs_close(h);
    }
    snd_fx_t rnd_fx = PRESET[0].fx;
    char rnd_name[24] = "";
    int sel = 0;
    const int COLS = 4, BW = 76, BH = 26;
    wait_release();
    while (1)
    {
        int n = PRESET_N + 1 + my_n;   // + the random button + my sounds
        gfx_clear(C_BG);
        header("Sound effects", "click: play  D: keep the random one  B: back");
        for (int i = 0; i < n; i++)
        {
            int x = 4 + (i % COLS) * (BW + 3), y = 26 + (i / COLS) * (BH + 3);
            bool s = i == sel;
            const char *name;
            uint16_t bg = C_CARD;
            if (i < PRESET_N) name = PRESET[i].name;
            else if (i == PRESET_N) { name = "\xF0\x9F\x8E\xB2 Random"; bg = HEX(0x6A3AB0); }
            else { name = my[i - PRESET_N - 1].name; bg = HEX(0x2A5A3A); }
            if (s) gfx_round_rect(x - 2, y - 2, BW + 4, BH + 4, 8, acc);
            gfx_round_rect(x, y, BW, BH, 7, s ? C_CARD2 : bg);
            gfx_text(x + 6, y + 6, name, F_SMALL, s ? C_BRIGHT : C_TEXT, BW - 10);
        }
        if (rnd_name[0])
        {
            char t[48];
            snprintf(t, sizeof(t), "Random made: %s", rnd_name);
            gfx_text_center(SCREEN_W / 2, 206, t, F_BOLDS, acc);
        }
        // the live wave
        if (lab_mode == 2)
            for (int i = 0; i < 160; i++) { int v = lab_scope[i] * 8 / 14000; gfx_rect(80 + i, 196 - v, 1, 1, acc); }
        lcd_flush();

        input_event_t ev = input_poll();
        if (want_back() || ev == EV_STOP) break;
        if (ev == EV_LEFT && sel > 0) sel--;
        if (ev == EV_RIGHT && sel < n - 1) sel++;
        if (ev == EV_UP && sel >= COLS) sel -= COLS;
        if (ev == EV_DOWN) sel = sel + COLS < n ? sel + COLS : n - 1;
        int tx, ty, hit = -1;
        if (touch_tap(&tx, &ty) && ty >= 26)
        {
            int c = (tx - 4) / (BW + 3), r = (ty - 26) / (BH + 3), k = r * COLS + c;
            if (c >= 0 && c < COLS && k < n) hit = sel = k;
        }
        if (ev == EV_SELECT || hit >= 0)
        {
            if (sel < PRESET_N) play_fx(&PRESET[sel].fx);
            else if (sel == PRESET_N) { random_fx(&rnd_fx, rnd_name, sizeof(rnd_name)); play_fx(&rnd_fx); }
            else play_fx(&my[sel - PRESET_N - 1].fx);
        }
        if (ev == EV_OPTION)
        {
            if (sel > PRESET_N)   // on one of mine: forget it
            {
                int k = sel - PRESET_N - 1;
                memmove(&my[k], &my[k + 1], (my_n - k - 1) * sizeof(my_snd_t));
                my_n--;
                sel--;
            }
            else if (rnd_name[0])   // keep the random one
            {
                if (my_n == MY_N) memmove(&my[0], &my[1], (MY_N - 1) * sizeof(my_snd_t));
                else my_n++;
                strlcpy(my[my_n - 1].name, rnd_name, sizeof(my[0].name));
                my[my_n - 1].fx = rnd_fx;
                rnd_name[0] = 0;
                sel = PRESET_N + my_n;
            }
            if (nvs_open("soundlab", NVS_READWRITE, &h) == ESP_OK)
            {
                nvs_set_blob(h, "my", my, my_n * sizeof(my_snd_t));
                nvs_commit(h);
                nvs_close(h);
            }
        }
        pause_ms(15);
    }
    lab_mode = 0;
}

static void test_soundlab(void)
{
    wait_release();
    if (!lab_start())
    {
        gfx_clear(C_BG);
        header("Sound lab", NULL);
        gfx_text_center(SCREEN_W / 2, 100, "The sound chip didn't start", F_BOLD, C_ORANGE);
        lcd_flush();
        pause_ms(2000);
        return;
    }
    static const char *const ITEMS[3] = {"Tone maker", "Sound effects", "Back"};
    static const char *const INFO[3] = {"choose the Hz (20 - 20000), the wave, the side", "pop, boing, laser... and random ones", ""};
    int sel = 0;
    while (1)
    {
        gfx_clear(C_BG);
        header("Sound lab", "click: open    B: back");
        for (int i = 0; i < 3; i++)
        {
            int y = 50 + i * 50;
            bool s = i == sel;
            if (s) gfx_round_rect(18, y - 2, SCREEN_W - 36, 44, 10, acc);
            gfx_round_rect(20, y, SCREEN_W - 40, 40, 9, s ? C_CARD2 : C_CARD);
            gfx_text(34, y + 4, ITEMS[i], F_BOLD, C_BRIGHT, 0);
            gfx_text(34, y + 22, INFO[i], F_SMALL, C_DIM, 250);
        }
        lcd_flush();
        input_event_t ev = input_poll();
        if (want_back() || ev == EV_STOP) break;
        if (ev == EV_UP) sel = (sel + 2) % 3;
        if (ev == EV_DOWN) sel = (sel + 1) % 3;
        int tx, ty, hit = -1;
        if (touch_tap(&tx, &ty) && ty >= 50 && ty < 200) hit = sel = (ty - 50) / 50;
        if (ev == EV_SELECT || hit >= 0)
        {
            if (sel == 0) tone_maker();
            else if (sel == 1) sound_effects();
            else break;
            wait_release();
        }
        pause_ms(15);
    }
    lab_stop();
}

// ------------------------------------------------------------------ emoji

const char *emo_name(int i);   // common/emoji_names.c

static void test_emoji(void)
{
    wait_release();
    int n = emo_count();
    if (!n)
    {
        gfx_clear(C_BG);
        header("Emoji test", "any button = back");
        gfx_text_center(SCREEN_W / 2, 70, "No emoji pictures found!", F_BOLD, C_ORANGE);
        gfx_text_center(SCREEN_W / 2, 100, "They live in the flash chip, next to", F_SMALL, C_TEXT);
        gfx_text_center(SCREEN_W / 2, 116, "the Station. Flash them again on the PC:", F_SMALL, C_TEXT);
        gfx_text_center(SCREEN_W / 2, 140, "allinone.ps1 flash COMx station", F_BOLDS, C_BRIGHT);
        lcd_flush();
        while (!input_buttons_raw()) { int tx, ty; if (touch_tap(&tx, &ty)) break; pause_ms(10); }
        wait_release();
        return;
    }
    const int COLS = 11, ROWSV = 5, CELL = 28, GX = 6, GY = 26;
    int sel = 0, top = 0;
    int64_t pop_at = 0;
    uint16_t *fb = lcd_framebuffer();
    while (1)
    {
        int row = sel / COLS, rows = (n + COLS - 1) / COLS;
        if (row < top) top = row;
        if (row >= top + ROWSV) top = row - ROWSV + 1;
        gfx_clear(C_BG);
        header("Emoji test", "move: choose  click: random  D: page  B: back");
        for (int r = 0; r < ROWSV; r++)
            for (int c = 0; c < COLS; c++)
            {
                int k = (top + r) * COLS + c;
                if (k >= n) break;
                int x = GX + c * CELL, y = GY + r * CELL;
                if (k == sel) gfx_round_rect(x - 2, y - 2, CELL, CELL, 6, acc);
                emo_draw(fb, SCREEN_W, SCREEN_H, x + 2, y + 2, emo_at(k), 20);
            }
        // scroll bar
        gfx_rect(SCREEN_W - 4, GY, 2, ROWSV * CELL, C_CARD2);
        int bh = ROWSV * CELL * ROWSV / rows;
        gfx_rect(SCREEN_W - 4, GY + (ROWSV * CELL - bh) * top / (rows - ROWSV > 0 ? rows - ROWSV : 1), 2, bh, acc);
        // the chosen one, big (it "pops" after a random pick)
        int64_t age = ms() - pop_at;
        int big = age < 250 ? 24 + (int)(age * 24 / 250) : 48;
        gfx_round_rect(6, 170, 56, 50, 8, C_CARD);
        emo_draw(fb, SCREEN_W, SCREEN_H, 34 - big / 2, 195 - big / 2, emo_at(sel), big);
        char t[64];
        const char *nm = emo_name(sel);
        gfx_text(70, 168, nm[0] ? nm : "(no name)", F_BOLDS, C_BRIGHT, 244);
        snprintf(t, sizeof(t), "U+%04lX     %d of %d", (unsigned long)emo_at(sel), sel + 1, n);
        gfx_text(70, 184, t, F_SMALL, C_DIM, 0);
        gfx_text(70, 202, "Text: I \xE2\x9D\xA4 \xF0\x9F\x8D\x95 + \xF0\x9F\x8E\xAE! \xF0\x9F\x98\x80\xF0\x9F\x91\x8D", F_TEXT, C_TEXT, 244);
        lcd_flush();

        input_event_t ev = input_poll();
        if (want_back() || ev == EV_STOP) break;
        if (ev == EV_LEFT && sel > 0) sel--;
        if (ev == EV_RIGHT && sel < n - 1) sel++;
        if (ev == EV_UP && sel >= COLS) sel -= COLS;
        if (ev == EV_DOWN) sel = sel + COLS < n ? sel + COLS : n - 1;
        if (ev == EV_OPTION) sel = sel + COLS * ROWSV < n ? sel + COLS * ROWSV : 0;   // next page
        if (ev == EV_SELECT) { sel = esp_random() % n; pop_at = ms(); top = sel / COLS; }
        int tx, ty;
        if (touch_tap(&tx, &ty) && ty >= GY && ty < GY + ROWSV * CELL && tx >= GX && tx < GX + COLS * CELL)
        {
            int k = (top + (ty - GY) / CELL) * COLS + (tx - GX) / CELL;
            if (k < n) sel = k;
        }
        pause_ms(15);
    }
}

// ------------------------------------------------------------------ touch: tap the dots

#define DOTS 10

static void touch_dots(void)
{
    int dx[DOTS], dy[DOTS], hx[DOTS], hy[DOTS];
    for (int i = 0; i < DOTS; i++) { dx[i] = 24 + esp_random() % 272; dy[i] = 40 + esp_random() % 170; }
    int done = 0;
    int64_t shown = ms();
    wait_release();
    while (done < DOTS)
    {
        gfx_clear(C_BG);
        char t[48];
        snprintf(t, sizeof(t), "Tap the middle of the dot: %d / %d", done + 1, DOTS);
        header("Tap the dots", "B = back");
        gfx_text_center(SCREEN_W / 2, 24, t, F_SMALL, C_DIM);
        for (int i = 0; i < done; i++)   // the ones before: where you tapped
        {
            gfx_circle(dx[i], dy[i], 3, C_DIM);
            gfx_rect(hx[i] - 1, hy[i] - 1, 3, 3, C_ORANGE);
        }
        int pulse = (int)((ms() - shown) / 80 % 4);
        gfx_circle(dx[done], dy[done], 12 + pulse, acc);
        gfx_circle(dx[done], dy[done], 8, C_BRIGHT);
        gfx_circle(dx[done], dy[done], 3, acc);
        lcd_flush();
        if (want_back()) return;
        int tx, ty;
        if (touch_tap(&tx, &ty) && ty > 22)
        {
            hx[done] = tx;
            hy[done] = ty;
            done++;
            shown = ms();
        }
        pause_ms(15);
    }
    // the result: every dot with a line to your tap
    float sum = 0, worst = 0;
    for (int i = 0; i < DOTS; i++)
    {
        float d = sqrtf((float)((hx[i] - dx[i]) * (hx[i] - dx[i]) + (hy[i] - dy[i]) * (hy[i] - dy[i])));
        sum += d;
        if (d > worst) worst = d;
    }
    float avg = sum / DOTS;
    gfx_clear(C_BG);
    header("Tap the dots", "any button = back");
    for (int i = 0; i < DOTS; i++)
    {
        int n = abs(hx[i] - dx[i]) > abs(hy[i] - dy[i]) ? abs(hx[i] - dx[i]) : abs(hy[i] - dy[i]);
        for (int k = 0; k <= n; k++) gfx_rect(dx[i] + (hx[i] - dx[i]) * k / (n ? n : 1), dy[i] + (hy[i] - dy[i]) * k / (n ? n : 1), 1, 1, C_ORANGE);
        gfx_circle(dx[i], dy[i], 4, acc);
        gfx_rect(hx[i] - 1, hy[i] - 1, 3, 3, C_ORANGE);
    }
    const char *verdict = avg < 6 ? "Super accurate!" : avg < 12 ? "Good!" : "A bit off: redo the touch setup";
    uint16_t vc = avg < 6 ? C_GREEN : avg < 12 ? acc : C_ORANGE;
    gfx_round_rect(40, 92, 240, 58, 10, C_BAR);
    gfx_text_center(SCREEN_W / 2, 98, verdict, F_BOLD, vc);
    char t[64];
    snprintf(t, sizeof(t), "off by %.1f pixels on average, at most %.0f", avg, worst);
    gfx_text_center(SCREEN_W / 2, 122, t, F_SMALL, C_TEXT);
    if (avg >= 12) gfx_text_center(SCREEN_W / 2, 136, "Settings > Calibrate the touch screen", F_SMALL, C_DIM);
    lcd_flush();
    wait_release();
    while (!input_buttons_raw()) { int tx, ty; if (touch_tap(&tx, &ty)) break; pause_ms(10); }
    wait_release();
}

// ------------------------------------------------------------------ SD card

static void test_sd(void)
{
    wait_release();
    gfx_clear(C_BG);
    header("SD card test", NULL);
    gfx_text_center(SCREEN_W / 2, 100, "Testing...", F_BOLD, C_BRIGHT);
    lcd_flush();

    lk_info_t info = {0};
    bool board = link_ping(&info);
    bool mounted = board && info.sd_ok && link_mount_sd(SD_MOUNT);
    const char *path = SD_MOUNT "/sdtest.tmp";
    const int SIZE = 256 * 1024;
    uint8_t *buf = heap_caps_malloc(16384, MALLOC_CAP_SPIRAM);
    long wkb = -1, rkb = -1;
    bool same = false;
    if (mounted && buf)
    {
        // write 256 KB of a known pattern, read it back, compare, delete
        int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        int64_t t = esp_timer_get_time();
        int written = 0;
        if (fd >= 0)
        {
            for (int off = 0; off < SIZE; off += 16384)
            {
                for (int i = 0; i < 16384; i++) buf[i] = (uint8_t)((off + i) * 7 + 3);
                if (write(fd, buf, 16384) != 16384) break;
                written += 16384;
            }
            close(fd);
        }
        int64_t us = esp_timer_get_time() - t;
        if (written == SIZE && us > 0) wkb = (long)((int64_t)SIZE * 1000000 / 1024 / us);
        fd = open(path, O_RDONLY);
        t = esp_timer_get_time();
        int got = 0;
        same = fd >= 0;
        if (fd >= 0)
        {
            for (int off = 0; off < SIZE; off += 16384)
            {
                if (read(fd, buf, 16384) != 16384) { same = false; break; }
                for (int i = 0; i < 16384; i++)
                    if (buf[i] != (uint8_t)((off + i) * 7 + 3)) { same = false; break; }
                got += 16384;
            }
            close(fd);
        }
        us = esp_timer_get_time() - t;
        if (got == SIZE && us > 0) rkb = (long)((int64_t)SIZE * 1000000 / 1024 / us);
        unlink(path);
    }
    free(buf);

    gfx_clear(C_BG);
    header("SD card test", "any button = back");
    char v[48];
    result_line(36, "Camera board answers", board ? "yes" : "NO", board ? C_GREEN : C_RED);
    result_line(58, "SD card in the camera board", board && info.sd_ok ? "yes" : "NO", board && info.sd_ok ? C_GREEN : C_RED);
    if (board && info.sd_ok)
    {
        snprintf(v, sizeof(v), "%lu MB (%lu MB free)", (unsigned long)info.sd_total_mb, (unsigned long)info.sd_free_mb);
        result_line(80, "Size", v, C_BRIGHT);
    }
    if (wkb >= 0) snprintf(v, sizeof(v), "%ld KB/s", wkb); else snprintf(v, sizeof(v), "failed");
    result_line(102, "Write 256 KB", mounted ? v : "-", wkb >= 0 ? C_GREEN : C_RED);
    if (rkb >= 0) snprintf(v, sizeof(v), "%ld KB/s", rkb); else snprintf(v, sizeof(v), "failed");
    result_line(124, "Read it back", mounted ? v : "-", rkb >= 0 ? C_GREEN : C_RED);
    result_line(146, "Same data came back", mounted ? (same ? "yes" : "NO") : "-", same ? C_GREEN : C_RED);
    snprintf(v, sizeof(v), "%.1f MHz", link_get_hz() / 1e6);
    result_line(168, "Wire speed", v, C_DIM);
    bool all = board && info.sd_ok && same && wkb >= 0 && rkb >= 0;
    gfx_text_center(SCREEN_W / 2, 194, all ? "SD card OK!" : !board ? "Check the 4 link wires + GND" : "Is the SD card in?",
                    F_BOLD, all ? C_GREEN : C_ORANGE);
    lcd_flush();
    while (!input_buttons_raw()) { int tx, ty; if (touch_tap(&tx, &ty)) break; pause_ms(10); }
    wait_release();
}

// ------------------------------------------------------------------ camera

static void test_camera(void)
{
    wait_release();
    lk_info_t info = {0};
    if (!link_ping(&info) || !info.cam_ok)
    {
        gfx_clear(C_BG);
        header("Camera test", "any button = back");
        gfx_text_center(SCREEN_W / 2, 80, link_alive() ? "The camera doesn't answer" : "No camera board", F_BOLD, C_ORANGE);
        gfx_text_center(SCREEN_W / 2, 106, link_alive() ? "Is the camera ribbon cable in?" : "Check the 4 link wires + GND", F_SMALL, C_TEXT);
        lcd_flush();
        while (!input_buttons_raw()) pause_ms(10);
        wait_release();
        return;
    }
    #define JPG_MAX (96 * 1024)
    uint8_t *jpg = heap_caps_malloc(JPG_MAX, MALLOC_CAP_SPIRAM);
    uint16_t *pic = jpeg_calloc_align(SCREEN_W * SCREEN_H * 2, 16);
    jpeg_dec_handle_t dec = NULL;
    jpeg_dec_config_t cfg = DEFAULT_JPEG_DEC_CONFIG();
    cfg.output_type = JPEG_PIXEL_FORMAT_RGB565_BE;
    if (!jpg || !pic || jpeg_dec_open(&cfg, &dec) != JPEG_ERR_OK) goto out;
    uint32_t num = 0, frames = 0;
    int64_t fps_t = ms();
    int fps = 0;
    char toast[64] = "";
    int64_t toast_until = 0;
    uint32_t prev = input_buttons_raw();
    while (1)
    {
        uint32_t now = input_buttons_raw(), p = now & ~prev;
        prev = now;
        int tx, ty;
        bool tap = touch_tap(&tx, &ty);
        if ((p & TB_B) || (tap && ty < 24 && tx < 90)) break;
        lk_frame_t fi;
        int n = link_cam_frame(jpg, JPG_MAX, &num, &fi);
        if (n > 0)
        {
            jpeg_dec_io_t io = {.inbuf = jpg, .inbuf_len = n, .outbuf = (uint8_t *)pic};
            jpeg_dec_header_info_t hi;
            if (jpeg_dec_parse_header(dec, &io, &hi) == JPEG_ERR_OK && hi.width == SCREEN_W && hi.height == SCREEN_H &&
                jpeg_dec_process(dec, &io) == JPEG_ERR_OK)
                frames++;
        }
        if (ms() - fps_t >= 1000) { fps = frames; frames = 0; fps_t = ms(); }
        memcpy(lcd_framebuffer(), pic, SCREEN_W * SCREEN_H * 2);
        char t[48];
        snprintf(t, sizeof(t), "%s  %d fps on screen", info.cam_name, fps);
        gfx_round_rect(4, 4, gfx_text_width(t, F_SMALL) + 12, 18, 8, HEX(0x000000));
        gfx_text(10, 6, t, F_SMALL, C_BRIGHT, 0);
        gfx_round_rect(46, 216, 228, 20, 10, HEX(0x000000));
        gfx_text_center(SCREEN_W / 2, 219, "A = take a photo    B = back", F_SMALL, C_BRIGHT);
        if ((p & TB_A) || (tap && ty > 24))
        {
            char path[64];
            bool ok = link_photo(path, sizeof(path));
            snprintf(toast, sizeof(toast), ok ? "Photo saved: %s" : "Photo failed", ok ? path + 3 : "");
            toast_until = ms() + 2500;
        }
        if (ms() < toast_until)
        {
            gfx_round_rect(20, 100, 280, 30, 12, acc);
            gfx_text_center(SCREEN_W / 2, 107, toast, F_BOLDS, HEX(0x000000));
        }
        lcd_flush();
        pause_ms(5);
    }
out:
    if (dec) jpeg_dec_close(dec);
    if (pic) jpeg_free_align(pic);
    free(jpg);
    wait_release();
}

// ------------------------------------------------------------------ motion sensor

__attribute__((unused)) static void test_motion(void)
{
    wait_release();
    bool ok = mpu_init();
    mpu_on();
    int shakes = 0;
    while (!want_back())
    {
        gfx_clear(C_BG);
        header("Motion sensor test", "tilt it, shake it   B = back");
        if (!ok || !mpu_present())
        {
            gfx_text_center(SCREEN_W / 2, 80, "No motion sensor found", F_BOLD, C_ORANGE);
            gfx_text_center(SCREEN_W / 2, 106, TXT_MPU_PINS, F_SMALL, C_TEXT);
        }
        else
        {
            float x = 0, y = 0;
            if (mpu_calibrated()) mpu_tilt(&x, &y);
            else mpu_motion(&x, &y);
            if (mpu_shaken()) shakes++;
            // a spirit level: the bubble moves the way you tilt
            int cx = 110, cy = 122, r = 76;
            gfx_circle(cx, cy, r + 3, C_CARD2);
            gfx_circle(cx, cy, r, HEX(0x16341F));
            gfx_circle(cx, cy, 14, HEX(0x1E4A2C));
            float bx = x, by = y;
            if (bx > 1) bx = 1;
            if (bx < -1) bx = -1;
            if (by > 1) by = 1;
            if (by < -1) by = -1;
            gfx_circle(cx + (int)(bx * (r - 12)), cy + (int)(by * (r - 12)), 11, C_GREEN);
            char t[40];
            snprintf(t, sizeof(t), "x %+.2f", x);
            gfx_text(210, 60, t, F_BOLD, C_BRIGHT, 0);
            snprintf(t, sizeof(t), "y %+.2f", y);
            gfx_text(210, 84, t, F_BOLD, C_BRIGHT, 0);
            snprintf(t, sizeof(t), "shakes: %d", shakes);
            gfx_text(210, 120, t, F_BOLD, shakes ? acc : C_DIM, 0);
            if (!mpu_calibrated()) gfx_text(200, 150, "(raw: tilt not set up)", F_SMALL, C_DIM, 0);
        }
        lcd_flush();
        pause_ms(20);
    }
    mpu_off();   // sleep again (and the board LED off: same wire)
}

// ------------------------------------------------------------------ temperature sensor

__attribute__((unused)) static void test_temp(void)
{
    static bool started;
    wait_release();
    if (!started) { dht_start(); started = true; }
    while (!want_back())
    {
        gfx_clear(C_BG);
        header("Temperature test", "B = back   (a new reading every few seconds)");
        float t, h;
        if (dht_get(&t, &h))
        {
            char s[24];
            snprintf(s, sizeof(s), "%.0f C", t);
            gfx_text_big(SCREEN_W / 2 - gfx_text_width(s, F_BOLD) * 3 / 2, 60, s, F_BOLD, C_ORANGE, 3);
            snprintf(s, sizeof(s), "humidity %.0f %%", h);
            gfx_text_center(SCREEN_W / 2, 130, s, F_BOLD, HEX(0x6FB8FF));
            gfx_text_center(SCREEN_W / 2, 160, "Breathe on it: both numbers go up", F_SMALL, C_DIM);
        }
        else if (dht_missing())
        {
            gfx_text_center(SCREEN_W / 2, 80, "No temperature sensor", F_BOLD, C_ORANGE);
            gfx_text_center(SCREEN_W / 2, 106, "DHT11 data = " TXT_DHT_PIN ", 3V3, GND", F_SMALL, C_TEXT);
        }
        else
            gfx_text_center(SCREEN_W / 2, 100, "Reading...", F_BOLD, C_TEXT);
        lcd_flush();
        pause_ms(100);
    }
}

// ------------------------------------------------------------------ pin check: which wires are connected?
// Parts that can talk (touch chip, camera board / SD link, joystick) are asked directly.
// Every other pin gets an electrical check:
//   1. the ESP's own weak pull-up, then pull-down: does something outside hold the pin HIGH or LOW?
//   2. how fast the pin charges through that weak pull: a wire + a chip on it is slower than a bare pin.
// The pins are set up differently afterwards, so leaving the test restarts the Boot Manager.

enum { PK_SCREEN, PK_WIRE, PK_BUTTON, PK_PULLUP, PK_ADC, PK_LINK, PK_TOUCH, PK_KEYS };
typedef struct { int8_t pin; const char *part, *name; uint8_t kind; } pin_t;
static pin_t PINS[] = {
#if CONFIG_IDF_TARGET_ESP32P4
    {-1, "Screen", "SCK MOSI CS DC RST", PK_SCREEN},
    {PIN_LCD_MISO, "Screen/touch", "MISO", PK_TOUCH},
    {PIN_TOUCH_CS, "Touch", "T_CS", PK_TOUCH},
    {20, "Joystick", "VRx", PK_ADC},
    {21, "Joystick", "VRy", PK_ADC},
    {PIN_JOY_SW, "Joystick", "SW (click)", PK_BUTTON},
    {47, "Screen light", "LED", PK_WIRE},
    {25, "Keypad", "row 1 (1 2 3 A)", PK_KEYS}, {36, "Keypad", "row 2 (4 5 6 B)", PK_KEYS},
    {6, "Keypad", "row 3 (7 8 9 C)", PK_KEYS}, {1, "Keypad", "row 4 (* 0 # D)", PK_KEYS},
    {7, "Keypad", "column 1 (1 4 7 *)", PK_KEYS}, {8, "Keypad", "column 2 (2 5 8 0)", PK_KEYS},
    {22, "Keypad", "column 3 (3 6 9 #)", PK_KEYS}, {0, "Keypad", "column 4 (A B C D)", PK_KEYS},
    {PIN_CAM_TX, "Camera board", "to its GPIO21", PK_LINK},
    {PIN_CAM_RX, "Camera board", "to its GPIO47", PK_LINK},
};
#else
    {-1, "Screen", "SCK MOSI CS DC RST", PK_SCREEN},
    {13, "Screen/touch", "MISO", PK_TOUCH},
    {16, "Touch", "T_CS", PK_TOUCH},
    {7, "Sound", "SCK (MCLK)", PK_WIRE},
    {4, "Sound", "BCK", PK_WIRE},
    {5, "Sound", "LCK", PK_WIRE},
    {6, "Sound", "DIN", PK_WIRE},
    {8, "SD/camera link", "SCK", PK_LINK},
    {15, "SD/camera link", "MOSI", PK_LINK},
    {46, "SD/camera link", "MISO", PK_LINK},
    {18, "SD/camera link", "CS", PK_LINK},
    {1, "Joystick", "VRx", PK_ADC},
    {2, "Joystick", "VRy", PK_ADC},
    {21, "Joystick", "SW (click)", PK_BUTTON},
    {3, "Button", "A", PK_BUTTON},
    {39, "Button", "B", PK_BUTTON},
    {40, "Button", "C", PK_BUTTON},
    {41, "Button", "MENU", PK_BUTTON},
    {42, "Button", "MODE", PK_BUTTON},
    {38, "Motion sensor", "SDA", PK_PULLUP},
    {48, "Motion sensor", "SCL", PK_PULLUP},
    {47, "Temp sensor", "DATA", PK_PULLUP},
};
#endif
#define PIN_N (int)(sizeof(PINS) / sizeof(PINS[0]))
#if CONFIG_IDF_TARGET_ESP32P4
// Every free pin of the P4 board has its own job or its own length of copper, so instead of one bare pin to compare
// with there is a list: how many ns each pin needs with nothing attached (measured on this board).
static int bare_ns(int pin)
{
    static const int16_t B[][2] = {{24, 443}, {25, 480}, {46, 705}, {47, 700}, {48, 710}, {26, 480}, {20, 525}, {21, 525},
                                   {2, 420}, {3, 420}, {PIN_TOUCH_CS, 458}};
    for (int i = 0; i < (int)(sizeof(B) / sizeof(B[0])); i++) if (B[i][0] == pin) return B[i][1];
    return 480;
}
#define REF_OF(pin) bare_ns(pin)
#else
#define REF_OF(pin) ref
#define REF_PIN 45            // a pin nothing is wired to: how fast a bare pin charges
#endif

enum { ST_OK, ST_MAYBE, ST_NONE, ST_LOW, ST_INFO };
typedef struct { uint8_t st; char txt[18]; const char *why; } pin_res_t;
static pin_res_t pres[PIN_N];
static portMUX_TYPE pin_mux = portMUX_INITIALIZER_UNLOCKED;

static int level_with(int pin, bool up)
{
    gpio_config_t c = {.pin_bit_mask = 1ULL << pin, .mode = GPIO_MODE_INPUT, .pull_up_en = up, .pull_down_en = !up};
    gpio_config(&c);
    esp_rom_delay_us(3000);
    int s = 0;
    for (int i = 0; i < 8; i++) { s += gpio_get_level(pin); esp_rom_delay_us(50); }
    return s >= 4;
}

static int cmp_u32(const void *a, const void *b) { uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return x < y ? -1 : x > y; }

// nanoseconds until the pin, driven to the other level and then let go, reaches 'up' through the weak pull.
// The pin is read with "dedicated GPIO" (one CPU instruction, ~20 ns) - the normal way takes ~140 ns, too rough.
static int charge_ns(int pin, bool up)
{
    gpio_config_t c = {.pin_bit_mask = 1ULL << pin, .mode = GPIO_MODE_INPUT_OUTPUT, .pull_up_en = up, .pull_down_en = !up};
    gpio_config(&c);
    int arr[1] = {pin};
    dedic_gpio_bundle_handle_t b = NULL;
    dedic_gpio_bundle_config_t bc = {.gpio_array = arr, .array_size = 1, .flags = {.in_en = 1}};
    uint32_t mask = 0;
    if (dedic_gpio_new_bundle(&bc, &b) != ESP_OK) return -1;
    dedic_gpio_get_in_mask(b, &mask);
    uint32_t want = up ? mask : 0;
    uint32_t t[9];
    for (int r = 0; r < 9; r++)
    {
        gpio_ll_set_level(&GPIO, pin, !up);
        gpio_ll_output_enable(&GPIO, pin);
        esp_rom_delay_us(30);
        portENTER_CRITICAL(&pin_mux);
        uint32_t t0 = esp_cpu_get_cycle_count(), dt;
        gpio_ll_output_disable(&GPIO, pin);
        do dt = esp_cpu_get_cycle_count() - t0;
        while ((dedic_gpio_cpu_ll_read_in() & mask) != want && dt < 48000);
        portEXIT_CRITICAL(&pin_mux);
        t[r] = dt;
    }
    gpio_ll_output_disable(&GPIO, pin);
    dedic_gpio_del_bundle(b);
    qsort(t, 9, sizeof(t[0]), cmp_u32);
    return t[4] * 1000 / CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ;
}

static void set_res(int i, int st, const char *txt, const char *why)
{
    pres[i].st = st;
    snprintf(pres[i].txt, sizeof(pres[i].txt), "%s", txt);
    pres[i].why = why;
}

static void pin_progress(const char *what, int pct)
{
    gfx_clear(C_BG);
    header("Pin check", NULL);
    gfx_text_center(SCREEN_W / 2, 70, "Checking the wires...", F_BOLD, C_BRIGHT);
    gfx_text_center(SCREEN_W / 2, 96, "Don't press any button", F_SMALL, C_ORANGE);
    gfx_round_rect(40, 130, 240, 12, 6, C_CARD2);
    gfx_round_rect(40, 130, 240 * pct / 100 < 12 ? 12 : 240 * pct / 100, 12, 6, acc);
    gfx_text_center(SCREEN_W / 2, 152, what, F_SMALL, C_DIM);
    lcd_flush();
}

static void test_pins(void)
{
    wait_release();
    pin_progress("asking the parts", 0);

    // 1. parts that answer
    lk_info_t info = {0};
    bool link_ok = link_ping(&info);
    int touch_v = touch_chip_check();
    int jx[12], jy[12];
    for (int i = 0; i < 12; i++) { input_joy_raw(&jx[i], &jy[i]); pause_ms(5); }

    // 2. the bare pin, to compare with
#if !CONFIG_IDF_TARGET_ESP32P4
    level_with(REF_PIN, false);
    int ref = (charge_ns(REF_PIN, true) + charge_ns(REF_PIN, false)) / 2;
    gpio_reset_pin(REF_PIN);
    printf("pincheck: GPIO%d bare: rise %d fall %d\n", REF_PIN, charge_ns(REF_PIN, true), charge_ns(REF_PIN, false));
    gpio_reset_pin(REF_PIN);
    printf("pincheck: bare pin GPIO%d charges in %d ns; link %d, touch %d\n", REF_PIN, ref,
           link_ok, touch_v);
#endif

#if CONFIG_IDF_TARGET_ESP32P4
    for (int i = 0; i < PIN_N; i++) if (PINS[i].pin == 22 && PIN_LCD_CS == 22) PINS[i].pin = 24;   // (CS and column 3 swapped: fine)
    static uint32_t keys_seen;
    keys_seen |= pad_keys();
#endif
    for (int i = 0; i < PIN_N; i++)
    {
        const pin_t *p = &PINS[i];
        pin_progress(p->part, 5 + 90 * i / PIN_N);
        if (p->kind == PK_SCREEN) { set_res(i, ST_OK, "working", "You can read this, so the screen wires are fine."); continue; }
#if CONFIG_IDF_TARGET_ESP32P4
        if (p->kind == PK_KEYS) { set_res(i, ST_INFO, "see Keypad test", "A keypad can only be checked by pressing its keys: Tests > Keypad."); continue; }
        if (p->pin == 47) { set_res(i, ST_OK, "working", "The light of the screen is on (the * key changes it)."); continue; }
#endif
        if (p->kind == PK_ADC)
        {
            int *v = p->name[2] == 'x' ? jx : jy, lo = 4095, hi = 0, sum = 0;
            for (int k = 0; k < 12; k++) { lo = v[k] < lo ? v[k] : lo; hi = v[k] > hi ? v[k] : hi; sum += v[k]; }
            int avg = sum / 12;
            printf("pincheck: GPIO%d %s %s: adc %d..%d\n", p->pin, p->part, p->name, lo, hi);
            if (hi - lo < 120 && avg > 300 && avg < 3800) set_res(i, ST_OK, "connected", "The stick sends a steady middle value.");
            else if (hi - lo < 120) set_res(i, ST_MAYBE, avg <= 300 ? "at 0 V" : "at 3.3 V",
                                            "Stick pushed? Otherwise: check this wire and the joystick's +5V / GND.");
            else set_res(i, ST_NONE, "nothing found", "The value jumps around: the wire is loose or missing.");
            continue;
        }
        if (p->kind == PK_LINK && link_ok)
        {
            set_res(i, ST_OK, "working", "The camera board / SD answers, so these wires are fine.");
            continue;
        }
        if (p->kind == PK_TOUCH && touch_v >= 0)
        {
            set_res(i, ST_OK, "working", "The touch chip answers, so this wire is fine.");
            continue;
        }
        int up = level_with(p->pin, true), down = level_with(p->pin, false);
        int rise = charge_ns(p->pin, true), fall = charge_ns(p->pin, false);
        int t = (rise + fall) / 2;
        printf("pincheck: GPIO%d %s %s: pull-up reads %d, pull-down reads %d, charge %d / %d ns\n", p->pin, p->part,
               p->name, up, down, rise, fall);
        if (up && down)
        {
            if (p->kind == PK_PULLUP) set_res(i, ST_OK, "connected", "The part holds the line high, like it should.");
            else set_res(i, ST_MAYBE, "held HIGH", "Something holds it at 3.3 V (a pull-up resistor, or touching 3V3?)");
        }
        else if (!up && !down)
        {
            if (p->kind == PK_BUTTON) set_res(i, ST_LOW, "held LOW", "Button pressed, or the wire touches GND.");
            else set_res(i, ST_LOW, "held LOW!", "Pulled to GND: the part may have NO POWER (check its VCC wire), or a short to GND.");
        }
        else if (up && !down)
        {
            int pct = t * 100 / REF_OF(p->pin);   // compared with the bare pin
            if (p->kind == PK_PULLUP && fall > rise * 16 / 10)
                set_res(i, ST_OK, "connected", "The part holds the line up a little, like it should.");
            else if (pct >= 120)
                set_res(i, p->kind == PK_PULLUP ? ST_MAYBE : ST_OK, "wire found",
                        p->kind == PK_PULLUP ? "A wire is there, but the part doesn't hold it up: no power?"
                                             : "There is a wire with something on it.");
            else if (pct >= 108)
                set_res(i, ST_MAYBE, "maybe", "Only a little bit found: push this wire in on both ends.");
            else set_res(i, ST_NONE, "nothing found", "Nothing is attached (or the wire is loose): push it in on both ends.");
        }
        else set_res(i, ST_MAYBE, "strange", "It reads the opposite of the pull: a busy signal?");
        printf("pincheck:   -> %s (%d%% of the bare pin)\n", pres[i].txt, t * 100 / REF_OF(p->pin));
    }
    pin_progress("switching the board LED off", 100);
    sys_board_led_off();
    // the buttons + stick click back to normal, so B works on the result screen
    gpio_config_t io = {
        .pin_bit_mask = PAD_GPIO_MASK,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&io);
    pause_ms(50);
    wait_release();

    // 3. the results
    int n_ok = 0, n_bad = 0;
    for (int i = 0; i < PIN_N; i++) { if (pres[i].st == ST_OK) n_ok++; if (pres[i].st == ST_NONE || pres[i].st == ST_LOW) n_bad++; }
    printf("pincheck: %d ok, %d problems, %d to look at\n", n_ok, n_bad, PIN_N - n_ok - n_bad);
    const int ROWS_V = 8, RH = 19;
    int sel = 0, top = 0;
    while (!want_back())
    {
        input_event_t ev = input_poll();
        if (ev == EV_UP && sel > 0) sel--;
        if (ev == EV_DOWN && sel < PIN_N - 1) sel++;
        if (ev == EV_STOP) break;
        if (sel < top) top = sel;
        if (sel >= top + ROWS_V) top = sel - ROWS_V + 1;
        gfx_clear(C_BG);
        header("Pin check", "^v = look at a pin    B = done (restarts)");
        char s[64];
        snprintf(s, sizeof(s), "%d OK", n_ok);
        int x = gfx_text(10, 26, s, F_BOLDS, C_GREEN, 0);
        snprintf(s, sizeof(s), "%d problem%s", n_bad, n_bad == 1 ? "" : "s");
        x = gfx_text(x + 14, 26, s, F_BOLDS, n_bad ? C_RED : C_DIM, 0);
        snprintf(s, sizeof(s), "%d to look at", PIN_N - n_ok - n_bad);
        gfx_text(x + 14, 26, s, F_BOLDS, PIN_N - n_ok - n_bad ? C_ORANGE : C_DIM, 0);
        for (int k = 0; k < ROWS_V && top + k < PIN_N; k++)
        {
            int i = top + k, y = 42 + k * RH;
            const pin_t *p = &PINS[i];
            uint16_t col = pres[i].st == ST_OK ? C_GREEN : pres[i].st == ST_MAYBE || pres[i].st == ST_INFO ? C_ORANGE : C_RED;
            if (i == sel) gfx_round_rect(4, y, SCREEN_W - 14, RH - 1, 6, C_CARD2);
            gfx_circle(13, y + 9, 4, col);
            if (p->pin >= 0) { snprintf(s, sizeof(s), "%d", p->pin); gfx_text(22, y + 2, s, F_BOLDS, C_BRIGHT, 0); }
            snprintf(s, sizeof(s), "%s %s", p->part, p->name);
            gfx_text(p->pin >= 0 ? 44 : 22, y + 2, s, F_SMALL, C_TEXT, 170);
            gfx_text(SCREEN_W - 14 - gfx_text_width(pres[i].txt, F_BOLDS), y + 3, pres[i].txt, F_BOLDS, col, 0);
        }
        gfx_rect(SCREEN_W - 6, 42, 3, ROWS_V * RH, C_BAR);
        int bh = ROWS_V * RH * ROWS_V / PIN_N;
        gfx_rect(SCREEN_W - 6, 42 + (ROWS_V * RH - bh) * top / (PIN_N - ROWS_V), 3, bh, acc);
        // what the selected line means
        gfx_round_rect(4, 196, SCREEN_W - 8, 24, 6, C_CARD);
        const char *why = pres[sel].why;
        if (PINS[sel].kind == PK_WIRE && pres[sel].st == ST_OK)
            why = "Wire OK. (The amplifier + speaker can't be checked: use the Sound test.)";
        gfx_text(10, 201, why, F_SMALL, C_TEXT, SCREEN_W - 20);
        lcd_flush();
        pause_ms(15);
    }
    gfx_clear(C_BG);
    header("Pin check", NULL);
    gfx_text_center(SCREEN_W / 2, 100, "Restarting...", F_BOLD, C_BRIGHT);
    lcd_flush();
    pause_ms(300);
    esp_restart();
}

// ------------------------------------------------------------------ the menu

static const struct { const char *name, *info; void (*run)(void); unsigned color; } tests[] = {
    {"Pin check", "which wires are connected, which not", test_pins, 0x30A0A0},
    {"Screen colors", "red, green, blue... then random colors", test_screen, 0xE0503A},
#if CONFIG_IDF_TARGET_ESP32P4
    {"Keypad", "press all 16 keys, they turn green", test_keypad, 0x2B6FE0},
    {"Buttons", "it says which one to press", test_buttons, 0x2B6FE0},
#else
    {"Buttons", "it says which one to press", test_buttons, 0x2B6FE0},
#endif
    {"Joystick", "where the stick is, the click", test_joystick, 0x8A4AD0},
#if CONFIG_IDF_TARGET_ESP32P4
    {"WiFi", "signal, internet, how fast is it", test_wifi, 0x2E9BE8},
#endif
    {"Touch screen", "draw, or tap dots in random places", test_touch, 0x28A86A},
    {"Sound", "plays notes: did you hear them?", test_sound, 0xE0A020},
    {"Sound lab", "choose the Hz, random sound effects", test_soundlab, 0xD04A9A},
    {"Emoji", "all 1402 emoji, a random one", test_emoji, 0xF0B020},
    {"SD card", "write, read back, speed", test_sd, 0x4A6A8A},
    {"Camera", "live picture, take a photo", test_camera, 0x2C3440},
#if !CONFIG_IDF_TARGET_ESP32P4
    {"Motion sensor", "a spirit level + shakes", test_motion, 0x2A8A6A},
    {"Temperature sensor", "temperature + humidity", test_temp, 0xD07020},
#endif
};
#define TEST_N (int)(sizeof(tests) / sizeof(tests[0]))
#define ROW_H 38
#define ROWS 5

void tests_menu(uint16_t accent)
{
    acc = accent;
    int sel = 0, top = 0;
    wait_release();
    while (1)
    {
        if (sel < top) top = sel;
        if (sel >= top + ROWS) top = sel - ROWS + 1;
        gfx_clear(C_BG);
        header("Tests", "click / A / tap = start    B = back");
        for (int k = 0; k < ROWS && top + k < TEST_N; k++)
        {
            int i = top + k, y = 26 + k * ROW_H;
            bool hl = i == sel;
            if (hl) gfx_round_rect(4, y - 1, SCREEN_W - 14, ROW_H - 2, 9, acc);
            gfx_round_rect(6, y + 1, SCREEN_W - 18, ROW_H - 6, 8, hl ? C_CARD2 : C_CARD);
            gfx_round_rect(12, y + 5, 24, 24, 6, HEX(tests[i].color));
            char num[12];
            snprintf(num, sizeof(num), "%d", i + 1);
            gfx_text_center(24, y + 9, num, F_BOLDS, C_BRIGHT);
            gfx_text(44, y + 2, tests[i].name, F_BOLDS, hl ? C_BRIGHT : C_TEXT, 0);
            gfx_text(44, y + 16, tests[i].info, F_SMALL, C_DIM, 250);
        }
        gfx_rect(SCREEN_W - 6, 26, 3, ROWS * ROW_H - 6, C_BAR);
        int bh = (ROWS * ROW_H - 6) * ROWS / TEST_N;
        gfx_rect(SCREEN_W - 6, 26 + (ROWS * ROW_H - 6 - bh) * top / (TEST_N - ROWS), 3, bh, acc);
        lcd_flush();

        input_event_t ev = input_poll();
        if (ev == EV_STOP || ev == EV_OPTION) return;
        if (ev == EV_UP) sel = (sel + TEST_N - 1) % TEST_N;
        if (ev == EV_DOWN) sel = (sel + 1) % TEST_N;
        int run = -1;
        if (ev == EV_SELECT || ev == EV_RIGHT) run = sel;
        int tx, ty;
        if (touch_tap(&tx, &ty))
        {
            if (ty < 24 && tx < 90) return;
            if (ty >= 26 && ty < 26 + ROWS * ROW_H)
            {
                int i = top + (ty - 26) / ROW_H;
                if (i < TEST_N) run = sel = i;
            }
        }
        if (run >= 0)
        {
            tests[run].run();
            wait_release();
        }
        pause_ms(10);
    }
}
