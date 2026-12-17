// WiFi: see wlan.h.
#include "wlan.h"
#include "syscfg.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "nvs.h"

static const char *TAG = "wlan";
static int64_t ms_now(void) { return esp_timer_get_time() / 1000; }

// ---------------------------------------------------------------- the networks we know

#define KNOWN 8
typedef struct { char ssid[33], pass[65]; uint8_t ch; uint8_t spare; } known_t;
static known_t known[KNOWN];
static int known_n;
static uint8_t bad[KNOWN];                  // wrong password this many times since the start (not saved)
static bool known_loaded;

static void known_load(void)
{
    if (known_loaded) return;
    known_loaded = true;
    nvs_handle_t h;
    if (nvs_open("wlan", NVS_READONLY, &h) != ESP_OK) return;
    size_t len = sizeof(known);
    if (nvs_get_blob(h, "known", known, &len) == ESP_OK) known_n = len / sizeof(known_t);
    nvs_close(h);
    for (int i = 0; i < known_n; i++) known[i].ssid[32] = known[i].pass[64] = 0;
}

static void known_save(void)
{
    nvs_handle_t h;
    if (nvs_open("wlan", NVS_READWRITE, &h) != ESP_OK) return;
    if (known_n) nvs_set_blob(h, "known", known, known_n * sizeof(known_t));
    else nvs_erase_key(h, "known");
    nvs_commit(h);
    nvs_close(h);
}

static int known_find(const char *ssid)
{
    known_load();
    for (int i = 0; i < known_n; i++) if (!strcmp(known[i].ssid, ssid)) return i;
    return -1;
}

bool wifi_known(const char *ssid, char *pass, int pass_len)
{
    int i = known_find(ssid);
    if (i < 0) return false;
    if (pass) strlcpy(pass, known[i].pass, pass_len);
    return true;
}

static void known_remove_at(int i)
{
    memmove(&known[i], &known[i + 1], (known_n - 1 - i) * sizeof(known_t));
    memmove(&bad[i], &bad[i + 1], known_n - 1 - i);
    known_n--;
}

static void remember(const char *ssid, const char *pass, uint8_t ch)
{
    int i = known_find(ssid);
    if (i == 0 && !strcmp(known[0].pass, pass) && (!ch || known[0].ch == ch)) { bad[0] = 0; return; }   // nothing new
    if (i >= 0) { if (!ch) ch = known[i].ch; known_remove_at(i); }
    if (known_n == KNOWN) known_n--;
    memmove(&known[1], &known[0], known_n * sizeof(known_t));
    memmove(&bad[1], &bad[0], known_n);
    memset(&known[0], 0, sizeof(known_t));
    strlcpy(known[0].ssid, ssid, sizeof(known[0].ssid));
    strlcpy(known[0].pass, pass, sizeof(known[0].pass));
    known[0].ch = ch;
    bad[0] = 0;
    known_n++;
    known_save();
}

void wifi_remember(const char *ssid, const char *pass) { remember(ssid, pass, 0); }
void wifi_unremember(const char *ssid)
{
    int i = known_find(ssid);
    if (i >= 0) { known_remove_at(i); known_save(); }
}
int wifi_known_count(void) { known_load(); return known_n; }
const char *wifi_known_name(int i) { known_load(); return i >= 0 && i < known_n ? known[i].ssid : ""; }

// ---------------------------------------------------------------- state

static esp_netif_t *sta;
static volatile bool started, up, connected, scanning, by_hand;
static char cur_ssid[33], want_ssid[33], want_pass[65];
static char ip_text[20];
static volatile conn_state_t conn_state = CONN_IDLE;
static volatile int64_t conn_started, next_try;
static volatile int level, last_rssi = -100;
static volatile bool fast_try, need_scan, linked;   // linked: on the network, the address may still be on its way
static void (*on_connect)(void);
static SemaphoreHandle_t scan_lock;

void wlan_on_connect(void (*fn)(void)) { on_connect = fn; }
bool net_ready(void) { return started; }
bool net_connected(void) { return connected; }
conn_state_t net_conn_state(void) { return conn_state; }
const char *net_ssid(void) { return connected ? cur_ssid : ""; }
const char *net_ip(void) { return connected ? ip_text : ""; }
int net_rssi(void) { return connected ? last_rssi : -100; }
int net_level(void) { return connected ? level : 0; }

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) linked = true;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED)
    {
        linked = false;
        wifi_event_sta_disconnected_t *d = data;
        bool was = connected;
        connected = false;
        ESP_LOGI(TAG, "not connected, reason %d", d->reason);
        if (d->reason == WIFI_REASON_ASSOC_LEAVE) return;   // we asked for it
        next_try = ms_now() + (was ? 1000 : 6000);
        if (conn_state == CONN_BUSY)
        {
            switch (d->reason)
            {
            case WIFI_REASON_AUTH_FAIL:
            case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
            case WIFI_REASON_HANDSHAKE_TIMEOUT:
            case WIFI_REASON_MIC_FAILURE:
            {
                conn_state = CONN_WRONG_PASSWORD;
                int i = known_find(want_ssid);
                if (i >= 0 && bad[i] < 250) bad[i]++;
                break;
            }
            case WIFI_REASON_NO_AP_FOUND:
            case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
            case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
            case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
                conn_state = CONN_NOT_FOUND;
                break;
            default:
                conn_state = CONN_FAILED;
            }
            if (fast_try) next_try = ms_now() + 100;         // it moved to another channel, or isn't here: look around now
        }
        else conn_state = CONN_FAILED;
        need_scan = true;
    }
    else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP)
    {
        ip_event_got_ip_t *e = data;
        snprintf(ip_text, sizeof(ip_text), IPSTR, IP2STR(&e->ip_info.ip));
        strlcpy(cur_ssid, want_ssid, sizeof(cur_ssid));
        level = level ? level : 1;
        connected = true;
        conn_state = CONN_OK;
        ESP_LOGI(TAG, "online after %d ms", (int)(ms_now() - conn_started));
    }
}

static void connect_to(const char *ssid, const char *pass, uint8_t ch, bool fast)
{
    if (connected || conn_state == CONN_BUSY)
    {
        esp_wifi_disconnect();
        vTaskDelay(pdMS_TO_TICKS(150));
    }
    connected = false;
    level = 0;
    strlcpy(want_ssid, ssid, sizeof(want_ssid));
    strlcpy(want_pass, pass, sizeof(want_pass));
    wifi_config_t wc = {0};
    memcpy(wc.sta.ssid, want_ssid, strnlen(want_ssid, sizeof(wc.sta.ssid)));
    memcpy(wc.sta.password, want_pass, strnlen(want_pass, sizeof(wc.sta.password)));
    wc.sta.threshold.authmode = pass[0] ? WIFI_AUTH_WEP : WIFI_AUTH_OPEN;   // accept any security
    wc.sta.channel = ch;                                                   // a known channel: only look there (fast)
    wc.sta.scan_method = ch ? WIFI_FAST_SCAN : WIFI_ALL_CHANNEL_SCAN;
    wc.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    wc.sta.pmf_cfg.capable = true;
    fast_try = fast;
    esp_err_t e = esp_wifi_set_config(WIFI_IF_STA, &wc);
    conn_state = CONN_BUSY;
    conn_started = ms_now();
    esp_err_t e2 = esp_wifi_connect();
    if (e != ESP_OK || e2 != ESP_OK) ESP_LOGW(TAG, "connect: %s, %s", esp_err_to_name(e), esp_err_to_name(e2));
}

void net_connect(const char *ssid, const char *pass)
{
    for (int i = 0; i < 80 && !up; i++) vTaskDelay(pdMS_TO_TICKS(100));
    if (!up) { conn_state = CONN_FAILED; return; }
    by_hand = true;
    connect_to(ssid, pass, 0, false);
}

void net_forget(void)
{
    wifi_unremember(connected ? cur_ssid : wifi_known_name(0));
    if (up) esp_wifi_disconnect();
    connected = false;
    conn_state = CONN_IDLE;
    next_try = ms_now() + 5000;
}

static int cmp_rssi(const void *a, const void *b) { return ((const ap_t *)b)->rssi - ((const ap_t *)a)->rssi; }

int net_scan(ap_t *out, int max)
{
    for (int i = 0; i < 80 && !up; i++) vTaskDelay(pdMS_TO_TICKS(100));
    if (!up) return 0;
    for (int i = 0; i < 15 && wifi_known_count() && conn_state == CONN_IDLE; i++) vTaskDelay(pdMS_TO_TICKS(100));   // it starts connecting first
    xSemaphoreTake(scan_lock, portMAX_DELAY);
    for (int i = 0; i < 70 && conn_state == CONN_BUSY && !connected; i++) vTaskDelay(pdMS_TO_TICKS(100));   // it's just connecting: let it
    scanning = true;
    if (!connected && !linked && conn_state == CONN_BUSY)
    {
        // a scan can't run while we're still trying to connect
        esp_wifi_disconnect();
        conn_state = CONN_IDLE;
        vTaskDelay(pdMS_TO_TICKS(600));
    }
    int n = 0;
    for (int tries = 0; tries < 4; tries++)
    {
        uint16_t found = 0;
        wifi_scan_config_t sc = {.scan_type = WIFI_SCAN_TYPE_ACTIVE, .scan_time = {.active = {.min = 100, .max = 220}, .passive = 300}};
        esp_err_t e = esp_wifi_scan_start(&sc, true);
        if (e == ESP_OK && esp_wifi_scan_get_ap_num(&found) == ESP_OK && found) break;
        ESP_LOGW(TAG, "scan %d: %s, %d found", tries + 1, esp_err_to_name(e), found);
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    uint16_t count = 40;
    wifi_ap_record_t *recs = calloc(count, sizeof(wifi_ap_record_t));
    if (recs && esp_wifi_scan_get_ap_records(&count, recs) == ESP_OK)
    {
        for (int i = 0; i < count; i++)
        {
            const char *s = (const char *)recs[i].ssid;
            if (!s[0]) continue;   // hidden network
            int found = -1;
            for (int j = 0; j < n; j++) if (!strcmp(out[j].ssid, s)) found = j;
            if (found >= 0)
            {
                if (recs[i].rssi > out[found].rssi) { out[found].rssi = recs[i].rssi; out[found].ch = recs[i].primary; }
                continue;
            }
            if (n == max) continue;
            strlcpy(out[n].ssid, s, sizeof(out[n].ssid));
            out[n].rssi = recs[i].rssi;
            out[n].secure = recs[i].authmode != WIFI_AUTH_OPEN;
            out[n].ch = recs[i].primary;
            n++;
        }
    }
    else
        esp_wifi_clear_ap_list();
    free(recs);
    qsort(out, n, sizeof(ap_t), cmp_rssi);
    scanning = false;
    xSemaphoreGive(scan_lock);
    return n;
}

// ---------------------------------------------------------------- in the background

static void auto_connect(void)
{
    known_load();
    if (!known_n) return;
    if (!need_scan && bad[0] < 3)
    {
        ESP_LOGI(TAG, "connecting to the last network (channel %d)", known[0].ch);
        static int quick;
        if (++quick >= 3) { need_scan = true; quick = 0; }  // 3 times no answer: look around
        next_try = ms_now() + 1500;
        connect_to(known[0].ssid, known[0].pass, known[0].ch, true);
        return;
    }
    static ap_t aps[24];
    int n = net_scan(aps, 24);
    for (int i = 0; i < n; i++)                           // the strongest network we know
    {
        int k = known_find(aps[i].ssid);
        if (k < 0 || bad[k] >= 3 || connected || conn_state == CONN_BUSY) continue;
        ESP_LOGI(TAG, "known network %d found (%d dBm)", k, aps[i].rssi);
        connect_to(known[k].ssid, known[k].pass, aps[i].ch, false);
        return;
    }
    ESP_LOGI(TAG, "%d networks, none that I know", n);
    need_scan = false;                                    // (and then try the last one again)
    next_try = ms_now() + 4000;
}

#if CONFIG_IDF_TARGET_ESP32P4
// The ESP32-C6 on the board has old factory software. It sends several packets in one go, but doesn't say so when it
// starts; the driver then makes its buffers for one packet (1536 bytes) and throws the big ones away: a WiFi list that
// stays empty, downloads and radio that stop. This is the driver's own function to make the buffers bigger.
void eh_host_bus_sdio_set_rx_staging_target(uint32_t target_size);
#define C6_BUFFER (20 * 1536)           // the C6 can have 20 packets waiting
#endif

static void wlan_task(void *arg)
{
    esp_netif_init();
    esp_event_loop_create_default();
    sta = esp_netif_create_default_wifi_sta();
    esp_netif_set_hostname(sta, "esp-allinone");
    wifi_init_config_t wcfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t e = esp_wifi_init(&wcfg);
    if (e != ESP_OK) { ESP_LOGE(TAG, "the WiFi chip doesn't answer: %s", esp_err_to_name(e)); conn_state = CONN_FAILED; vTaskDelete(NULL); }
#if CONFIG_IDF_TARGET_ESP32P4
    eh_host_bus_sdio_set_rx_staging_target(C6_BUFFER);
#endif
    esp_wifi_set_storage(WIFI_STORAGE_RAM);               // our own list is in NVS "wlan"
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL);
    esp_wifi_set_mode(WIFI_MODE_STA);
    // Europe: the channels 1 to 13 are allowed. Without this the chip only listens on 12 and 13 instead of calling, and a
    // router on channel 13 is often missed.
    wifi_country_t land = {.cc = "BE", .schan = 1, .nchan = 13, .policy = WIFI_COUNTRY_POLICY_MANUAL};
    esp_err_t c1 = esp_wifi_set_country(&land);
    esp_wifi_start();
    vTaskDelay(pdMS_TO_TICKS(100));
    if (c1 != ESP_OK) c1 = esp_wifi_set_country(&land);
    wifi_country_t is = {0};
    esp_wifi_get_country(&is);
    ESP_LOGI(TAG, "channels %d to %d (%.2s, %s)", is.schan, is.schan + is.nchan - 1, is.cc, esp_err_to_name(c1));
    up = true;
    bool was = false, sntp = false;
    int64_t next_rssi = 0;
    int64_t next_mem = ms_now() + 5000;
    while (1)
    {
        int64_t now = ms_now();
        if (now > next_mem)
        {
            next_mem = now + 60000;
            ESP_LOGI(TAG, "fast memory: %d KB free, lowest %d KB", (int)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) / 1024),
                     (int)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) / 1024));
        }
        if (conn_state == CONN_BUSY && now - conn_started > 15000)   // an attempt that never answers
        {
            esp_wifi_disconnect();
            conn_state = CONN_FAILED;
            need_scan = true;
            next_try = now + 1000;
        }
        if (connected && now > next_rssi)
        {
            wifi_ap_record_t ap;
            if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK)
            {
                last_rssi = ap.rssi;
                level = wifi_bars_of(ap.rssi);
                if (!was) remember(want_ssid, want_pass, ap.primary);   // it works: on top of the list
            }
            else if (!was) remember(want_ssid, want_pass, 0);
            next_rssi = now + 2000;
        }
        if (connected && !was)
        {
            by_hand = false;
            if (!sntp)
            {
                esp_sntp_config_t sc = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
                esp_netif_sntp_init(&sc);
                sntp = true;
            }
            if (on_connect) on_connect();
        }
        if (!connected) next_rssi = 0;
        was = connected;
        if (!connected && !scanning && conn_state != CONN_BUSY && now > next_try)
        {
            next_try = now + 8000;
            if (by_hand) { by_hand = false; next_try = now + 12000; }   // you just tried a network yourself: give you a moment
            else auto_connect();
        }
        vTaskDelay(pdMS_TO_TICKS(150));
    }
}

void wlan_start(void)
{
    if (started || !sys_on(SYS_WIFI)) return;             // (WiFi can be switched off in Settings)
    started = true;
    scan_lock = xSemaphoreCreateMutex();
    xTaskCreatePinnedToCore(wlan_task, "wlan", 6144, NULL, 4, NULL, 0);
}
