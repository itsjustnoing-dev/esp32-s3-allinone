// The few functions of the "retro-go" library that DOOM uses, made for the ESP32-P4 board. See bridge.c.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RG_PATH_MAX 255
#define RG_STORAGE_ROOT "/sd"
#define RG_BASE_PATH_ROMS RG_STORAGE_ROOT "/roms"
#define RG_BASE_PATH_SAVES RG_STORAGE_ROOT "/retro-go/saves"
#define NS_APP "doom"
#define _(s) s
#define RG_COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define RG_MIN(a, b) ((a) < (b) ? (a) : (b))
#define RG_MAX(a, b) ((a) > (b) ? (a) : (b))
#define RG_LOGI(f, ...) printf("[doom] " f "\n", ##__VA_ARGS__)
#define RG_LOGW RG_LOGI
#define RG_LOGE RG_LOGI
#define RG_PANIC(s) do { printf("PANIC: %s\n", s); abort(); } while (0)
enum { RG_LOG_PRINTF = 0 };
void rg_system_vlog(int level, const char *tag, const char *format, va_list va);

// ---- system
struct rg_gui_option_s;
typedef struct { const char *romPath; float speed; } rg_app_t;
typedef struct {
    bool (*loadState)(const char *);
    bool (*saveState)(const char *);
    bool (*reset)(bool);
    bool (*screenshot)(const char *, int, int);
    void (*event)(int, void *);
    void (*options)(struct rg_gui_option_s *);
} rg_handlers_t;
enum { RG_EVENT_SHUTDOWN = 1, RG_EVENT_REDRAW };
rg_app_t *rg_system_init(int sample_rate, const rg_handlers_t *h, void *unused);
void rg_system_set_tick_rate(int hz);
void rg_system_tick(int busy);
int64_t rg_system_timer(void);
void rg_system_exit(void);
void rg_system_switch_app(const char *part, const char *name, const char *args, uint32_t flags);
void rg_usleep(uint32_t us);
void rg_task_delay(int ms);
#define RG_TASK_PRIORITY_7 7
bool rg_task_create(const char *name, void (*fn)(void *), void *arg, int stack, int prio, int core);

// ---- memory and files
enum { MEM_FAST = 1, MEM_SLOW = 2 };
void *rg_alloc(size_t size, uint32_t caps);
enum { RG_FILE_USER_BUFFER = 1 };
bool rg_storage_ready(void);
bool rg_storage_read_file(const char *path, void **data, size_t *len, uint32_t flags);
bool rg_storage_unzip_file(const char *path, const char *filter, void **data, size_t *len, uint32_t flags);
bool rg_extension_match(const char *path, const char *list);
double rg_settings_get_number(const char *ns, const char *key, double def);
void rg_settings_set_number(const char *ns, const char *key, double v);
char *rg_settings_get_string(const char *ns, const char *key, const char *def);
void rg_settings_set_string(const char *ns, const char *key, const char *v);
void rg_settings_commit(void);

// ---- screen
typedef uint16_t rg_color_t;
#define C_TRANSPARENT (-1)
#define C_BLACK 0
enum { RG_PIXEL_PAL565_BE = 1, RG_PIXEL_565_LE };
typedef struct { int width, height, stride; uint16_t *palette; void *data; } rg_surface_t;
rg_surface_t *rg_surface_create(int w, int h, int format, uint32_t caps);
void rg_surface_free(rg_surface_t *s);
bool rg_surface_save_image_file(const rg_surface_t *s, const char *file, int w, int h);
int rg_display_get_width(void);
int rg_display_get_height(void);
void rg_display_submit(const rg_surface_t *s, uint32_t flags);
void rg_display_sync(bool wait);
void rg_display_clear(uint16_t color);
void rg_display_write_rect(int x, int y, int w, int h, int stride, const uint16_t *pixels, uint32_t flags);

// ---- text and menus
enum { RG_TEXT_NO_PADDING = 1, RG_TEXT_BIGGER = 2, RG_TEXT_MULTILINE = 4, RG_TEXT_ALIGN_RIGHT = 8, RG_TEXT_ALIGN_CENTER = 16 };
typedef enum { RG_DIALOG_VOID, RG_DIALOG_PREV, RG_DIALOG_NEXT, RG_DIALOG_REDRAW } rg_gui_event_t;
typedef struct rg_gui_option_s rg_gui_option_t;
struct rg_gui_option_s { intptr_t arg; const char *label; char *value; int flags; rg_gui_event_t (*cb)(rg_gui_option_t *, rg_gui_event_t); };
#define RG_DIALOG_FLAG_NORMAL 1
#define RG_DIALOG_END {0, NULL, NULL, 0, NULL}
void rg_gui_set_surface(rg_surface_t *s);
void rg_gui_draw_text(int x, int y, int w, const char *text, uint16_t color, int bg, uint32_t flags);
void rg_gui_alert(const char *title, const char *msg);
void rg_gui_options_menu(void);
void rg_gui_game_menu(void);

// ---- keys
enum {
    RG_KEY_UP = 1 << 0, RG_KEY_RIGHT = 1 << 1, RG_KEY_DOWN = 1 << 2, RG_KEY_LEFT = 1 << 3, RG_KEY_SELECT = 1 << 4, RG_KEY_START = 1 << 5,
    RG_KEY_MENU = 1 << 6, RG_KEY_OPTION = 1 << 7, RG_KEY_A = 1 << 8, RG_KEY_B = 1 << 9, RG_KEY_X = 1 << 10, RG_KEY_Y = 1 << 11,
    RG_KEY_L = 1 << 12, RG_KEY_R = 1 << 13, RG_KEY_ALL = 0xFFFF,
};
uint32_t rg_input_read_gamepad(void);
bool rg_input_wait_for_key(uint32_t mask, bool pressed, int timeout_ms);
bool rg_input_touch_ready(void);
bool rg_input_touch_tap(int *x, int *y);
void rg_input_touch_zones(bool on);

// ---- sound
typedef struct { int16_t left, right; } rg_audio_sample_t;
void rg_audio_submit(const rg_audio_sample_t *s, size_t n);
void rg_audio_set_mute(bool mute);
int rg_audio_get_volume(void);
void rg_audio_set_volume(int v);
