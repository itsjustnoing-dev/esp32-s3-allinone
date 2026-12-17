// Weather Station: clock, weather + forecast (over WiFi), and the room temperature / humidity from a DHT11.
#pragma once
#include <stdbool.h>
#include "esp_attr.h"      // EXT_RAM_BSS_ATTR = this table lives in the big memory (PSRAM)
#include <stdint.h>
#include "board.h"
#include "lcd.h"
#include "gfx.h"
#include "input.h"
#include "touch.h"
#include "wlan.h"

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

#define F_SMALL  (&font_small)
#define F_NORMAL (&font_normal)
#define F_BOLD   (&font_bold)
#define F_BOLD_S (&font_bold_s)

// ---------------------------------------------------------------- main.c helpers
int64_t now_ms(void);
input_event_t get_input(void);              // input_poll() + GPIO3+click = back to the Boot Manager
extern bool key_c_own;                      // true: the key C comes as EV_C (normally it goes back, like B)
void exit_to_bootmenu(void);
void draw_header(const char *title, uint16_t accent);
void draw_footer(const char *hint);
void show_message(const char *title, const char *line1, const char *line2, uint16_t color, int ms);
void toast(const char *msg);
void draw_toast(void);
void draw_spinner(int cx, int cy, int r, uint16_t color);
void fmt_temp(char *out, int len, float celsius, bool unit, bool decimal);
void draw_wifi(int x, int y);               // the WiFi bars of this moment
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
    char town[40];   // the weather of this town ("" = the capital)
    float lat, lon;  // the place of the weather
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
#define WX_DAYS 7
#define WX_HOURS 25
typedef struct {
    bool valid;
    int64_t fetched_ms;
    float temp, feels, wind, gusts, pressure, rain_mm;
    int hum, code, wind_dir, cloud;
    bool is_day;
    int days;
    char date[WX_DAYS][11];   // "2026-11-23"
    int dcode[WX_DAYS];
    float tmax[WX_DAYS], tmin[WX_DAYS], uv[WX_DAYS];
    int rain[WX_DAYS];        // chance of rain in %, -1 = unknown
    int sunrise[WX_DAYS], sunset[WX_DAYS];   // minutes after midnight, -1 = unknown
    // the next 24 hours (the first one is this hour)
    int hours, h0;            // h0 = the hour on the clock of the first one
    float htemp[WX_HOURS];
    int8_t hcode[WX_HOURS], hrain[WX_HOURS];
    bool hday[WX_HOURS];
    int aqi;                  // European air quality index (0 = clean .. 100+), -1 = unknown
} weather_t;

#define TAP_BACK -2                         // tap_x after a tap on the back arrow
typedef struct { char name[40], where[48]; float lat, lon; } place_t;
int place_search(const char *text, place_t *out, int max);   // towns with this name (needs WiFi), -1 = no answer

char *net_fetch(const char *url, int cap);   // a web page / JSON as text (free() it), NULL = no answer
void net_init(bool weather);                // WiFi on (see wlan.h); weather = keep the weather fresh too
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
#define PAGE_COUNT 5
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
enum { MODE_WEATHER = 0, MODE_AI = 1, MODE_TIMER = 2, MODE_FILES = 3, MODE_BROWSER = 4, MODE_TERMINAL = 5, MODE_CALENDAR = 6, MODE_UPLOAD = 7,
       MODE_WIFI = 8, MODE_RADIO = 9, MODE_WORLD = 10, MODE_MONEY = 11 };
bool sd_mount(void);
bool sd_ok(void);
void ai_app(void);
void timer_app(void);
void files_app(void);
void browser_app(void);
void terminal_app(void);
void calendar_app(void);
void upload_app(void);
void radio_app(void);
void world_app(void);
void money_app(void);
