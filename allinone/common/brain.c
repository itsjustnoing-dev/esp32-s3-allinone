// The connection to the AI Brain on the computer: see brain.h and esp/brain/brain.py.
// One message = "BR", type (1), flags (1), number (4), length (4), then the data.
#include "brain.h"
#include "wlan.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "lwip/sockets.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "nvs.h"
#include "cJSON.h"

static const char *TAG = "brain";
#define PORT_CALL 8791
#define PORT 8790
enum { M_CHAT = 1, M_LOOK, M_STOP, M_SAY, M_HELLO = 10, M_TEXT, M_DONE, M_SEEN, M_VOICE, M_PING, M_STATUS };
typedef struct __attribute__((packed)) { char m[2]; uint8_t type, flags; uint32_t num, len; } head_t;

static SemaphoreHandle_t lock, tx_lock;      // lock: the results below; tx_lock: one message at a time
static volatile int sock = -1;
static volatile bool online, chat_ok;
static char pc[32], model[48], status[64];
static int64_t status_ms, refused_ms = -100000;

static uint32_t ask_num;
static char *ans;
static int ans_len, ans_cap, ans_state;      // 0 busy, 1 ready, -1 wrong
static brain_seen_t seen;
static bool seen_new;
static int16_t *voice;
static int voice_n;

static int64_t ms_now(void) { return esp_timer_get_time() / 1000; }
bool brain_online(void) { return online; }
bool brain_chat(void) { return online && chat_ok; }
const char *brain_pc(void) { return pc; }
const char *brain_model(void) { return model; }
bool brain_refused(void) { return ms_now() - refused_ms < 30000; }
bool brain_status(char *out, int len)
{
    out[0] = 0;
    if (!lock) return false;
    xSemaphoreTake(lock, portMAX_DELAY);
    if (status[0] && ms_now() - status_ms < 60000) strlcpy(out, status, len);
    xSemaphoreGive(lock);
    return out[0];
}

// ------------------------------------------------------------------ sending

static bool put(const void *d, int n)
{
    const char *p = d;
    while (n > 0)
    {
        int w = send(sock, p, n > 16384 ? 16384 : n, 0);
        if (w <= 0) return false;
        p += w;
        n -= w;
    }
    return true;
}
static bool msg(int type, uint32_t num, const void *d, int n)
{
    if (!online) return false;
    head_t h = {{'B', 'R'}, type, 0, num, n};
    xSemaphoreTake(tx_lock, portMAX_DELAY);
    bool ok = online && put(&h, sizeof(h)) && put(d, n);
    if (!ok && online) shutdown(sock, SHUT_RDWR);   // (the reading task cleans up)
    xSemaphoreGive(tx_lock);
    return ok;
}

bool brain_ask(const char *json, const brain_file_t *files, int n)
{
    if (!online) return false;
    xSemaphoreTake(lock, portMAX_DELAY);
    ask_num++;
    ans_len = 0;
    ans_state = 0;
    if (ans) ans[0] = 0;
    uint32_t num = ask_num;
    xSemaphoreGive(lock);
    uint32_t jl = strlen(json), nf = n, total = 8 + jl;
    for (int i = 0; i < n; i++) total += 8 + strlen(files[i].name) + files[i].len;
    head_t h = {{'B', 'R'}, M_CHAT, 0, num, total};
    xSemaphoreTake(tx_lock, portMAX_DELAY);
    bool ok = online && put(&h, sizeof(h)) && put(&jl, 4) && put(&nf, 4) && put(json, jl);
    for (int i = 0; i < n && ok; i++)
    {
        uint32_t l[2] = {strlen(files[i].name), files[i].len};
        ok = put(l, 8) && put(files[i].name, l[0]) && put(files[i].data, l[1]);
    }
    if (!ok && online) shutdown(sock, SHUT_RDWR);
    xSemaphoreGive(tx_lock);
    return ok;
}
int brain_answer(char **text)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    int s = ans_state;
    if (text) *text = strdup(ans ? ans : "");
    xSemaphoreGive(lock);
    return s;
}
void brain_cancel(void)
{
    msg(M_STOP, ask_num, NULL, 0);
    xSemaphoreTake(lock, portMAX_DELAY);
    ask_num++;                               // (what still comes in is for nobody)
    xSemaphoreGive(lock);
}
bool brain_look(const uint8_t *jpg, int len, uint32_t num) { return msg(M_LOOK, num, jpg, len); }
bool brain_say(const char *text) { return msg(M_SAY, 0, text, strlen(text)); }
bool brain_seen(brain_seen_t *out)
{
    if (!lock) return false;
    xSemaphoreTake(lock, portMAX_DELAY);
    bool n = seen_new;
    if (n) *out = seen;
    seen_new = false;
    xSemaphoreGive(lock);
    return n;
}
int brain_voice(int16_t **pcm)
{
    if (!lock) return 0;
    xSemaphoreTake(lock, portMAX_DELAY);
    int n = voice_n;
    *pcm = voice;
    voice = NULL;
    voice_n = 0;
    xSemaphoreGive(lock);
    return n;
}

// ------------------------------------------------------------------ receiving

static bool get(int s, void *d, int n)
{
    char *p = d;
    while (n > 0)
    {
        int r = recv(s, p, n, 0);
        if (r <= 0) return false;
        p += r;
        n -= r;
    }
    return true;
}

static bool known(const char *id)            // is this our computer? (the first one is remembered)
{
    nvs_handle_t h;
    char old[40] = "";
    size_t l = sizeof(old);
    bool ok = false;
    if (strlen(id) < 16 || strlen(id) >= sizeof(old) || nvs_open("brain", NVS_READWRITE, &h) != ESP_OK) return false;
    if (nvs_get_str(h, "id", old, &l) != ESP_OK || !old[0]) { nvs_set_str(h, "id", id); nvs_commit(h); ok = true; }
    else ok = !strcmp(old, id);
    nvs_close(h);
    return ok;
}
void brain_forget(void)
{
    nvs_handle_t h;
    if (nvs_open("brain", NVS_READWRITE, &h) == ESP_OK) { nvs_erase_key(h, "id"); nvs_commit(h); nvs_close(h); }
    if (online) shutdown(sock, SHUT_RDWR);
    refused_ms = -100000;
}

static void unpack_seen(const uint8_t *d, int n, uint32_t num)
{
    static brain_seen_t s;
    const uint8_t *e = d + n;
    memset(&s, 0, sizeof(s));
    if (n < 4) return;
    int c = d[0] | d[1] << 8;
    s.num = num;
    s.ms = d[2] | d[3] << 8;
    d += 4;
    for (int i = 0; i < c && d + 11 <= e && d + 11 + d[10] <= e; i++)
    {
        brain_obj_t o = {0};
        memcpy(&o, d, 10);
        int l = d[10];
        memcpy(o.name, d + 11, l < 39 ? l : 39);
        d += 11 + l;
        if (s.count < BRAIN_MAX) s.obj[s.count++] = o;
    }
    if (d < e && d + 1 + d[0] <= e) memcpy(s.text, d + 1, d[0] < 151 ? d[0] : 151);
    xSemaphoreTake(lock, portMAX_DELAY);
    seen = s;
    seen_new = true;
    xSemaphoreGive(lock);
}

static void talk(int s)
{
    head_t h;
    while (get(s, &h, sizeof(h)) && h.m[0] == 'B' && h.m[1] == 'R' && h.len < 4000000)
    {
        uint8_t *d = heap_caps_malloc(h.len + 2, MALLOC_CAP_SPIRAM);
        if (!d) return;
        if (!get(s, d, h.len)) { free(d); return; }
        d[h.len] = d[h.len + 1] = 0;
        if (!online && h.type != M_HELLO) { free(d); return; }
        switch (h.type)
        {
        case M_HELLO:
        {
            cJSON *j = cJSON_Parse((char *)d);
            cJSON *id = cJSON_GetObjectItem(j, "id"), *n = cJSON_GetObjectItem(j, "name"), *m = cJSON_GetObjectItem(j, "model");
            bool ok = cJSON_IsString(id) && known(id->valuestring);
            if (ok)
            {
                strlcpy(pc, cJSON_IsString(n) ? n->valuestring : "computer", sizeof(pc));
                strlcpy(model, cJSON_IsString(m) ? m->valuestring : "", sizeof(model));
                chat_ok = cJSON_IsTrue(cJSON_GetObjectItem(j, "chat"));
                sock = s;
                online = true;
                ESP_LOGI(TAG, "the AI Brain is here: %s, %s", pc, model);
            }
            cJSON_Delete(j);
            if (!ok)
            {
                head_t no = {{'B', 'R'}, M_STATUS, 0, 0, 2};
                send(s, &no, sizeof(no), 0);
                send(s, "no", 2, 0);
                refused_ms = ms_now();
                ESP_LOGW(TAG, "another computer wanted to connect: refused");
                free(d);
                return;
            }
            break;
        }
        case M_TEXT:
        case M_DONE:
            xSemaphoreTake(lock, portMAX_DELAY);
            status[0] = 0;
            if (h.num == ask_num)
            {
                if (h.type == M_DONE && h.flags) ans_len = 0;      // (what went wrong, instead of half an answer)
                if (ans_len + (int)h.len + 1 > ans_cap)
                {
                    int cap = ans_len + h.len + 4096;
                    char *a = heap_caps_realloc(ans, cap, MALLOC_CAP_SPIRAM);
                    if (a) { ans = a; ans_cap = cap; }
                }
                if (ans && ans_len + (int)h.len + 1 <= ans_cap) { memcpy(ans + ans_len, d, h.len + 1); ans_len += h.len; }
                if (h.type == M_DONE) ans_state = h.flags ? -1 : 1;
            }
            xSemaphoreGive(lock);
            break;
        case M_SEEN: status[0] = 0; unpack_seen(d, h.len, h.num); break;
        case M_VOICE:
            xSemaphoreTake(lock, portMAX_DELAY);
            free(voice);
            voice = (int16_t *)d;
            voice_n = h.len / 2;
            d = NULL;
            xSemaphoreGive(lock);
            break;
        case M_STATUS:
            xSemaphoreTake(lock, portMAX_DELAY);
            strlcpy(status, (char *)d, sizeof(status));
            status_ms = ms_now();
            xSemaphoreGive(lock);
            break;
        }
        free(d);
    }
}

static void caller_task(void *arg)           // "who is there?" -> "me"
{
    int s = -1;
    char b[32];
    while (1)
    {
        if (!net_connected()) { if (s >= 0) { close(s); s = -1; } vTaskDelay(pdMS_TO_TICKS(500)); continue; }
        if (s < 0)
        {
            struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(PORT_CALL), .sin_addr.s_addr = htonl(INADDR_ANY)};
            struct timeval tv = {2, 0};
            s = socket(AF_INET, SOCK_DGRAM, 0);
            if (s < 0 || bind(s, (struct sockaddr *)&a, sizeof(a))) { if (s >= 0) close(s); s = -1; vTaskDelay(pdMS_TO_TICKS(2000)); continue; }
            setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        }
        struct sockaddr_in from;
        socklen_t fl = sizeof(from);
        int n = recvfrom(s, b, sizeof(b), 0, (struct sockaddr *)&from, &fl);
        if (n >= 10 && !memcmp(b, "ESPBRAIN1?", 10)) sendto(s, "ESPBRAIN1!", 10, 0, (struct sockaddr *)&from, fl);
    }
}

static void brain_task(void *arg)
{
    int srv = -1;
    while (1)
    {
        if (!net_connected()) { vTaskDelay(pdMS_TO_TICKS(500)); continue; }
        if (srv < 0)
        {
            struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(PORT), .sin_addr.s_addr = htonl(INADDR_ANY)};
            int one = 1;
            srv = socket(AF_INET, SOCK_STREAM, 0);
            if (srv >= 0) setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
            if (srv < 0 || bind(srv, (struct sockaddr *)&a, sizeof(a)) || listen(srv, 1))
            {
                if (srv >= 0) close(srv);
                srv = -1;
                vTaskDelay(pdMS_TO_TICKS(3000));
                continue;
            }
        }
        int s = accept(srv, NULL, NULL);
        if (s < 0) { close(srv); srv = -1; continue; }
        int one = 1;
        struct timeval tv = {12, 0};         // (the computer says something every 4 seconds)
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        talk(s);
        bool was = online;
        online = false;
        xSemaphoreTake(tx_lock, portMAX_DELAY);   // (nobody is sending any more)
        sock = -1;
        close(s);
        xSemaphoreGive(tx_lock);
        xSemaphoreTake(lock, portMAX_DELAY);
        status[0] = 0;
        if (ans_state == 0 && ask_num)
        {
            ans_state = -1;
            if (ans) { strlcpy(ans, "The computer went away.", ans_cap); ans_len = strlen(ans); }
        }
        xSemaphoreGive(lock);
        if (was) ESP_LOGI(TAG, "the AI Brain went away");
    }
}

void brain_start(void)
{
    if (lock) return;
    lock = xSemaphoreCreateMutex();
    tx_lock = xSemaphoreCreateMutex();
    ans = heap_caps_calloc(1, 4096, MALLOC_CAP_SPIRAM);
    ans_cap = ans ? 4096 : 0;
    xTaskCreatePinnedToCore(caller_task, "braincall", 3072, NULL, 3, NULL, 0);
    xTaskCreatePinnedToCore(brain_task, "brain", 6144, NULL, 5, NULL, 0);
}
