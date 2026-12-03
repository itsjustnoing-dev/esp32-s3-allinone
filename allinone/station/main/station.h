// Weather Station: clock, weather + forecast (over WiFi), and the room temperature / humidity from a DHT11.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "board.h"
#include "lcd.h"
#include "gfx.h"
#include "input.h"

// ---------------------------------------------------------------- look
#include "theme.h"
// Dark / Light + the accent color from Boot Manager > Settings (see theme.h)
#define C_BG       th.bg
#define C_HEADER   th.bar
#define C_CARD     th.card
#define C_CARD2    th.card2
#define C_LINE     th.line
#define C_WHITE    th.bright        // (the main text color: white in Dark mode)
#define C_TEXT     th.text
#define C_MUTED    th.muted
#define C_DIM      th.dim
#define C_ACCENT   th.accent
#define C_BLUE     HEX(0x5AA9FF)
#define C_YELLOW   HEX(0xFFD45A)
#define C_ORANGE   HEX(0xFFB454)
#define C_RED      HEX(0xFF6868)
#define C_GREEN    HEX(0x55DB9A)
#define C_PURPLE   HEX(0xB98CFF)
#define C_SEL_TEXT th.on_accent

#define F_SMALL  (&font_DejaVu12)
#define F_NORMAL (&font_DejaVu15)
#define F_BOLD   (&font_VeraBold14)
#define F_BOLD_S (&font_VeraBold11)

// ---------------------------------------------------------------- main.c helpers
int64_t now_ms(void);
input_event_t get_input(void);              // input_poll() + GPIO3+click = back to the Boot Manager
void exit_to_bootmenu(void);
void draw_header(const char *title, uint16_t accent);
void draw_footer(const char *hint);
void show_message(const char *title, const char *line1, const char *line2, uint16_t color, int ms);
void toast(const char *msg);
void draw_toast(void);
void draw_spinner(int cx, int cy, int r, uint16_t color);
void fmt_temp(char *out, int len, float celsius, bool unit, bool decimal);
void wifi_bars(int x, int y, int rssi, uint16_t on, uint16_t off);   // 18 x 14 px

// ---------------------------------------------------------------- config.c  (/flash = SPIFFS on the ESP)
typedef struct {
    const char *name, *city;
    float lat, lon;
    const char *tz;   // POSIX time zone (summer time included)
} country_t;
extern const country_t countries[];
extern const int country_count;

typedef struct {
    char country[40];
    bool fahrenheit;
    bool clock12;
    bool sound;
    bool chime;      // cuckoo every hour (not at night)
} config_t;
extern config_t cfg;

bool storage_init(void);
void config_load(void);
void config_save(void);
const country_t *country_current(void);
void apply_timezone(void);
bool wifi_file_load(char *ssid, int ssid_len, char *pass, int pass_len);
void wifi_file_save(const char *ssid, const char *pass);
void wifi_file_delete(void);

// ---------------------------------------------------------------- dht.c
void dht_start(void);
bool dht_get(float *temp_c, float *hum);    // false = no reading yet
bool dht_missing(void);                     // several reads failed: probably not wired

// ---------------------------------------------------------------- net.c
typedef struct { char ssid[33]; int rssi; bool secure; } ap_t;

typedef enum { CONN_IDLE, CONN_BUSY, CONN_OK, CONN_WRONG_PASSWORD, CONN_NOT_FOUND, CONN_FAILED } conn_state_t;

#define WX_DAYS 6
typedef struct {
    bool valid;
    int64_t fetched_ms;
    float temp, feels, wind;
    int hum, code;
    bool is_day;
    int days;
    char date[WX_DAYS][11];   // "2026-11-23"
    int dcode[WX_DAYS];
    float tmax[WX_DAYS], tmin[WX_DAYS];
    int rain[WX_DAYS];        // chance of rain in %, -1 = unknown
} weather_t;

void net_init(void);
bool net_ready(void);                       // false in the Timer / File Explorer (no WiFi there)
bool net_connected(void);
const char *net_ssid(void);
int net_rssi(void);
const char *net_ip(void);
int net_scan(ap_t *out, int max);           // blocks ~3 s, sorted strongest first
void net_connect(const char *ssid, const char *pass);
conn_state_t net_conn_state(void);
void net_forget(void);
bool time_valid(void);
bool weather_get(weather_t *out);
void weather_refresh(void);
bool weather_busy(void);
bool weather_failed(void);

// ---------------------------------------------------------------- icons.c
void draw_weather_icon(int code, bool day, int cx, int cy, int size, uint16_t bg);
const char *weather_text(int code);
const char *weather_tip(int code, float tmax, float tmin, int rain);
void draw_lock(int x, int y, uint16_t c);
void draw_thermo(int x, int y, uint16_t c, uint16_t bg);
void draw_drop(int cx, int cy, int r, uint16_t c);

// ---------------------------------------------------------------- fun.c (funny lines + tunes)
#define FUN_SLOT() ((int)(now_ms() / 7000))          // a new funny line every 7 seconds
const char *fun_weather(int code, float temp, bool day, int slot);
const char *fun_room(float t, float h, int slot);
const char *fun_offline(int slot);
const char *fun_scanning(int slot);
const char *fun_connecting(int slot);
const char *fun_wrong_password(int slot);
const char *fun_connected(int slot);
const char *fun_signal(int rssi);
void tune_weather(int code, bool day);
void tune_hello(void);
void tune_connected(void);
void tune_offline(void);
void tune_wrong(void);
void tune_cuckoo(int times);
void snd_swipe(int dir);
void snd_move(void);
void snd_select(void);
void snd_back(void);
void snd_key(void);
void snd_delete(void);

// ---------------------------------------------------------------- pages.c / screens.c / keyboard.c
#define PAGE_COUNT 3
void draw_page(int page);                   // draws into the current target
bool page_link_active(void);                // the "click here" link is on screen
void settings_screen(void);
void wifi_screen(void);
// placeholder = grey text when empty; password = SELECT can hide the text
bool keyboard_input(const char *title, const char *subtitle, char *buf, int maxlen, const char *placeholder, bool password);
void seg_digit(int x, int y, int w, int h, int t, int digit, uint16_t on, uint16_t off);   // 7-segment digit
void wifi_link(int y);                      // "Not connected to WiFi, click here..." box
bool wait_for_wifi(const char *title);      // "Connecting to ..." until online (no click needed); false = B

// ---------------------------------------------------------------- the extra tools (opened from the Boot Manager)
enum { MODE_WEATHER = 0, MODE_AI = 1, MODE_TIMER = 2, MODE_FILES = 3, MODE_BROWSER = 4, MODE_TERMINAL = 5, MODE_CALENDAR = 6, MODE_UPLOAD = 7 };
bool sd_mount(void);
bool sd_ok(void);
void ai_app(void);
void timer_app(void);
void files_app(void);
void browser_app(void);
void terminal_app(void);
void calendar_app(void);
void upload_app(void);
