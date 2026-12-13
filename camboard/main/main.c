// ESP32-S3-CAM "helper" board: it has the camera (OV3660) and the SD card slot.
// The main ESP (the "boss") talks to it over 4 wires + GND (see link_proto.h) and can:
//   - use the SD card as if it were its own (open, read, write, folders ...)
//   - ask for a photo (saved as /pictures/camera/IMG_0001.jpg ...)
// Everything that happens is also printed over USB (COM port) for testing.
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include <stdlib.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_rom_crc.h"
#include "esp_vfs_fat.h"
#include "driver/sdmmc_host.h"
#include "driver/spi_slave.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_rom_gpio.h"
#include "soc/spi_periph.h"
#include "sdmmc_cmd.h"
#include "esp_camera.h"
#include "led_strip.h"
#include "link_proto.h"

static const char *TAG = "CAM";

// ---- the wires to the main ESP
#define PIN_LK_SCK   14
#define PIN_LK_MOSI  21
#define PIN_LK_MISO  47
#define PIN_LK_CS    1
// the newer main board (ESP32-P4-NANO) uses only 2 of them, as a fast serial line:
#define PIN_U_RX     PIN_LK_MOSI     // GPIO21 <- P4 GPIO2
#define PIN_U_TX     PIN_LK_MISO     // GPIO47 -> P4 GPIO3
#define U_BAUD       3000000

// ---- SD card slot (1-bit SD_MMC) and camera pins of this board (tested)
#define PIN_SD_CLK 39
#define PIN_SD_CMD 38
#define PIN_SD_D0  40

static volatile bool sd_ok, cam_ok;

// ---- the RGB LED on GPIO48: off, or white as the camera flash / flashlight
#define PIN_LED 48
static led_strip_handle_t led;
static int flash_mode;          // 0 off, 1 only while taking a photo, 2 always on

static void led_white(bool on)
{
    if (!led) return;
    if (on) led_strip_set_pixel(led, 0, 255, 255, 255);
    else led_strip_set_pixel(led, 0, 0, 0, 0);
    led_strip_refresh(led);
}

static void led_init(void)
{
    led_strip_config_t sc = {
        .strip_gpio_num = PIN_LED,
        .max_leds = 1,
        .led_pixel_format = LED_PIXEL_FORMAT_GRB,
        .led_model = LED_MODEL_WS2812,
    };
    led_strip_rmt_config_t rc = {.clk_src = RMT_CLK_SRC_DEFAULT, .resolution_hz = 10 * 1000 * 1000};
    if (led_strip_new_rmt_device(&sc, &rc, &led) != ESP_OK) { led = NULL; return; }
    led_white(false);   // the old demo left it green: switch it off
}
static sdmmc_card_t *card;
static uint32_t sd_total_mb, sd_free_mb, photos, requests;
static char cam_name[12] = "-";

// ------------------------------------------------------------------ SD card + camera

static bool sd_init(void)
{
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.max_freq_khz = SDMMC_FREQ_HIGHSPEED;
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 1;
    slot.clk = PIN_SD_CLK; slot.cmd = PIN_SD_CMD; slot.d0 = PIN_SD_D0;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    esp_vfs_fat_sdmmc_mount_config_t mc = {.format_if_mount_failed = false, .max_files = 12, .allocation_unit_size = 16 * 1024};
    esp_err_t e = esp_vfs_fat_sdmmc_mount("/sd", &host, &slot, &mc, &card);
    if (e != ESP_OK)
    {
        host.max_freq_khz = SDMMC_FREQ_DEFAULT;
        e = esp_vfs_fat_sdmmc_mount("/sd", &host, &slot, &mc, &card);
    }
    if (e != ESP_OK) { ESP_LOGW(TAG, "SD card: not ready (%s), trying again", esp_err_to_name(e)); return false; }
    uint64_t total = 0, freeb = 0;
    if (esp_vfs_fat_info("/sd", &total, &freeb) == ESP_OK)
    {
        sd_total_mb = total / (1024 * 1024);
        sd_free_mb = freeb / (1024 * 1024);
    }
    ESP_LOGI(TAG, "SD card: OK, %lu MB (%lu MB free)", (unsigned long)sd_total_mb, (unsigned long)sd_free_mb);
    return true;
}

static bool cam_init(void)
{
    camera_config_t c = {
        .pin_pwdn = -1, .pin_reset = -1, .pin_xclk = 15,
        .pin_sccb_sda = 4, .pin_sccb_scl = 5,
        .pin_d7 = 16, .pin_d6 = 17, .pin_d5 = 18, .pin_d4 = 12,
        .pin_d3 = 10, .pin_d2 = 8, .pin_d1 = 9, .pin_d0 = 11,
        .pin_vsync = 6, .pin_href = 7, .pin_pclk = 13,
        .xclk_freq_hz = 20000000,
        .ledc_timer = LEDC_TIMER_0, .ledc_channel = LEDC_CHANNEL_0,
        .pixel_format = PIXFORMAT_JPEG,
        .frame_size = FRAMESIZE_QXGA,        // the biggest photo size: buffers big enough for it
        .jpeg_quality = 12,
        .fb_count = 2,
        .fb_location = CAMERA_FB_IN_PSRAM,
        .grab_mode = CAMERA_GRAB_LATEST,
    };
    esp_err_t e = esp_camera_init(&c);
    if (e != ESP_OK) { ESP_LOGW(TAG, "camera: not ready (%s), trying again", esp_err_to_name(e)); return false; }
    sensor_t *s = esp_camera_sensor_get();
    camera_sensor_info_t *info = s ? esp_camera_sensor_get_info(&s->id) : NULL;
    snprintf(cam_name, sizeof(cam_name), "%s", info ? info->name : "camera");
    if (s) s->set_framesize(s, FRAMESIZE_QVGA);   // live picture: 320x240, the screen size
    ESP_LOGI(TAG, "camera: OK (%s)", cam_name);
    return true;
}

// starts the SD card and the camera; right after power-on they're not ready yet, so keep trying
static void hw_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(2500));
    while (!sd_ok || !cam_ok)
    {
        if (!sd_ok) sd_ok = sd_init();
        if (!cam_ok) { cam_ok = cam_init(); if (!cam_ok) esp_camera_deinit(); }
        if (!sd_ok || !cam_ok) vTaskDelay(pdMS_TO_TICKS(1500));
    }
    vTaskDelete(NULL);
}

// ------------------------------------------------------------------ open files and folders

#define MAX_FILES 8
#define MAX_DIRS  4
static int fds[MAX_FILES];
static struct { DIR *d; bool has_pend; struct dirent pend; } dirs[MAX_DIRS];

static void close_all(void)
{
    for (int i = 0; i < MAX_FILES; i++) if (fds[i] >= 0) { close(fds[i]); fds[i] = -1; }
    for (int i = 0; i < MAX_DIRS; i++) if (dirs[i].d) { closedir(dirs[i].d); dirs[i].d = NULL; dirs[i].has_pend = false; }
}

static void full_path(char *out, int size, const char *p)
{
    snprintf(out, size, "/sd%s%s", p[0] == '/' ? "" : "/", p);
}

// next free number for NAME_0001.ext files in a folder
static int next_number(const char *dir, const char *prefix)
{
    int next = 1, pl = strlen(prefix);
    DIR *d = opendir(dir);
    if (d)
    {
        struct dirent *e;
        while ((e = readdir(d)))
        {
            if (strncmp(e->d_name, prefix, pl)) continue;
            int n = atoi(e->d_name + pl);
            if (n >= next) next = n + 1;
        }
        closedir(d);
    }
    return next;
}

// ---- the camera engine: one task gets every picture from the camera and
//      1) keeps a copy of the newest one for the live view on the main ESP
//      2) writes it into the video file when recording
//      3) takes the full-size photos when asked
#define PREVIEW_MAX (96 * 1024)
static SemaphoreHandle_t cam_mx;
static uint8_t *latest, *snap;
static uint32_t latest_len, latest_n, snap_len;
static uint16_t latest_w, latest_h, fps10;
static int photo_size = LKP_HD, quality = 12;
static volatile int photo_req = -1, photo_status;
static char photo_path[64];
static bool photo_to_ram;           // keep the photo in memory (the P4 has its own SD card)
static uint8_t *shot;
static uint32_t shot_len;
static uint16_t shot_w, shot_h;
static SemaphoreHandle_t photo_done;

static struct {
    int mode;
    FILE *f;
    uint32_t frames, bytes;
    int64_t start, next_due, interval;
    char path[48];
} rec;
static SemaphoreHandle_t rec_mx;

static framesize_t photo_framesize(int size)
{
    switch (size)
    {
    case LKP_SMALL: return FRAMESIZE_QVGA;
    case LKP_MEDIUM: return FRAMESIZE_SVGA;
    case LKP_FULL: return FRAMESIZE_QXGA;
    default: return FRAMESIZE_UXGA;
    }
}

static void do_photo(int size)
{
    sensor_t *s = esp_camera_sensor_get();
    framesize_t fs = photo_framesize(size);
    photo_status = EIO;
    if (flash_mode == 1) led_white(true);
    if (fs != FRAMESIZE_QVGA) s->set_framesize(s, fs);
    camera_fb_t *fb = NULL;
    // throw away a few pictures: the camera needs them to switch size and set its exposure
    for (int i = 0; i < 4; i++)
    {
        fb = esp_camera_fb_get();
        if (i < 3 && fb) { esp_camera_fb_return(fb); fb = NULL; }
    }
    if (photo_to_ram)
    {
        free(shot);
        shot = fb ? heap_caps_malloc(fb->len, MALLOC_CAP_SPIRAM) : NULL;
        shot_len = 0;
        if (shot)
        {
            memcpy(shot, fb->buf, fb->len);
            shot_len = fb->len; shot_w = fb->width; shot_h = fb->height;
            photos++;
            photo_status = 0;
            ESP_LOGI(TAG, "photo for the main board: %dx%d, %u bytes", fb->width, fb->height, (unsigned)fb->len);
        }
    }
    else if (fb && sd_ok)
    {
        mkdir("/sd/pictures", 0777);
        mkdir("/sd/pictures/camera", 0777);
        snprintf(photo_path, sizeof(photo_path), "/pictures/camera/IMG_%04d.jpg", next_number("/sd/pictures/camera", "IMG_"));
        char path[96];
        full_path(path, sizeof(path), photo_path);
        FILE *f = fopen(path, "wb");
        size_t w = f ? fwrite(fb->buf, 1, fb->len, f) : 0;
        if (f) fclose(f);
        bool ok = f && w == fb->len;
        ESP_LOGI(TAG, "photo %s: %dx%d, %u bytes %s", photo_path, fb->width, fb->height, (unsigned)fb->len, ok ? "saved" : "SAVE FAILED");
        if (ok) { photos++; photo_status = 0; if (sd_free_mb) sd_free_mb -= fb->len / (1024 * 1024); }
    }
    else if (!sd_ok) photo_status = ENODEV;
    if (fb) esp_camera_fb_return(fb);
    if (flash_mode == 1) led_white(false);
    if (fs != FRAMESIZE_QVGA) s->set_framesize(s, FRAMESIZE_QVGA);
}

static void rec_write(camera_fb_t *fb)
{
    size_t w = fwrite(fb->buf, 1, fb->len, rec.f);
    rec.frames++;
    rec.bytes += w;
}

static void record(camera_fb_t *fb)
{
    xSemaphoreTake(rec_mx, portMAX_DELAY);
    if (rec.mode && rec.f)
    {
        int64_t now = esp_timer_get_time();
        if (rec.mode == LKR_VIDEO)
        {
            // the Media Player plays 24 pictures per second: write exactly that many
            // (the same picture twice if the camera was slower)
            if (now - rec.next_due > 500000) rec.next_due = now;
            for (int n = 0; now >= rec.next_due && n < 3; n++) { rec_write(fb); rec.next_due += 1000000 / 24; }
        }
        else if (rec.mode == LKR_SLOWMO) rec_write(fb);           // every picture: plays back slower
        else if (now >= rec.next_due) { rec_write(fb); rec.next_due += rec.interval; }   // time-lapse
    }
    xSemaphoreGive(rec_mx);
}

// the AI (ai.cpp) gets a copy of the newest preview picture
void ai_start(void);
void ai_set_mode(int m);
int ai_get(lk_ai_t *out);
int cam_copy_latest(uint8_t *buf, int max, uint32_t *number)
{
    if (!cam_ok || !latest) return 0;
    xSemaphoreTake(cam_mx, portMAX_DELAY);
    int n = latest_len <= (uint32_t)max ? (int)latest_len : 0;
    if (n) memcpy(buf, latest, n);
    *number = latest_n;
    xSemaphoreGive(cam_mx);
    return n;
}

static void cam_task(void *arg)
{
    while (!cam_ok) vTaskDelay(pdMS_TO_TICKS(200));
    int64_t fps_t = esp_timer_get_time();
    int fps_n = 0;
    while (1)
    {
        if (photo_req >= 0)
        {
            do_photo(photo_req);
            photo_req = -1;
            xSemaphoreGive(photo_done);
            continue;
        }
        camera_fb_t *fb = esp_camera_fb_get();
        if (!fb) { vTaskDelay(pdMS_TO_TICKS(5)); continue; }
        if (fb->width == 320 && fb->len <= PREVIEW_MAX)
        {
            xSemaphoreTake(cam_mx, portMAX_DELAY);
            memcpy(latest, fb->buf, fb->len);
            latest_len = fb->len; latest_w = fb->width; latest_h = fb->height;
            latest_n++;
            xSemaphoreGive(cam_mx);
            record(fb);
            fps_n++;
        }
        esp_camera_fb_return(fb);
        int64_t now = esp_timer_get_time();
        if (now - fps_t >= 1000000)
        {
            fps10 = fps_n * 10000000LL / (now - fps_t);
            fps_n = 0;
            fps_t = now;
        }
    }
}

static int rec_start(int mode, int interval_ms, char *out, int out_size)
{
    if (!cam_ok) return ENODEV;
    if (!sd_ok) return EIO;
    xSemaphoreTake(rec_mx, portMAX_DELAY);
    if (rec.f) { fclose(rec.f); rec.f = NULL; }
    const char *prefix = mode == LKR_SLOWMO ? "SLOWMO_" : mode == LKR_TIMELAPSE ? "TIMELAPSE_" : "VID_";
    mkdir("/sd/videos", 0777);
    snprintf(rec.path, sizeof(rec.path), "/videos/%s%04d.mjpeg", prefix, next_number("/sd/videos", prefix));
    char path[96];
    full_path(path, sizeof(path), rec.path);
    rec.f = fopen(path, "wb");
    int st = 0;
    if (rec.f)
    {
        setvbuf(rec.f, NULL, _IOFBF, 32 * 1024);
        rec.mode = mode;
        rec.frames = rec.bytes = 0;
        rec.start = rec.next_due = esp_timer_get_time();
        rec.interval = (int64_t)(interval_ms < 100 ? 100 : interval_ms) * 1000;
        snprintf(out, out_size, "%s", rec.path);
        ESP_LOGI(TAG, "recording %s (mode %d, every %d ms)", rec.path, mode, interval_ms);
    }
    else st = errno ? errno : EIO;
    xSemaphoreGive(rec_mx);
    return st;
}

static void rec_info(lk_rec_t *r)
{
    memset(r, 0, sizeof(*r));
    r->mode = rec.mode;
    r->frames = rec.frames;
    r->bytes = rec.bytes;
    r->ms = rec.mode ? (esp_timer_get_time() - rec.start) / 1000 : 0;
    snprintf(r->path, sizeof(r->path), "%s", rec.path);
}

static void rec_stop(lk_rec_t *r)
{
    xSemaphoreTake(rec_mx, portMAX_DELAY);
    rec_info(r);
    if (rec.f)
    {
        fclose(rec.f);
        rec.f = NULL;
        ESP_LOGI(TAG, "recording done: %s, %lu pictures, %lu KB", rec.path, (unsigned long)rec.frames, (unsigned long)(rec.bytes / 1024));
        // a video with no pictures is useless: delete it
        if (!rec.frames) { char path[96]; full_path(path, sizeof(path), rec.path); unlink(path); }
        else if (rec.mode == LKR_SLOWMO)
        {
            // slow motion: tell the Media Player to play it at 10 pictures per second
            // (it was filmed at ~28, so it looks almost 3x slower)
            char path[96];
            full_path(path, sizeof(path), rec.path);
            char *dot = strrchr(path, '.');
            if (dot) { strcpy(dot, ".fps"); FILE *f = fopen(path, "w"); if (f) { fputs("10\n", f); fclose(f); } }
        }
        if (sd_free_mb) sd_free_mb -= rec.bytes / (1024 * 1024);
    }
    rec.mode = LKR_NONE;
    xSemaphoreGive(rec_mx);
}

static int cam_set(int what, int v)
{
    sensor_t *s = esp_camera_sensor_get();
    if (!s) return ENODEV;
    switch (what)
    {
    case LKC_EFFECT: s->set_special_effect(s, v); break;
    case LKC_BRIGHTNESS: s->set_brightness(s, v); break;
    case LKC_CONTRAST: s->set_contrast(s, v); break;
    case LKC_SATURATION: s->set_saturation(s, v); break;
    case LKC_MIRROR: s->set_hmirror(s, v); break;
    case LKC_FLIP: s->set_vflip(s, v); break;
    case LKC_PHOTO_SIZE: photo_size = v; break;
    case LKC_QUALITY: quality = v < 6 ? 6 : v > 30 ? 30 : v; s->set_quality(s, quality); break;
    case LKC_FLASH: flash_mode = v; led_white(v == 2); break;
    default: return EINVAL;
    }
    return 0;
}

// ------------------------------------------------------------------ answering the main ESP

// handle one request: fill in the answer's status, arg and data. returns the data length
static const uint8_t *chunk_src;        // what LK_CAM_CHUNK sends: the live picture or a photo
static uint32_t chunk_len;
static SemaphoreHandle_t handle_mx;     // the two kinds of wires take turns

static int handle(const lk_hdr_t *q, const uint8_t *in, lk_hdr_t *r, uint8_t *out)
{
    char path[300], path2[300];
    int32_t a = q->arg;
    r->status = 0;
    r->arg = 0;
    bool needs_sd = q->cmd >= LK_OPEN && q->cmd <= LK_FSYNC;
    if (needs_sd && !sd_ok) { r->status = ENODEV; return 0; }
    bool bad_fd = (a < 0 || a >= MAX_FILES || fds[a] < 0);
    bool bad_dir = (a < 0 || a >= MAX_DIRS || !dirs[a].d);
    errno = 0;
    switch (q->cmd)
    {
    case LK_PING:
    {
        lk_info_t *i = (lk_info_t *)out;
        memset(i, 0, sizeof(*i));
        snprintf(i->name, sizeof(i->name), "ESP32-S3-CAM");
        i->version = LK_VERSION;
        i->sd_ok = sd_ok; i->cam_ok = cam_ok;
        i->sd_total_mb = sd_total_mb; i->sd_free_mb = sd_free_mb;
        snprintf(i->cam_name, sizeof(i->cam_name), "%s", cam_name);
        i->uptime_s = esp_timer_get_time() / 1000000;
        i->photos = photos;
        return sizeof(*i);
    }
    case LK_RESET:
        close_all();
        flash_mode = 0;
        led_white(false);
        ai_set_mode(LKA_OFF);   // the program that used the AI is gone
        if (rec.mode) { lk_rec_t tmp; rec_stop(&tmp); }   // the app that was recording is gone
        ESP_LOGI(TAG, "main ESP connected (it just started a program)");
        return 0;
    case LK_OPEN:
    {
        int32_t flags, mode;
        memcpy(&flags, in, 4); memcpy(&mode, in + 4, 4);
        full_path(path, sizeof(path), (const char *)in + 8);
        int slot = -1;
        for (int i = 0; i < MAX_FILES; i++) if (fds[i] < 0) { slot = i; break; }
        if (slot < 0) { r->status = EMFILE; return 0; }
        int fd = open(path, flags, mode);
        if (fd < 0) { r->status = errno ? errno : ENOENT; return 0; }
        fds[slot] = fd;
        r->arg = slot;
        return 0;
    }
    case LK_CLOSE:
        if (bad_fd) { r->status = EBADF; return 0; }
        close(fds[a]); fds[a] = -1;
        return 0;
    case LK_READ:
    {
        if (bad_fd) { r->status = EBADF; return 0; }
        int32_t want; memcpy(&want, in, 4);
        if (want > LK_MAX_DATA) want = LK_MAX_DATA;
        int n = read(fds[a], out, want);
        if (n < 0) { r->status = errno ? errno : EIO; return 0; }
        return n;
    }
    case LK_WRITE:
    {
        if (bad_fd) { r->status = EBADF; return 0; }
        int n = write(fds[a], in, q->len);
        if (n < 0) { r->status = errno ? errno : EIO; return 0; }
        r->arg = n;
        return 0;
    }
    case LK_LSEEK:
    {
        if (bad_fd) { r->status = EBADF; return 0; }
        int32_t off, wh; memcpy(&off, in, 4); memcpy(&wh, in + 4, 4);
        off_t p = lseek(fds[a], off, wh);
        if (p < 0) { r->status = errno ? errno : EINVAL; return 0; }
        r->arg = p;
        return 0;
    }
    case LK_FSTAT:
    case LK_STAT:
    {
        struct stat st;
        int res;
        if (q->cmd == LK_FSTAT) { if (bad_fd) { r->status = EBADF; return 0; } res = fstat(fds[a], &st); }
        else { full_path(path, sizeof(path), (const char *)in); res = stat(path, &st); }
        if (res != 0) { r->status = errno ? errno : ENOENT; return 0; }
        lk_stat_t *s = (lk_stat_t *)out;
        s->size = st.st_size; s->mode = st.st_mode; s->mtime = st.st_mtime;
        return sizeof(*s);
    }
    case LK_OPENDIR:
    {
        full_path(path, sizeof(path), (const char *)in);
        int slot = -1;
        for (int i = 0; i < MAX_DIRS; i++) if (!dirs[i].d) { slot = i; break; }
        if (slot < 0) { r->status = EMFILE; return 0; }
        DIR *d = opendir(path);
        if (!d) { r->status = errno ? errno : ENOENT; return 0; }
        dirs[slot].d = d; dirs[slot].has_pend = false;
        r->arg = slot;
        return 0;
    }
    case LK_READDIR:
    {
        if (bad_dir) { r->status = EBADF; return 0; }
        int n = 0, count = 0;
        while (1)
        {
            struct dirent *e;
            if (dirs[a].has_pend) e = &dirs[a].pend;
            else if (!(e = readdir(dirs[a].d))) break;
            int nl = strlen(e->d_name);
            if (n + 2 + nl > LK_MAX_DATA)
            {
                // doesn't fit any more: keep it for the next batch
                if (e != &dirs[a].pend) { dirs[a].pend = *e; dirs[a].has_pend = true; }
                break;
            }
            out[n++] = e->d_type == DT_DIR ? 2 : 1;
            memcpy(out + n, e->d_name, nl + 1);
            n += nl + 1;
            count++;
            dirs[a].has_pend = false;
        }
        r->arg = count;
        return n;
    }
    case LK_CLOSEDIR:
        if (bad_dir) { r->status = EBADF; return 0; }
        closedir(dirs[a].d); dirs[a].d = NULL;
        return 0;
    case LK_MKDIR: full_path(path, sizeof(path), (const char *)in); if (mkdir(path, 0777)) r->status = errno ? errno : EIO; return 0;
    case LK_UNLINK: full_path(path, sizeof(path), (const char *)in); if (unlink(path)) r->status = errno ? errno : EIO; return 0;
    case LK_RMDIR: full_path(path, sizeof(path), (const char *)in); if (rmdir(path)) r->status = errno ? errno : EIO; return 0;
    case LK_RENAME:
    {
        const char *s1 = (const char *)in;
        full_path(path, sizeof(path), s1);
        full_path(path2, sizeof(path2), s1 + strlen(s1) + 1);
        if (rename(path, path2)) r->status = errno ? errno : EIO;
        return 0;
    }
    case LK_FSYNC:
        if (bad_fd) { r->status = EBADF; return 0; }
        fsync(fds[a]);
        return 0;
    case LK_PHOTO:
    {
        if (!cam_ok) { r->status = ENODEV; return 0; }
        if (rec.mode) { r->status = EBUSY; return 0; }
        photo_to_ram = false;
        photo_req = (a >= LKP_HD && a <= LKP_FULL) ? a : photo_size;
        xSemaphoreTake(photo_done, pdMS_TO_TICKS(5000));
        r->status = photo_status;
        if (r->status) return 0;
        int l = strlen(photo_path);
        memcpy(out, photo_path, l + 1);
        return l + 1;
    }
    case LK_PHOTO_RAM:
    {
        if (!cam_ok) { r->status = ENODEV; return 0; }
        xSemaphoreTake(photo_done, 0);               // (a late answer of an older photo)
        photo_to_ram = true;
        photo_req = (a >= LKP_HD && a <= LKP_FULL) ? a : photo_size;
        if (xSemaphoreTake(photo_done, pdMS_TO_TICKS(5000)) != pdTRUE || photo_status || !shot_len) { r->status = EIO; return 0; }
        lk_frame_t *f = (lk_frame_t *)out;
        memset(f, 0, sizeof(*f));
        f->size = shot_len; f->w = shot_w; f->h = shot_h;
        chunk_src = shot; chunk_len = shot_len;
        return sizeof(*f);
    }
    case LK_AI_SET:
        ai_set_mode(a);
        ESP_LOGI(TAG, "AI mode %d", (int)a);
        return 0;
    case LK_AI_RESULT:
        return ai_get((lk_ai_t *)out);
    case LK_CAM_FRAME:
    {
        if (!cam_ok) { r->status = ENODEV; return 0; }
        lk_frame_t *f = (lk_frame_t *)out;
        xSemaphoreTake(cam_mx, portMAX_DELAY);
        memcpy(snap, latest, latest_len);
        snap_len = latest_len;
        chunk_src = snap; chunk_len = snap_len;
        f->number = latest_n; f->size = latest_len; f->w = latest_w; f->h = latest_h;
        xSemaphoreGive(cam_mx);
        f->fps10 = fps10;
        f->rsv = 0;
        return sizeof(*f);
    }
    case LK_CAM_CHUNK:
    {
        if (a < 0 || !chunk_src || (uint32_t)a >= chunk_len) return 0;
        int n = chunk_len - a > LK_MAX_DATA ? LK_MAX_DATA : chunk_len - a;
        memcpy(out, chunk_src + a, n);
        return n;
    }
    case LK_CAM_SET:
    {
        int32_t v = 0;
        if (q->len >= 4) memcpy(&v, in, 4);
        r->status = cam_set(a, v);
        return 0;
    }
    case LK_REC_START:
    {
        lk_rec_start_t rs = {0};
        memcpy(&rs, in, q->len < sizeof(rs) ? q->len : sizeof(rs));
        char p[48];
        r->status = rec_start(rs.mode, rs.interval_ms, p, sizeof(p));
        if (r->status) return 0;
        int l = strlen(p);
        memcpy(out, p, l + 1);
        return l + 1;
    }
    case LK_REC_STOP:
        rec_stop((lk_rec_t *)out);
        return sizeof(lk_rec_t);
    case LK_REC_STATUS:
        rec_info((lk_rec_t *)out);
        return sizeof(lk_rec_t);
    default:
        r->status = ENOSYS;
        return 0;
    }
}

static volatile bool tx_is_uart;         // GPIO47 belongs to the serial line now

static void link_task(void *arg)
{
    spi_bus_config_t bus = {
        .mosi_io_num = PIN_LK_MOSI, .miso_io_num = PIN_LK_MISO, .sclk_io_num = PIN_LK_SCK,
        .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = LK_FRAME,
    };
    spi_slave_interface_config_t sc = {.spics_io_num = PIN_LK_CS, .queue_size = 1, .mode = 0};
    ESP_ERROR_CHECK(spi_slave_initialize(SPI2_HOST, &bus, &sc, SPI_DMA_CH_AUTO));
    // nothing connected: keep the inputs quiet (CS high = "not talking")
    gpio_set_pull_mode(PIN_LK_CS, GPIO_PULLUP_ONLY);
    gpio_set_pull_mode(PIN_LK_SCK, GPIO_PULLDOWN_ONLY);
    gpio_set_pull_mode(PIN_LK_MOSI, GPIO_PULLUP_ONLY);
    uint8_t *rx = heap_caps_malloc(LK_FRAME, MALLOC_CAP_DMA);
    uint8_t *tx = heap_caps_calloc(1, LK_FRAME, MALLOC_CAP_DMA);
    uint16_t last_seq = 0;
    ESP_LOGI(TAG, "listening for the main ESP (SCK %d, MOSI %d, MISO %d, CS %d)", PIN_LK_SCK, PIN_LK_MOSI, PIN_LK_MISO, PIN_LK_CS);
    while (1)
    {
        spi_slave_transaction_t t = {.length = LK_FRAME * 8, .tx_buffer = tx, .rx_buffer = rx};
        if (spi_slave_transmit(SPI2_HOST, &t, portMAX_DELAY) != ESP_OK) continue;
        int got = t.trans_len / 8;
        lk_hdr_t *q = (lk_hdr_t *)rx;
        if (got < LK_HDR || q->magic != LK_MAGIC_REQ || q->len > LK_MAX_DATA || LK_HDR + q->len > got) continue;
        uint32_t c = q->crc;
        q->crc = 0;
        bool good = esp_rom_crc32_le(0, rx, LK_HDR + q->len) == c;
        q->crc = c;
        if (!good || q->cmd == LK_POLL) continue;   // poll: the answer stays in tx, it goes out again
        if (q->seq == last_seq) continue;           // the same request again: already answered
        last_seq = q->seq;
        requests++;
        if (tx_is_uart)                             // the old main board talks: GPIO47 is its MISO wire again
        {
            tx_is_uart = false;
            esp_rom_gpio_connect_out_signal(PIN_LK_MISO, spi_periph_signal[SPI2_HOST].spiq_out, false, false);
        }
        lk_hdr_t *r = (lk_hdr_t *)tx;
        memset(r, 0, LK_HDR);
        xSemaphoreTake(handle_mx, portMAX_DELAY);
        int n = handle(q, rx + LK_HDR, r, tx + LK_HDR);
        xSemaphoreGive(handle_mx);
        r->magic = LK_MAGIC_RESP;
        r->cmd = q->cmd;
        r->seq = q->seq;
        r->len = n;
        r->crc = esp_rom_crc32_le(0, tx, LK_HDR + n);
    }
}

// ---- the same messages over 2 wires (the ESP32-P4-NANO): request in, answer out right away
static bool u_bytes(uint8_t *p, int n, int ms)
{
    while (n > 0)
    {
        int got = uart_read_bytes(UART_NUM_1, p, n, ms < 0 ? portMAX_DELAY : pdMS_TO_TICKS(ms));
        if (got <= 0) return false;
        p += got; n -= got;
    }
    return true;
}

static void uart_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(200));                  // after link_task has set its pins
    uart_config_t uc = {
        .baud_rate = U_BAUD, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE, .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE, .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_driver_install(UART_NUM_1, 2 * LK_FRAME, 0, 0, NULL, 0));
    uart_param_config(UART_NUM_1, &uc);
    uart_set_pin(UART_NUM_1, UART_PIN_NO_CHANGE, PIN_U_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);   // only listen for now
    gpio_set_pull_mode(PIN_U_RX, GPIO_PULLUP_ONLY);
    uint8_t *rx = malloc(LK_FRAME), *tx = malloc(LK_FRAME);
    while (1)
    {
        lk_hdr_t *q = (lk_hdr_t *)rx;
        if (!u_bytes(rx, 2, -1)) continue;
        bool lost = false;
        while (q->magic != LK_MAGIC_REQ) { rx[0] = rx[1]; if (!u_bytes(rx + 1, 1, -1)) { lost = true; break; } }
        if (lost || !u_bytes(rx + 2, LK_HDR - 2, 30) || q->len > LK_MAX_DATA || !u_bytes(rx + LK_HDR, q->len, 30)) continue;
        uint32_t c = q->crc;
        q->crc = 0;
        if (esp_rom_crc32_le(0, rx, LK_HDR + q->len) != c) continue;
        q->crc = c;
        if (!tx_is_uart)
        {
            tx_is_uart = true;
            uart_set_pin(UART_NUM_1, PIN_U_TX, PIN_U_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
            ESP_LOGI(TAG, "the main board talks over 2 wires (RX %d, TX %d)", PIN_U_RX, PIN_U_TX);
        }
        requests++;
        lk_hdr_t *r = (lk_hdr_t *)tx;
        memset(r, 0, LK_HDR);
        xSemaphoreTake(handle_mx, portMAX_DELAY);
        int n = handle(q, rx + LK_HDR, r, tx + LK_HDR);
        xSemaphoreGive(handle_mx);
        r->magic = LK_MAGIC_RESP; r->cmd = q->cmd; r->seq = q->seq; r->len = n;
        r->crc = 0;
        r->crc = esp_rom_crc32_le(0, tx, LK_HDR + n);
        uart_write_bytes(UART_NUM_1, tx, LK_HDR + n);
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "ESP32-S3-CAM helper starting");
    led_init();
    for (int i = 0; i < MAX_FILES; i++) fds[i] = -1;
    handle_mx = xSemaphoreCreateMutex();
    xTaskCreatePinnedToCore(link_task, "link", 8192, NULL, 10, NULL, 1);
    xTaskCreatePinnedToCore(uart_task, "link2", 8192, NULL, 10, NULL, 1);
    cam_mx = xSemaphoreCreateMutex();
    rec_mx = xSemaphoreCreateMutex();
    photo_done = xSemaphoreCreateBinary();
    latest = heap_caps_malloc(PREVIEW_MAX, MALLOC_CAP_SPIRAM);
    snap = heap_caps_malloc(PREVIEW_MAX, MALLOC_CAP_SPIRAM);
    xTaskCreatePinnedToCore(hw_task, "hw", 6144, NULL, 5, NULL, 0);
    xTaskCreatePinnedToCore(cam_task, "cam", 6144, NULL, 6, NULL, 0);
    ai_start();
    uint32_t last_req = 0;
    while (1)
    {
        vTaskDelay(pdMS_TO_TICKS(5000));
        ESP_LOGI(TAG, "status: SD %s, camera %s %.1f fps, %lu messages from the main ESP (%+ld in the last 5 s), %lu photos%s",
                 sd_ok ? "OK" : "-", cam_ok ? cam_name : "-", fps10 / 10.0, (unsigned long)requests, (long)(requests - last_req),
                 (unsigned long)photos, rec.mode ? ", RECORDING" : "");
        last_req = requests;
    }
}
