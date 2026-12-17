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
#include "webui.h"

static const char *TAG = "net";

static SemaphoreHandle_t wx_lock;
static weather_t wx;
static volatile bool wx_request, wx_busy, wx_failed;

bool time_valid(void) { return time(NULL) > 1700000000; }

// ---------------------------------------------------------------- weather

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

static int minutes_of(cJSON *t)          // "2026-12-17T08:41" -> 521
{
    int h, m;
    return cJSON_IsString(t) && sscanf(t->valuestring, "%*d-%*d-%*dT%d:%d", &h, &m) == 2 ? h * 60 + m : -1;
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
        w->gusts = num(cur, "wind_gusts_10m");
        w->wind_dir = (int)num(cur, "wind_direction_10m");
        w->pressure = num(cur, "surface_pressure");
        w->rain_mm = num(cur, "precipitation");
        w->cloud = (int)num(cur, "cloud_cover");
        w->aqi = -1;
        cJSON *hr = cJSON_GetObjectItem(root, "hourly");
        cJSON *ht = cJSON_GetObjectItem(hr, "time"), *hT = cJSON_GetObjectItem(hr, "temperature_2m"), *hc = cJSON_GetObjectItem(hr, "weather_code"),
              *hp = cJSON_GetObjectItem(hr, "precipitation_probability"), *hd = cJSON_GetObjectItem(hr, "is_day");
        w->hours = cJSON_GetArraySize(ht);
        if (w->hours > WX_HOURS) w->hours = WX_HOURS;
        for (int i = 0; i < w->hours; i++)
        {
            cJSON *a = cJSON_GetArrayItem(hT, i), *b = cJSON_GetArrayItem(hc, i), *p = cJSON_GetArrayItem(hp, i), *d = cJSON_GetArrayItem(hd, i);
            if (!i && cJSON_IsString(cJSON_GetArrayItem(ht, 0))) sscanf(cJSON_GetArrayItem(ht, 0)->valuestring, "%*d-%*d-%*dT%d", &w->h0);
            w->htemp[i] = cJSON_IsNumber(a) ? (float)a->valuedouble : 0;
            w->hcode[i] = cJSON_IsNumber(b) ? b->valueint : 0;
            w->hrain[i] = cJSON_IsNumber(p) ? p->valueint : 0;
            w->hday[i] = cJSON_IsNumber(d) ? d->valueint : 1;
        }
        w->is_day = num(cur, "is_day") > 0.5f;
        cJSON *t = cJSON_GetObjectItem(daily, "time"), *c = cJSON_GetObjectItem(daily, "weather_code"),
              *hi = cJSON_GetObjectItem(daily, "temperature_2m_max"), *lo = cJSON_GetObjectItem(daily, "temperature_2m_min"),
              *rain = cJSON_GetObjectItem(daily, "precipitation_probability_max"), *uv = cJSON_GetObjectItem(daily, "uv_index_max"),
              *up = cJSON_GetObjectItem(daily, "sunrise"), *dn = cJSON_GetObjectItem(daily, "sunset");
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
            cJSON *u = cJSON_GetArrayItem(uv, i);
            w->uv[i] = cJSON_IsNumber(u) ? (float)u->valuedouble : 0;
            w->sunrise[i] = minutes_of(cJSON_GetArrayItem(up, i));
            w->sunset[i] = minutes_of(cJSON_GetArrayItem(dn, i));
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

char *net_fetch(const char *url, int cap)
{
    esp_http_client_config_t hc = {
        .url = url, .crt_bundle_attach = esp_crt_bundle_attach, .timeout_ms = 12000, .buffer_size = 2048, .buffer_size_tx = 1024,
        .user_agent = "esp-allinone/1.0",
    };
    esp_http_client_handle_t h = esp_http_client_init(&hc);
    if (!h) return NULL;
    char *buf = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
    int status = 0, len = 0, n;
    if (buf && esp_http_client_open(h, 0) == ESP_OK)
    {
        esp_http_client_fetch_headers(h);
        status = esp_http_client_get_status_code(h);
        while (len < cap - 1 && (n = esp_http_client_read(h, buf + len, cap - 1 - len)) > 0) len += n;
        buf[len] = 0;
        esp_http_client_close(h);
    }
    esp_http_client_cleanup(h);
    ESP_LOGI(TAG, "HTTP %d, %d bytes", status, len);
    if (status == 200 && len) return buf;
    free(buf);
    return NULL;
}

static bool fetch_weather(void)
{
    char url[900];
    snprintf(url, sizeof(url),
             "https://api.open-meteo.com/v1/forecast?latitude=%.2f&longitude=%.2f"
             "&current=temperature_2m,relative_humidity_2m,apparent_temperature,is_day,weather_code,wind_speed_10m,"
             "wind_gusts_10m,wind_direction_10m,surface_pressure,precipitation,cloud_cover"
             "&hourly=temperature_2m,weather_code,precipitation_probability,is_day&forecast_hours=%d"
             "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max,sunrise,sunset,uv_index_max"
             "&timezone=auto&forecast_days=%d",
             cfg.lat, cfg.lon, WX_HOURS, WX_DAYS);
    char *buf = net_fetch(url, 32 * 1024);
    weather_t w;
    bool ok = buf && parse_weather(buf, &w);
    free(buf);
    if (!ok) return false;
    w.fetched_ms = esp_timer_get_time() / 1000;
    xSemaphoreTake(wx_lock, portMAX_DELAY);
    if (wx.valid) w.aqi = wx.aqi;
    wx = w;
    xSemaphoreGive(wx_lock);
    // the air: another server of the same people. No answer = the page just doesn't show it
    snprintf(url, sizeof(url), "https://air-quality-api.open-meteo.com/v1/air-quality?latitude=%.2f&longitude=%.2f&current=european_aqi", cfg.lat, cfg.lon);
    if ((buf = net_fetch(url, 4096)))
    {
        cJSON *root = cJSON_Parse(buf), *v = cJSON_GetObjectItem(cJSON_GetObjectItem(root, "current"), "european_aqi");
        xSemaphoreTake(wx_lock, portMAX_DELAY);
        wx.aqi = cJSON_IsNumber(v) ? v->valueint : -1;
        xSemaphoreGive(wx_lock);
        cJSON_Delete(root);
        free(buf);
    }
    return true;
}

int place_search(const char *text, place_t *out, int max)
{
    char url[300];
    int o = snprintf(url, sizeof(url), "https://geocoding-api.open-meteo.com/v1/search?count=%d&language=en&format=json&name=", max);
    for (const unsigned char *p = (const unsigned char *)text; *p && o < (int)sizeof(url) - 4; p++)
    {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9')) url[o++] = *p;
        else o += sprintf(url + o, "%%%02X", *p);
    }
    url[o] = 0;
    char *buf = net_fetch(url, 24 * 1024);
    if (!buf) return -1;
    cJSON *root = cJSON_Parse(buf), *list = cJSON_GetObjectItem(root, "results"), *it;
    int n = 0;
    cJSON_ArrayForEach(it, list)
    {
        cJSON *nm = cJSON_GetObjectItem(it, "name"), *ct = cJSON_GetObjectItem(it, "country"), *ad = cJSON_GetObjectItem(it, "admin1");
        if (n == max || !cJSON_IsString(nm)) continue;
        place_t *p = &out[n++];
        strlcpy(p->name, nm->valuestring, sizeof(p->name));
        snprintf(p->where, sizeof(p->where), "%s%s%s", cJSON_IsString(ad) ? ad->valuestring : "", cJSON_IsString(ad) ? ", " : "",
                 cJSON_IsString(ct) ? ct->valuestring : "");
        p->lat = num(it, "latitude");
        p->lon = num(it, "longitude");
    }
    cJSON_Delete(root);
    free(buf);
    return n;
}

// ---------------------------------------------------------------- background task

static void online(void) { wx_request = true; }

static void net_task(void *arg)
{
    int64_t last_try_ms = -1000000;
    char last_place[48] = "";
    while (1)
    {
        if (net_connected())
        {
            int64_t ms = esp_timer_get_time() / 1000;
            char place[48];
            snprintf(place, sizeof(place), "%.2f,%.2f", cfg.lat, cfg.lon);
            if (strcmp(place, last_place))            // another place was picked: the old weather is wrong
            {
                if (last_place[0]) { xSemaphoreTake(wx_lock, portMAX_DELAY); wx.valid = false; xSemaphoreGive(wx_lock); }
                strlcpy(last_place, place, sizeof(last_place));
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

static void *psram_malloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); }

// weather = also keep the weather up to date (only the Weather Station needs that)
void net_init(bool weather)
{
    wx_lock = xSemaphoreCreateMutex();
    cJSON_Hooks hk = {.malloc_fn = psram_malloc, .free_fn = free};   // (a list of radio stations is big: not in the fast memory)
    cJSON_InitHooks(&hk);
    wlan_on_connect(online);
    wlan_start();
    webui_init();
    if (weather && net_ready()) xTaskCreatePinnedToCore(net_task, "net", 12 * 1024, NULL, 4, NULL, 0);
}
