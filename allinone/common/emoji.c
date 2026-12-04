// Emoji pictures in text: see emoji.h
#include "emoji.h"
#include <string.h>
#include <stdlib.h>
#include "esp_partition.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "miniz.h"   // the inflate code in ROM (the Media Player brings its own copy, same use)

#define SLOT_OFFSET 0xE0000      // where emoji.bin starts inside the "launcher" flash slot
#define SLOT_SIZE   0xA0000      // room for it (640 KB)
#define CACHE_N     48           // pictures kept unpacked

typedef struct __attribute__((packed)) { uint32_t cp, off; uint16_t len, pad; } entry_t;

static const uint8_t *blob;      // the file, read straight from flash
static const entry_t *index_;
static int count, side;
static bool tried;
static void *inflater;           // the unpacker's work memory (big: kept in PSRAM)

typedef struct { uint32_t cp; uint32_t used; uint8_t px[16 * 16 * 3]; } cached_t;
static cached_t *cache;
static uint32_t tick;

static bool load(void)
{
    if (tried) return blob != NULL;
    tried = true;
    const esp_partition_t *part = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, "launcher");
    if (!part || part->size < SLOT_OFFSET + SLOT_SIZE) return false;
    const void *p;
    esp_partition_mmap_handle_t h;
    if (esp_partition_mmap(part, SLOT_OFFSET, SLOT_SIZE, ESP_PARTITION_MMAP_DATA, &p, &h) != ESP_OK) return false;
    const uint8_t *b = p;
    if (memcmp(b, "EMO1", 4))
    {
        ESP_LOGW("emoji", "no emoji pictures in flash (flash them: allinone.ps1 flash COMx emoji)");
        esp_partition_munmap(h);
        return false;
    }
    count = b[4] | b[5] << 8;
    side = b[6] | b[7] << 8;
    if (side != 16) { esp_partition_munmap(h); return false; }
    index_ = (const entry_t *)(b + 8);
    blob = b;
    return true;
}

static const entry_t *find(uint32_t cp)
{
    if (cp < 0x2000 || !load()) return NULL;
    int lo = 0, hi = count - 1;
    while (lo <= hi)
    {
        int mid = (lo + hi) / 2;
        uint32_t c = index_[mid].cp;
        if (c == cp) return &index_[mid];
        if (c < cp) lo = mid + 1;
        else hi = mid - 1;
    }
    return NULL;
}

bool emo_is(uint32_t cp) { return find(cp) != NULL; }

// the unpacked picture: 256 alpha bytes, then 256 RGB565 (normal byte order)
static const uint8_t *pixels(const entry_t *e)
{
    if (!cache)
    {
        cache = heap_caps_calloc(CACHE_N, sizeof(cached_t), MALLOC_CAP_SPIRAM);
        inflater = heap_caps_malloc(16384, MALLOC_CAP_SPIRAM);   // more than tinfl_decompressor needs
        if (!cache || !inflater) return NULL;
    }
    tick++;
    cached_t *slot = &cache[0];
    for (int i = 0; i < CACHE_N; i++)
    {
        if (cache[i].cp == e->cp) { cache[i].used = tick; return cache[i].px; }
        if (cache[i].used < slot->used) slot = &cache[i];
    }
    tinfl_decompressor *d = inflater;
    tinfl_init(d);
    size_t in_len = e->len, out_len = sizeof(slot->px);
    tinfl_status st = tinfl_decompress(d, blob + e->off, &in_len, slot->px, slot->px, &out_len,
                                       TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    if (st != TINFL_STATUS_DONE || out_len != sizeof(slot->px)) { slot->cp = 0; return NULL; }
    slot->cp = e->cp;
    slot->used = tick;
    return slot->px;
}

void emo_draw(uint16_t *fb, int fbw, int fbh, int x0, int y0, uint32_t cp, int size)
{
    const entry_t *e = find(cp);
    const uint8_t *px = e ? pixels(e) : NULL;
    if (!px || size < 4) return;
    const uint8_t *alpha = px;
    const uint8_t *col = px + 256;
    for (int y = 0; y < size; y++)
    {
        int py = y0 + y;
        if ((unsigned)py >= (unsigned)fbh) continue;
        // the source rows / columns this pixel covers (area average when smaller, nearest when bigger)
        int sy0 = y * 16 / size, sy1 = (y + 1) * 16 / size;
        if (sy1 <= sy0) sy1 = sy0 + 1;
        for (int x = 0; x < size; x++)
        {
            int pxx = x0 + x;
            if ((unsigned)pxx >= (unsigned)fbw) continue;
            int sx0 = x * 16 / size, sx1 = (x + 1) * 16 / size;
            if (sx1 <= sx0) sx1 = sx0 + 1;
            uint32_t a = 0, r = 0, g = 0, b = 0, n = 0;
            for (int sy = sy0; sy < sy1; sy++)
                for (int sx = sx0; sx < sx1; sx++)
                {
                    int k = sy * 16 + sx;
                    uint32_t al = alpha[k];
                    uint16_t v = col[k * 2] | col[k * 2 + 1] << 8;
                    a += al;
                    r += ((v >> 11) & 31) * al;
                    g += ((v >> 5) & 63) * al;
                    b += (v & 31) * al;
                    n++;
                }
            if (!a) continue;
            uint32_t aa = a / n;                       // coverage 0..255
            uint16_t *d = &fb[py * fbw + pxx];
            uint16_t dv = (uint16_t)(*d >> 8 | *d << 8);
            uint32_t dr = (dv >> 11) & 31, dg = (dv >> 5) & 63, db = dv & 31;
            // the color of this pixel (colors weighted by alpha), mixed with what is under it
            uint32_t sr = r / a, sg = g / a, sb = b / a;
            dr = (sr * aa + dr * (255 - aa)) / 255;
            dg = (sg * aa + dg * (255 - aa)) / 255;
            db = (sb * aa + db * (255 - aa)) / 255;
            uint16_t o = (uint16_t)(dr << 11 | dg << 5 | db);
            *d = (uint16_t)(o >> 8 | o << 8);
        }
    }
}

static uint32_t utf8_one(const unsigned char **pp)
{
    const unsigned char *p = *pp;
    uint32_t c = *p++;
    int more = c >= 0xF0 && c < 0xF8 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (c >= 0x80 && !more) { *pp = p; return 0xFFFD; }   // a stray byte (not UTF-8)
    if (more) c &= 0x3F >> more;
    for (int i = 0; i < more; i++)
    {
        if ((*p & 0xC0) != 0x80) { *pp = p; return 0xFFFD; }
        c = c << 6 | (*p++ & 0x3F);
    }
    *pp = p;
    return c;
}

uint32_t emo_next(const char **s)
{
    const unsigned char *p = (const unsigned char *)*s;
    uint32_t c = utf8_one(&p);
    // eat the look-changers and joined parts that follow
    while (*p)
    {
        const unsigned char *q = p;
        uint32_t n = utf8_one(&q);
        if (n == 0xFE0F || n == 0xFE0E || n == 0x20E3 || (n >= 0x1F3FB && n <= 0x1F3FF) || (n >= 0xE0020 && n <= 0xE007F))
            p = q;
        else if (n == 0x200D && *q)   // zero-width joiner: skip it and the part it joins
        {
            utf8_one(&q);
            p = q;
        }
        else break;
    }
    *s = (const char *)p;
    return c;
}

uint32_t emo_plain(uint32_t c)
{
    switch (c)
    {
    case 0x2018: case 0x2019: case 0x201A: case 0x2032: return '\'';
    case 0x201C: case 0x201D: case 0x201E: case 0x2033: return '"';
    case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2015: case 0x2212: return '-';
    case 0x2022: case 0x2027: case 0x2219: return 0xB7;   // ·
    case 0x2026: return '.';
    case 0x00A0: case 0x2002: case 0x2003: case 0x2009: case 0x200A: case 0x202F: return ' ';
    case 0x2039: return '<';
    case 0x203A: return '>';
    case 0x0152: return 'O';    // Œ (the fonts are Latin-1)
    case 0x0153: return 'o';
    case 0x20AC: return 'E';    // €
    }
    // Latin Extended-A (Czech, Polish, Turkish... names): ů -> u, ě -> e, ł -> l (the fonts only have Latin-1)
    if (c >= 0x100 && c < 0x180)
        return (uint8_t)"AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiIiJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs"[c - 0x100];
    if (c == 0x0218 || c == 0x021A) return c == 0x0218 ? 'S' : 'T';   // Romanian Ș Ț
    if (c == 0x0219 || c == 0x021B) return c == 0x0219 ? 's' : 't';
    return 0;
}

// the list of all the pictures (for the emoji test)
int emo_count(void) { return load() ? count : 0; }
uint32_t emo_at(int i) { return load() && i >= 0 && i < count ? index_[i].cp : 0; }
