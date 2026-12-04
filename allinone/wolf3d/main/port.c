// Wolfenstein 3D on the all-in-one ESP32-S3: the "SDL" the game talks to.
//   screen   -> port_lcd.c (320x200, 256 colors, black bars above and below)
//   buttons  -> keyboard keys:
//       joystick = arrow keys (walk / turn, menus)
//       A = Ctrl (fire, OK)      B = Space (open doors, OK)
//       C = Alt while playing (hold: sidestep), Escape in menus (back)
//       click = Shift while playing (hold: run), Enter in menus
//       MENU = Escape (the game menu)    MODE = next weapon
//       hold A + click 1 s = straight back to the Boot Manager
//   sound    -> mixer.c
//   files    -> the SD card: /sd/wolf3d/ (the shareware episode: *.WL1)
#include "SDL.h"
#include "board.h"
#include "lcd.h"
#include "gfx.h"
#include "port_lcd.h"
#include <dirent.h>
#include <ctype.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_vfs_fat.h"
#include "driver/sdspi_host.h"
#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "nvs_flash.h"
#include "link.h"

#define DATA_DIR "/sd/wolf3d"
#define F_SMALL (&font_DejaVu12)
#define F_BOLD (&font_VeraBold14)

int main(int argc, char *argv[]);   // the game (wl_main.cpp)

// ------------------------------------------------------------------ leaving

static void back_to_bootmenu(void)
{
    const esp_partition_t *bm = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
    if (bm) esp_ota_set_boot_partition(bm);
    lcd_clear_black();
    gfx_text_center(SCREEN_W / 2, 112, "Loading...", F_BOLD, HEX(0xFFFFFF));
    lcd_flush();
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_restart();
}

void port_exit(int code)
{
    (void)code;
    back_to_bootmenu();
    while (1) vTaskDelay(1000);
}

static bool any_button(void);

// a message on the screen (word wrapped), then any button = back
static void info_screen(const char *title, const char *const *lines, int n, uint16_t title_color)
{
    gfx_clear(HEX(0x101418));
    gfx_rect(0, 0, SCREEN_W, 26, HEX(0x3E4A34));
    gfx_text(10, 6, "Wolfenstein 3D", F_BOLD, HEX(0xFFFFFF), 0);
    gfx_text_center(SCREEN_W / 2, 36, title, F_BOLD, title_color);
    for (int i = 0; i < n; i++)
        gfx_text(12, 62 + i * 17, lines[i], F_SMALL, HEX(0xE0E4E8), SCREEN_W - 20);
    gfx_text_center(SCREEN_W / 2, 222, "any button = back", F_SMALL, HEX(0x8A949E));
    lcd_flush();
    while (any_button()) vTaskDelay(pdMS_TO_TICKS(20));
    while (!any_button()) vTaskDelay(pdMS_TO_TICKS(20));
    back_to_bootmenu();
}

void port_error(const char *text)
{
    static char buf[256];
    snprintf(buf, sizeof(buf), "%s", text ? text : "");
    // cut it in lines of ~48 characters
    const char *lines[10];
    int n = 0;
    char *p = buf;
    while (*p && n < 10)
    {
        while (*p == ' ' || *p == '\n') p++;
        if (!*p) break;
        lines[n++] = p;
        int len = strlen(p);
        if (len <= 48) break;
        char *cut = p + 48;
        while (cut > p && *cut != ' ') cut--;
        if (cut == p) cut = p + 48;
        char *nl = strchr(p, '\n');
        if (nl && nl < cut) cut = nl;
        *cut = 0;
        p = cut + 1;
    }
    info_screen("Oops, the game stopped", lines, n, HEX(0xFF6A5A));
}

// ------------------------------------------------------------------ video

static SDL_Surface *primary;
static SDL_VideoInfo vinfo;
static SDL_PixelFormat vfmt = {.BitsPerPixel = 8, .BytesPerPixel = 1};

static SDL_Surface *new_surface(int w, int h)
{
    SDL_Surface *s = calloc(1, sizeof(SDL_Surface));
    SDL_PixelFormat *f = calloc(1, sizeof(SDL_PixelFormat));
    SDL_Palette *p = calloc(1, sizeof(SDL_Palette));
    if (!s || !f || !p) return NULL;
    p->ncolors = 256;
    p->colors = calloc(256, sizeof(SDL_Color));
    f->palette = p;
    f->BitsPerPixel = 8;
    f->BytesPerPixel = 1;
    s->format = f;
    s->w = w;
    s->h = h;
    s->pitch = w;
    s->clip_rect = (SDL_Rect){0, 0, w, h};
    s->refcount = 1;
    size_t size = (size_t)w * h;
    // the screen pictures are drawn into all the time: fast internal memory when there is room
    if (size <= 64000 && heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) > size + 48 * 1024)
        s->pixels = heap_caps_calloc(1, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!s->pixels) s->pixels = heap_caps_calloc(1, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s->pixels) s->pixels = calloc(1, size);
    if (!s->pixels) { free(p->colors); free(p); free(f); free(s); return NULL; }
    return s;
}

SDL_Surface *SDL_SetVideoMode(int width, int height, int bpp, Uint32 flags)
{
    if (!primary)
    {
        primary = new_surface(width, height);
        if (primary) primary->flags = flags | SDL_DOUBLEBUF | SDL_HWSURFACE;
    }
    return primary;
}

SDL_Surface *SDL_CreateRGBSurface(Uint32 flags, int width, int height, int depth, Uint32 Rmask, Uint32 Gmask, Uint32 Bmask, Uint32 Amask)
{
    SDL_Surface *s = new_surface(width, height);
    if (s) s->flags = flags;
    return s;
}

void SDL_FreeSurface(SDL_Surface *s)
{
    if (!s || s == primary) return;
    free(s->pixels);
    if (s->format)
    {
        if (s->format->palette) { free(s->format->palette->colors); free(s->format->palette); }
        free(s->format);
    }
    free(s);
}

int SDL_SetColors(SDL_Surface *s, SDL_Color *colors, int first, int n)
{
    for (int i = 0; i < n && first + i < 256; i++)
    {
        if (s && s->format && s->format->palette) s->format->palette->colors[first + i] = colors[i];
        if (s == primary) lcd_set_color(first + i, colors[i].r, colors[i].g, colors[i].b);
    }
    return 1;
}

int SDL_SetPalette(SDL_Surface *s, int flags, SDL_Color *colors, int first, int n)
{
    return SDL_SetColors(s, colors, first, n);
}

int SDL_BlitSurface(SDL_Surface *src, SDL_Rect *sr, SDL_Surface *dst, SDL_Rect *dr)
{
    if (!src || !dst) return -1;
    int sx = sr ? sr->x : 0, sy = sr ? sr->y : 0;
    int w = sr ? sr->w : src->w, h = sr ? sr->h : src->h;
    int dx = dr ? dr->x : 0, dy = dr ? dr->y : 0;
    if (sx < 0) { w += sx; dx -= sx; sx = 0; }
    if (sy < 0) { h += sy; dy -= sy; sy = 0; }
    if (dx < 0) { w += dx; sx -= dx; dx = 0; }
    if (dy < 0) { h += dy; sy -= dy; dy = 0; }
    if (sx + w > src->w) w = src->w - sx;
    if (sy + h > src->h) h = src->h - sy;
    if (dx + w > dst->w) w = dst->w - dx;
    if (dy + h > dst->h) h = dst->h - dy;
    if (w <= 0 || h <= 0) return 0;
    for (int y = 0; y < h; y++)
        memcpy((uint8_t *)dst->pixels + (dy + y) * dst->pitch + dx, (uint8_t *)src->pixels + (sy + y) * src->pitch + sx, w);
    return 0;
}

int SDL_FillRect(SDL_Surface *dst, SDL_Rect *r, Uint32 color)
{
    if (!dst) return -1;
    int x = r ? r->x : 0, y = r ? r->y : 0, w = r ? r->w : dst->w, h = r ? r->h : dst->h;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > dst->w) w = dst->w - x;
    if (y + h > dst->h) h = dst->h - y;
    for (int i = 0; i < h; i++) memset((uint8_t *)dst->pixels + (y + i) * dst->pitch + x, (uint8_t)color, w);
    return 0;
}

int SDL_Flip(SDL_Surface *s)
{
    if (s) lcd_show_frame(s->pixels, s->pitch);
    return 0;
}

void SDL_UpdateRect(SDL_Surface *s, Sint32 x, Sint32 y, Sint32 w, Sint32 h) { SDL_Flip(s); }
int SDL_LockSurface(SDL_Surface *s) { return 0; }
void SDL_UnlockSurface(SDL_Surface *s) {}
Uint32 SDL_MapRGB(const SDL_PixelFormat *fmt, Uint8 r, Uint8 g, Uint8 b) { return 0; }
const SDL_VideoInfo *SDL_GetVideoInfo(void) { vinfo.vfmt = &vfmt; return &vinfo; }
int SDL_SaveBMP(SDL_Surface *s, const char *file) { return -1; }
void SDL_WM_SetCaption(const char *title, const char *icon) {}
int SDL_ShowCursor(int toggle) { return 0; }
SDL_GrabMode SDL_WM_GrabInput(SDL_GrabMode mode) { return SDL_GRAB_OFF; }
void spi_lcd_clear(void) { lcd_clear_black(); }

// ------------------------------------------------------------------ buttons -> keys

static adc_oneshot_unit_handle_t adc;
int keyMode = 1;
static int64_t playing_until;      // the game is walking around (not in a menu) until this time
void port_playing(void) { playing_until = esp_timer_get_time() + 250000; }   // called by PollControls

enum { IN_UP, IN_DOWN, IN_LEFT, IN_RIGHT, IN_A, IN_B, IN_C, IN_CLICK, IN_MENU, IN_MODE, IN_N };
static bool held[IN_N];
static SDLKey sent[IN_N][2];      // the keys a button sent when it went down (released the same way)
static int64_t combo_since;

static void input_init(void)
{
    adc_oneshot_unit_init_cfg_t ucfg = {.unit_id = ADC_UNIT_1};
    adc_oneshot_new_unit(&ucfg, &adc);
    adc_oneshot_chan_cfg_t ccfg = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_12};
    adc_oneshot_config_channel(adc, JOY_ADC_X, &ccfg);
    adc_oneshot_config_channel(adc, JOY_ADC_Y, &ccfg);
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << PIN_JOY_SW) | (1ULL << PIN_BTN_STOP) | (1ULL << PIN_BTN_A) | (1ULL << PIN_BTN_B) |
                        (1ULL << PIN_BTN_START) | (1ULL << PIN_BTN_SELECT),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&io);
}

static void read_inputs(bool now[IN_N])
{
    int x = 2048, y = 2048;
    adc_oneshot_read(adc, JOY_ADC_X, &x);
    adc_oneshot_read(adc, JOY_ADC_Y, &y);
    now[IN_UP] = y < 1000;             // Y low = up
    now[IN_DOWN] = y > 3100;
    now[IN_LEFT] = x > 3100;           // X high = left
    now[IN_RIGHT] = x < 1000;
    now[IN_A] = !gpio_get_level(PIN_BTN_STOP);    // GPIO3, "A"
    now[IN_B] = !gpio_get_level(PIN_BTN_A);       // GPIO39, "B"
    now[IN_C] = !gpio_get_level(PIN_BTN_B);       // GPIO40, "C"
    now[IN_CLICK] = !gpio_get_level(PIN_JOY_SW);
    now[IN_MENU] = !gpio_get_level(PIN_BTN_START);
    now[IN_MODE] = !gpio_get_level(PIN_BTN_SELECT);
}

static bool any_button(void)
{
    bool now[IN_N];
    read_inputs(now);
    for (int i = 0; i < IN_N; i++) if (now[i]) return true;
    return false;
}

bool port_next_weapon(void) { return held[IN_MODE]; }

static void keys_for(int b, bool playing, SDLKey k[2])
{
    k[0] = k[1] = SDLK_UNKNOWN;
    switch (b)
    {
    case IN_UP: k[0] = SDLK_UP; break;
    case IN_DOWN: k[0] = SDLK_DOWN; break;
    case IN_LEFT: k[0] = SDLK_LEFT; break;
    case IN_RIGHT: k[0] = SDLK_RIGHT; break;
    case IN_A: k[0] = SDLK_LCTRL; break;
    case IN_B: k[0] = SDLK_SPACE; break;
    case IN_C: k[0] = playing ? SDLK_LALT : SDLK_ESCAPE; break;
    case IN_CLICK: k[0] = playing ? SDLK_LSHIFT : SDLK_RETURN; break;
    case IN_MENU: k[0] = SDLK_ESCAPE; break;
    case IN_MODE: break;   // next weapon: read by the game (port_next_weapon)
    }
}

// key events waiting to be picked up
static SDL_Event queue[32];
static int q_head, q_tail;
static void push_key(SDLKey k, bool down)
{
    if (k == SDLK_UNKNOWN) return;
    int next = (q_tail + 1) % 32;
    if (next == q_head) return;
    SDL_Event *e = &queue[q_tail];
    memset(e, 0, sizeof(*e));
    e->key.type = down ? SDL_KEYDOWN : SDL_KEYUP;
    e->key.state = down ? SDL_PRESSED : SDL_RELEASED;
    e->key.keysym.sym = k;
    e->key.keysym.scancode = (Uint8)k;
    q_tail = next;
}

static void poll_buttons(void)
{
    bool now[IN_N];
    read_inputs(now);
    bool playing = esp_timer_get_time() < playing_until;
    for (int b = 0; b < IN_N; b++)
    {
        if (now[b] == held[b]) continue;
        held[b] = now[b];
        if (now[b])
        {
            keys_for(b, playing, sent[b]);
            push_key(sent[b][0], true);
            push_key(sent[b][1], true);
        }
        else
        {
            push_key(sent[b][0], false);
            push_key(sent[b][1], false);
        }
    }
    // A + click held 1 s: back to the Boot Manager (like everywhere on the device)
    if (now[IN_A] && now[IN_CLICK])
    {
        if (!combo_since) combo_since = esp_timer_get_time();
        else if (esp_timer_get_time() - combo_since > 1000000) back_to_bootmenu();
    }
    else combo_since = 0;
}

int SDL_PollEvent(SDL_Event *event)
{
    if (q_head == q_tail) poll_buttons();
    if (q_head == q_tail) return 0;
    if (event) *event = queue[q_head];
    q_head = (q_head + 1) % 32;
    return 1;
}

int SDL_WaitEvent(SDL_Event *event)
{
    while (!SDL_PollEvent(event)) vTaskDelay(pdMS_TO_TICKS(5));
    return 1;
}

SDLMod SDL_GetModState(void) { return KMOD_NUM; }   // (the keypad numbers are never arrows here)
Uint8 SDL_EventState(Uint8 type, int state) { return 0; }
Uint8 SDL_GetMouseState(int *x, int *y) { if (x) *x = 0; if (y) *y = 0; return 0; }
Uint8 SDL_GetRelativeMouseState(int *x, int *y) { return SDL_GetMouseState(x, y); }
void SDL_WarpMouse(Uint16 x, Uint16 y) {}
int SDL_NumJoysticks(void) { return 0; }
SDL_Joystick *SDL_JoystickOpen(int index) { return NULL; }
void SDL_JoystickClose(SDL_Joystick *j) {}
int SDL_JoystickNumButtons(SDL_Joystick *j) { return 0; }
int SDL_JoystickNumHats(SDL_Joystick *j) { return 0; }
void SDL_JoystickUpdate(void) {}
Sint16 SDL_JoystickGetAxis(SDL_Joystick *j, int axis) { return 0; }
Uint8 SDL_JoystickGetHat(SDL_Joystick *j, int hat) { return 0; }
Uint8 SDL_JoystickGetButton(SDL_Joystick *j, int button) { return 0; }

// ------------------------------------------------------------------ system

int SDL_Init(Uint32 flags) { return 0; }
int SDL_InitSubSystem(Uint32 flags) { return 0; }
void SDL_QuitSubSystem(Uint32 flags) {}
Uint32 SDL_WasInit(Uint32 flags) { return flags; }
void SDL_Quit(void) {}
const char *SDL_GetError(void) { return "out of memory?"; }
Uint32 SDL_GetTicks(void) { return (Uint32)(esp_timer_get_time() / 1000); }
void SDL_Delay(Uint32 ms)
{
    if (ms == 0) taskYIELD();
    else vTaskDelay(pdMS_TO_TICKS(ms) ? pdMS_TO_TICKS(ms) : 1);
}

static bool sd_ok;

static bool link_no_card;   // the camera board answers, but its SD card doesn't work

static bool mount_sd(void)
{
    // the SD card sits in the camera board (talked to over the link wires)
    if (link_sd(SD_MOUNT, 2500)) return true;
    if (link_alive()) { link_no_card = true; return false; }   // (keep the wires for the link)
    // no camera board: an old SD module on the same pins
    spi_bus_config_t bus = {
        .mosi_io_num = PIN_SD_MOSI, .miso_io_num = PIN_SD_MISO, .sclk_io_num = PIN_SD_SCK,
        .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = 4096,
    };
    if (spi_bus_initialize(SPI3_HOST, &bus, SPI_DMA_CH_AUTO) != ESP_OK) return false;
    gpio_set_pull_mode(PIN_SD_MISO, GPIO_PULLUP_ONLY);
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SPI3_HOST;
    host.max_freq_khz = 20000;
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.host_id = SPI3_HOST;
    slot.gpio_cs = PIN_SD_CS;
    esp_vfs_fat_mount_config_t mount = {.format_if_mount_failed = false, .max_files = 6, .allocation_unit_size = 0};
    sdmmc_card_t *card;
    return esp_vfs_fat_sdspi_mount(SD_MOUNT, &host, &slot, &mount, &card) == ESP_OK;
}

void SDL_InitSD(void) {}   // (mounted before the game starts)

// ------------------------------------------------------------------ start

static const char *const NEEDED[] = {"vswap", "maphead", "gamemaps", "vgahead", "vgagraph", "vgadict", "audiohed", "audiot"};
#define NEEDED_N (int)(sizeof(NEEDED) / sizeof(NEEDED[0]))

// which game files are on the card (any upper / lower case works on the SD card)
static int missing_files(char *list, int size)
{
    int miss = 0;
    list[0] = 0;
    for (int i = 0; i < NEEDED_N; i++)
    {
        char p[64];
        snprintf(p, sizeof(p), DATA_DIR "/%s.wl1", NEEDED[i]);
        struct stat st;
        if (stat(p, &st) != 0)
        {
            char up[16];
            snprintf(up, sizeof(up), "%s.WL1", NEEDED[i]);
            for (char *c = up; *c; c++) *c = toupper((unsigned char)*c);
            if (miss) strlcat(list, ", ", size);
            strlcat(list, up, size);
            miss++;
        }
    }
    return miss;
}

static bool full_version_only(void)
{
    struct stat st;
    return stat(DATA_DIR "/vswap.wl6", &st) == 0;
}

static void wolf_task(void *arg)
{
    char *argv[] = {"wolf3d", NULL};
    main(1, argv);
    port_exit(0);
}

void app_main(void)
{
    // the next power-on (or a crash) goes back to the Boot Manager
    const esp_partition_t *bm = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
    if (bm && esp_ota_get_boot_partition() != bm) esp_ota_set_boot_partition(bm);
    nvs_flash_init();
    lcd_init();
    input_init();
    sd_ok = mount_sd();
    if (!sd_ok)
    {
        static const char *const L[] = {"Wolfenstein 3D needs its game files from the", "SD card, but there is no SD card (or it", "didn't start). Put it in and try again."};
        static const char *const LC[] = {"The camera board answers, but its SD card", "doesn't. Push the card in well (it clicks),", "or take it out and put it back."};
        if (link_no_card) info_screen("The SD card doesn't answer", LC, 3, HEX(0xFFB454));
        info_screen("No SD card", L, 3, HEX(0xFFB454));
    }
    char miss[160];
    int n = missing_files(miss, sizeof(miss));
    if (n)
    {
        static char last[200];
        snprintf(last, sizeof(last), "Missing (%d): %s", n, miss);
        const char *L[] = {
            "Put the files of the free shareware episode",
            "(Wolfenstein 3D 1.4 shareware, the *.WL1 files)",
            "on the SD card, in a folder called:   wolf3d",
            "",
            "VSWAP  MAPHEAD  GAMEMAPS  VGAHEAD  VGAGRAPH",
            "VGADICT  AUDIOHED  AUDIOT   (all .WL1)",
            "",
            last,
            full_version_only() ? "(The full game's .WL6 files don't work here.)" : "",
        };
        info_screen("The game files are missing", L, 9, HEX(0xFFB454));
    }
    lcd_clear_black();
    // the game: on core 0 with a big stack in fast memory; sound + screen work on core 1
    xTaskCreatePinnedToCore(wolf_task, "wolf", 32 * 1024, NULL, 5, NULL, 0);
}
