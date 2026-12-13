// Removed apps (App Store) and recent apps: see appcat.h. Saved in NVS namespace "apps".
#include "appcat.h"
#include <stdio.h>
#include <string.h>
#include "nvs.h"
#include "esp_ota_ops.h"
#include "esp_system.h"

static void key_of(const char *name, char *k)
{
    uint32_t h = 5381;
    for (const char *q = name; *q; q++) h = h * 33 + (unsigned char)*q;
    snprintf(k, 12, "r%08lx", (unsigned long)(h & 0x0FFFFFFF));
}

bool app_removed(const char *name)
{
    char k[12];
    key_of(name, k);
    nvs_handle_t h;
    uint8_t v = 0;
    if (nvs_open("apps", NVS_READONLY, &h) == ESP_OK) { nvs_get_u8(h, k, &v); nvs_close(h); }
    return v != 0;
}

void app_set_removed(const char *name, bool removed)
{
    char k[12];
    key_of(name, k);
    nvs_handle_t h;
    if (nvs_open("apps", NVS_READWRITE, &h) != ESP_OK) return;
    if (removed) nvs_set_u8(h, k, 1);
    else nvs_erase_key(h, k);
    nvs_commit(h);
    nvs_close(h);
    if (removed) app_recent_forget(name);
}

// the list is one text: "name\nname\n..." (newest first, 8 at most)
#define RECENT_MAX 8
static void recent_load(char *buf, size_t size)
{
    buf[0] = 0;
    nvs_handle_t h;
    if (nvs_open("apps", NVS_READONLY, &h) != ESP_OK) return;
    size_t len = size;
    if (nvs_get_str(h, "recent", buf, &len) != ESP_OK) buf[0] = 0;
    nvs_close(h);
}

static void recent_save(const char *buf)
{
    nvs_handle_t h;
    if (nvs_open("apps", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_str(h, "recent", buf);
    nvs_commit(h);
    nvs_close(h);
}

int app_recent_list(char names[][28], int max)
{
    char buf[RECENT_MAX * 28 + 8];
    recent_load(buf, sizeof(buf));
    int n = 0;
    for (char *p = buf; *p && n < max;)
    {
        char *e = strchr(p, '\n');
        size_t l = e ? (size_t)(e - p) : strlen(p);
        if (l && l < 28) { memcpy(names[n], p, l); names[n][l] = 0; n++; }
        if (!e) break;
        p = e + 1;
    }
    return n;
}

static void recent_write(char names[][28], int n)
{
    char buf[RECENT_MAX * 28 + 8];
    buf[0] = 0;
    for (int i = 0; i < n && i < RECENT_MAX; i++)
    {
        strcat(buf, names[i]);
        strcat(buf, "\n");
    }
    recent_save(buf);
}

void app_recent_forget(const char *name)
{
    char names[RECENT_MAX][28];
    int n = app_recent_list(names, RECENT_MAX), m = 0;
    for (int i = 0; i < n; i++)
        if (strcmp(names[i], name)) memmove(names[m++], names[i], 28);
    if (m != n) recent_write(names, m);
}

void app_recent_add(const char *name)
{
    if (!name || !name[0] || strlen(name) >= 28) return;
    char names[RECENT_MAX + 1][28];
    int n = app_recent_list(names + 1, RECENT_MAX), m = 1;
    snprintf(names[0], 28, "%s", name);
    for (int i = 1; i <= n; i++)
        if (strcmp(names[i], name) && m < RECENT_MAX) memmove(names[m++], names[i], 28);
    recent_write(names, m);
}

// test mode over USB (common/devtest.c): start the Games program right in this app
void devtest_open(const char *name)
{
    nvs_handle_t h;
    const esp_partition_t *g = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, "games");
    if (!g || nvs_open("bootmenu", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_str(h, "gopen", name);
    nvs_set_i32(h, "mode", 4);
    nvs_commit(h);
    nvs_close(h);
    esp_ota_set_boot_partition(g);
    esp_restart();
}
