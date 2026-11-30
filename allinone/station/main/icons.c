// Weather pictures drawn with circles and triangles, plus the words for every weather code.
// Codes are the WMO codes Open-Meteo uses (0 = clear sky ... 99 = thunderstorm with hail).
#include "station.h"
#include <math.h>

#define SUN    HEX(0xFFD45A)
#define MOON   HEX(0xF2E7B8)
#define CLOUD  HEX(0xDCE6F2)
#define CLOUD2 HEX(0x9AAEC6)
#define DARKC  HEX(0x6F7F96)
#define RAIN   HEX(0x5AA9FF)
#define SNOW   HEX(0xFFFFFF)
#define BOLT   HEX(0xFFD45A)

typedef enum { I_SUN, I_PARTLY, I_CLOUD, I_FOG, I_DRIZZLE, I_RAIN, I_SNOW, I_STORM } icon_t;

static icon_t icon_for(int code)
{
    if (code <= 1) return I_SUN;
    if (code == 2) return I_PARTLY;
    if (code == 3) return I_CLOUD;
    if (code == 45 || code == 48) return I_FOG;
    if (code >= 51 && code <= 57) return I_DRIZZLE;
    if ((code >= 61 && code <= 67) || (code >= 80 && code <= 82)) return I_RAIN;
    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return I_SNOW;
    if (code >= 95) return I_STORM;
    return I_CLOUD;
}

const char *weather_text(int code)
{
    switch (code)
    {
    case 0: return "Clear sky";
    case 1: return "Mostly clear";
    case 2: return "Partly cloudy";
    case 3: return "Cloudy";
    case 45: return "Fog";
    case 48: return "Icy fog";
    case 51: return "Light drizzle";
    case 53: return "Drizzle";
    case 55: return "Heavy drizzle";
    case 56: case 57: return "Freezing drizzle";
    case 61: return "Light rain";
    case 63: return "Rain";
    case 65: return "Heavy rain";
    case 66: case 67: return "Freezing rain";
    case 71: return "Light snow";
    case 73: return "Snow";
    case 75: return "Heavy snow";
    case 77: return "Snow grains";
    case 80: return "Rain showers";
    case 81: return "Showers";
    case 82: return "Heavy showers";
    case 85: return "Snow showers";
    case 86: return "Heavy snow showers";
    case 95: return "Thunderstorm";
    case 96: case 99: return "Storm with hail";
    default: return "Unknown";
    }
}

const char *weather_tip(int code, float tmax, float tmin, int rain)
{
    switch (icon_for(code))
    {
    case I_STORM: return "Storms coming - better stay inside!";
    case I_SNOW: return "Snow! Wear a warm coat and gloves.";
    case I_RAIN: return "Rain - take an umbrella!";
    case I_DRIZZLE: return "A bit of drizzle - bring a rain jacket.";
    case I_FOG: return "Foggy - be careful on the road.";
    default: break;
    }
    if (rain >= 50) return "It might rain - take an umbrella.";
    if (tmin < 0) return "Freezing cold - watch out for ice!";
    if (tmax >= 28) return "Hot day - drink lots of water!";
    if (icon_for(code) == I_SUN) return tmax < 8 ? "Sunny but cold - wear a jacket." : "Sunny day - enjoy it!";
    if (icon_for(code) == I_PARTLY) return "Sun and clouds - a nice day.";
    return "Cloudy, but it stays dry.";
}

// ---------------------------------------------------------------- drawing pieces

static void sun(int cx, int cy, int r)
{
    for (int i = 0; i < 8; i++)
    {
        float a = i * (float)M_PI / 4, a1 = a - 0.22f, a2 = a + 0.22f;
        float r1 = r * 1.25f, r2 = r * 1.75f;
        gfx_triangle(cx + (int)(cosf(a1) * r1), cy + (int)(sinf(a1) * r1), cx + (int)(cosf(a2) * r1),
                     cy + (int)(sinf(a2) * r1), cx + (int)(cosf(a) * r2), cy + (int)(sinf(a) * r2), SUN);
    }
    gfx_circle(cx, cy, r, SUN);
}

static void moon(int cx, int cy, int r, uint16_t bg)
{
    gfx_circle(cx, cy, r, MOON);
    gfx_circle(cx + r * 5 / 10, cy - r * 4 / 10, r * 8 / 10, bg);
}

static void cloud(int cx, int cy, int s, uint16_t c)
{
    gfx_circle(cx - s * 45 / 100, cy + s * 8 / 100, s * 36 / 100, c);
    gfx_circle(cx + s * 2 / 100, cy - s * 16 / 100, s * 50 / 100, c);
    gfx_circle(cx + s * 48 / 100, cy + s * 10 / 100, s * 34 / 100, c);
    gfx_round_rect(cx - s * 80 / 100, cy + s * 4 / 100, s * 162 / 100, s * 40 / 100, s * 20 / 100, c);
}

void draw_drop(int cx, int cy, int r, uint16_t c)
{
    gfx_circle(cx, cy, r, c);
    gfx_triangle(cx - r, cy - r / 3, cx + r, cy - r / 3, cx, cy - r * 2 - r / 2, c);
}

void draw_weather_icon(int code, bool day, int cx, int cy, int s, uint16_t bg)
{
    icon_t ic = icon_for(code);
    int sw = s / 10 > 1 ? s / 10 : 1;   // stroke size
    switch (ic)
    {
    case I_SUN:
        if (day) sun(cx, cy, s * 48 / 100); else moon(cx, cy, s * 62 / 100, bg);
        if (code == 1) cloud(cx + s * 45 / 100, cy + s * 45 / 100, s * 40 / 100, CLOUD);
        break;
    case I_PARTLY:
        if (day) sun(cx - s * 28 / 100, cy - s * 28 / 100, s * 36 / 100);
        else moon(cx - s * 28 / 100, cy - s * 30 / 100, s * 45 / 100, bg);
        cloud(cx + s * 12 / 100, cy + s * 18 / 100, s * 78 / 100, CLOUD);
        break;
    case I_CLOUD:
        cloud(cx - s * 25 / 100, cy - s * 22 / 100, s * 60 / 100, CLOUD2);
        cloud(cx + s * 10 / 100, cy + s * 12 / 100, s * 82 / 100, CLOUD);
        break;
    case I_FOG:
        cloud(cx, cy - s * 30 / 100, s * 70 / 100, CLOUD2);
        for (int i = 0; i < 3; i++)
            gfx_round_rect(cx - s * 75 / 100 + (i & 1) * s / 6, cy + s * 18 / 100 + i * s * 22 / 100, s * 140 / 100,
                           sw + 2, sw, CLOUD);
        break;
    case I_DRIZZLE:
    case I_RAIN:
    {
        cloud(cx, cy - s * 28 / 100, s * 82 / 100, ic == I_RAIN ? CLOUD2 : CLOUD);
        int n = ic == I_RAIN ? 3 : 4;
        for (int i = 0; i < n; i++)
        {
            int x = cx - s * 50 / 100 + i * s * 100 / 100 / (n - 1);
            int y = cy + s * 48 / 100 + (i & 1) * s * 18 / 100;
            if (ic == I_RAIN) draw_drop(x, y, sw + 1, RAIN);
            else gfx_circle(x, y, sw, RAIN);
        }
        break;
    }
    case I_SNOW:
        cloud(cx, cy - s * 28 / 100, s * 82 / 100, CLOUD);
        for (int i = 0; i < 4; i++)
        {
            int x = cx - s * 54 / 100 + i * s * 36 / 100, y = cy + s * 50 / 100 + (i & 1) * s * 22 / 100;
            gfx_circle(x, y, sw + 1, SNOW);
        }
        break;
    case I_STORM:
        cloud(cx, cy - s * 30 / 100, s * 82 / 100, DARKC);
        gfx_triangle(cx + s * 8 / 100, cy + s * 5 / 100, cx - s * 22 / 100, cy + s * 50 / 100, cx + s * 2 / 100,
                     cy + s * 46 / 100, BOLT);
        gfx_triangle(cx + s * 2 / 100, cy + s * 38 / 100, cx + s * 22 / 100, cy + s * 42 / 100, cx - s * 12 / 100,
                     cy + s * 92 / 100, BOLT);
        break;
    }
}

void draw_lock(int x, int y, uint16_t c)
{
    gfx_frame(x + 2, y, 7, 6, 2, c);
    gfx_round_rect(x, y + 5, 11, 8, 2, c);
}

// small thermometer, about 10 x 26 px
void draw_thermo(int x, int y, uint16_t c, uint16_t bg)
{
    gfx_round_rect(x + 2, y, 7, 20, 3, c);
    gfx_circle(x + 5, y + 21, 5, c);
    gfx_rect(x + 4, y + 3, 3, 15, bg);
    gfx_rect(x + 4, y + 10, 3, 10, C_RED);
    gfx_circle(x + 5, y + 21, 3, C_RED);
}
