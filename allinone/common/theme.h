// The look of every program: Dark or Light mode + an accent color.
// Chosen in Boot Manager > Settings > Look & Colors (saved as SYS_MODE / SYS_THEME in syscfg).
// Programs use these colors for their menus, lists, bars and buttons; games keep their own colors inside the game.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// the Dark colors (0xRRGGBB). Background, cards and bars are "glass": see gfx.h
#define TH_BG     0x0C0D1C
#define TH_BAR    0x15172B
#define TH_CARD   0x1D203A
#define TH_CARD2  0x2C3054
#define TH_LINE   0x363B62
#define TH_TEXT   0xD3D8EE
#define TH_MUTED  0xA0A8CC
#define TH_DIM    0x767EA6

typedef struct {
    bool light;              // Light mode
    uint16_t bg;             // the background
    uint16_t bar;            // header / footer bars
    uint16_t card, card2;    // boxes / buttons on the background (card2 a bit stronger)
    uint16_t line;           // thin lines, empty progress bars
    uint16_t bright;         // titles, important text (white in Dark mode)
    uint16_t text;           // normal text
    uint16_t muted;          // less important text
    uint16_t dim;            // hints, disabled things
    uint16_t accent;         // the accent color (selected things, progress, icons)
    uint16_t accent_soft;    // a soft version of it (selected row background)
    uint16_t on_accent;      // text on top of the accent color
    unsigned accent_rgb;     // the accent as 0xRRGGBB
} theme_t;

extern theme_t th;
void theme_load(void);       // read the settings again (the programs call it at the start)

// mix two 0xRRGGBB colors: k = 0 -> a, 256 -> b
unsigned theme_mix(unsigned a, unsigned b, int k);
