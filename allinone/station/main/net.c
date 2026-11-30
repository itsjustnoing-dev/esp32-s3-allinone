// WiFi (scan, connect, reconnect to the saved network), internet time (SNTP) and the weather
// from Open-Meteo (free, no account needed): https://open-meteo.com
#include "station.h"
#include "syscfg.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <sys/time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "cJSON.h"

static const char *TAG = "net";

static esp_netif_t *sta;
static volatile bool connected, scanning, sntp_on;
static char cur_ssid[33], want_ssid[33], want_pass[65];
static char ip_text[20];
static volatile conn_state_t conn_state = CONN_IDLE;
static volatile int64_t conn_started, next_retry;

// Fast reconnect: the channel of the saved network is remembered (NVS "net"/"ch"), so the next connect
// goes straight to that channel instead of searching all 13 (saves 1-2 seconds).
#include "nvs.h"
static uint8_t fast_ch;
static bool fast_try;

static void fast_ch_save(uint8_t ch)
{
    nvs_handle_t h;
    if (nvs_open("net", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "ch", ch);
    nvs_commit(h);
    nvs_close(h);
    fast_ch = ch;
}

static SemaphoreHandle_t wx_lock;
static weather_t wx;
static volatile bool wx_request, wx_busy, wx_failed;

// ---------------------------------------------------------------- WiFi events

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED)
    {
        wifi_event_sta_disconnected_t *d = data;
        bool was = connected;
        connected = false;
        ESP_LOGI(TAG, "Disconnected, reason %d", d->reason);
        if (d->reason == WIFI_REASON_ASSOC_LEAVE) return;   // we asked for it
        if (conn_state == CONN_BUSY)
        {
            switch (d->reason)
            {
            case WIFI_REASON_AUTH_FAIL:
            case WIFI_REASON_AUTH_EXPIRE:
            case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
            case WIFI_REASON_HANDSHAKE_TIMEOUT:
            case WIFI_REASON_MIC_FAILURE:
                conn_state = CONN_WRONG_PASSWORD;
                break;
            case WIFI_REASON_NO_AP_FOUND:
                if (fast_try)
                {
                    // the network moved to another channel: forget it and search everywhere, right away
                    fast_ch_save(0);
                    conn_state = CONN_FAILED;
                    next_retry = esp_timer_get_time() + 300000;
                    return;
                }
                conn_state = CONN_NOT_FOUND;
                break;
            case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
            case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
            case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
                conn_state = CONN_NOT_FOUND;
                break;
            default:
                conn_state = CONN_FAILED;
            }
        }
        next_retry = esp_timer_get_time() + (was ? 2000000 : 10000000);
    }
    else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP)
    {
        ip_event_got_ip_t *e = data;
        snprintf(ip_text, sizeof(ip_text), IPSTR, IP2STR(&e->ip_info.ip));
        strlcpy(cur_ssid, want_ssid, sizeof(cur_ssid));
        connected = true;
        conn_state = CONN_OK;
        wx_request = true;
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK && ap.primary != fast_ch) fast_ch_save(ap.primary);
        ESP_LOGI(TAG, "Connected to %s, IP %s", cur_ssid, ip_text);
    }
}

void net_connect(const char *ssid, const char *pass)
{
    if (connected || conn_state == CONN_BUSY)
    {
        esp_wifi_disconnect();
        vTaskDelay(pdMS_TO_TICKS(150));
    }
    connected = false;
    strlcpy(want_ssid, ssid, sizeof(want_ssid));
    strlcpy(want_pass, pass, sizeof(want_pass));
    wifi_config_t wc = {0};
    strlcpy((char *)wc.sta.ssid, ssid, sizeof(wc.sta.ssid));
    strlcpy((char *)wc.sta.password, pass, sizeof(wc.sta.password));
    wc.sta.threshold.authmode = pass[0] ? WIFI_AUTH_WEP : WIFI_AUTH_OPEN;   // accept any security
    // the saved network on its remembered channel: only look there (fast)
    char saved[33], sp[65];
    fast_try = fast_ch && wifi_file_load(saved, sizeof(saved), sp, sizeof(sp)) && strcmp(saved, ssid) == 0;
    wc.sta.channel = fast_try ? fast_ch : 0;
    wc.sta.scan_method = fast_try ? WIFI_FAST_SCAN : WIFI_ALL_CHANNEL_SCAN;
    wc.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    wc.sta.pmf_cfg.capable = true;
    esp_wifi_set_config(WIFI_IF_STA, &wc);
    conn_state = CONN_BUSY;
    conn_started = esp_timer_get_time();
    esp_wifi_connect();
}

conn_state_t net_conn_state(void) { return conn_state; }
bool net_connected(void) { return connected; }
const char *net_ssid(void) { return connected ? cur_ssid : ""; }
const char *net_ip(void) { return connected ? ip_text : ""; }

int net_rssi(void)
{
    wifi_ap_record_t ap;
    if (!connected || esp_wifi_sta_get_ap_info(&ap) != ESP_OK) return -100;
    return ap.rssi;
}

void net_forget(void)
{
    wifi_file_delete();
    want_ssid[0] = 0;
    esp_wifi_disconnect();
    connected = false;
    conn_state = CONN_IDLE;
}

static int cmp_rssi(const void *a, const void *b) { return ((const ap_t *)b)->rssi - ((const ap_t *)a)->rssi; }

int net_scan(ap_t *out, int max)
{
    scanning = true;
    if (!connected && conn_state == CONN_BUSY)
    {
        // a scan can't run while we're still trying to connect
        esp_wifi_disconnect();
        conn_state = CONN_IDLE;
        vTaskDelay(pdMS_TO_TICKS(200));
    }
    int n = 0;
    for (int tries = 0; tries < 3; tries++)
    {
        if (esp_wifi_scan_start(NULL, true) == ESP_OK) break;
        vTaskDelay(pdMS_TO_TICKS(400));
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
            if (found >= 0) { if (recs[i].rssi > out[found].rssi) out[found].rssi = recs[i].rssi; continue; }
            if (n == max) continue;
            strlcpy(out[n].ssid, s, sizeof(out[n].ssid));
            out[n].rssi = recs[i].rssi;
            out[n].secure = recs[i].authmode != WIFI_AUTH_OPEN;
            n++;
        }
    }
    else
        esp_wifi_clear_ap_list();
    free(recs);
    qsort(out, n, sizeof(ap_t), cmp_rssi);
    scanning = false;
    next_retry = esp_timer_get_time() + 3000000;
    return n;
}

bool time_valid(void) { return time(NULL) > 1700000000; }

// ---------------------------------------------------------------- weather

bool net_ready(void) { return sta != NULL; }

bool weather_get(weather_t *out)
{
    if (!wx_lock) { out->valid = false; return false; }
    xSemaphoreTake(wx_lock, portMAX_DELAY);
    *out = wx;
    xSemaphoreGive(wx_lock);
    return out->valid;
}

void weather_refresh(void)
{
    wx_request = true;
}

bool weather_busy(void) { return wx_busy; }
bool weather_failed(void) { return wx_failed; }

static float num(cJSON *o, const char *k)
{
    cJSON *v = cJSON_GetObjectItem(o, k);
    return cJSON_IsNumber(v) ? (float)v->valuedouble : 0;
}

static bool parse_weather(const char *json, weather_t *w)
{
    cJSON *root = cJSON_Parse(json);
    if (!root) return false;
    bool ok = false;
    cJSON *cur = cJSON_GetObjectItem(root, "current");
    cJSON *daily = cJSON_GetObjectItem(root, "daily");
    if (cur && daily)
    {
        memset(w, 0, sizeof(*w));
        w->temp = num(cur, "temperature_2m");
        w->feels = num(cur, "apparent_temperature");
        w->hum = (int)num(cur, "relative_humidity_2m");
        w->wind = num(cur, "wind_speed_10m");
        w->code = (int)num(cur, "weather_code");
        w->is_day = num(cur, "is_day") > 0.5f;
        cJSON *t = cJSON_GetObjectItem(daily, "time"), *c = cJSON_GetObjectItem(daily, "weather_code"),
              *hi = cJSON_GetObjectItem(daily, "temperature_2m_max"), *lo = cJSON_GetObjectItem(daily, "temperature_2m_min"),
              *rain = cJSON_GetObjectItem(daily, "precipitation_probability_max");
        int n = cJSON_GetArraySize(t);
        if (n > WX_DAYS) n = WX_DAYS;
        for (int i = 0; i < n; i++)
        {
            cJSON *ti = cJSON_GetArrayItem(t, i), *ci = cJSON_GetArrayItem(c, i), *hii = cJSON_GetArrayItem(hi, i),
                  *loi = cJSON_GetArrayItem(lo, i), *ri = cJSON_GetArrayItem(rain, i);
            if (cJSON_IsString(ti)) strlcpy(w->date[i], ti->valuestring, sizeof(w->date[i]));
            w->dcode[i] = cJSON_IsNumber(ci) ? ci->valueint : 0;
            w->tmax[i] = cJSON_IsNumber(hii) ? (float)hii->valuedouble : 0;
            w->tmin[i] = cJSON_IsNumber(loi) ? (float)loi->valuedouble : 0;
            w->rain[i] = cJSON_IsNumber(ri) ? ri->valueint : -1;
        }
        w->days = n;
        w->valid = n > 0;
        ok = w->valid;

        // No internet time yet? Take the clock from the weather answer ("2026-11-23T14:15", local time).
        cJSON *ct = cJSON_GetObjectItem(cur, "time");
        cJSON *off = cJSON_GetObjectItem(root, "utc_offset_seconds");
        int Y, M, D, h, m;
        if (!time_valid() && cJSON_IsString(ct) && cJSON_IsNumber(off) &&
            sscanf(ct->valuestring, "%d-%d-%dT%d:%d", &Y, &M, &D, &h, &m) == 5)
        {
            // days since 1970 for a calendar date (works for any year after 1970)
            int y = Y - (M <= 2);
            int era = y / 400, yoe = y - era * 400;
            int doy = (153 * (M + (M > 2 ? -3 : 9)) + 2) / 5 + D - 1;
            int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
            long days = era * 146097L + doe - 719468L;
            struct timeval tv = {.tv_sec = days * 86400L + h * 3600 + m * 60 - off->valueint};
            settimeofday(&tv, NULL);
        }
    }
    cJSON_Delete(root);
    return ok;
}

static bool fetch_weather(void)
{
    const country_t *c = country_current();
    char url[420];
    snprintf(url, sizeof(url),
             "https://api.open-meteo.com/v1/forecast?latitude=%.2f&longitude=%.2f"
             "&current=temperature_2m,relative_humidity_2m,apparent_temperature,is_day,weather_code,wind_speed_10m"
             "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max"
             "&timezone=auto&forecast_days=%d",
             c->lat, c->lon, WX_DAYS);
    esp_http_client_config_t hc = {
        .url = url, .crt_bundle_attach = esp_crt_bundle_attach, .timeout_ms = 12000, .buffer_size = 2048,
    };
    esp_http_client_handle_t h = esp_http_client_init(&hc);
    if (!h) return false;
    bool ok = false;
    const int cap = 24 * 1024;
    char *buf = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
    if (buf && esp_http_client_open(h, 0) == ESP_OK)
    {
        esp_http_client_fetch_headers(h);
        int status = esp_http_client_get_status_code(h);
        int len = 0, n;
        while (len < cap - 1 && (n = esp_http_client_read(h, buf + len, cap - 1 - len)) > 0) len += n;
        buf[len] = 0;
        ESP_LOGI(TAG, "Weather: HTTP %d, %d bytes", status, len);
        if (status == 200)
        {
            weather_t w;
            if (parse_weather(buf, &w))
            {
                w.fetched_ms = esp_timer_get_time() / 1000;
                xSemaphoreTake(wx_lock, portMAX_DELAY);
                wx = w;
                xSemaphoreGive(wx_lock);
                ok = true;
            }
        }
        esp_http_client_close(h);
    }
    esp_http_client_cleanup(h);
    free(buf);
    return ok;
}

// ---------------------------------------------------------------- background task

static void net_task(void *arg)
{
    char saved_ssid[33], saved_pass[65];
    int64_t last_try_ms = -1000000;
    const char *last_country = NULL;
    while (1)
    {
        int64_t now = esp_timer_get_time();
        // an attempt that never answers
        if (conn_state == CONN_BUSY && now - conn_started > 20000000)
        {
            esp_wifi_disconnect();
            conn_state = CONN_FAILED;
        }
        // not connected: keep trying the saved network (wifi.txt)
        if (!connected && !scanning && conn_state != CONN_BUSY && now > next_retry &&
            wifi_file_load(saved_ssid, sizeof(saved_ssid), saved_pass, sizeof(saved_pass)))
        {
            ESP_LOGI(TAG, "Connecting to the saved network %s", saved_ssid);
            net_connect(saved_ssid, saved_pass);
            next_retry = now + 25000000;
        }
        if (connected)
        {
            if (!sntp_on)
            {
                esp_sntp_config_t sc = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
                esp_netif_sntp_init(&sc);
                sntp_on = true;
            }
            int64_t ms = now / 1000;
            // a new country was picked: the old weather is for the wrong place
            if (last_country != country_current()->name)
            {
                if (last_country) { xSemaphoreTake(wx_lock, portMAX_DELAY); wx.valid = false; xSemaphoreGive(wx_lock); }
                last_country = country_current()->name;
                wx_request = true;
            }
            bool stale = !wx.valid ? ms - last_try_ms > 30000 : ms - wx.fetched_ms > 15 * 60 * 1000;
            if (wx_request || stale)
            {
                wx_request = false;
                wx_busy = true;
                last_try_ms = ms;
                wx_failed = !fetch_weather();
                wx_busy = false;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(300));
    }
}

void net_init(void)
{
    wx_lock = xSemaphoreCreateMutex();
    nvs_handle_t nh;
    if (nvs_open("net", NVS_READONLY, &nh) == ESP_OK) { nvs_get_u8(nh, "ch", &fast_ch); nvs_close(nh); }
    esp_netif_init();
    esp_event_loop_create_default();
    sta = esp_netif_create_default_wifi_sta();
    esp_netif_set_hostname(sta, "weather-station");
    wifi_init_config_t wcfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_wifi_init(&wcfg);
    esp_wifi_set_storage(WIFI_STORAGE_RAM);   // the WiFi details live in wifi.txt instead
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL);
    esp_wifi_set_mode(WIFI_MODE_STA);
    if (!sys_on(SYS_WIFI)) return;   // WiFi switched off in Settings
    esp_wifi_start();
    xTaskCreatePinnedToCore(net_task, "net", 12 * 1024, NULL, 4, NULL, 0);
}
