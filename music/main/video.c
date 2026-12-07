// MJPEG video player: decodes JPEG frames on core 0 while the previous frame is sent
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

static const char *TAG = "video";
#define VIDEOS_DIR "/sd/videos"

static char **names;
static int count;

static int cmp(const void *a, const void *b) { return strcasecmp(*(char *const *)a, *(char *const *)b); }

int video_scan(void)
{
    for (int i = 0; i < count; i++) free(names[i]);
    free(names);
    names = NULL;
    count = 0;
    DIR *d = opendir(VIDEOS_DIR);
    if (!d) return 0;
    int cap = 0;
    struct dirent *e;
    while ((e = readdir(d)))
    {
        size_t len = strlen(e->d_name);
        if (e->d_name[0] == '.' || len < 7 || strcasecmp(e->d_name + len - 6, ".mjpeg")) continue;
        if (count == cap) { cap = cap ? cap * 2 : 16; names = realloc(names, cap * sizeof(char *)); }
        names[count++] = strndup(e->d_name, len - 6);
    }
    closedir(d);
    qsort(names, count, sizeof(char *), cmp);
    ESP_LOGI(TAG, "Found %d videos", count);
    for (int i = 0; i < count; i++) ESP_LOGD(TAG, "  %d: %s", i, names[i]);
    return count;
}

int video_count(void) { return count; }
const char *video_name(int i) { return (i >= 0 && i < count) ? names[i] : NULL; }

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

typedef struct { uint8_t *data; int len; } vframe_t;
static volatile bool reader_run, reader_done;

static void reader_task(void *arg)
{
    while (reader_run)
    {
        uint8_t *jpg;
        int len;
        vframe_t f = {NULL, 0};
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

static void draw_overlay(const char *name, bool paused, int volume)
{
    audio_status_t a;
    audio_get_status(&a);
    uint32_t pos = a.sample_rate ? a.pos_frames / a.sample_rate : 0;
    uint32_t tot = a.sample_rate ? a.total_frames / a.sample_rate : 0;
    gfx_rect(0, 196, SCREEN_W, 44, HEX(0x091321));
    gfx_text(8, 198, name, &font_VeraBold11, HEX(0xFFFFFF), 230);
    char v[12];
    snprintf(v, sizeof(v), "Vol %d%%", volume);
    gfx_text(312 - gfx_text_width(v, &font_DejaVu12), 198, v, &font_DejaVu12, HEX(0x91A9C2), 0);
    gfx_round_rect(8, 218, 220, 5, 2, HEX(0x26364B));
    if (tot)
        gfx_round_rect(8, 218, 220 * (pos > tot ? tot : pos) / tot + 1, 5, 2, HEX(0x39D6C2));
    if (ov_preview >= 0) gfx_circle(8 + (int)(220 * ov_preview), 220, 6, HEX(0xFFFFFF));
    char t1[16], t2[16], t[40];
    fmt_time(t1, pos);
    fmt_time(t2, tot);
    snprintf(t, sizeof(t), "%s / %s", t1, t2);
    gfx_text(236, 213, t, &font_DejaVu12, HEX(0xFFFFFF), 0);
    gfx_text(8, 225, paused ? "PAUSED - click to play" : "< > jump  hold click: speed  click: pause", &font_DejaVu12,
             paused ? HEX(0xFFB454) : HEX(0x91A9C2), 0);
    float sp = audio_get_speed();
    if (sp != 1.0f)
    {
        char s[12];
        snprintf(s, sizeof(s), "%gx", sp);
        gfx_round_rect(270, 224, 42, 14, 7, HEX(0x39D6C2));
        gfx_text_center(291, 224, s, &font_VeraBold11, HEX(0x091321));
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
                                    "decode JPEG", "send to screen", "paused"};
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
    video_result_t result = VIDEO_DONE;
    char path[300];

    // pictures per second: 24, unless NAME.fps says otherwise (the camera writes one for slow motion)
    int fps = VIDEO_FPS;
    snprintf(path, sizeof(path), VIDEOS_DIR "/%s.fps", name);
    FILE *ff = fopen(path, "r");
    if (ff) { int v = 0; if (fscanf(ff, "%d", &v) == 1 && v >= 1 && v <= 60) fps = v; fclose(ff); }
    snprintf(path, sizeof(path), VIDEOS_DIR "/%s.mjpeg", name);
    vf = fopen(path, "rb");
    if (!vf) return VIDEO_DONE;
    setvbuf(vf, NULL, _IOFBF, 32 * 1024);
    fseek(vf, 0, SEEK_END);
    long file_size = ftell(vf);
    fseek(vf, 0, SEEK_SET);
    rb = heap_caps_malloc(RB_SIZE, MALLOC_CAP_SPIRAM);
    rb_len = rb_pos = 0;
    rb_eof = false;
    rb_base = 0;
    if (!idx) idx = heap_caps_malloc(IDX_MAX * sizeof(uint32_t), MALLOC_CAP_SPIRAM);
    idx_n = 0;
    idx_done = false;
    idx_run = idx != NULL;
    snprintf(idx_path, sizeof(idx_path), "%s", path);
    // the other core, lowest priority: the picture decoding (this core) always goes first
    if (idx_run) xTaskCreatePinnedToCore(index_task, "vindex", 4096, NULL, 1, NULL, 1);
    else idx_done = true;
    ov_preview = -1;
    uint16_t *frames[2] = {
        jpeg_calloc_align(SCREEN_W * SCREEN_H * 2, 16),
        jpeg_calloc_align(SCREEN_W * SCREEN_H * 2, 16),
    };

    frame_q = NULL;
    if (rb)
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
    snprintf(path, sizeof(path), VIDEOS_DIR "/%s.mp3", name);
    if (stat(path, &stt) == 0) { audio_play_file(path, KIND_MP3); has_audio = true; }
    else
    {
        snprintf(path, sizeof(path), VIDEOS_DIR "/%s.wav", name);
        if (stat(path, &stt) == 0) { audio_play_file(path, KIND_WAV); has_audio = true; }
        else audio_stop();
    }

    jpeg_dec_config_t cfg = DEFAULT_JPEG_DEC_CONFIG();
    cfg.output_type = JPEG_PIXEL_FORMAT_RGB565_BE; // same byte order the screen wants
    jpeg_dec_handle_t dec = NULL;
    if (!rb || !frames[0] || !frames[1] || jpeg_dec_open(&cfg, &dec) != JPEG_ERR_OK)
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
    int64_t stat_t = start;
    double vt = 0;                              // the video's own clock (when it has no soundtrack)
    int64_t vt_last = esp_timer_get_time();

    while (1)
    {
        // ---- input
        stage = 0;
        input_event_t ev = input_poll();
        // touch: tap = pause, swipe down = back, swipe left = next video, swipe up / right = louder / quieter
        int tx, ty;
        if (ev == EV_TAP) { input_tap_pos(&tx, &ty); ev = ty >= 206 ? EV_NONE : EV_SELECT; }   // (a tap on the time bar jumps, below)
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
        if (input_touching(&tx, &ty) && ty >= 206)
        {
            input_touch_used();   // letting go jumps; it's no swipe (next video / quieter)
            ov_preview = (tx - 8) / 220.0f;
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
                           : (double)idx_n / fps;
            double to = jump_abs ? ov_preview * total_s : now_s + jump_ms / 1000.0;
            ov_preview = -1;
            if (to < 0) to = 0;
            if (total_s > 1 && to > total_s - 1) to = total_s - 1;
            frame_no = seek_frame((int)(to * fps), file_size);
            file_end = false;
            if (has_audio) audio_seek_ms((uint32_t)(frame_no * 1000.0 / fps));
            vt = (double)frame_no / fps;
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

        int target = (int)(t * fps);
        if (frame_no > target) { vTaskDelay(pdMS_TO_TICKS(2)); continue; }

        vframe_t vfr = {NULL, 0};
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
        frame_no++;
        if (frame_no < target - 1) { dropped++; free(jpg); continue; } // running late: skip this frame

        stage = 3;
        xSemaphoreTake(free_bufs, portMAX_DELAY);
        stage = 4;
        jpeg_dec_io_t io = {.inbuf = jpg, .inbuf_len = jlen, .outbuf = (uint8_t *)frames[cur]};
        jpeg_dec_header_info_t hi;
        bool hdr = jpeg_dec_parse_header(dec, &io, &hi) == JPEG_ERR_OK;
        if (hdr && (hi.width != SCREEN_W || hi.height != SCREEN_H))
        {
            static int warned;
            if (warned++ < 3) ESP_LOGW(TAG, "picture %d is %dx%d, not %dx%d: skipped", frame_no, hi.width, hi.height, SCREEN_W, SCREEN_H);
        }
        if (hdr && hi.width == SCREEN_W && hi.height == SCREEN_H && jpeg_dec_process(dec, &io) == JPEG_ERR_OK)
        {
            stage = 5;
            if (overlay)
            {
                lcd_set_target(frames[cur]);
                draw_overlay(name, false, *volume);
                lcd_set_target(NULL);
            }
            xQueueSend(show_q, &frames[cur], portMAX_DELAY);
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
            ESP_LOGI(TAG, "%.1f fps shown, %d dropped, picture %d ms, sound %d ms (apart %d ms), speed %.2f", shown * 1e6 / (esp_timer_get_time() - stat_t),
                     dropped, frame_no * 1000 / fps, sound_ms, sound_ms >= 0 ? frame_no * 1000 / fps - sound_ms : 0, audio_get_speed());
            shown = dropped = 0;
            stat_t = esp_timer_get_time();
        }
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
    free(rb);
    fclose(vf);
    vf = NULL;
    return result;
}
