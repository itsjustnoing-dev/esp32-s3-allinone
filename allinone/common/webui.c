// The web page of the device: see webui.h. The page itself is webui.html.
#include "webui.h"
#include "wlan.h"
#include "pad.h"
#include "devtest.h"
#include "syscfg.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_http_server.h"
#include "esp_wifi.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_random.h"
#include "nvs.h"
#include "esp_jpeg_enc.h"

static const char *TAG = "webui";
extern const char page_start[] asm("_binary_webui_html_start");
extern const char page_end[] asm("_binary_webui_html_end");
static int64_t ms_now(void) { return esp_timer_get_time() / 1000; }

static httpd_handle_t srv;
static volatile int64_t seen_ms = -1;                 // when somebody asked for a picture
bool webui_running(void) { return srv && net_connected(); }
int webui_viewers(void) { return seen_ms < 0 ? -1 : (int)((ms_now() - seen_ms) / 1000); }

// ------------------------------------------------------------------ the code of 4 digits

static char code[5];
const char *webui_code(void)
{
    if (code[0]) return code;
    nvs_handle_t h;
    size_t len = sizeof(code);
    if (nvs_open("webui", NVS_READONLY, &h) == ESP_OK)
    {
        if (nvs_get_str(h, "code", code, &len) != ESP_OK) code[0] = 0;
        nvs_close(h);
    }
    if (strlen(code) != 4) webui_new_code();
    return code;
}
void webui_new_code(void)
{
    nvs_handle_t h;
    snprintf(code, sizeof(code), "%04d", (int)(esp_random() % 10000));
    if (nvs_open("webui", NVS_READWRITE, &h) == ESP_OK) { nvs_set_str(h, "code", code); nvs_commit(h); nvs_close(h); }
}

static bool query(httpd_req_t *req, const char *key, char *out, int len)
{
    static char q[700];                               // (one request at a time: the server is one task)
    out[0] = 0;
    return httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK && httpd_query_key_value(q, key, out, len) == ESP_OK;
}

static bool allowed(httpd_req_t *req)
{
    char c[300], *p;
    if (httpd_req_get_hdr_value_str(req, "Cookie", c, sizeof(c)) != ESP_OK) return false;
    if (!(p = strstr(c, "espcode="))) return false;
    if (!strncmp(p + 8, webui_code(), 4)) return true;
    vTaskDelay(pdMS_TO_TICKS(1500));                  // (a wrong code: guessing goes slowly here too)
    return false;
}
#define GUARD(req) do { if (!allowed(req)) { httpd_resp_set_status(req, "401 Unauthorized"); return httpd_resp_sendstr(req, "code?"); } } while (0)

static const char ASK[] =
"<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'><title>ESP Remote</title>"
"<body style='margin:0;background:#0b1220;color:#e2eaf5;font:16px system-ui;display:grid;place-items:center;height:90vh;text-align:center'><form>"
"<h2>ESP Remote</h2><p style=color:#91a9c2>Type the code of 4 digits.<br>It is on the device: home screen &gt; Remote.</p>"
"<input name=p inputmode=numeric maxlength=4 autofocus autocomplete=off style='font-size:34px;width:150px;text-align:center;letter-spacing:8px;border-radius:12px;border:2px solid #39d6c2;background:#16243a;color:#fff;padding:8px'>"
"<p><button style='font-size:17px;border:0;border-radius:99px;padding:10px 34px;background:#39d6c2'>OK</button></form>";

static esp_err_t h_page(httpd_req_t *req)
{
    char c[8];
    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    if (query(req, "p", c, sizeof(c)))
    {
        if (!strcmp(c, webui_code()))
        {
            char ck[80];
            snprintf(ck, sizeof(ck), "espcode=%s; Path=/; Max-Age=31536000; SameSite=Strict; HttpOnly", code);
            httpd_resp_set_hdr(req, "Set-Cookie", ck);
            httpd_resp_set_status(req, "303 See Other");
            httpd_resp_set_hdr(req, "Location", "/");
            return httpd_resp_send(req, NULL, 0);
        }
        vTaskDelay(pdMS_TO_TICKS(1500));              // (trying all 10000 codes takes hours)
    }
    if (!allowed(req)) return httpd_resp_send(req, ASK, sizeof(ASK) - 1);
    return httpd_resp_send(req, page_start, page_end - page_start - 1);
}

// ------------------------------------------------------------------ the live screen

static uint16_t *shot;                                // a copy of the last picture that went to the screen
static volatile int shot_w, shot_h;
static volatile uint32_t shot_n;
static SemaphoreHandle_t shot_lock;

static const uint16_t *volatile scr_fb;                // the picture the program draws in
static volatile int scr_w, scr_h;
static volatile uint32_t flush_n, shot_at;            // how many pictures went to the screen; the one in the copy

static void copy_screen(void)                         // (with shot_lock taken)
{
    if (!shot) shot = heap_caps_aligned_alloc(16, 320 * 240 * 2, MALLOC_CAP_SPIRAM);
    if (!shot || !scr_fb) return;
    shot_at = flush_n;
    shot_w = scr_w; shot_h = scr_h;
    memcpy(shot, scr_fb, shot_w * shot_h * 2);
    shot_n++;
}

void webui_frame(const uint16_t *fb, int w, int h)
{
    static int64_t last;
    int64_t t = ms_now();
    scr_fb = fb; scr_w = w; scr_h = h;
    flush_n++;
    if (!srv || seen_ms < 0 || t - seen_ms > 5000 || t - last < 40) return;   // nobody looks, or too soon after the last one
    last = t;
    if (xSemaphoreTake(shot_lock, 0) != pdTRUE) return;
    copy_screen();
    xSemaphoreGive(shot_lock);
}

static esp_err_t h_screen(httpd_req_t *req)
{
    GUARD(req);
    static uint8_t *out;
    static jpeg_enc_handle_t enc;
    static int enc_w, enc_h;
    const int CAP = 70 * 1024;
    char n[16];
    query(req, "n", n, sizeof(n));
    seen_ms = ms_now();
    uint32_t have = strtoul(n, NULL, 10);
    for (int i = 0; i < 12 && (!shot_n || shot_n == have); i++) vTaskDelay(pdMS_TO_TICKS(10));   // a new picture may come any moment
    if ((!shot_n || shot_n == have) && (!have || shot_at != flush_n))   // the program doesn't draw now: take what is on the screen
    {
        xSemaphoreTake(shot_lock, portMAX_DELAY);
        copy_screen();
        xSemaphoreGive(shot_lock);
    }
    if (!shot_n || shot_n == have) { httpd_resp_set_status(req, "204 No Content"); return httpd_resp_send(req, NULL, 0); }
    if (!out) out = heap_caps_aligned_alloc(16, CAP, MALLOC_CAP_SPIRAM);
    int len = 0;
    xSemaphoreTake(shot_lock, portMAX_DELAY);
    if (!enc || enc_w != shot_w || enc_h != shot_h)
    {
        if (enc) jpeg_enc_close(enc);
        enc = NULL;
        jpeg_enc_config_t c = DEFAULT_JPEG_ENC_CONFIG();
        c.width = enc_w = shot_w;
        c.height = enc_h = shot_h;
        c.src_type = JPEG_PIXEL_FORMAT_RGB565_BE;
        c.subsampling = JPEG_SUBSAMPLE_444;           // (small colored letters stay sharp)
        c.quality = 78;
        if (jpeg_enc_open(&c, &enc) != JPEG_ERR_OK) enc = NULL;
    }
    bool ok = out && enc && jpeg_enc_process(enc, (uint8_t *)shot, shot_w * shot_h * 2, out, CAP, &len) == JPEG_ERR_OK;
    uint32_t nr = shot_n;
    xSemaphoreGive(shot_lock);
    if (!ok) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no picture");
    snprintf(n, sizeof(n), "%lu", (unsigned long)nr);
    httpd_resp_set_type(req, "image/jpeg");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-N", n);
    return httpd_resp_send(req, (char *)out, len);
}

// ------------------------------------------------------------------ keys, taps, apps

static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static void url_decode(char *s)
{
    char *o = s;
    for (; *s; s++)
    {
        if (*s == '%' && hexv(s[1]) >= 0 && hexv(s[2]) >= 0) { *o++ = (char)(hexv(s[1]) * 16 + hexv(s[2])); s += 2; }
        else if (*s == '+') *o++ = ' ';
        else *o++ = *s;
    }
    *o = 0;
}

static esp_err_t h_key(httpd_req_t *req)
{
    GUARD(req);
    char k[8], ms[8];
    query(req, "k", k, sizeof(k));
    query(req, "ms", ms, sizeof(ms));
    url_decode(k);
    int t = atoi(ms);
    if (k[0]) pad_press(k[0], t < 60 ? 140 : t > 1500 ? 1500 : t);
    seen_ms = ms_now();
    return httpd_resp_sendstr(req, "ok");
}

static esp_err_t h_touch(httpd_req_t *req)
{
    GUARD(req);
    char a[60];
    int x, y, x2, y2, t;
    query(req, "a", a, sizeof(a));
    url_decode(a);
    if (sscanf(a, "%d,%d,%d,%d,%d", &x, &y, &x2, &y2, &t) == 5) devtest_finger(x, y, x2, y2, t);
    return httpd_resp_sendstr(req, "ok");
}

__attribute__((weak)) void webui_open(const char *name)
{
    nvs_handle_t h;
    if (nvs_open("webui", NVS_READWRITE, &h) == ESP_OK) { nvs_set_str(h, "open", name); nvs_commit(h); nvs_close(h); }
    // like holding # : the program itself goes home (this is the task of the web server: it must not draw)
    pad_press('#', 1000);
    vTaskDelay(pdMS_TO_TICKS(5000));                  // (normally the device restarts before this is over)
    extern void topbar_go_home(void);
    topbar_go_home();
}
bool webui_wanted(char *name, int len)
{
    nvs_handle_t h;
    size_t l = len;
    bool ok = false;
    name[0] = 0;
    if (nvs_open("webui", NVS_READWRITE, &h) != ESP_OK) return false;
    if (nvs_get_str(h, "open", name, &l) == ESP_OK) { ok = name[0]; nvs_erase_key(h, "open"); nvs_commit(h); }
    nvs_close(h);
    return ok;
}

static esp_err_t h_open(httpd_req_t *req)
{
    GUARD(req);
    char a[32];
    query(req, "a", a, sizeof(a));
    url_decode(a);
    httpd_resp_sendstr(req, "ok");
    vTaskDelay(pdMS_TO_TICKS(120));                   // (the answer goes out before a restart)
    webui_open(!strcmp(a, "Home") ? "" : a);
    return ESP_OK;
}

// ------------------------------------------------------------------ the files

static volatile bool busy;
static volatile int64_t got_bytes, want_bytes, start_ms;
static volatile int files_done, files_failed;
static char cur_name[64], last_name[64];
void webui_upload(webui_up_t *o)
{
    o->busy = busy; o->got = got_bytes; o->want = want_bytes; o->start_ms = start_ms; o->done = files_done; o->failed = files_failed;
    strlcpy(o->now, cur_name, sizeof(o->now));
    strlcpy(o->last, last_name, sizeof(o->last));
}

// the path from "?p=..." (must stay inside /sd, no "..")
static bool get_path(httpd_req_t *req, char *out, int len)
{
    if (!query(req, "p", out, len)) return false;
    url_decode(out);
    if (strncmp(out, "/sd", 3) || (out[3] && out[3] != '/') || strstr(out, "..")) return false;
    int n = strlen(out);
    while (n > 3 && out[n - 1] == '/') out[--n] = 0;
    return true;
}

static void json_str(char *o, int len, const char *s)
{
    int k = 0;
    o[k++] = '"';
    for (; *s && k < len - 8; s++)
    {
        unsigned char c = *s;
        if (c == '"' || c == '\\') { o[k++] = '\\'; o[k++] = c; }
        else if (c < 32) o[k++] = ' ';
        else o[k++] = c;
    }
    o[k++] = '"';
    o[k] = 0;
}

static void mkdirs(const char *path)   // make every folder of a file path
{
    char p[300];
    strlcpy(p, path, sizeof(p));
    for (char *s = p + 4; *s; s++)
        if (*s == '/') { *s = 0; mkdir(p, 0775); *s = '/'; }
}

#define BAD_PATH(req) httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad path")

static esp_err_t h_ls(httpd_req_t *req)
{
    GUARD(req);
    char p[300];
    if (!get_path(req, p, sizeof(p))) return BAD_PATH(req);
    DIR *d = opendir(p);
    if (!d && !strcmp(p, "/sd")) return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "no SD card");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr_chunk(req, "[");
    int n = 0;
    struct dirent *e;
    char full[560], name[300], line[400];
    while (d && (e = readdir(d)) && n < 400)
    {
        if (e->d_name[0] == '.') continue;
        snprintf(full, sizeof(full), "%s/%s", p, e->d_name);
        struct stat st = {0};
        bool dir = e->d_type == DT_DIR;
        if (!dir) stat(full, &st);
        json_str(name, sizeof(name), e->d_name);
        snprintf(line, sizeof(line), "%s{\"n\":%s,\"d\":%d,\"s\":%ld}", n ? "," : "", name, dir, (long)st.st_size);
        httpd_resp_sendstr_chunk(req, line);
        n++;
    }
    if (d) closedir(d);
    httpd_resp_sendstr_chunk(req, "]");
    return httpd_resp_sendstr_chunk(req, NULL);
}

// a helper task writes to the SD card while the web server already receives the next piece
#define UP_BUFS 4
#define UP_BUF 32768
typedef struct { char *data; int len; } piece_t;
static QueueHandle_t to_writer, free_bufs;
static FILE *up_file;
static volatile bool write_failed;
static SemaphoreHandle_t writer_idle;

static void writer_task(void *arg)
{
    piece_t p;
    while (1)
    {
        xQueueReceive(to_writer, &p, portMAX_DELAY);
        if (p.len < 0) { xSemaphoreGive(writer_idle); continue; }   // "all written" marker
        if (up_file && !write_failed && (int)fwrite(p.data, 1, p.len, up_file) != p.len) write_failed = true;
        xQueueSend(free_bufs, &p.data, portMAX_DELAY);
    }
}

static bool writer_init(void)
{
    if (to_writer) return true;
    QueueHandle_t w = xQueueCreate(UP_BUFS + 1, sizeof(piece_t));
    free_bufs = xQueueCreate(UP_BUFS, sizeof(char *));
    writer_idle = xSemaphoreCreateBinary();
    for (int i = 0; i < UP_BUFS; i++)
    {
        char *b = heap_caps_malloc(UP_BUF, MALLOC_CAP_SPIRAM);
        if (!b) return false;
        xQueueSend(free_bufs, &b, 0);
    }
    to_writer = w;
    return xTaskCreatePinnedToCore(writer_task, "upwrite", 4096, NULL, 6, NULL, 1) == pdPASS;
}

static esp_err_t h_up(httpd_req_t *req)
{
    GUARD(req);
    char p[300];
    if (!get_path(req, p, sizeof(p))) return BAD_PATH(req);
    const char *slash = strrchr(p, '/');
    strlcpy(cur_name, slash ? slash + 1 : p, sizeof(cur_name));
    got_bytes = 0;
    want_bytes = req->content_len;
    start_ms = ms_now();
    busy = true;
    mkdirs(p);
    FILE *f = fopen(p, "wb");
    if (f) setvbuf(f, NULL, _IONBF, 0);   // 32 KB pieces go straight to the card
    bool opened = f != NULL, ok = f && writer_init();
    up_file = f;
    write_failed = false;
    int left = req->content_len, timeouts = 0;
    while (ok && left > 0)
    {
        char *buf;
        xQueueReceive(free_bufs, &buf, portMAX_DELAY);
        // fill a whole 32 KB piece (or the rest), then hand it to the writer
        int fill = 0, want = left < UP_BUF ? left : UP_BUF;
        while (fill < want)
        {
            int r = httpd_req_recv(req, buf + fill, want - fill);
            if (r == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 5) continue;
            if (r <= 0) { ok = false; break; }
            timeouts = 0;
            fill += r;
            got_bytes += r;
        }
        piece_t pc = {buf, fill};
        if (fill > 0) xQueueSend(to_writer, &pc, portMAX_DELAY);
        else xQueueSend(free_bufs, &buf, 0);
        left -= fill;
        if (write_failed) ok = false;
    }
    if (to_writer)
    {
        piece_t done = {NULL, -1};
        xQueueSend(to_writer, &done, portMAX_DELAY);
        xSemaphoreTake(writer_idle, portMAX_DELAY);   // wait until everything is on the card
    }
    if (write_failed) ok = false;
    ESP_LOGI(TAG, "file of %d bytes in %d ms: %s", (int)got_bytes, (int)(ms_now() - start_ms), ok ? "ok" : "FAILED");
    up_file = NULL;
    if (f && fclose(f) != 0) ok = false;
    busy = false;
    if (!ok)
    {
        if (opened) unlink(p);                        // (half a file)
        files_failed++;
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "write failed");
    }
    files_done++;
    strlcpy(last_name, cur_name, sizeof(last_name));
    return httpd_resp_sendstr(req, "ok");
}

static esp_err_t h_get(httpd_req_t *req)
{
    GUARD(req);
    char p[300];
    if (!get_path(req, p, sizeof(p))) return BAD_PATH(req);
    FILE *f = fopen(p, "rb");
    if (!f) return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
    httpd_resp_set_type(req, "application/octet-stream");
    char *buf = heap_caps_malloc(16384, MALLOC_CAP_SPIRAM);
    int r;
    while (buf && (r = fread(buf, 1, 16384, f)) > 0)
        if (httpd_resp_send_chunk(req, buf, r) != ESP_OK) break;
    fclose(f);
    free(buf);
    return httpd_resp_send_chunk(req, NULL, 0);
}

static esp_err_t h_mkdir(httpd_req_t *req)
{
    GUARD(req);
    char p[300];
    if (!get_path(req, p, sizeof(p))) return BAD_PATH(req);
    mkdir(p, 0775);
    return httpd_resp_sendstr(req, "ok");
}

static esp_err_t h_rm(httpd_req_t *req)
{
    GUARD(req);
    char p[300];
    if (!get_path(req, p, sizeof(p)) || !strcmp(p, "/sd")) return BAD_PATH(req);
    if (unlink(p) != 0 && rmdir(p) != 0) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "can't");
    return httpd_resp_sendstr(req, "ok");
}

// ------------------------------------------------------------------ the AI chat

__attribute__((weak)) bool webui_ai_state(webui_ai_t *o) { return false; }
__attribute__((weak)) bool webui_ai_file(const char *name, uint8_t *data, int len) { return false; }
__attribute__((weak)) bool webui_ai_ask(const char *q) { return false; }

static char *body_of(httpd_req_t *req, int max)
{
    int n = req->content_len, got = 0, tries = 0;
    char *b = n > 0 && n <= max ? heap_caps_malloc(n + 1, MALLOC_CAP_SPIRAM) : NULL;
    while (b && got < n)
    {
        int r = httpd_req_recv(req, b + got, n - got);
        if (r == HTTPD_SOCK_ERR_TIMEOUT && ++tries < 5) continue;
        if (r <= 0) { free(b); return NULL; }
        got += r;
    }
    if (b) b[n] = 0;
    return b;
}
static esp_err_t h_ai(httpd_req_t *req)
{
    GUARD(req);
    webui_ai_t a = {0};
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    if (!webui_ai_state(&a)) return httpd_resp_sendstr(req, "{\"open\":0}");
    int cap = strlen(a.text) * 2 + 140;
    char *o = malloc(cap);
    if (o)
    {
        int k = snprintf(o, cap, "{\"open\":1,\"brain\":%d,\"busy\":%d,\"files\":%d,\"n\":%lu,\"text\":", a.brain, a.busy, a.files, (unsigned long)a.n);
        json_str(o + k, cap - k - 2, a.text);
        strcat(o, "}");
    }
    free(a.text);
    esp_err_t e = httpd_resp_sendstr(req, o ? o : "{\"open\":0}");
    free(o);
    return e;
}
static esp_err_t h_ai_file(httpd_req_t *req)
{
    GUARD(req);
    char n[200];
    query(req, "n", n, sizeof(n));
    url_decode(n);
    int len = req->content_len;
    char *b = body_of(req, 8000000);
    if (!b) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "too big (8 MB)");
    if (!webui_ai_file(n, (uint8_t *)b, len)) { free(b); return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "not now"); }
    return httpd_resp_sendstr(req, "ok");
}
static esp_err_t h_ai_ask(httpd_req_t *req)
{
    GUARD(req);
    char *b = body_of(req, 2000);
    bool ok = b && webui_ai_ask(b);
    free(b);
    return ok ? httpd_resp_sendstr(req, "ok") : httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "busy");
}

// ------------------------------------------------------------------ start

static void start(void)
{
    httpd_config_t c = HTTPD_DEFAULT_CONFIG();
    c.stack_size = 10240;
    c.recv_wait_timeout = 20;
    c.send_wait_timeout = 10;
    c.max_uri_handlers = 16;
    c.max_open_sockets = 5;
    c.lru_purge_enable = true;
    httpd_handle_t s = NULL;
    if (httpd_start(&s, &c) != ESP_OK) { ESP_LOGW(TAG, "the web server didn't start"); return; }
    static const struct { const char *uri; httpd_method_t m; esp_err_t (*h)(httpd_req_t *); } U[] = {
        {"/", HTTP_GET, h_page}, {"/s", HTTP_GET, h_screen}, {"/k", HTTP_POST, h_key}, {"/t", HTTP_POST, h_touch}, {"/open", HTTP_POST, h_open},
        {"/api/ls", HTTP_GET, h_ls}, {"/api/up", HTTP_POST, h_up}, {"/api/get", HTTP_GET, h_get}, {"/api/mkdir", HTTP_POST, h_mkdir}, {"/api/rm", HTTP_POST, h_rm},
        {"/api/ai", HTTP_GET, h_ai}, {"/api/ai/file", HTTP_POST, h_ai_file}, {"/api/ai/ask", HTTP_POST, h_ai_ask},
    };
    for (int i = 0; i < (int)(sizeof(U) / sizeof(U[0])); i++)
    {
        httpd_uri_t u = {.uri = U[i].uri, .method = U[i].m, .handler = U[i].h};
        httpd_register_uri_handler(s, &u);
    }
    srv = s;
    ESP_LOGI(TAG, "the web page is on");
}

static void webui_task(void *arg)
{
    while (!srv)
    {
        vTaskDelay(pdMS_TO_TICKS(400));
        if (net_connected()) { start(); if (!srv) vTaskDelay(pdMS_TO_TICKS(5000)); }
    }
    // somebody looks at the live screen: no WiFi naps, or the picture stutters
    bool fast = false;
    while (1)
    {
        vTaskDelay(pdMS_TO_TICKS(500));
        bool want = busy || (seen_ms >= 0 && ms_now() - seen_ms < 5000);
        if (want && !fast) { esp_wifi_set_ps(WIFI_PS_NONE); fast = true; }
    }
}

void webui_init(void)
{
    if (shot_lock || !sys_on(SYS_WEBUI)) return;
    shot_lock = xSemaphoreCreateMutex();
    xTaskCreatePinnedToCore(webui_task, "webui", 4096, NULL, 3, NULL, 0);
}
