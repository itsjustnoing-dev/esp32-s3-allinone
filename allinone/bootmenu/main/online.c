// What the home screen does with the WiFi: see online.h. The weather comes from Open-Meteo, for the place you chose in
// the Weather app (it writes "lat lon fahrenheit town" in NVS "wx"/"place").
#include "online.h"
#include "board.h"
#include "wlan.h"
#include "webui.h"
#include "lcd.h"
#include "gfx.h"
#include "theme.h"
#include "input.h"
#include "touch.h"
#include "syscfg.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_http_client.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "nvs.h"
#include "qrcode.h"

// also saved in NVS: after a restart (you come back from an app) the card is there at once
static home_wx_t wx;

static void place(float *lat, float *lon, int *f, char *town, int len)
{
    char p[60] = "";
    size_t l = sizeof(p);
    nvs_handle_t h;
    *lat = 50.85f; *lon = 4.35f; *f = 0;
    strlcpy(town, "Brussels", len);
    if (nvs_open("wx", NVS_READONLY, &h) != ESP_OK) return;
    float a, b;
    int c, at = 0;
    if (nvs_get_str(h, "place", p, &l) == ESP_OK && sscanf(p, "%f %f %d %n", &a, &b, &c, &at) == 3 && at)
    {
        *lat = a; *lon = b; *f = c;
        strlcpy(town, p + at, len);
    }
    nvs_close(h);
}

static float number(const char *json, const char *key, float def)
{
    const char *c = strstr(json, "\"current\":");
    char k[40];
    snprintf(k, sizeof(k), "\"%s\":", key);
    const char *p = c ? strstr(c, k) : NULL;
    return p ? strtof(p + strlen(k), NULL) : def;
}

static bool fetch(void)
{
    home_wx_t w = {0};
    float lat, lon;
    int f;
    place(&lat, &lon, &f, w.town, sizeof(w.town));
    char url[220];
    snprintf(url, sizeof(url), "http://api.open-meteo.com/v1/forecast?latitude=%.2f&longitude=%.2f&current=temperature_2m,weather_code,is_day&timezone=auto", lat, lon);
    esp_http_client_config_t hc = {.url = url, .timeout_ms = 8000, .user_agent = "esp-allinone/1.0"};
    esp_http_client_handle_t h = esp_http_client_init(&hc);
    if (!h) return false;
    static char buf[1500];
    int len = 0, n, status = 0;
    if (esp_http_client_open(h, 0) == ESP_OK)
    {
        esp_http_client_fetch_headers(h);
        status = esp_http_client_get_status_code(h);
        while (len < (int)sizeof(buf) - 1 && (n = esp_http_client_read(h, buf + len, sizeof(buf) - 1 - len)) > 0) len += n;
        esp_http_client_close(h);
    }
    esp_http_client_cleanup(h);
    buf[len] = 0;
    if (status != 200 || !strstr(buf, "temperature_2m")) return false;
    w.temp = number(buf, "temperature_2m", 0);
    w.code = (int)number(buf, "weather_code", 0);
    w.day = number(buf, "is_day", 1) > 0.5f;
    w.fahrenheit = f;
    w.ok = true;
    bool same = wx.ok && wx.temp == w.temp && wx.code == w.code && wx.day == w.day && wx.fahrenheit == w.fahrenheit && !strcmp(wx.town, w.town);
    wx = w;
    nvs_handle_t nv;
    if (!same && nvs_open("wx", NVS_READWRITE, &nv) == ESP_OK) { nvs_set_blob(nv, "last", &wx, sizeof(wx)); nvs_commit(nv); nvs_close(nv); }
    return true;
}

bool home_weather(home_wx_t *w) { *w = wx; return wx.ok; }

static void online_task(void *arg)
{
    int64_t next = 0;
    while (1)
    {
        vTaskDelay(pdMS_TO_TICKS(500));
        int64_t t = esp_timer_get_time() / 1000000;
        if (net_connected() && t >= next) next = t + (fetch() ? 15 * 60 : 30);
    }
}

void online_start(void)
{
    nvs_handle_t n;
    size_t len = sizeof(wx);
    if (nvs_open("wx", NVS_READONLY, &n) == ESP_OK)
    {
        if (nvs_get_blob(n, "last", &wx, &len) != ESP_OK || len != sizeof(wx)) memset(&wx, 0, sizeof(wx));
        nvs_close(n);
    }
    wx.town[sizeof(wx.town) - 1] = 0;
    wlan_start();
    webui_init();
    if (net_ready()) xTaskCreatePinnedToCore(online_task, "online", 6144, NULL, 2, NULL, 0);
}

// ------------------------------------------------------------------ Phone Remote

static uint8_t qr[45][45];
static int qr_n;
static void qr_keep(esp_qrcode_handle_t q)
{
    qr_n = esp_qrcode_get_size(q);
    if (qr_n > 45) qr_n = 45;
    for (int y = 0; y < qr_n; y++)
        for (int x = 0; x < qr_n; x++) qr[y][x] = esp_qrcode_get_module(q, x, y);
}

void remote_screen(uint16_t acc)
{
    extern const font_t font_small, font_normal, font_bold, font_bold_s;
    char made[64] = "";
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        char t[64];
        gfx_clear(th.bg);
        gfx_rect(0, 0, SCREEN_W, 22, th.bar);
        gfx_text(8, 4, "<  Remote", &font_bold_s, acc, 0);
        wifi_icon(SCREEN_W - 26, 3, net_level(), net_conn_state() == CONN_BUSY, th.bright, th.dim);
        if (!sys_on(SYS_WEBUI) || !net_ready())
        {
            gfx_text_center(SCREEN_W / 2, 90, "It's switched off", &font_bold, HEX(0xFFB454));
            gfx_text_center(SCREEN_W / 2, 116, "Settings > Phone & WiFi (then restart)", &font_small, th.text);
        }
        else if (!webui_running())
        {
            gfx_text_center(SCREEN_W / 2, 90, net_connected() ? "Starting..." : "Waiting for WiFi...", &font_bold, th.bright);
            gfx_text_center(SCREEN_W / 2, 116, "Tap the WiFi sign on the home screen to connect", &font_small, th.text);
        }
        else
        {
            snprintf(t, sizeof(t), "http://%s/?p=%s", net_ip(), webui_code());
            if (strcmp(t, made))
            {
                esp_qrcode_config_t qc = ESP_QRCODE_CONFIG_DEFAULT();
                qc.display_func = qr_keep;
                qc.max_qrcode_version = 4;
                qc.qrcode_ecc_level = ESP_QRCODE_ECC_LOW;
                if (esp_qrcode_generate(&qc, t) == ESP_OK) strlcpy(made, t, sizeof(made));
            }
            int px = qr_n ? 134 / (qr_n + 4) : 1, sz = (qr_n + 4) * px, qx = 10, qy = 34;
            gfx_round_rect(qx, qy, sz, sz, 6, HEX(0xFFFFFF));
            for (int y = 0; y < qr_n; y++)
                for (int x = 0; x < qr_n; x++) if (qr[y][x]) gfx_rect(qx + (x + 2) * px, qy + (y + 2) * px, px, px, HEX(0x000000));
            gfx_text_center(qx + sz / 2, qy + sz + 6, "Scan with your phone", &font_small, th.dim);
            int x = 156;
            gfx_text(x, 34, "Your phone or computer", &font_small, th.text, 0);
            gfx_text(x, 48, "in the same WiFi shows this", &font_small, th.text, 0);
            gfx_text(x, 62, "screen: tap it, use the keys", &font_small, th.text, 0);
            gfx_text(x, 76, "or send files.", &font_small, th.text, 0);
            gfx_round_rect(x - 4, 98, 162, 28, 9, th.card);
            gfx_text(x + 4, 103, net_ip(), &font_bold, acc, 150);
            gfx_text(x, 138, "Code", &font_normal, th.dim, 0);
            gfx_text_big(x + 46, 130, webui_code(), &font_bold, HEX(0xFFD45A), 2);
            int v = webui_viewers();
            if (v >= 0 && v < 5) { gfx_circle(x + 5, 172, 4, HEX(0x55DB9A)); gfx_text(x + 14, 165, "Somebody is watching", &font_small, HEX(0x55DB9A), 0); }
            gfx_text_center(SCREEN_W / 2, 192, "Only give the code to people you trust:", &font_small, th.text);
            gfx_text_center(SCREEN_W / 2, 206, "with it they can also delete files.", &font_small, th.text);
        }
        gfx_rect(0, 222, SCREEN_W, 18, th.bar);
        gfx_text_center(SCREEN_W / 2, 224, "D = a new code    B = back", &font_small, th.text);
        lcd_flush();
        for (int i = 0; i < 20; i++)
        {
            input_event_t ev = input_poll();
            if (ev == EV_STOP || ev == EV_EXIT || (touch_tap(&tx, &ty) && ty < 26)) return;
            if (ev == EV_OPTION) { webui_new_code(); break; }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
}
