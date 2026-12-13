// Video player for .mjpeg and (on the ESP32-P4) .mp4: decodes the pictures on core 0 while the previous frame is sent
// to the screen by a helper task, and keeps the picture in sync with the soundtrack.
#include "video.h"
#include "board.h"
#include "lcd.h"
#include "gfx.h"
#include "input.h"
#include "audio.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_jpeg_dec.h"
#include "theme.h"
#include "devtest.h"
#include "mp4.h"

static const char *TAG = "video";
#define VIDEOS_DIR "/sd/videos"

typedef struct { char *name; bool mp4; } vfile_t;   // the name without .mjpeg / .mp4
static vfile_t *files;
static int count;

static int cmp(const void *a, const void *b) { return strcasecmp(((const vfile_t *)a)->name, ((const vfile_t *)b)->name); }

static void add_file(const char *name, size_t len, bool mp4)
{
    static int cap;
    if (!files) cap = 0;
    if (count == cap)
    {
        vfile_t *n = realloc(files, (cap ? cap * 2 : 16) * sizeof(vfile_t));
        if (!n) return;
        files = n;
        cap = cap ? cap * 2 : 16;
    }
    files[count].name = strndup(name, len);
    files[count].mp4 = mp4;
    if (files[count].name) count++;
}
static void file_path(char *out, size_t n, const vfile_t *v)
{
    snprintf(out, n, VIDEOS_DIR "/%s.%s", v->name, v->mp4 ? "mp4" : "mjpeg");
}

static void thumbs_reset(int n);
static SemaphoreHandle_t th_lock;

int video_scan(void)
{
    if (!th_lock) th_lock = xSemaphoreCreateMutex();
    xSemaphoreTake(th_lock, portMAX_DELAY);
    for (int i = 0; i < count; i++) free(files[i].name);
    free(files);
    files = NULL;
    count = 0;
    DIR *d = opendir(VIDEOS_DIR);
    struct dirent *e;
    while (d && (e = readdir(d)))
    {
        size_t len = strlen(e->d_name);
        if (e->d_name[0] == '.') continue;
        if (len >= 7 && !strcasecmp(e->d_name + len - 6, ".mjpeg")) add_file(e->d_name, len - 6, false);
#ifdef HAVE_MP4
        else if (len >= 5 && !strcasecmp(e->d_name + len - 4, ".mp4")) add_file(e->d_name, len - 4, true);
#endif
    }
    if (d) closedir(d);
    if (count) qsort(files, count, sizeof(vfile_t), cmp);
    thumbs_reset(count);
    xSemaphoreGive(th_lock);
    ESP_LOGI(TAG, "Found %d videos", count);
    for (int i = 0; i < count; i++) ESP_LOGD(TAG, "  %d: %s", i, files[i].name);
    return count;
}

int video_count(void) { return count; }
const char *video_name(int i) { return (i >= 0 && i < count) ? files[i].name : NULL; }
bool video_is_mp4(int i) { return i >= 0 && i < count && files[i].mp4; }

static const char *play_error;
const char *video_error(void) { return play_error; }

// ------------------------------------------------------------------ picture previews (the video list)
// A helper on the side makes a small picture of every video that is on the screen: it reads one picture a bit
// into the video (the first one is often black), decodes it and shrinks it to 64x48. Kept in PSRAM until the
// list is read again. It rests while a video plays.

typedef struct { uint16_t *px; uint32_t kb; uint8_t state; } vthumb_t;   // state: 0 not yet, 1 ready, 2 failed
static vthumb_t *thumbs;
static int thumbs_n, th_gen;
static volatile int th_first = 0, th_last = -1;
static volatile bool th_changed, th_pause, th_busy;
static TaskHandle_t th_task;

static void thumbs_reset(int n)
{
    for (int i = 0; i < thumbs_n; i++) free(thumbs[i].px);
    free(thumbs);
    thumbs = n ? heap_caps_calloc(n, sizeof(vthumb_t), MALLOC_CAP_SPIRAM) : NULL;
    thumbs_n = thumbs ? n : 0;
    th_gen++;
}

#define TH_READ (112 * 1024)
#ifdef HAVE_MP4
#define TH_STACK (24 * 1024)   // (the H.264 decoder needs more)
#else
#define TH_STACK 6144
#endif

// shrink: the average of every little block (the pixels have their 2 bytes swapped)
static void shrink(const uint16_t *full, int w, int h, uint16_t *out)
{
    for (int ty = 0; ty < VIDEO_THUMB_H; ty++)
        for (int tx = 0; tx < VIDEO_THUMB_W; tx++)
        {
            int x0 = tx * w / VIDEO_THUMB_W, x1 = (tx + 1) * w / VIDEO_THUMB_W;
            int y0 = ty * h / VIDEO_THUMB_H, y1 = (ty + 1) * h / VIDEO_THUMB_H;
            int r = 0, g = 0, b = 0, k = 0;
            for (int y = y0; y < y1; y++)
                for (int x = x0; x < x1; x++)
                {
                    uint16_t c = full[y * w + x];
                    c = (uint16_t)((c >> 8) | (c << 8));
                    r += c >> 11; g += (c >> 5) & 63; b += c & 31; k++;
                }
            uint16_t c = k ? (uint16_t)(((r / k) << 11) | ((g / k) << 5) | (b / k)) : 0;
            out[ty * VIDEO_THUMB_W + tx] = (uint16_t)((c >> 8) | (c << 8));
        }
}

#ifdef HAVE_MP4
// the same for an .mp4: the complete picture closest to a tenth into the video
static bool thumb_mp4(const char *path, uint16_t *full, uint16_t *out, long *bytes)
{
    mp4_t *m = mp4_open(path, true, false, NULL, 0);
    if (!m) return false;
    fseek(m->f, 0, SEEK_END);
    *bytes = ftell(m->f);
    bool ok = false;
    h264_player_t *h = mp4_video_problem(&m->video) ? NULL : h264_open();
    int len;
    uint8_t *d = h ? mp4_read_picture(m, mp4_key_before(&m->video, m->video.n / 10), &len) : NULL;
    if (d) ok = h264_picture(h, d, len, &m->video, full, SCREEN_W, SCREEN_H);
    if (ok) shrink(full, SCREEN_W, SCREEN_H, out);
    free(d);
    h264_close(h);
    mp4_close(m);
    return ok;
}
#endif

// one picture of the file at about `at` -> 64x48 (false = none found there)
static bool thumb_from(FILE *f, long at, uint8_t *buf, uint16_t *full, uint16_t *out)
{
    if (fseek(f, at, SEEK_SET)) return false;
    int n = fread(buf, 1, TH_READ, f);
    long soi = -1, eoi = -1;
    for (int i = 0; i + 2 < n; i++)
        if (buf[i] == 0xFF && buf[i + 1] == 0xD8 && buf[i + 2] == 0xFF) { soi = i; break; }
    if (soi < 0) return false;
    for (int i = soi + 2; i + 1 < n; i++)
        if (buf[i] == 0xFF && buf[i + 1] == 0xD9) { eoi = i + 2; break; }
    if (eoi < 0) return false;
    jpeg_dec_config_t cfg = DEFAULT_JPEG_DEC_CONFIG();
    cfg.output_type = JPEG_PIXEL_FORMAT_RGB565_BE;
    jpeg_dec_handle_t dec = NULL;
    if (jpeg_dec_open(&cfg, &dec) != JPEG_ERR_OK) return false;
    jpeg_dec_io_t io = {.inbuf = buf + soi, .inbuf_len = eoi - soi, .outbuf = (uint8_t *)full};
    jpeg_dec_header_info_t hi;
    bool ok = jpeg_dec_parse_header(dec, &io, &hi) == JPEG_ERR_OK && hi.width >= VIDEO_THUMB_W && hi.height >= VIDEO_THUMB_H &&
              hi.width <= SCREEN_W && hi.height <= SCREEN_H && jpeg_dec_process(dec, &io) == JPEG_ERR_OK;
    jpeg_dec_close(dec);
    if (!ok) return false;
    shrink(full, hi.width, hi.height, out);
    return true;
}

static void thumb_task(void *arg)
{
    uint8_t *buf = heap_caps_malloc(TH_READ, MALLOC_CAP_SPIRAM);
    uint16_t *full = jpeg_calloc_align(SCREEN_W * SCREEN_H * 2, 16);
    char path[300];
    while (1)
    {
        vTaskDelay(pdMS_TO_TICKS(20));
        if (th_pause || !buf || !full) continue;
        int pick = -1, gen;
        bool mp4 = false;
        xSemaphoreTake(th_lock, portMAX_DELAY);
        for (int i = th_first; i <= th_last; i++)
            if (i >= 0 && i < thumbs_n && thumbs[i].state == 0) { pick = i; break; }
        if (pick >= 0) { file_path(path, sizeof(path), &files[pick]); mp4 = files[pick].mp4; }
        gen = th_gen;
        xSemaphoreGive(th_lock);
        if (pick < 0) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }

        th_busy = true;
        uint16_t *px = heap_caps_malloc(VIDEO_THUMB_W * VIDEO_THUMB_H * 2, MALLOC_CAP_SPIRAM);
        bool ok = false;
        long size = 0;
#ifdef HAVE_MP4
        if (mp4 && px) ok = thumb_mp4(path, full, px, &size);
#endif
        FILE *f = mp4 ? NULL : fopen(path, "rb");
        if (f && px)
        {
            fseek(f, 0, SEEK_END);
            size = ftell(f);
            // about a tenth into the video (often the first picture is black), else the start
            ok = (size > 4 * TH_READ && thumb_from(f, size / 10, buf, full, px)) || thumb_from(f, 0, buf, full, px);
        }
        if (f) fclose(f);
        th_busy = false;
        if (!ok) { free(px); px = NULL; }
        xSemaphoreTake(th_lock, portMAX_DELAY);
        if (gen == th_gen && pick < thumbs_n)
        {
            thumbs[pick].px = px;
            thumbs[pick].kb = (uint32_t)(size / 1024);
            thumbs[pick].state = ok ? 1 : 2;
            px = NULL;
        }
        xSemaphoreGive(th_lock);
        free(px);
        th_changed = true;
    }
}

void video_thumbs_want(int first, int last)
{
    th_first = first;
    th_last = last;
    if (!th_task && last >= first && th_lock)
        xTaskCreatePinnedToCore(thumb_task, "vthumb", TH_STACK, NULL, 1, &th_task, 0);
}

bool video_thumbs_changed(void)
{
    bool c = th_changed;
    th_changed = false;
    return c;
}

const uint16_t *video_thumb(int i, uint32_t *kb)
{
    if (i < 0 || i >= thumbs_n || !thumbs) return NULL;
    if (kb) *kb = thumbs[i].kb;
    return thumbs[i].state == 1 ? thumbs[i].px : NULL;
}

int video_thumb_state(int i) { return (i >= 0 && i < thumbs_n && thumbs) ? thumbs[i].state : 0; }

// ------------------------------------------------------------------ frame reader

#define RB_SIZE (256 * 1024)
#define RB_CHUNK (32 * 1024)
static FILE *vf;
static uint8_t *rb;
static size_t rb_len, rb_pos;
static bool rb_eof;
static long rb_base;          // file position of rb[0]
static long last_soi;         // file position of the last frame next_frame() gave
// where every picture starts in the file. A helper reads the whole file once when the video opens (fast: it
// only looks for the "picture starts here" marker), so every jump lands on the exact picture = video and sound
// stay together. (Before, jumping forward guessed the place -> the picture could stay a few seconds off.)
#define IDX_MAX 30000
static uint32_t *idx;
static volatile int idx_n;
static volatile bool idx_run, idx_done;
static char idx_path[300];

static QueueHandle_t frame_q;
#define READ_AHEAD 48 // about 2 seconds at 24 fps

static void index_task(void *arg)
{
    FILE *f = fopen(idx_path, "rb");
    uint8_t *buf = heap_caps_malloc(8 * 1024 + 2, MALLOC_CAP_SPIRAM);
    if (f && buf)
    {
        long base = 0;
        int keep = 0;   // the last 2 bytes of the previous block (a marker can be cut in half)
        while (idx_run && idx_n < IDX_MAX)
        {
            // the video itself goes first: only read while its 2 seconds of pictures in advance are half full
            // (but never wait more than 0.3 s, or a slow card would stop the helper completely)
            for (int w = 0; w < 15 && idx_run && (!frame_q || uxQueueMessagesWaiting(frame_q) < READ_AHEAD / 2); w++)
                vTaskDelay(pdMS_TO_TICKS(20));
            int n = fread(buf + keep, 1, 8 * 1024, f);
            if (n <= 0) break;
            int len = keep + n;
            for (int i = 0; i + 2 < len; i++)
            {
                uint8_t *p = memchr(buf + i, 0xFF, len - 2 - i);   // (fast: jumps to the next 0xFF)
                if (!p) break;
                i = p - buf;
                if (buf[i + 1] != 0xD8 || buf[i + 2] != 0xFF) continue;
                if (idx_n < IDX_MAX) idx[idx_n] = (uint32_t)(base - keep + i);
                idx_n++;
                i += 2;
            }
            memmove(buf, buf + len - 2, 2);
            keep = 2;
            base += n;
            vTaskDelay(1);   // the picture + sound reading come first
        }
    }
    if (f) fclose(f);
    free(buf);
    ESP_LOGI(TAG, "index: %d pictures", idx_n);
    idx_done = true;
    vTaskDelete(NULL);
}
static float ov_preview = -1;   // 0..1 while a finger drags the time bar

static void rb_fill(size_t keep_from)
{
    if (keep_from > 0)
    {
        memmove(rb, rb + keep_from, rb_len - keep_from);
        rb_base += keep_from;
        rb_len -= keep_from;
        rb_pos -= keep_from;
    }
    if (!rb_eof && rb_len < RB_SIZE)
    {
        size_t want = RB_SIZE - rb_len;
        if (want > RB_CHUNK) want = RB_CHUNK;
        size_t n = fread(rb + rb_len, 1, want, vf);
        if (n == 0) rb_eof = true;
        rb_len += n;
    }
}

static long find_marker(size_t from, uint8_t second)
{
    for (size_t i = from; i + 1 < rb_len; i++)
    {
        uint8_t *p = memchr(rb + i, 0xFF, rb_len - 1 - i);
        if (!p) return -1;
        i = p - rb;
        if (rb[i + 1] == second) return (long)i;
    }
    return -1;
}

// Returns the next JPEG (start..end of image) or false at the end of the file.
static bool next_frame(uint8_t **ptr, int *len)
{
    for (int tries = 0; tries < 64; tries++)
    {
        long soi = find_marker(rb_pos, 0xD8);
        if (soi < 0)
        {
            if (rb_eof) return false;
            rb_fill(rb_len > 0 ? rb_len - 1 : 0);
            continue;
        }
        long eoi = find_marker(soi + 2, 0xD9);
        if (eoi >= 0)
        {
            *ptr = rb + soi;
            *len = eoi + 2 - soi;
            last_soi = rb_base + soi;
            rb_pos = eoi + 2;
            return true;
        }
        if (rb_eof) return false;
        if (soi == 0 && rb_len == RB_SIZE) { rb_pos = rb_len; continue; } // frame too big: skip it
        rb_pos = soi;
        rb_fill(soi);
    }
    return false;
}

// ------------------------------------------------------------------ reader task
// Reads frames from the SD card ahead of time and keeps up to READ_AHEAD of them ready in memory,
// so a slow SD card read never makes the picture freeze.

typedef struct { uint8_t *data; int len; int no; } vframe_t;
static volatile bool reader_run, reader_done;
#ifdef HAVE_MP4
static mp4_t *vm;        // the open .mp4 (NULL = it's an .mjpeg)
#else
static mp4_t *const vm = NULL;   // (this board only plays .mjpeg: the compiler leaves the rest out)
#endif
#ifdef HAVE_MP4
static int vm_next;      // the next picture to read from it
#endif

static void reader_task(void *arg)
{
    while (reader_run)
    {
        uint8_t *jpg;
        int len;
        vframe_t f = {NULL, 0, 0};
#ifdef HAVE_MP4
        if (vm)
        {
            // (a picture that can't be read is skipped)
            while (reader_run && !f.data && vm_next < (int)vm->video.n)
            {
                f.no = vm_next;
                f.data = mp4_read_picture(vm, vm_next++, &f.len);
            }
        }
        else
#endif
        if (next_frame(&jpg, &len))
        {
            f.data = heap_caps_malloc(len, MALLOC_CAP_SPIRAM);
            if (!f.data) { vTaskDelay(pdMS_TO_TICKS(5)); continue; }
            memcpy(f.data, jpg, len);
            f.len = len;
        }
        // f.data == NULL means: end of the file
        while (reader_run && xQueueSend(frame_q, &f, pdMS_TO_TICKS(50)) != pdTRUE) {}
        if (!reader_run) { free(f.data); break; }
        if (!f.data) break;
    }
    reader_done = true;
    vTaskDelete(NULL);
}

// ------------------------------------------------------------------ display helper task

static QueueHandle_t show_q;
static SemaphoreHandle_t free_bufs;
static volatile bool display_task_run;

static void display_task(void *arg)
{
    uint16_t *buf;
    while (display_task_run)
    {
        if (xQueueReceive(show_q, &buf, pdMS_TO_TICKS(50)))
        {
            lcd_push(buf);
            xSemaphoreGive(free_bufs);
        }
    }
    vTaskDelete(NULL);
}

// ------------------------------------------------------------------ overlay

static void fmt_time(char *out, uint32_t s) { sprintf(out, "%02lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60)); }

// Like a PC video player: dark glass over the picture, the name at the top, the time bar and the buttons at the bottom.
#define OV_BAR_X 12
#define OV_BAR_W 296
#define OV_BAR_Y 206
#define OV_PLAY_X 160
#define OV_ROW_Y 226

static void ov_play_icon(int cx, int cy, int s, uint16_t c)
{
    gfx_triangle(cx - s / 2 + 2, cy - s / 2, cx - s / 2 + 2, cy + s / 2, cx + s / 2 + 2, cy, c);
}
static void ov_pause_icon(int cx, int cy, int s, uint16_t c)
{
    gfx_rect(cx - s / 2, cy - s / 2, s / 3, s + 1, c);
    gfx_rect(cx + s / 2 - s / 3 + 1, cy - s / 2, s / 3, s + 1, c);
}

static void draw_overlay(const char *name, bool paused, int volume)
{
    const uint16_t WHITE = HEX(0xFFFFFF), SOFT = HEX(0xC9D3E0);
    audio_status_t a;
    audio_get_status(&a);
    uint32_t pos = a.sample_rate ? a.pos_frames / a.sample_rate : 0;
    uint32_t tot = a.sample_rate ? a.total_frames / a.sample_rate : 0;

    // top: the name
    gfx_shade_fade(0, 0, SCREEN_W, 28, 70, 230);
    gfx_text(10, 6, name, &font_bold_s, WHITE, 300);

    // bottom: times, the time bar, the buttons
    gfx_shade_fade(0, 176, SCREEN_W, 64, 210, 60);
    char t1[16], t2[16];
    fmt_time(t1, ov_preview >= 0 && tot ? (uint32_t)(ov_preview * tot) : pos);
    fmt_time(t2, tot);
    gfx_text(OV_BAR_X, 186, t1, &font_small, WHITE, 0);
    gfx_text(OV_BAR_X + OV_BAR_W - gfx_text_width(t2, &font_small), 186, t2, &font_small, SOFT, 0);
    float f = ov_preview >= 0 ? ov_preview : tot ? (float)(pos > tot ? tot : pos) / tot : 0;
    int fx = (int)(OV_BAR_W * f);
    gfx_round_rect(OV_BAR_X, OV_BAR_Y, OV_BAR_W, 4, 2, HEX(0x4A5466));
    if (fx > 0) gfx_round_rect(OV_BAR_X, OV_BAR_Y, fx < 4 ? 4 : fx, 4, 2, th.accent);
    gfx_circle(OV_BAR_X + fx, OV_BAR_Y + 1, ov_preview >= 0 ? 7 : 5, WHITE);

    // play / pause in the middle, with jump back / forward next to it
    gfx_circle(OV_PLAY_X, OV_ROW_Y, 12, WHITE);
    if (paused) ov_play_icon(OV_PLAY_X - 1, OV_ROW_Y, 12, HEX(0x101418));
    else ov_pause_icon(OV_PLAY_X, OV_ROW_Y, 10, HEX(0x101418));
    for (int k = 0; k < 2; k++)
    {
        int x = OV_PLAY_X - 40;   // <<
        gfx_triangle(x + 2 - k * 8, OV_ROW_Y - 5, x + 2 - k * 8, OV_ROW_Y + 5, x - 5 - k * 8, OV_ROW_Y, SOFT);
        x = OV_PLAY_X + 40;       // >>
        gfx_triangle(x - 2 + k * 8, OV_ROW_Y - 5, x - 2 + k * 8, OV_ROW_Y + 5, x + 5 + k * 8, OV_ROW_Y, SOFT);
    }

    // volume on the left: speaker + a small bar + the number
    int vx = OV_BAR_X;
    gfx_rect(vx, OV_ROW_Y - 3, 4, 7, WHITE);
    gfx_triangle(vx + 3, OV_ROW_Y, vx + 9, OV_ROW_Y - 6, vx + 9, OV_ROW_Y + 6, WHITE);
    gfx_round_rect(vx + 15, OV_ROW_Y - 1, 52, 3, 1, HEX(0x4A5466));
    if (volume > 0) gfx_round_rect(vx + 15, OV_ROW_Y - 1, 52 * volume / 100 < 3 ? 3 : 52 * volume / 100, 3, 1, WHITE);
    char v[8];
    snprintf(v, sizeof(v), "%d", volume);
    gfx_text(vx + 72, OV_ROW_Y - 7, v, &font_small, SOFT, 0);

    // speed on the right (hold the click to change it)
    float sp = audio_get_speed();
    char s[12];
    snprintf(s, sizeof(s), "%gx", sp);
    int pw = gfx_text_width(s, &font_bold_s) + 14;
    bool fast = sp != 1.0f;
    gfx_round_rect(OV_BAR_X + OV_BAR_W - pw, OV_ROW_Y - 8, pw, 16, 8, fast ? th.accent : HEX(0x2A3340));
    gfx_text_center(OV_BAR_X + OV_BAR_W - pw / 2, OV_ROW_Y - 7, s, &font_bold_s, fast ? th.on_accent : SOFT);

    // paused: a big play button in the middle of the picture
    if (paused)
    {
        gfx_circle(SCREEN_W / 2, 100, 27, HEX(0x0E1218));
        gfx_circle(SCREEN_W / 2, 100, 25, HEX(0x1C232E));
        ov_play_icon(SCREEN_W / 2 - 1, 100, 22, WHITE);
    }
}

// ------------------------------------------------------------------ jumping + speed


static void reader_stop(void)
{
    reader_run = false;
    while (!reader_done) vTaskDelay(pdMS_TO_TICKS(2));
    vframe_t left;
    while (xQueueReceive(frame_q, &left, 0) == pdTRUE) free(left.data);
}

static void reader_start(void)
{
    reader_run = true;
    reader_done = false;
    xTaskCreatePinnedToCore(reader_task, "vread", 4096, NULL, 7, NULL, 0);
}

// go to picture number f; returns the picture number it really went to
static int seek_frame(int f, long file_size)
{
    if (f < 0) f = 0;
    long off;
    int known = idx_n < IDX_MAX ? idx_n : IDX_MAX;
    if (f >= known) f = known - 1;   // (the helper hasn't got that far yet: go as far as it knows)
    if (f < 0) f = 0;
    off = known ? idx[f] : 0;
    reader_stop();
    fseek(vf, off, SEEK_SET);
    rb_len = rb_pos = 0;
    rb_eof = false;
    rb_base = off;
    reader_start();
    for (int i = 0; i < 30 && uxQueueMessagesWaiting(frame_q) < 6 && !reader_done; i++) vTaskDelay(pdMS_TO_TICKS(10));
    return f;
}

#ifdef HAVE_MP4
// .mp4: start reading at picture k (a complete one)
static void mp4_restart(int k)
{
    reader_stop();
    vm_next = k;
    reader_start();
    for (int i = 0; i < 30 && uxQueueMessagesWaiting(frame_q) < 6 && !reader_done; i++) vTaskDelay(pdMS_TO_TICKS(10));
}

// jump to picture f. Most pictures are only "what changed", so the decoder has to start at a complete one before f
// and quickly work its way to f. When that's far away: go to the complete one that is closest instead.
// *start = where the decoder starts; returns the picture it really goes to.
static int mp4_seek(int f, int now, int *start)
{
    const mp4_track_t *t = &vm->video;
    if (f >= (int)t->n) f = t->n - 1;
    if (f < 0) f = 0;
    int k = mp4_key_before(t, f);
    if (f - k > 60)
    {
        int next = mp4_key_after(t, f);
        if (f > now && next >= 0 && next - f < 250) f = k = next;
        else if (f <= now) f = k;
    }
    *start = k;
    mp4_restart(k);
    return f;
}
#endif

static void video_cycle_speed(void)
{
    static const float SP[] = {0.2f, 0.5f, 0.75f, 1.0f, 1.25f, 1.5f, 2.0f};
    float now = audio_get_speed();
    int k = 3;
    for (int i = 0; i < 7; i++) if (SP[i] == now) k = i;
    audio_set_speed(SP[(k + 1) % 7]);
}

// ------------------------------------------------------------------ stall watcher
// If the picture stops moving for 2 s, write in the log where the player is waiting (to find freezes).
static volatile int stage;            // what the main loop is doing right now
static volatile int64_t last_progress;
static volatile bool watch_run;
static const char *const STAGE[] = {"input", "clock", "wait for a picture", "wait for a free screen buffer",
                                    "decode the picture", "send to screen", "paused"};
static void watch_task(void *arg)
{
    while (watch_run)
    {
        vTaskDelay(pdMS_TO_TICKS(1000));
        int64_t idle = esp_timer_get_time() - last_progress;
        if (watch_run && idle > 2000000 && stage != 6)
            ESP_LOGW(TAG, "stuck %d s at '%s' (pictures waiting %d, reader %s)", (int)(idle / 1000000), STAGE[stage],
                     frame_q ? (int)uxQueueMessagesWaiting(frame_q) : -1, reader_done ? "done" : "running");
    }
    vTaskDelete(NULL);
}

// ------------------------------------------------------------------ playback

video_result_t video_play(int index, int *volume, void (*volume_changed)(int))
{
    const char *name = video_name(index);
    if (!name) return VIDEO_DONE;
    ESP_LOGI(TAG, "play %d: %s", index, name);
    th_pause = true;   // the preview helper rests (the card + the processor are for the video now)
    for (int i = 0; i < 40 && th_busy; i++) vTaskDelay(pdMS_TO_TICKS(10));
    video_result_t result = VIDEO_DONE;
    char path[300];
    play_error = NULL;
#ifdef HAVE_MP4
    vm = NULL;
    vm_next = 0;
#endif
    vf = NULL;

    // pictures per second: 24, unless NAME.fps says otherwise (the camera writes one for slow motion)
    int fps = VIDEO_FPS;
    snprintf(path, sizeof(path), VIDEOS_DIR "/%s.fps", name);
    FILE *ff = fopen(path, "r");
    if (ff) { int v = 0; if (fscanf(ff, "%d", &v) == 1 && v >= 1 && v <= 60) fps = v; fclose(ff); }
    file_path(path, sizeof(path), &files[index]);
    long file_size = 0;
#ifdef HAVE_MP4
    h264_player_t *h264 = NULL;
    if (files[index].mp4)
    {
        static char why[64];
        vm = mp4_open(path, true, true, why, sizeof(why));
        play_error = vm ? mp4_video_problem(&vm->video) : why;
        if (!play_error && !(h264 = h264_open())) play_error = "Out of memory";
        if (play_error)
        {
            ESP_LOGW(TAG, "can't play %s: %s", path, play_error);
            mp4_close(vm);
            vm = NULL;
            th_pause = false;
            return VIDEO_DONE;
        }
        double sec = mp4_time(&vm->video, vm->video.n);
        fps = sec > 0 ? (int)(vm->video.n / sec + 0.5) : VIDEO_FPS;
        if (fps < 1) fps = 1;
        ESP_LOGI(TAG, "mp4: %dx%d, %d pictures, %d per second, profile %d, %s", vm->video.w, vm->video.h, (int)vm->video.n, fps,
                 vm->video.profile, vm->audio.n ? "AAC sound" : "no sound");
    }
    else
#endif
    {
        vf = fopen(path, "rb");
        if (!vf) { play_error = "Can't open the file"; th_pause = false; return VIDEO_DONE; }
        setvbuf(vf, NULL, _IOFBF, 32 * 1024);
        fseek(vf, 0, SEEK_END);
        file_size = ftell(vf);
        fseek(vf, 0, SEEK_SET);
    }
    rb = vm ? NULL : heap_caps_malloc(RB_SIZE, MALLOC_CAP_SPIRAM);
    rb_len = rb_pos = 0;
    rb_eof = false;
    rb_base = 0;
    if (!idx) idx = heap_caps_malloc(IDX_MAX * sizeof(uint32_t), MALLOC_CAP_SPIRAM);
    idx_n = 0;
    idx_done = false;
    idx_run = idx != NULL && !vm;   // (an .mp4 has its own list)
    snprintf(idx_path, sizeof(idx_path), "%s", path);
    // the other core, lowest priority: the picture decoding (this core) always goes first
    if (idx_run) xTaskCreatePinnedToCore(index_task, "vindex", 4096, NULL, 1, NULL, 1);
    else idx_done = true;
    ov_preview = -1;
    uint16_t *frames[2] = {
        jpeg_calloc_align(SCREEN_W * SCREEN_H * 2, 16),
        jpeg_calloc_align(SCREEN_W * SCREEN_H * 2, 16),
    };
    // the last picture without the controls on it: paused, the dark glass is drawn again on a clean picture
    // (else it gets darker every time)
    uint16_t *clean = heap_caps_malloc(SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);
    bool clean_ok = false;

    frame_q = NULL;
    if (rb || vm)
    {
        frame_q = xQueueCreate(READ_AHEAD, sizeof(vframe_t));
        reader_run = true;
        reader_done = false;
        xTaskCreatePinnedToCore(reader_task, "vread", 4096, NULL, 7, NULL, 0);
        // let it read a little before the picture and sound start
        for (int i = 0; i < 40 && uxQueueMessagesWaiting(frame_q) < 12 && !reader_done; i++) vTaskDelay(pdMS_TO_TICKS(10));
    }

    // Soundtrack: NAME.mp3 (or .wav). Its clock drives the video.
    struct stat stt;
    bool has_audio = false;
    if (vm)
    {
        if (vm->audio.n) { audio_play_file(path, KIND_M4A); has_audio = true; }   // the sound is in the same file
        else audio_stop();
    }
    else if (snprintf(path, sizeof(path), VIDEOS_DIR "/%s.mp3", name) > 0 && stat(path, &stt) == 0) { audio_play_file(path, KIND_MP3); has_audio = true; }
    else
    {
        snprintf(path, sizeof(path), VIDEOS_DIR "/%s.wav", name);
        if (stat(path, &stt) == 0) { audio_play_file(path, KIND_WAV); has_audio = true; }
        else audio_stop();
    }

    jpeg_dec_config_t cfg = DEFAULT_JPEG_DEC_CONFIG();
    cfg.output_type = JPEG_PIXEL_FORMAT_RGB565_BE; // same byte order the screen wants
    jpeg_dec_handle_t dec = NULL;
    if ((!rb && !vm) || !frame_q || !frames[0] || !frames[1] || jpeg_dec_open(&cfg, &dec) != JPEG_ERR_OK)
    {
        ESP_LOGE(TAG, "Out of memory");
        goto done;
    }

    show_q = xQueueCreate(1, sizeof(uint16_t *));
    free_bufs = xSemaphoreCreateCounting(2, 2);
    display_task_run = true;
    xTaskCreatePinnedToCore(display_task, "vshow", 4096, NULL, 6, NULL, 1);

    stage = 0;
    last_progress = esp_timer_get_time();
    watch_run = true;
    xTaskCreatePinnedToCore(watch_task, "vwatch", 3072, NULL, 2, NULL, 1);
    int64_t start = esp_timer_get_time(), paused_at = 0, overlay_until = esp_timer_get_time() + 2500000;
    bool paused = false, need_repaint = false, file_end = false;
    int frame_no = 0, cur = 0, shown = 0, dropped = 0, last_shown = -1;
    int64_t stat_t = start, dec_us = 0;
    double vt = 0;                              // the video's own clock (when it has no soundtrack)
    int64_t vt_last = esp_timer_get_time();

    while (1)
    {
        // ---- input
        stage = 0;
        input_event_t ev = input_poll();
        // touch: tap = pause, swipe down = back, swipe left = next video, swipe up / right = louder / quieter
        int tx, ty;
        if (ev == EV_TAP)
        {
            // the play button pauses, the time bar jumps (below), anywhere on the picture pauses too
            input_tap_pos(&tx, &ty);
            ev = (ty >= OV_ROW_Y - 12 && abs(tx - OV_PLAY_X) < 26) || ty < OV_BAR_Y - 14 ? EV_SELECT : EV_NONE;
        }
        else if (ev == EV_SWIPE_DOWN) ev = EV_BACK;
        else if (ev == EV_SWIPE_LEFT) ev = EV_NEXT;
        else if (ev == EV_SWIPE_UP) ev = EV_UP;
        else if (ev == EV_SWIPE_RIGHT) ev = EV_DOWN;
        if (ev == EV_EXIT) { result = VIDEO_EXIT_REQUESTED; break; }
        if (ev == EV_STOP || ev == EV_BACK) break;
        if (ev == EV_NEXT) { result = VIDEO_NEXT; break; }
        if (ev == EV_SELECT || ev == EV_PLAY)
        {
            paused = !paused;
            if (has_audio) audio_toggle_pause();
            if (paused) paused_at = esp_timer_get_time();
            else start += esp_timer_get_time() - paused_at;
            need_repaint = true;
        }
        // jump: left / right, or a finger on the time bar (it jumps when the finger lifts)
        int jump_ms = 0;
        bool jump_abs = false;
        if (ev == EV_LEFT) jump_ms = -5000;
        if (ev == EV_RIGHT) jump_ms = 5000;
        if (input_touching(&tx, &ty) && ty >= OV_BAR_Y - 14 && ty < OV_ROW_Y - 12)
        {
            input_touch_used();   // letting go jumps; it's no swipe (next video / quieter)
            ov_preview = (tx - OV_BAR_X) / (float)OV_BAR_W;
            if (ov_preview < 0) ov_preview = 0;
            if (ov_preview > 1) ov_preview = 1;
            overlay_until = esp_timer_get_time() + 2500000;
            need_repaint = true;
        }
        else if (ov_preview >= 0) { jump_abs = true; }
        if (jump_ms || jump_abs)
        {
            audio_status_t as;
            audio_get_status(&as);
            double now_s = has_audio && as.sample_rate ? (double)as.pos_frames / as.sample_rate : vt;
            double total_s = has_audio && as.sample_rate && as.total_frames ? (double)as.total_frames / as.sample_rate
                           : vm ? mp4_time(&vm->video, vm->video.n) : (double)idx_n / fps;
            double to = jump_abs ? ov_preview * total_s : now_s + jump_ms / 1000.0;
            ov_preview = -1;
            if (to < 0) to = 0;
            if (total_s > 1 && to > total_s - 1) to = total_s - 1;
#ifdef HAVE_MP4
            if (vm)
            {
                int start_at, f = mp4_seek(mp4_at(&vm->video, to), frame_no, &start_at);
                frame_no = start_at;   // (from here to f the pictures are only decoded, not shown)
                vt = mp4_time(&vm->video, f);
            }
            else
#endif
            {
                frame_no = seek_frame((int)(to * fps), file_size);
                vt = (double)frame_no / fps;
            }
            file_end = false;
            vt_last = last_progress = esp_timer_get_time();
            if (has_audio) audio_seek_ms((uint32_t)(vt * 1000));
            overlay_until = esp_timer_get_time() + 2500000;
            need_repaint = true;
        }
        if (ev == EV_SELECT_LONG) { video_cycle_speed(); overlay_until = esp_timer_get_time() + 2500000; need_repaint = true; }   // hold the click
        if (ev == EV_UP || ev == EV_DOWN || ev == EV_VOL_UP || ev == EV_VOL_DOWN)
        {
            *volume += ev == EV_UP || ev == EV_VOL_UP ? 5 : -5;
            if (*volume < 0) *volume = 0;
            if (*volume > 100) *volume = 100;
            volume_changed(*volume);
            need_repaint = true;
        }
        if (ev != EV_NONE)
            overlay_until = esp_timer_get_time() + 2500000;

        // ---- clock
        stage = 1;
        double t;
        audio_status_t a;
        audio_get_status(&a);
        if (has_audio && a.state == PLAYER_STOPPED && frame_no > 0 &&
            (a.error[0] || (vm && frame_no < (int)vm->video.n - fps)) && esp_timer_get_time() - start > 500000)
        {
            // the sound can't be played, or it's shorter than the picture: go on without it
            ESP_LOGW(TAG, "no sound from here (%s)", a.error);
            has_audio = false;
            vt = vm ? mp4_time(&vm->video, frame_no) : (double)frame_no / fps;
            vt_last = esp_timer_get_time();
        }
        if (has_audio && a.sample_rate && a.state != PLAYER_LOADING)
        {
            if (a.state == PLAYER_STOPPED && a.pos_frames == 0 && frame_no > fps) break; // soundtrack ended
            t = (double)a.pos_frames / a.sample_rate;
        }
        else
        {
            int64_t nu = esp_timer_get_time();
            if (!paused) vt += (nu - vt_last) / 1e6 * audio_get_speed();
            vt_last = nu;
            t = vt;
        }

        bool overlay = paused || esp_timer_get_time() < overlay_until;
        if (paused)
        {
            stage = 6;
            if (need_repaint && last_shown >= 0)
            {
                // redraw the paused frame with the overlay on top
                xSemaphoreTake(free_bufs, portMAX_DELAY);
                xSemaphoreTake(free_bufs, portMAX_DELAY); // both buffers idle
                uint16_t *b = frames[last_shown];
                if (clean && clean_ok) memcpy(b, clean, SCREEN_W * SCREEN_H * 2);
                else if (clean) { memcpy(clean, b, SCREEN_W * SCREEN_H * 2); clean_ok = true; }
                lcd_set_target(b);
                draw_overlay(name, true, *volume);
                lcd_set_target(NULL);
                xSemaphoreGive(free_bufs);
                xQueueSend(show_q, &b, portMAX_DELAY);
                need_repaint = false;
            }
            vTaskDelay(pdMS_TO_TICKS(15));
            continue;
        }
        need_repaint = false;

        int target = vm ? mp4_at(&vm->video, t) : (int)(t * fps);
        if (frame_no > target) { vTaskDelay(pdMS_TO_TICKS(2)); continue; }

        vframe_t vfr = {NULL, 0, 0};
        stage = 2;
        if (file_end || xQueueReceive(frame_q, &vfr, pdMS_TO_TICKS(20)) != pdTRUE)
        {
            if (file_end && (!has_audio || a.state != PLAYER_PLAYING)) break; // end of video
            vTaskDelay(pdMS_TO_TICKS(file_end ? 20 : 1));
            continue;
        }
        if (!vfr.data) { file_end = true; continue; }
        uint8_t *jpg = vfr.data;
        int jlen = vfr.len;
        frame_no = vm ? vfr.no + 1 : frame_no + 1;
#ifdef HAVE_MP4
        static int64_t shown_at;            // (a too heavy video: still show a picture 8 times a second)
        if (vm && frame_no < target - 1 && esp_timer_get_time() - shown_at < 120000)
        {
            // running late (or just jumped). Every picture builds on the one before, so it can't be skipped: decode it
            // but don't draw it. More than a second behind: go on from the next complete picture.
            stage = 4;
            h264_picture(h264, jpg, jlen, &vm->video, NULL, 0, 0);
            free(jpg);
            dropped++;
            last_progress = esp_timer_get_time();
            int k = target - frame_no > fps ? mp4_key_before(&vm->video, target) : 0;
            if (k > frame_no + (int)uxQueueMessagesWaiting(frame_q)) { mp4_restart(k); frame_no = k; }
            continue;
        }
        if (vm) shown_at = esp_timer_get_time();
#endif
        if (!vm && frame_no < target - 1) { dropped++; free(jpg); continue; } // running late: skip this frame

        stage = 3;
        xSemaphoreTake(free_bufs, portMAX_DELAY);
        stage = 4;
        int64_t dec_t = esp_timer_get_time();
        bool pic_ok = false;
#ifdef HAVE_MP4
        if (vm) pic_ok = h264_picture(h264, jpg, jlen, &vm->video, frames[cur], SCREEN_W, SCREEN_H);
        else
#endif
        {
        jpeg_dec_io_t io = {.inbuf = jpg, .inbuf_len = jlen, .outbuf = (uint8_t *)frames[cur]};
        jpeg_dec_header_info_t hi;
        bool hdr = jpeg_dec_parse_header(dec, &io, &hi) == JPEG_ERR_OK;
        if (hdr && (hi.width != SCREEN_W || hi.height != SCREEN_H))
        {
            static int warned;
            if (warned++ < 3) ESP_LOGW(TAG, "picture %d is %dx%d, not %dx%d: skipped", frame_no, hi.width, hi.height, SCREEN_W, SCREEN_H);
        }
        pic_ok = hdr && hi.width == SCREEN_W && hi.height == SCREEN_H && jpeg_dec_process(dec, &io) == JPEG_ERR_OK;
        }
        if (pic_ok)
        {
            dec_us += esp_timer_get_time() - dec_t;
            stage = 5;
            clean_ok = false;
            if (overlay)
            {
                if (clean) { memcpy(clean, frames[cur], SCREEN_W * SCREEN_H * 2); clean_ok = true; }
                lcd_set_target(frames[cur]);
                draw_overlay(name, false, *volume);
                lcd_set_target(NULL);
            }
            xQueueSend(show_q, &frames[cur], portMAX_DELAY);
            if (devtest_active()) devtest_set_screen(frames[cur], SCREEN_W, SCREEN_H, true);   // test screenshots show the video
            last_shown = cur;
            cur ^= 1;
            shown++;
            last_progress = esp_timer_get_time();
        }
        else
            xSemaphoreGive(free_bufs);
        free(jpg);

        if (esp_timer_get_time() - stat_t > 3000000)
        {
            audio_status_t sa;
            audio_get_status(&sa);
            int sound_ms = sa.sample_rate ? (int)((uint64_t)sa.pos_frames * 1000 / sa.sample_rate) : -1;
            int pic_ms = vm ? (int)(mp4_time(&vm->video, frame_no) * 1000) : frame_no * 1000 / fps;
            ESP_LOGI(TAG, "%.1f fps shown (%.1f ms to decode one), %d dropped, picture %d ms, sound %d ms (apart %d ms), speed %.2f", shown * 1e6 / (esp_timer_get_time() - stat_t),
                     shown ? dec_us / 1000.0 / shown : 0.0, dropped, pic_ms, sound_ms, sound_ms >= 0 ? pic_ms - sound_ms : 0, audio_get_speed());
            ESP_LOGI(TAG, "fast memory free: %d KB (biggest piece %d KB)", (int)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                     (int)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) / 1024));
            shown = dropped = 0;
            dec_us = 0;
            stat_t = esp_timer_get_time();
        }
    }

    if (last_shown < 0 && file_end)
    {
        ESP_LOGW(TAG, "no pictures in %s (%ld bytes)", name, vf ? file_size : 0L);
        play_error = vm ? "Can't read this video: convert it first" : "This video file is empty or damaged";
    }
    // wait for the screen to finish, then stop the helper
    watch_run = false;
    xSemaphoreTake(free_bufs, portMAX_DELAY);
    xSemaphoreTake(free_bufs, portMAX_DELAY);
    display_task_run = false;
    vTaskDelay(pdMS_TO_TICKS(80));
    vQueueDelete(show_q);
    vSemaphoreDelete(free_bufs);

done:
    idx_run = false;
    while (!idx_done) vTaskDelay(pdMS_TO_TICKS(5));
    if (frame_q)
    {
        // stop the reader and throw away the frames it already read
        reader_run = false;
        while (!reader_done) vTaskDelay(pdMS_TO_TICKS(5));
        vframe_t left;
        while (xQueueReceive(frame_q, &left, 0) == pdTRUE) free(left.data);
        vQueueDelete(frame_q);
        frame_q = NULL;
    }
    audio_stop();
    audio_take_finished();
    if (dec) jpeg_dec_close(dec);
    jpeg_free_align(frames[0]);
    jpeg_free_align(frames[1]);
    free(clean);
    th_pause = false;
    devtest_set_screen(lcd_framebuffer(), lcd_width(), lcd_height(), true);
    free(rb);
    if (vf) fclose(vf);
    vf = NULL;
#ifdef HAVE_MP4
    h264_close(h264);
    mp4_close(vm);
    vm = NULL;
#endif
    return result;
}
