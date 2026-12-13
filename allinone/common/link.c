// Main ESP side of the link to the ESP32-S3-CAM board. See link_proto.h for the wires and the format.
// It also makes the camera board's SD card look like a normal "/sd" folder (an ESP-IDF "VFS"),
// so all the existing fopen / opendir / mkdir code keeps working without changes.
#include "link.h"
#include "syscfg.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <strings.h>
#include <dirent.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_rom_crc.h"
#include "esp_rom_sys.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_vfs.h"

#if CONFIG_IDF_TARGET_ESP32P4
#include "driver/uart.h"
#include "board_p4.h"
#include "p4.h"
#else
#define PIN_LK_SCK   8
#define PIN_LK_MOSI  15
#define PIN_LK_MISO  46
#define PIN_LK_CS    18
#define LK_HOST      SPI3_HOST
#define LK_HZ_DEFAULT 26666666          // speed of the wires: 26.7 MHz tested OK (0 errors, 1.4 MB/s). link_set_hz changes it

#endif

#ifndef LK_REARM_US
#define LK_REARM_US 150
#endif
static const char *TAG = "link";
#if !CONFIG_IDF_TARGET_ESP32P4
static spi_device_handle_t dev;
#endif
static uint8_t *txb, *rxb;
static SemaphoreHandle_t lock;
static uint16_t seq;
static bool started, alive;
#if CONFIG_IDF_TARGET_ESP32P4
static int link_hz = CAM_BAUD;
#else
static int link_hz = LK_HZ_DEFAULT;
#endif
int lk_debug = 0;
uint32_t lk_st_calls, lk_st_peek, lk_st_notready, lk_st_stale, lk_st_bad, lk_st_resend, lk_st_fail;

static uint32_t frame_crc(uint8_t *f, int len)
{
    lk_hdr_t *h = (lk_hdr_t *)f;
    uint32_t keep = h->crc;
    h->crc = 0;
    uint32_t c = esp_rom_crc32_le(0, f, LK_HDR + len);
    h->crc = keep;
    return c;
}

#if CONFIG_IDF_TARGET_ESP32P4
// ------------------------------------------------------------------ 2 wires: a fast serial line
#define LK_UART UART_NUM_1

// read exactly n bytes; false = they didn't come in time
static bool rx_bytes(uint8_t *p, int n, int64_t until)
{
    while (n > 0)
    {
        int64_t left = until - esp_timer_get_time();
        if (left <= 0) return false;
        int got = uart_read_bytes(LK_UART, p, n, pdMS_TO_TICKS(left / 1000 + 1));
        if (got <= 0) return false;
        p += got; n -= got;
    }
    return true;
}

int link_call(uint8_t cmd, int32_t arg, const void *data, int len, void *out, int out_max,
              int *out_len, int32_t *out_arg, int timeout_ms)
{
    if (!started || len > LK_MAX_DATA) return -1;
    xSemaphoreTake(lock, portMAX_DELAY);
    uint16_t my = ++seq;
    if (my == 0) my = ++seq;
    int result = -1;
    int64_t give_up = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    lk_st_calls++;
    for (int attempt = 0; attempt < 3 && result < 0 && esp_timer_get_time() < give_up; attempt++)
    {
        if (attempt) lk_st_resend++;
        uart_flush_input(LK_UART);
        lk_hdr_t *h = (lk_hdr_t *)txb;
        memset(h, 0, LK_HDR);
        h->magic = LK_MAGIC_REQ; h->cmd = cmd; h->seq = my; h->len = len; h->arg = arg;
        if (len) memcpy(txb + LK_HDR, data, len);
        h->crc = frame_crc(txb, len);
        uart_write_bytes(LK_UART, txb, LK_HDR + len);
        // look for the start of the answer, then read all of it
        lk_hdr_t *r = (lk_hdr_t *)rxb;
        while (result < 0)
        {
            if (!rx_bytes(rxb, 2, give_up)) { attempt = 99; break; }
            for (int skipped = 0; r->magic != LK_MAGIC_RESP && skipped < 2 * LK_FRAME; skipped++)
            {
                rxb[0] = rxb[1];
                if (!rx_bytes(rxb + 1, 1, give_up)) break;
            }
            int64_t soon = esp_timer_get_time() + 60000;      // the rest follows right away
            if (r->magic != LK_MAGIC_RESP || !rx_bytes(rxb + 2, LK_HDR - 2, soon) || r->len > LK_MAX_DATA ||
                !rx_bytes(rxb + LK_HDR, r->len, soon) || frame_crc(rxb, r->len) != r->crc) { lk_st_bad++; break; }   // scrambled: ask again
            if (r->seq != my) { lk_st_stale++; continue; }    // an old answer: the right one comes next
            int got = r->len < out_max ? r->len : out_max;
            if (out && got) memcpy(out, rxb + LK_HDR, got);
            if (out_len) *out_len = got;
            if (out_arg) *out_arg = r->arg;
            result = r->status;
        }
    }
    alive = result >= 0;
    if (result < 0) lk_st_fail++;
    xSemaphoreGive(lock);
    return result;
}
#else
// clock one frame out (tx_len bytes) while reading the same number of bytes back
static void xfer(int nbytes)
{
    nbytes = (nbytes + 3) & ~3;
    spi_transaction_t t = {.length = nbytes * 8, .tx_buffer = txb, .rx_buffer = rxb};
    if (nbytes > 512) spi_device_transmit(dev, &t);   // long: let other tasks run meanwhile
    else spi_device_polling_transmit(dev, &t);
}

int link_call(uint8_t cmd, int32_t arg, const void *data, int len, void *out, int out_max,
              int *out_len, int32_t *out_arg, int timeout_ms)
{
    if (!started || len > LK_MAX_DATA) return -1;
    if (out_max > LK_MAX_DATA) out_max = LK_MAX_DATA;
    xSemaphoreTake(lock, portMAX_DELAY);
    uint16_t my = ++seq;
    if (my == 0) my = ++seq;
    int result = -1;
    int64_t give_up = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    lk_st_calls++;
    for (int attempt = 0; attempt < 4 && result < 0; attempt++)
    {
        if (attempt) lk_st_resend++;
        // 1) the request
        lk_hdr_t *h = (lk_hdr_t *)txb;
        memset(h, 0, LK_HDR);
        h->magic = LK_MAGIC_REQ; h->cmd = cmd; h->seq = my; h->len = len; h->arg = arg;
        if (len) memcpy(txb + LK_HDR, data, len);
        h->crc = frame_crc(txb, len);
        xfer(LK_HDR + len);
        // 2) ask for the answer until it's there
        lk_hdr_t *p = (lk_hdr_t *)txb;
        memset(p, 0, LK_HDR);
        p->magic = LK_MAGIC_REQ; p->cmd = LK_POLL; p->seq = my;
        p->crc = frame_crc(txb, 0);
        int stale = 0, bad = 0;
        for (int n = 0;; n++)
        {
            if (n < 20) esp_rom_delay_us(n < 4 ? 60 : 200); else vTaskDelay(1);
            // a short look first (just the header): is the answer ready?
            xfer(LK_HDR);
            lk_st_peek++;
            lk_hdr_t *r = (lk_hdr_t *)rxb;
            if (r->magic != LK_MAGIC_RESP || r->len > LK_MAX_DATA) { lk_st_notready++; goto not_yet; }
            if (r->seq != my) { lk_st_stale++; if (++stale > 40) break; goto not_yet; }   // never got our request: send again
            // it's there: now read all of it (the helper sends the same answer again)
            int need = LK_HDR + r->len;               // all of it, the checksum covers everything
            esp_rom_delay_us(LK_REARM_US);            // the helper needs a moment to get ready again
            xfer(need);
            if (r->magic == LK_MAGIC_RESP && r->len <= LK_MAX_DATA && frame_crc(rxb, r->len) == r->crc)
            {
                if (r->seq == my)
                {
                    int got = r->len < out_max ? r->len : out_max;
                    if (out && got) memcpy(out, rxb + LK_HDR, got);
                    if (out_len) *out_len = got;
                    if (out_arg) *out_arg = r->arg;
                    result = r->status;
                    break;
                }
            }
            else
            {
                lk_st_bad++;
                if (lk_debug > 0)
                {
                    lk_debug--;
                    lk_hdr_t *x = (lk_hdr_t *)rxb;
                    ESP_LOGW(TAG, "bad full frame: magic %04X seq %u/%u len %u crc %08lX calc %08lX need %d  bytes %02X %02X %02X %02X | %02X %02X %02X %02X",
                             x->magic, x->seq, my, x->len, (unsigned long)x->crc, (unsigned long)frame_crc(rxb, x->len <= LK_MAX_DATA ? x->len : 0), need,
                             rxb[16], rxb[17], rxb[18], rxb[19], rxb[need - 4], rxb[need - 3], rxb[need - 2], rxb[need - 1]);
                }
                if (++bad > 20) break;
            }              // scrambled again and again: send the request again
        not_yet:
            if (esp_timer_get_time() > give_up) { attempt = 99; break; }
        }
    }
    alive = result >= 0;
    if (result < 0) lk_st_fail++;
    xSemaphoreGive(lock);
    return result;
}
#endif

bool link_ping(lk_info_t *info)
{
    lk_info_t tmp;
    int n = 0;
    int st = link_call(LK_PING, 0, NULL, 0, &tmp, sizeof(tmp), &n, NULL, 150);
    if (st != 0 || n < (int)sizeof(tmp)) return false;
    if (info) *info = tmp;
    return true;
}

bool link_alive(void) { return alive; }

int link_get_hz(void) { return link_hz; }

// change the speed of the wires (e.g. 8, 20, 26, 40 MHz). Works before or after link_start.
bool link_set_hz(int hz)
{
#if CONFIG_IDF_TARGET_ESP32P4
    return true;    // (the 2 wires have one speed)
#else
    link_hz = hz;
    if (!started) return true;
    xSemaphoreTake(lock, portMAX_DELAY);
    spi_bus_remove_device(dev);
    spi_device_interface_config_t dc = {
        .clock_speed_hz = link_hz, .mode = 0, .spics_io_num = PIN_LK_CS, .queue_size = 1,
        .cs_ena_pretrans = 2, .cs_ena_posttrans = 2,
    };
    bool ok = spi_bus_add_device(LK_HOST, &dc, &dev) == ESP_OK;
    xSemaphoreGive(lock);
    return ok;
#endif
}

bool link_start(int wait_ms)
{
    if (!sys_on(SYS_CAM)) return false;     // switched off in Settings
    if (!started)
    {
#if CONFIG_IDF_TARGET_ESP32P4
        uart_config_t uc = {
            .baud_rate = CAM_BAUD, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE, .stop_bits = UART_STOP_BITS_1,
            .flow_ctrl = UART_HW_FLOWCTRL_DISABLE, .source_clk = UART_SCLK_DEFAULT,
        };
        if (uart_driver_install(LK_UART, 4 * LK_FRAME, 0, 0, NULL, 0) != ESP_OK) return false;
        uart_param_config(LK_UART, &uc);
        uart_set_pin(LK_UART, PIN_CAM_TX, PIN_CAM_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
        gpio_set_pull_mode(PIN_CAM_RX, GPIO_PULLUP_ONLY);    // nothing connected = quiet
        txb = malloc(LK_FRAME);
        rxb = malloc(LK_FRAME);
#else
        link_hz = sys_link_hz();
        spi_bus_config_t bus = {
            .mosi_io_num = PIN_LK_MOSI, .miso_io_num = PIN_LK_MISO, .sclk_io_num = PIN_LK_SCK,
            .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = LK_FRAME,
        };
        if (spi_bus_initialize(LK_HOST, &bus, SPI_DMA_CH_AUTO) != ESP_OK) return false;
        gpio_set_pull_mode(PIN_LK_MISO, GPIO_PULLUP_ONLY);   // nothing connected = reads 0xFF = "no answer"
        spi_device_interface_config_t dc = {
            .clock_speed_hz = link_hz, .mode = 0, .spics_io_num = PIN_LK_CS, .queue_size = 1,
            .cs_ena_pretrans = 2, .cs_ena_posttrans = 2,
        };
        if (spi_bus_add_device(LK_HOST, &dc, &dev) != ESP_OK) { spi_bus_free(LK_HOST); return false; }
        txb = heap_caps_malloc(LK_FRAME, MALLOC_CAP_DMA);
        rxb = heap_caps_malloc(LK_FRAME, MALLOC_CAP_DMA);
#endif
        if (!lock) lock = xSemaphoreCreateMutex();
        seq = (uint16_t)esp_random();
        started = true;
    }
    int64_t end = esp_timer_get_time() + (int64_t)wait_ms * 1000;
    do
    {
        lk_info_t info;
        if (link_ping(&info))
        {
            link_call(LK_RESET, 0, NULL, 0, NULL, 0, NULL, NULL, 300);   // forget files a previous app left open
            ESP_LOGI(TAG, "camera board found: %s v%d, SD %s (%lu MB), camera %s",
                     info.name, info.version, info.sd_ok ? "ok" : "missing", (unsigned long)info.sd_total_mb,
                     info.cam_ok ? info.cam_name : "missing");
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    } while (esp_timer_get_time() < end);
    ESP_LOGW(TAG, "no camera board on the link wires");
    return false;
}

void link_stop(void)
{
    if (!started) return;
#if CONFIG_IDF_TARGET_ESP32P4
    uart_driver_delete(LK_UART);
#else
    spi_bus_remove_device(dev);
    spi_bus_free(LK_HOST);
#endif
    free(txb); free(rxb);
    txb = rxb = NULL;
    started = alive = false;
}

bool link_photo(char *path_out, int path_size) { return link_photo_size(-1, path_out, path_size); }

#if !CONFIG_IDF_TARGET_ESP32P4
// ------------------------------------------------------------------ "/sd" over the link

static int fail(int st) { errno = st > 0 ? st : EIO; return -1; }

static int call_path(uint8_t cmd, const char *path, int32_t *out_arg)
{
    int st = link_call(cmd, 0, path, strlen(path) + 1, NULL, 0, NULL, out_arg, 1500);
    return st == 0 ? 0 : fail(st);
}

static int v_open(const char *path, int flags, int mode)
{
    uint8_t buf[8 + 256];
    int pl = strlen(path) + 1;
    if (pl > 256) { errno = ENAMETOOLONG; return -1; }
    int32_t f = flags, m = mode;
    memcpy(buf, &f, 4); memcpy(buf + 4, &m, 4); memcpy(buf + 8, path, pl);
    int32_t h = -1;
    int st = link_call(LK_OPEN, 0, buf, 8 + pl, NULL, 0, NULL, &h, 1500);
    return st == 0 ? h : fail(st);
}

static int v_close(int fd)
{
    int st = link_call(LK_CLOSE, fd, NULL, 0, NULL, 0, NULL, NULL, 1500);
    return st == 0 ? 0 : fail(st);
}

static ssize_t v_read(int fd, void *dst, size_t size)
{
    size_t done = 0;
    while (done < size)
    {
        int32_t want = size - done > LK_MAX_DATA ? LK_MAX_DATA : size - done;
        int got = 0;
        int st = link_call(LK_READ, fd, &want, 4, (uint8_t *)dst + done, want, &got, NULL, 1500);
        if (st != 0) return done ? (ssize_t)done : fail(st);
        done += got;
        if (got < want) break;                   // end of the file
    }
    return done;
}

static ssize_t v_write(int fd, const void *src, size_t size)
{
    size_t done = 0;
    while (done < size)
    {
        int n = size - done > LK_MAX_DATA ? LK_MAX_DATA : size - done;
        int32_t w = 0;
        int st = link_call(LK_WRITE, fd, (const uint8_t *)src + done, n, NULL, 0, NULL, &w, 2000);
        if (st != 0) return done ? (ssize_t)done : fail(st);
        done += w;
        if (w < n) break;                        // card full
    }
    return done;
}

static off_t v_lseek(int fd, off_t off, int whence)
{
    int32_t a[2] = {(int32_t)off, whence};
    int32_t pos = -1;
    int st = link_call(LK_LSEEK, fd, a, 8, NULL, 0, NULL, &pos, 1500);
    return st == 0 ? pos : fail(st);
}

static void fill_stat(const lk_stat_t *s, struct stat *st)
{
    memset(st, 0, sizeof(*st));
    st->st_size = s->size;
    st->st_mode = s->mode;
    st->st_mtime = s->mtime;
    st->st_blksize = 512;
}

static int v_fstat(int fd, struct stat *st)
{
    lk_stat_t s;
    int n = 0;
    int r = link_call(LK_FSTAT, fd, NULL, 0, &s, sizeof(s), &n, NULL, 1500);
    if (r != 0 || n < (int)sizeof(s)) return fail(r);
    fill_stat(&s, st);
    return 0;
}

static int v_stat(const char *path, struct stat *st)
{
    lk_stat_t s;
    int n = 0;
    int r = link_call(LK_STAT, 0, path, strlen(path) + 1, &s, sizeof(s), &n, NULL, 1500);
    if (r != 0 || n < (int)sizeof(s)) return fail(r);
    fill_stat(&s, st);
    return 0;
}

// "does this file exist?" (DOOM and others use access() for that)
static int v_access(const char *path, int amode)
{
    struct stat st;
    return v_stat(path, &st);
}

static int v_fsync(int fd)
{
    int st = link_call(LK_FSYNC, fd, NULL, 0, NULL, 0, NULL, NULL, 2000);
    return st == 0 ? 0 : fail(st);
}

static int v_mkdir(const char *p, mode_t m) { return call_path(LK_MKDIR, p, NULL); }
static int v_unlink(const char *p) { return call_path(LK_UNLINK, p, NULL); }
static int v_rmdir(const char *p) { return call_path(LK_RMDIR, p, NULL); }

static int v_rename(const char *a, const char *b)
{
    char buf[520];
    int la = strlen(a) + 1, lb = strlen(b) + 1;
    if (la + lb > (int)sizeof(buf)) { errno = ENAMETOOLONG; return -1; }
    memcpy(buf, a, la); memcpy(buf + la, b, lb);
    int st = link_call(LK_RENAME, 0, buf, la + lb, NULL, 0, NULL, NULL, 1500);
    return st == 0 ? 0 : fail(st);
}

// a folder being listed: entries come over in batches of up to 4 KB
typedef struct {
    DIR dir;                 // must be first (the VFS writes into it)
    int32_t h;
    int pos, len, left;      // where we are in buf, how much is in it, entries left in it
    bool end;
    struct dirent de;
    uint8_t buf[LK_MAX_DATA];
} ldir_t;

static DIR *v_opendir(const char *path)
{
    int32_t h = -1;
    int st = link_call(LK_OPENDIR, 0, path, strlen(path) + 1, NULL, 0, NULL, &h, 1500);
    if (st != 0) { fail(st); return NULL; }
    ldir_t *d = heap_caps_calloc(1, sizeof(ldir_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!d) d = calloc(1, sizeof(ldir_t));
    if (!d) { link_call(LK_CLOSEDIR, h, NULL, 0, NULL, 0, NULL, NULL, 500); errno = ENOMEM; return NULL; }
    d->h = h;
    return &d->dir;
}

static struct dirent *v_readdir(DIR *pd)
{
    ldir_t *d = (ldir_t *)pd;
    if (d->left <= 0)
    {
        if (d->end) return NULL;
        int n = 0;
        int32_t count = 0;
        int st = link_call(LK_READDIR, d->h, NULL, 0, d->buf, LK_MAX_DATA, &n, &count, 2000);
        if (st != 0 || count <= 0) { d->end = true; return NULL; }
        d->pos = 0; d->len = n; d->left = count;
    }
    if (d->pos >= d->len) { d->end = true; return NULL; }
    uint8_t type = d->buf[d->pos++];
    const char *name = (const char *)d->buf + d->pos;
    int nl = strnlen(name, d->len - d->pos);
    d->pos += nl + 1;
    d->left--;
    memset(&d->de, 0, sizeof(d->de));
    d->de.d_type = type == 2 ? DT_DIR : DT_REG;
    snprintf(d->de.d_name, sizeof(d->de.d_name), "%.*s", nl, name);
    return &d->de;
}

static int v_closedir(DIR *pd)
{
    ldir_t *d = (ldir_t *)pd;
    link_call(LK_CLOSEDIR, d->h, NULL, 0, NULL, 0, NULL, NULL, 500);
    free(d);
    return 0;
}

bool link_mount_sd(const char *mount_point)
{
    static bool done;
    if (done) return true;
    esp_vfs_t v = {
        .flags = ESP_VFS_FLAG_DEFAULT,
        .open = v_open, .close = v_close, .read = v_read, .write = v_write, .lseek = v_lseek,
        .fstat = v_fstat, .stat = v_stat, .fsync = v_fsync, .access = v_access,
        .mkdir = v_mkdir, .unlink = v_unlink, .rmdir = v_rmdir, .rename = v_rename,
        .opendir = v_opendir, .readdir = v_readdir, .closedir = v_closedir,
    };
    done = esp_vfs_register(mount_point, &v, NULL) == ESP_OK;
    return done;
}

#endif

// For the apps: use the camera board's SD card as "/sd".
// true = ready. false = no camera board (its pins are free again, so an old SD module can be tried)
// or the camera board has no working SD card.
bool link_sd(const char *mount_point, int wait_ms)
{
#if CONFIG_IDF_TARGET_ESP32P4
    bool ok = p4_sd_mount(mount_point);   // the SD slot on the board itself
    link_start(0);                         // (and look for the camera)
    return ok;
#else
    if (!link_start(wait_ms)) { link_stop(); return false; }
    lk_info_t info;
    bool card = link_ping(&info) && info.sd_ok;
    return link_mount_sd(mount_point) && card;
#endif
}

// ------------------------------------------------------------------ camera

// Get the newest live picture (a 320x240 JPEG). Returns its size in bytes, 0 = no newer picture
// than *number (then nothing is copied), -1 = no camera. *number is updated.
int link_cam_frame(uint8_t *jpg, int max, uint32_t *number, lk_frame_t *info_out)
{
    lk_frame_t fi;
    int n = 0;
    if (link_call(LK_CAM_FRAME, 0, NULL, 0, &fi, sizeof(fi), &n, NULL, 500) != 0 || n < (int)sizeof(fi)) return -1;
    if (info_out) *info_out = fi;
    if (number && fi.number == *number) return 0;
    if ((int)fi.size > max || fi.size == 0) return 0;
    int got = 0;
    while (got < (int)fi.size)
    {
        int part = 0;
        int want = fi.size - got > LK_MAX_DATA ? LK_MAX_DATA : fi.size - got;
        if (link_call(LK_CAM_CHUNK, got, NULL, 0, jpg + got, want, &part, NULL, 500) != 0 || part <= 0) return -1;
        got += part;
    }
    if (number) *number = fi.number;
    return got;
}

bool link_cam_set(int what, int value)
{
    int32_t v = value;
    return link_call(LK_CAM_SET, what, &v, 4, NULL, 0, NULL, NULL, 800) == 0;
}

#if !CONFIG_IDF_TARGET_ESP32P4
bool link_photo_size(int size, char *path_out, int path_size)
{
    char p[128] = {0};
    int n = 0;
    if (link_call(LK_PHOTO, size, NULL, 0, p, sizeof(p) - 1, &n, NULL, 8000) != 0) return false;
    p[n < (int)sizeof(p) ? n : (int)sizeof(p) - 1] = 0;
    if (path_out) snprintf(path_out, path_size, "/sd%s", p);
    return true;
}

bool link_rec_start(int mode, int interval_ms, char *path_out, int path_size)
{
    lk_rec_start_t rs = {mode, interval_ms};
    char p[64] = {0};
    int n = 0;
    if (link_call(LK_REC_START, 0, &rs, sizeof(rs), p, sizeof(p) - 1, &n, NULL, 2000) != 0) return false;
    if (path_out) snprintf(path_out, path_size, "/sd%s", p);
    return true;
}

bool link_rec_stop(lk_rec_t *out)
{
    lk_rec_t r;
    int n = 0;
    if (link_call(LK_REC_STOP, 0, NULL, 0, &r, sizeof(r), &n, NULL, 3000) != 0) return false;
    if (out) *out = r;
    return true;
}

#endif

bool link_ai_set(int mode)
{
    return link_call(LK_AI_SET, mode, NULL, 0, NULL, 0, NULL, NULL, 800) == 0;
}

bool link_ai_result(lk_ai_t *out)
{
    int n = 0;
    memset(out, 0, sizeof(*out));
    return link_call(LK_AI_RESULT, 0, NULL, 0, out, sizeof(*out), &n, NULL, 500) == 0 && n >= 8;
}

#if !CONFIG_IDF_TARGET_ESP32P4
bool link_rec_status(lk_rec_t *out)
{
    lk_rec_t r;
    int n = 0;
    if (link_call(LK_REC_STATUS, 0, NULL, 0, &r, sizeof(r), &n, NULL, 500) != 0) return false;
    if (out) *out = r;
    return true;
}
#endif

#if CONFIG_IDF_TARGET_ESP32P4
// ------------------------------------------------------------------ photos + videos, saved on the P4's own SD card

bool link_mount_sd(const char *mount_point) { return p4_sd_mount(mount_point); }

// the next free number in a folder: IMG_0007.jpg -> 8
static int next_number(const char *dir, const char *prefix)
{
    int top = 0, pl = strlen(prefix);
    DIR *d = opendir(dir);
    if (!d) return 1;
    struct dirent *e;
    while ((e = readdir(d)))
        if (strncasecmp(e->d_name, prefix, pl) == 0 && atoi(e->d_name + pl) > top) top = atoi(e->d_name + pl);
    closedir(d);
    return top + 1;
}

// size -1 = the size chosen in the camera settings
bool link_photo_size(int size, char *path_out, int path_size)
{
    lk_frame_t fi;
    int n = 0;
    if (link_call(LK_PHOTO_RAM, size, NULL, 0, &fi, sizeof(fi), &n, NULL, 8000) != 0 || n < (int)sizeof(fi) || !fi.size) return false;
    uint8_t *jpg = heap_caps_malloc(fi.size, MALLOC_CAP_SPIRAM);
    if (!jpg) return false;
    uint32_t got = 0;
    while (got < fi.size)
    {
        int part = 0, want = fi.size - got > LK_MAX_DATA ? LK_MAX_DATA : fi.size - got;
        if (link_call(LK_CAM_CHUNK, got, NULL, 0, jpg + got, want, &part, NULL, 1000) != 0 || part <= 0) break;
        got += part;
    }
    bool ok = false;
    if (got == fi.size)
    {
        char path[64];
        mkdir("/sd/pictures", 0777);
        mkdir("/sd/pictures/camera", 0777);
        snprintf(path, sizeof(path), "/sd/pictures/camera/IMG_%04d.jpg", next_number("/sd/pictures/camera", "IMG_"));
        FILE *f = fopen(path, "wb");
        if (f)
        {
            ok = fwrite(jpg, 1, got, f) == got;
            if (fclose(f) != 0) ok = false;
            if (ok && path_out) snprintf(path_out, path_size, "%s", path);
        }
    }
    free(jpg);
    return ok;
}

// Videos: a task fetches the live pictures and writes them to the card one after the other (.mjpeg)
#define REC_MAX (80 * 1024)
static lk_rec_t rec;
static int64_t rec_t0;
static int rec_interval;                 // time-lapse: ms between two pictures
static volatile bool rec_on, rec_busy;

static void rec_task(void *arg)
{
    FILE *f = arg;
    uint8_t *jpg = heap_caps_malloc(REC_MAX, MALLOC_CAP_SPIRAM);
    uint32_t num = 0;
    int64_t due = esp_timer_get_time();
    while (rec_on && jpg)
    {
        int64_t now = esp_timer_get_time();
        if (rec.mode == LKR_TIMELAPSE && now < due) { vTaskDelay(pdMS_TO_TICKS(10)); continue; }
        int n = link_cam_frame(jpg, REC_MAX, &num, NULL);
        if (n <= 0) { vTaskDelay(pdMS_TO_TICKS(5)); continue; }
        now = esp_timer_get_time();
        int copies = 1;
        if (rec.mode == LKR_TIMELAPSE) due += rec_interval * 1000LL;
        else if (rec.mode == LKR_VIDEO)
        {
            // the Media Player plays 24 pictures per second: write exactly that many
            if (now - due > 500000) due = now;
            for (copies = 0; now >= due && copies < 3; copies++) due += 1000000 / 24;
        }
        bool full = false;
        for (int i = 0; i < copies && !full; i++)
        {
            full = fwrite(jpg, 1, n, f) != (size_t)n;
            if (!full) { rec.frames++; rec.bytes += n; }
        }
        if (full) { ESP_LOGW(TAG, "video: the card is full"); break; }
    }
    fclose(f);
    free(jpg);
    rec_on = false;
    rec_busy = false;
    vTaskDelete(NULL);
}

bool link_rec_start(int mode, int interval_ms, char *path_out, int path_size)
{
    if (rec_busy) return false;
    const char *prefix = mode == LKR_SLOWMO ? "SLOWMO_" : mode == LKR_TIMELAPSE ? "TIMELAPSE_" : "VID_";
    char path[64];
    mkdir("/sd/videos", 0777);
    memset(&rec, 0, sizeof(rec));
    snprintf(rec.path, sizeof(rec.path), "/videos/%s%04d.mjpeg", prefix, next_number("/sd/videos", prefix));
    snprintf(path, sizeof(path), "/sd%s", rec.path);
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    setvbuf(f, NULL, _IOFBF, 32 * 1024);
    rec.mode = mode;
    rec_interval = interval_ms < 100 ? 100 : interval_ms;
    rec_t0 = esp_timer_get_time();
    rec_on = rec_busy = true;
    if (xTaskCreatePinnedToCore(rec_task, "rec", 6144, f, 6, NULL, 0) != pdPASS)
    {
        rec_on = rec_busy = false;
        rec.mode = LKR_NONE;
        fclose(f);
        return false;
    }
    if (path_out) snprintf(path_out, path_size, "%s", path);
    return true;
}

bool link_rec_status(lk_rec_t *out)
{
    if (!rec_busy) rec.mode = LKR_NONE;       // (stopped by itself: the card is full)
    if (rec.mode) rec.ms = (esp_timer_get_time() - rec_t0) / 1000;
    if (out) *out = rec;
    return true;
}

bool link_rec_stop(lk_rec_t *out)
{
    int mode = rec.mode;
    link_rec_status(out);
    if (!mode) return true;
    rec_on = false;
    for (int i = 0; i < 300 && rec_busy; i++) vTaskDelay(pdMS_TO_TICKS(10));
    if (out) { out->frames = rec.frames; out->bytes = rec.bytes; }
    if (mode == LKR_SLOWMO && rec.frames)
    {
        // slow motion: tell the Media Player to play it at 10 pictures per second
        char path[64];
        snprintf(path, sizeof(path), "/sd%s", rec.path);
        char *dot = strrchr(path, '.');
        if (dot) { strcpy(dot, ".fps"); FILE *f = fopen(path, "w"); if (f) { fputs("10\n", f); fclose(f); } }
    }
    rec.mode = LKR_NONE;
    return true;
}
#endif
