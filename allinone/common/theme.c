// The look of every program: see theme.h
#include "theme.h"
#include "syscfg.h"
#include "lcd.h"

theme_t th;

unsigned theme_mix(unsigned a, unsigned b, int k)
{
    int r = (((a >> 16) & 255) * (256 - k) + ((b >> 16) & 255) * k) >> 8;
    int g = (((a >> 8) & 255) * (256 - k) + ((b >> 8) & 255) * k) >> 8;
    int bl = ((a & 255) * (256 - k) + (b & 255) * k) >> 8;
    return (unsigned)(r << 16 | g << 8 | bl);
}

static int luma(unsigned c) { return (((c >> 16) & 255) * 299 + ((c >> 8) & 255) * 587 + (c & 255) * 114) / 1000; }

void theme_load(void)
{
    unsigned acc = sys_theme_rgb(sys_get(SYS_THEME));
    th.light = sys_get(SYS_MODE) == 1;
    if (th.light)
    {
        // light colors are too pale on white: make the accent a bit deeper
        unsigned deep = luma(acc) > 150 ? theme_mix(acc, 0x000000, 80) : theme_mix(acc, 0x000000, 24);
        th.accent_rgb = deep;
        th.bg = HEX(0xF1F4F9);
        th.bar = HEX(0xFFFFFF);
        th.card = HEX(0xFFFFFF);
        th.card2 = HEX(0xE2E8F0);
        th.line = HEX(0xD0D8E2);
        th.bright = HEX(0x0F1621);
        th.text = HEX(0x2A3442);
        th.muted = HEX(0x56647A);
        th.dim = HEX(0x8A96A8);
        th.accent_soft = HEX(theme_mix(deep, 0xFFFFFF, 205));
    }
    else
    {
        th.accent_rgb = acc;
        th.bg = HEX(0x0B0F17);
        th.bar = HEX(0x141B27);
        th.card = HEX(0x1B2433);
        th.card2 = HEX(0x24304A);
        th.line = HEX(0x2A3548);
        th.bright = HEX(0xFFFFFF);
        th.text = HEX(0xC9D3E0);
        th.muted = HEX(0x9AA8BC);
        th.dim = HEX(0x6C7A8E);
        th.accent_soft = HEX(theme_mix(acc, 0x000000, 170));
    }
    th.accent = HEX(th.accent_rgb);
    th.on_accent = luma(th.accent_rgb) > 140 ? HEX(0x0B0F17) : HEX(0xFFFFFF);
}
