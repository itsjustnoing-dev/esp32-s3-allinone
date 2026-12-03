// Pictures on web pages + the browser's memory on the SD card (/sd/browser):
//   pictures  -> /sd/browser/3F9A21C7.thb  (already shrunk, ready to draw: shows at once next time)
//   pages     -> /sd/browser/pages/3F9A21C7.htm  (kept 1 day: a page you open again loads fast)
// The folder is kept under 50 MB: the oldest files go first (their order is written in /sd/browser/index.txt).
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct { uint16_t *px; int w, h; } webimg_t;   // px: screen format (RGB565, bytes swapped), malloc'd

uint32_t web_hash(const char *s);                     // the 8-character name of an address (FNV-1a)

// a picture from the cache, or downloaded with dl() and shrunk to fit max_w x max_h.
// dl(url, &buf, &len) returns the HTTP status and a malloc'd buffer.
typedef int (*web_dl_fn)(const char *url, char **buf, int *len);
bool webimg_get(const char *url, int max_w, int max_h, web_dl_fn dl, webimg_t *out);
bool webimg_cached(const char *url, webimg_t *out);   // only from the SD card (no internet)

// whole pages (the HTML as it came, + its final address and type)
bool webpage_get(const char *url, char **html, int *len, char *final_url, int final_len, char *ctype, int ctype_len);
void webpage_put(const char *url, const char *html, int len, const char *final_url, const char *ctype);

void webcache_tidy(void);                             // keep the folder under 50 MB (call when the browser starts)
void webcache_clear(void);                            // "Clear saved pictures and pages"
int webcache_mb(void);                                // how big the folder is now (MB, from the index)
