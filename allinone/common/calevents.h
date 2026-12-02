// Calendar events, shared by the Calendar (Station) and the Boot Manager ("Today: ..." reminder).
// Saved in NVS "cal" / "ev" as a list of cal_event_t.
#pragma once
#include <stdint.h>
#include <string.h>
#include <stdbool.h>
#include "nvs.h"

enum { CAL_BIRTHDAY = 0, CAL_EVENT = 1, CAL_SCHOOL = 2, CAL_PARTY = 3, CAL_KINDS };
typedef struct {
    uint16_t year;     // 0 = every year (birthdays)
    uint8_t mon, day;  // 1..12, 1..31
    uint8_t kind;      // CAL_*
    char name[27];
} cal_event_t;         // 32 bytes
#define CAL_MAX 64

// returns how many events were loaded
static inline int cal_load(cal_event_t *ev)
{
    nvs_handle_t h;
    size_t len = CAL_MAX * sizeof(cal_event_t);
    int n = 0;
    if (nvs_open("cal", NVS_READONLY, &h) == ESP_OK)
    {
        if (nvs_get_blob(h, "ev", ev, &len) == ESP_OK) n = (int)(len / sizeof(cal_event_t));
        nvs_close(h);
    }
    return n;
}

static inline void cal_save(const cal_event_t *ev, int n)
{
    nvs_handle_t h;
    if (nvs_open("cal", NVS_READWRITE, &h) != ESP_OK) return;
    if (n > 0) nvs_set_blob(h, "ev", ev, n * sizeof(cal_event_t));
    else nvs_erase_key(h, "ev");
    nvs_commit(h);
    nvs_close(h);
}

static inline bool cal_on_day(const cal_event_t *e, int year, int mon, int day)
{
    return e->mon == mon && e->day == day && (e->year == 0 || e->year == year);
}
