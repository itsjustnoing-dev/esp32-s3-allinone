// Save a picture (screen format: RGB565 with the bytes swapped) as a real PNG file.
// Uses the zlib compressor (miniz "tdefl") that is built into the ESP32-S3 ROM.
#include "png_out.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "esp_heap_caps.h"
#include "miniz.h"   // the ROM copy (esp_rom)

static uint32_t crc_table[256];

static uint32_t crc32_png(uint32_t crc, const uint8_t *p, size_t n)
{
    if (!crc_table[1])
        for (uint32_t i = 0; i < 256; i++)
        {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            crc_table[i] = c;
        }
    crc = ~crc;
    while (n--) crc = crc_table[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

static void put32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

static void chunk(FILE *f, const char *type, const uint8_t *data, uint32_t len)
{
    uint8_t h[8];
    put32(h, len);
    memcpy(h + 4, type, 4);
    fwrite(h, 1, 8, f);
    if (len) fwrite(data, 1, len, f);
    uint32_t crc = crc32_png(0, (const uint8_t *)type, 4);
    crc = crc32_png(crc, data, len);
    put32(h, crc);
    fwrite(h, 1, 4, f);
}

bool png_write565(const char *path, const uint16_t *px, int w, int h, int stride, int scale)
{
    if (scale < 1) scale = 1;
    int W = w * scale, H = h * scale;
    size_t row = 1 + W * 3, raw_len = row * H, cap = raw_len + raw_len / 8 + 1024;
    uint8_t *raw = heap_caps_malloc(raw_len, MALLOC_CAP_SPIRAM);
    uint8_t *out = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
    tdefl_compressor *comp = heap_caps_malloc(sizeof(tdefl_compressor), MALLOC_CAP_SPIRAM);
    bool ok = false;
    if (raw && out && comp)
    {
        for (int y = 0; y < H; y++)
        {
            uint8_t *o = raw + y * row;
            *o++ = 0;   // filter: none
            const uint16_t *src = px + (y / scale) * stride;
            for (int x = 0; x < W; x++, o += 3)
            {
                uint16_t p = src[x / scale];
                uint16_t v = (uint16_t)(p >> 8 | p << 8);
                int r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
                o[0] = r << 3 | r >> 2;
                o[1] = g << 2 | g >> 4;
                o[2] = b << 3 | b >> 2;
            }
        }
        size_t in_len = raw_len, out_len = cap;
        tdefl_init(comp, NULL, NULL, TDEFL_WRITE_ZLIB_HEADER | 128);
        if (tdefl_compress(comp, raw, &in_len, out, &out_len, TDEFL_FINISH) == TDEFL_STATUS_DONE)
        {
            FILE *f = fopen(path, "wb");
            if (f)
            {
                static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
                fwrite(sig, 1, 8, f);
                uint8_t ihdr[13];
                put32(ihdr, W);
                put32(ihdr + 4, H);
                ihdr[8] = 8;    // 8 bits per color
                ihdr[9] = 2;    // RGB
                ihdr[10] = ihdr[11] = ihdr[12] = 0;
                chunk(f, "IHDR", ihdr, 13);
                chunk(f, "IDAT", out, out_len);
                chunk(f, "IEND", NULL, 0);
                ok = fclose(f) == 0;
            }
        }
    }
    free(raw);
    free(out);
    free(comp);
    return ok;
}

// the next free name: /sd/pictures/booth/booth001.png ...
bool png_next_name(const char *dir, const char *prefix, char *out, int len)
{
    for (int i = 1; i < 1000; i++)
    {
        snprintf(out, len, "%s/%s%03d.png", dir, prefix, i);
        FILE *f = fopen(out, "rb");
        if (!f) return true;
        fclose(f);
    }
    return false;
}
