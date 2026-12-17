// Settings and WiFi details are text files on the ESP's own flash (SPIFFS, mounted at /flash):
//   /flash/config.txt   country: Belgium / units: C / clock: 24h
//   /flash/wifi.txt     ssid: MyWifi / password: secret
#include "station.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <strings.h>
#include <time.h>
#include "esp_spiffs.h"
#include "nvs.h"
#include "esp_log.h"

static const char *TAG = "config";
#define CONFIG_FILE "/flash/config.txt"
#define WIFI_FILE   "/flash/wifi.txt"

#define CET "CET-1CEST,M3.5.0,M10.5.0/3"
#define EET "EET-2EEST,M3.5.0/3,M10.5.0/4"

// The weather is taken at the capital city.
const country_t countries[] = {
    {"Argentina", "Buenos Aires", -34.60f, -58.38f, "<-03>3"},
    {"Australia", "Canberra", -35.28f, 149.13f, "AEST-10AEDT,M10.1.0,M4.1.0/3"},
    {"Austria", "Vienna", 48.21f, 16.37f, CET},
    {"Belgium", "Brussels", 50.85f, 4.35f, CET},
    {"Brazil", "Brasilia", -15.79f, -47.88f, "<-03>3"},
    {"Canada", "Ottawa", 45.42f, -75.70f, "EST5EDT,M3.2.0,M11.1.0"},
    {"China", "Beijing", 39.90f, 116.40f, "CST-8"},
    {"Congo (DRC)", "Kinshasa", -4.44f, 15.27f, "WAT-1"},
    {"Croatia", "Zagreb", 45.81f, 15.98f, CET},
    {"Czechia", "Prague", 50.08f, 14.44f, CET},
    {"Denmark", "Copenhagen", 55.68f, 12.57f, CET},
    {"Egypt", "Cairo", 30.04f, 31.24f, "EET-2EEST,M4.5.5/0,M10.5.4/24"},
    {"Finland", "Helsinki", 60.17f, 24.94f, EET},
    {"France", "Paris", 48.86f, 2.35f, CET},
    {"Germany", "Berlin", 52.52f, 13.40f, CET},
    {"Greece", "Athens", 37.98f, 23.73f, EET},
    {"Hungary", "Budapest", 47.50f, 19.04f, CET},
    {"Iceland", "Reykjavik", 64.15f, -21.94f, "GMT0"},
    {"India", "New Delhi", 28.61f, 77.21f, "IST-5:30"},
    {"Indonesia", "Jakarta", -6.21f, 106.85f, "WIB-7"},
    {"Ireland", "Dublin", 53.35f, -6.26f, "GMT0IST,M3.5.0/1,M10.5.0"},
    {"Italy", "Rome", 41.90f, 12.50f, CET},
    {"Japan", "Tokyo", 35.68f, 139.69f, "JST-9"},
    {"Kenya", "Nairobi", -1.29f, 36.82f, "EAT-3"},
    {"Luxembourg", "Luxembourg", 49.61f, 6.13f, CET},
    {"Mexico", "Mexico City", 19.43f, -99.13f, "CST6"},
    {"Morocco", "Rabat", 34.02f, -6.84f, "<+01>-1"},
    {"Netherlands", "Amsterdam", 52.37f, 4.90f, CET},
    {"New Zealand", "Wellington", -41.29f, 174.78f, "NZST-12NZDT,M9.5.0,M4.1.0/3"},
    {"Nigeria", "Abuja", 9.08f, 7.40f, "WAT-1"},
    {"Norway", "Oslo", 59.91f, 10.75f, CET},
    {"Poland", "Warsaw", 52.23f, 21.01f, CET},
    {"Portugal", "Lisbon", 38.72f, -9.14f, "WET0WEST,M3.5.0/1,M10.5.0"},
    {"Romania", "Bucharest", 44.43f, 26.10f, EET},
    {"Russia", "Moscow", 55.76f, 37.62f, "MSK-3"},
    {"Saudi Arabia", "Riyadh", 24.71f, 46.68f, "<+03>-3"},
    {"South Africa", "Pretoria", -25.75f, 28.19f, "SAST-2"},
    {"South Korea", "Seoul", 37.57f, 126.98f, "KST-9"},
    {"Spain", "Madrid", 40.42f, -3.70f, CET},
    {"Sweden", "Stockholm", 59.33f, 18.07f, CET},
    {"Switzerland", "Bern", 46.95f, 7.45f, CET},
    {"Thailand", "Bangkok", 13.76f, 100.50f, "<+07>-7"},
    {"Turkey", "Ankara", 39.93f, 32.86f, "<+03>-3"},
    {"Ukraine", "Kyiv", 50.45f, 30.52f, EET},
    {"United Arab Emirates", "Abu Dhabi", 24.45f, 54.38f, "<+04>-4"},
    {"United Kingdom", "London", 51.51f, -0.13f, "GMT0BST,M3.5.0/1,M10.5.0"},
    {"United States", "Washington", 38.90f, -77.04f, "EST5EDT,M3.2.0,M11.1.0"},
};
const int country_count = sizeof(countries) / sizeof(countries[0]);

config_t cfg = {.country = "Belgium", .fahrenheit = false, .clock12 = false, .sound = true, .chime = true, .lat = 50.85f, .lon = 4.35f};

bool storage_init(void)
{
    esp_vfs_spiffs_conf_t c = {
        .base_path = "/flash", .partition_label = "storage", .max_files = 4, .format_if_mount_failed = true,
    };
    esp_err_t e = esp_vfs_spiffs_register(&c);
    if (e != ESP_OK) ESP_LOGE(TAG, "SPIFFS mount failed: %s", esp_err_to_name(e));
    return e == ESP_OK;
}

// Reads "key: value" lines. Returns the value for key (trimmed) in out.
static bool read_key(const char *file, const char *key, char *out, int len)
{
    FILE *f = fopen(file, "r");
    if (!f) return false;
    char line[160];
    size_t kl = strlen(key);
    bool found = false;
    while (fgets(line, sizeof(line), f))
    {
        line[strcspn(line, "\r\n")] = 0;
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (strncasecmp(p, key, kl) || p[kl] != ':') continue;
        p += kl + 1;
        if (*p == ' ') p++;   // one space after the colon; the rest (even spaces) belongs to the value
        strlcpy(out, p, len);
        found = true;
        break;
    }
    fclose(f);
    return found;
}

const country_t *country_current(void)
{
    for (int i = 0; i < country_count; i++)
        if (!strcasecmp(countries[i].name, cfg.country)) return &countries[i];
    return &countries[3]; // Belgium
}

void apply_timezone(void)
{
    setenv("TZ", country_current()->tz, 1);
    tzset();
    nvs_handle_t h;
    if (nvs_open("wx", NVS_READWRITE, &h) == ESP_OK)        // the weather card on the home screen: which place
    {
        char was[60] = "", want[60];
        size_t len = sizeof(was);
        snprintf(want, sizeof(want), "%.2f %.2f %d %.38s", cfg.lat, cfg.lon, cfg.fahrenheit, cfg.town[0] ? cfg.town : country_current()->city);
        nvs_get_str(h, "place", was, &len);
        if (strcmp(was, want)) { nvs_set_str(h, "place", want); nvs_commit(h); }
        nvs_close(h);
    }
    // the Boot Manager shows the clock too: tell it the time zone
    if (nvs_open("sys", NVS_READWRITE, &h) == ESP_OK)
    {
        char old[48];
        size_t len = sizeof(old);
        if (nvs_get_str(h, "tz", old, &len) != ESP_OK || strcmp(old, country_current()->tz))
        {
            nvs_set_str(h, "tz", country_current()->tz);
            nvs_commit(h);
        }
        nvs_close(h);
    }
}

void config_load(void)
{
    char v[40];
    if (read_key(CONFIG_FILE, "country", v, sizeof(v))) strlcpy(cfg.country, v, sizeof(cfg.country));
    if (read_key(CONFIG_FILE, "units", v, sizeof(v))) cfg.fahrenheit = (v[0] == 'F' || v[0] == 'f');
    if (read_key(CONFIG_FILE, "clock", v, sizeof(v))) cfg.clock12 = atoi(v) == 12;
    if (read_key(CONFIG_FILE, "sound", v, sizeof(v))) cfg.sound = strncasecmp(v, "off", 3) != 0;
    if (read_key(CONFIG_FILE, "chime", v, sizeof(v))) cfg.chime = strncasecmp(v, "off", 3) != 0;
    strlcpy(cfg.country, country_current()->name, sizeof(cfg.country));
    cfg.lat = country_current()->lat;
    cfg.lon = country_current()->lon;
    char p[90];
    float la, lo;
    if (read_key(CONFIG_FILE, "town", p, sizeof(p)))        // "town: 51.05 3.72 Gent"
    {
        int at = 0;
        if (sscanf(p, "%f %f %n", &la, &lo, &at) == 2 && at && p[at]) { cfg.lat = la; cfg.lon = lo; strlcpy(cfg.town, p + at, sizeof(cfg.town)); }
    }
    apply_timezone();
    // a WiFi written in wifi.txt (File Explorer) joins the networks the device knows
    char ssid[33], pass[65], have[65];
    if (wifi_file_load(ssid, sizeof(ssid), pass, sizeof(pass)) && (!wifi_known(ssid, have, sizeof(have)) || strcmp(have, pass)))
        wifi_remember(ssid, pass);
}

void config_save(void)
{
    FILE *f = fopen(CONFIG_FILE, "w");
    if (!f) return;
    fprintf(f, "country: %s\nunits: %s\nclock: %s\nsound: %s\nchime: %s\n", cfg.country, cfg.fahrenheit ? "F" : "C",
            cfg.clock12 ? "12h" : "24h", cfg.sound ? "on" : "off", cfg.chime ? "on" : "off");
    if (cfg.town[0]) fprintf(f, "town: %.3f %.3f %s\n", cfg.lat, cfg.lon, cfg.town);
    fclose(f);
}

bool wifi_file_load(char *ssid, int ssid_len, char *pass, int pass_len)
{
    pass[0] = 0;
    if (!read_key(WIFI_FILE, "ssid", ssid, ssid_len) || !ssid[0]) return false;
    read_key(WIFI_FILE, "password", pass, pass_len);
    return true;
}

void wifi_file_save(const char *ssid, const char *pass)
{
    wifi_remember(ssid, pass);
    FILE *f = fopen(WIFI_FILE, "w");
    if (!f) return;
    fprintf(f, "ssid: %s\npassword: %s\n", ssid, pass);
    fclose(f);
}

void wifi_file_delete(void) { remove(WIFI_FILE); }
