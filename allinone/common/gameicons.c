// The little pictures of the games and Studio apps, shared by the Games program (its menus) and the Boot Manager
// (App Store, recent apps). Drawn with the program's own gfx functions (they are the same in every program).
#include "appcat.h"
#include "lcd.h"
#include "gfx.h"
#include <math.h>

extern const font_t font_bold_s;
// the colors of the Games program (games.h), here too so the Boot Manager draws the same pictures
#define C_BG       HEX(0x0C0D1C)
#define C_ACCENT   HEX(0x39D6C2)
#define C_WHITE    HEX(0xFFFFFF)
#define C_DIM      HEX(0x4A6077)
#define C_GREEN    HEX(0x55DB9A)
#define C_RED      HEX(0xFF6868)
#define C_ORANGE   HEX(0xFFB454)
#define C_YELLOW   HEX(0xFFE066)
#define C_BLUE     HEX(0x5AA9FF)
#define C_PURPLE   HEX(0xB98CFF)
#define C_PINK     HEX(0xFF7EB6)
#define C_SEL_TEXT HEX(0x0C0D1C)
#define F_BOLD_S   (&font_bold_s)

void game_icon(int i, int cx, int cy, uint16_t fg, uint16_t bg)
{
    switch (i)
    {
    case 0: // DOOM: a little skull-ish face
        gfx_round_rect(cx - 10, cy - 10, 20, 18, 6, HEX(0xC8452F));
        gfx_rect(cx - 6, cy - 5, 5, 5, bg);
        gfx_rect(cx + 2, cy - 5, 5, 5, bg);
        gfx_rect(cx - 6, cy + 5, 13, 5, HEX(0xC8452F));
        gfx_rect(cx - 4, cy + 5, 2, 3, bg);
        gfx_rect(cx + 1, cy + 5, 2, 3, bg);
        break;
    case 1: // Blocks
        gfx_rect(cx - 12, cy + 2, 7, 7, C_PURPLE); gfx_rect(cx - 4, cy + 2, 7, 7, C_PURPLE);
        gfx_rect(cx + 4, cy + 2, 7, 7, C_PURPLE); gfx_rect(cx - 4, cy - 6, 7, 7, C_PURPLE);
        gfx_rect(cx + 4, cy - 14, 7, 7, C_ORANGE); gfx_rect(cx + 4, cy - 6, 7, 7, C_ORANGE);
        break;
    case 2: // Snake
        gfx_rect(cx - 12, cy + 4, 18, 5, C_GREEN); gfx_rect(cx + 1, cy - 6, 5, 15, C_GREEN);
        gfx_rect(cx + 1, cy - 6, 12, 5, C_GREEN); gfx_circle(cx - 12, cy - 6, 3, C_RED);
        break;
    case 3: // Mines
        gfx_circle(cx, cy, 8, fg);
        gfx_rect(cx - 12, cy - 1, 24, 2, fg); gfx_rect(cx - 1, cy - 12, 2, 24, fg);
        gfx_rect(cx - 4, cy - 4, 3, 3, bg);
        break;
    case 4: // Maze
        gfx_frame(cx - 12, cy - 12, 24, 24, 2, C_ACCENT);
        gfx_rect(cx - 6, cy - 12, 2, 14, C_ACCENT); gfx_rect(cx + 2, cy - 4, 2, 16, C_ACCENT);
        gfx_rect(cx - 12, cy - 1, 4, 2, bg); gfx_circle(cx + 8, cy + 7, 2, C_YELLOW);
        break;
    case 5: // Tic Tac Toe
        gfx_rect(cx - 4, cy - 12, 2, 24, fg); gfx_rect(cx + 3, cy - 12, 2, 24, fg);
        gfx_rect(cx - 12, cy - 4, 24, 2, fg); gfx_rect(cx - 12, cy + 3, 24, 2, fg);
        gfx_circle(cx + 8, cy - 8, 3, C_BLUE); gfx_circle(cx + 8, cy - 8, 1, bg);
        gfx_rect(cx - 10, cy + 6, 4, 4, C_PINK);
        break;
    case 6: // Bricks
        for (int r = 0; r < 2; r++)
            for (int c = 0; c < 3; c++)
                gfx_rect(cx - 13 + c * 9, cy - 12 + r * 6, 8, 5, r ? C_ORANGE : C_RED);
        gfx_circle(cx + 2, cy + 3, 2, fg);
        gfx_rect(cx - 8, cy + 9, 16, 3, C_ACCENT);
        break;
    case 7: // Flashcards: two stacked cards
        gfx_round_rect(cx - 9, cy - 13, 22, 16, 3, C_BLUE);
        gfx_round_rect(cx - 13, cy - 7, 22, 16, 3, bg == C_WHITE ? C_SEL_TEXT : C_WHITE);
        gfx_round_rect(cx - 11, cy - 5, 18, 12, 2, C_YELLOW);
        gfx_text(cx - 7, cy - 6, "A", F_BOLD_S, C_SEL_TEXT, 0);
        break;
    case 10: // Star Shooter
        gfx_round_rect(cx - 9, cy - 13, 18, 9, 4, C_PURPLE);
        gfx_rect(cx - 5, cy - 11, 3, 3, bg); gfx_rect(cx + 2, cy - 11, 3, 3, bg);
        gfx_rect(cx - 1, cy - 2, 2, 5, C_YELLOW);
        gfx_triangle(cx, cy + 3, cx - 9, cy + 14, cx + 9, cy + 14, C_ACCENT);
        break;
    case 11: // Tiles
        gfx_round_rect(cx - 13, cy - 13, 12, 12, 3, HEX(0xFFB454));
        gfx_round_rect(cx + 1, cy - 13, 12, 12, 3, HEX(0x33618A));
        gfx_round_rect(cx - 13, cy + 1, 12, 12, 3, HEX(0x2B4A6B));
        gfx_round_rect(cx + 1, cy + 1, 12, 12, 3, HEX(0xFF5050));
        break;
    case 12: // Memory
        gfx_circle(cx, cy - 8, 5, C_GREEN); gfx_circle(cx + 8, cy, 5, C_RED);
        gfx_circle(cx, cy + 8, 5, C_BLUE); gfx_circle(cx - 8, cy, 5, C_YELLOW);
        break;
    case 13: // Four in a Row
        gfx_round_rect(cx - 14, cy - 11, 28, 22, 3, HEX(0x2457B8));
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 4; c++)
                gfx_circle(cx - 10 + c * 7, cy - 6 + r * 6, 2, r == 2 && c < 3 ? C_YELLOW : r == 1 && c == 1 ? C_RED : C_BG);
        break;
    case 14: // Marble Maze: a wooden board with a marble and a hole
        gfx_round_rect(cx - 14, cy - 12, 28, 24, 3, HEX(0x6B4A2E));
        gfx_rect(cx - 11, cy - 9, 22, 18, HEX(0xD9B98C));
        gfx_rect(cx - 2, cy - 9, 3, 11, HEX(0x6B4A2E));
        gfx_circle(cx + 6, cy + 4, 3, HEX(0x0E0A08));
        gfx_circle(cx - 6, cy - 3, 3, HEX(0xA8B4C4));
        break;
    case 17: // Paint: a palette with color blobs and a brush
        gfx_circle(cx - 2, cy + 1, 12, HEX(0xD2A86E));
        gfx_circle(cx + 4, cy + 6, 3, bg);
        gfx_circle(cx - 8, cy - 3, 3, C_RED); gfx_circle(cx - 2, cy - 7, 3, C_YELLOW);
        gfx_circle(cx + 5, cy - 4, 3, C_BLUE); gfx_circle(cx - 7, cy + 5, 3, C_GREEN);
        for (int i = 0; i < 6; i++) gfx_rect(cx + 6 + i * 2, cy + 2 - i * 2, 3, 3, C_ORANGE);
        break;
    case 19: // Notepad: a page with lines and a pencil
        gfx_rect(cx - 11, cy - 13, 20, 26, C_WHITE);
        for (int i = 0; i < 4; i++) gfx_rect(cx - 8, cy - 8 + i * 5, 14, 1, C_DIM);
        for (int i = 0; i < 6; i++) gfx_rect(cx + 4 + i, cy + 6 - i * 2, 3, 3, C_YELLOW);
        break;
    case 20: // Band: a guitar
        gfx_circle(cx - 5, cy + 5, 8, HEX(0xC8743A)); gfx_circle(cx - 5, cy + 5, 2, HEX(0x3A2010));
        for (int i = 0; i < 9; i++) gfx_rect(cx + i * 2 - 2, cy - 1 - i * 2, 3, 3, HEX(0x6B4A2E));
        gfx_rect(cx + 14, cy - 18, 4, 5, HEX(0x3A2010));
        break;
    case 21: // Voice Box: a microphone
        gfx_round_rect(cx - 6, cy - 14, 12, 17, 6, HEX(0xA8B4C4));
        gfx_rect(cx - 1, cy + 3, 2, 7, C_DIM); gfx_rect(cx - 7, cy + 10, 14, 2, C_DIM);
        gfx_circle(cx + 12, cy - 8, 2, C_PINK); gfx_circle(cx - 12, cy - 6, 2, C_PINK);
        break;
    case 22: // Chip Tune: a game pad
        gfx_round_rect(cx - 15, cy - 7, 30, 15, 6, C_PURPLE);
        gfx_rect(cx - 10, cy - 1, 7, 2, C_SEL_TEXT); gfx_rect(cx - 8, cy - 3, 2, 7, C_SEL_TEXT);
        gfx_circle(cx + 6, cy, 2, C_RED); gfx_circle(cx + 10, cy - 3, 2, C_YELLOW);
        break;
    case 23: // Melody Maker: piano roll bars
        gfx_rect(cx - 14, cy - 12, 28, 24, HEX(0x22324A));
        gfx_rect(cx - 12, cy + 4, 8, 4, C_BLUE); gfx_rect(cx - 4, cy - 2, 6, 4, C_PINK);
        gfx_rect(cx + 2, cy - 8, 10, 4, C_GREEN); gfx_rect(cx - 12, cy - 9, 5, 4, C_ORANGE);
        break;
    case 24: // Piano: keys
        gfx_rect(cx - 14, cy - 10, 28, 20, C_WHITE);
        for (int i = 1; i < 5; i++) gfx_rect(cx - 14 + i * 6, cy - 10, 1, 20, C_DIM);
        for (int i = 0; i < 4; i++) if (i != 2) gfx_rect(cx - 11 + i * 6 + (i > 2 ? 0 : 0), cy - 10, 4, 11, HEX(0x15151A));
        break;
    case 25: // Calculator
        gfx_round_rect(cx - 11, cy - 14, 22, 28, 4, C_DIM);
        gfx_rect(cx - 8, cy - 11, 16, 6, HEX(0x9FE8DE));
        for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) gfx_rect(cx - 8 + c * 6, cy - 2 + r * 5, 4, 3, c == 2 ? C_ORANGE : C_WHITE);
        break;
    case 26: // Sorcery Clash: a purple orb between a blue and a red one
        gfx_circle(cx - 12, cy + 6, 6, C_BLUE);
        gfx_circle(cx + 12, cy + 6, 6, C_RED);
        gfx_circle(cx, cy - 3, 11, HEX(0x7020E0));
        gfx_circle(cx, cy - 3, 7, C_PURPLE);
        gfx_circle(cx, cy - 3, 3, C_WHITE);
        break;
    case 27: // Block World: a grass block
        gfx_rect(cx - 13, cy - 13, 26, 26, HEX(0x86603C));
        gfx_rect(cx - 13, cy - 13, 26, 8, HEX(0x46AA3C));
        for (int i = 0; i < 5; i++) gfx_rect(cx - 13 + i * 6, cy - 5, 3, 2 + (i % 2) * 2, HEX(0x46AA3C));
        gfx_rect(cx - 6, cy + 3, 3, 3, HEX(0x5A3E26)); gfx_rect(cx + 5, cy + 7, 3, 3, HEX(0x5A3E26));
        break;
    case 28: // Gem Match: three gems
        gfx_circle(cx - 10, cy + 6, 7, HEX(0xFF4A5A));
        gfx_triangle(cx, cy - 15, cx - 8, cy - 4, cx + 8, cy - 4, HEX(0x4AA0FF)); gfx_triangle(cx - 8, cy - 4, cx + 8, cy - 4, cx, cy + 4, HEX(0x4AA0FF));
        gfx_round_rect(cx + 4, cy, 13, 13, 3, HEX(0x50D870));
        gfx_circle(cx - 12, cy + 4, 2, C_WHITE);
        break;
    case 29: // Ragdoll Lab: a stick figure flying
        gfx_circle(cx - 6, cy - 9, 5, HEX(0xF0C8A0));
        for (int i = 0; i < 8; i++) gfx_rect(cx - 4 + i, cy - 4 + i, 3, 3, HEX(0x4AA0FF));
        for (int i = 0; i < 7; i++) { gfx_rect(cx + 4 + i, cy + 4 - i / 2, 2, 2, HEX(0x3050A0)); gfx_rect(cx + 3 + i / 2, cy + 4 + i, 2, 2, HEX(0x3050A0)); }
        for (int i = 0; i < 8; i++) gfx_rect(cx - 2 - i, cy - 1 + i / 2, 2, 2, HEX(0xF0C8A0));
        break;
    case 31: // Text Reader: an open book
        gfx_triangle(cx - 15, cy - 10, cx, cy - 7, cx, cy + 12, HEX(0xF6F1E4)); gfx_triangle(cx - 15, cy - 10, cx - 15, cy + 9, cx, cy + 12, HEX(0xF6F1E4));
        gfx_triangle(cx + 15, cy - 10, cx, cy - 7, cx, cy + 12, HEX(0xE8E0CC)); gfx_triangle(cx + 15, cy - 10, cx + 15, cy + 9, cx, cy + 12, HEX(0xE8E0CC));
        for (int i = 0; i < 4; i++) { gfx_rect(cx - 12, cy - 5 + i * 4, 9, 1, C_DIM); gfx_rect(cx + 3, cy - 5 + i * 4, 9, 1, C_DIM); }
        break;
    case 33: // Camera: a camera body with a big lens
        gfx_round_rect(cx - 16, cy - 9, 32, 22, 5, HEX(0x2A2F38));
        gfx_round_rect(cx - 7, cy - 14, 14, 7, 2, HEX(0x2A2F38));
        gfx_circle(cx, cy + 2, 9, HEX(0xC8D0DA));
        gfx_circle(cx, cy + 2, 6, HEX(0x1A2A4A));
        gfx_circle(cx - 2, cy, 2, HEX(0x8AB8FF));
        gfx_circle(cx + 11, cy - 5, 2, C_RED);
        break;
    case 34: // Chess: a king and a pawn on a checkered square
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 4; c++)
                gfx_rect(cx - 14 + c * 7, cy - 14 + r * 7, 7, 7, (r + c) % 2 ? HEX(0xB2865B) : HEX(0xEED6AE));
        gfx_round_rect(cx - 6, cy - 3, 12, 12, 3, HEX(0x26262E));
        gfx_rect(cx - 1, cy - 13, 3, 11, HEX(0x26262E));
        gfx_rect(cx - 4, cy - 10, 9, 3, HEX(0x26262E));
        gfx_round_rect(cx - 8, cy + 8, 16, 4, 2, HEX(0x26262E));
        break;
    case 35: // Reversi: four discs
        gfx_circle(cx - 7, cy - 7, 7, HEX(0x22252C)); gfx_circle(cx + 7, cy - 7, 7, HEX(0xF4F1EA));
        gfx_circle(cx - 7, cy + 7, 7, HEX(0xF4F1EA)); gfx_circle(cx + 7, cy + 7, 7, HEX(0x22252C));
        break;
    case 36: // Whack-a-Mole: a mole in a hole
        gfx_circle(cx, cy + 8, 13, HEX(0x1A0F08));
        gfx_circle(cx, cy - 2, 10, HEX(0x8A5A34)); gfx_rect(cx - 10, cy - 2, 21, 9, HEX(0x8A5A34));
        gfx_circle(cx - 4, cy - 5, 2, C_BG); gfx_circle(cx + 4, cy - 5, 2, C_BG); gfx_circle(cx, cy + 1, 3, HEX(0xFF8AA0));
        gfx_rect(cx - 15, cy + 9, 31, 6, HEX(0x358A42));
        break;
    case 37: // Sudoku: a little grid with numbers
        gfx_rect(cx - 14, cy - 14, 28, 28, C_WHITE);
        for (int k = 1; k < 3; k++) { gfx_rect(cx - 14 + k * 9, cy - 14, 1, 28, HEX(0x1A2433)); gfx_rect(cx - 14, cy - 14 + k * 9, 28, 1, HEX(0x1A2433)); }
        gfx_text(cx - 11, cy - 15, "5", F_BOLD_S, HEX(0x1A2433), 0); gfx_text(cx + 7, cy - 6, "3", F_BOLD_S, HEX(0x2563C9), 0);
        gfx_text(cx - 2, cy + 3, "9", F_BOLD_S, HEX(0x1A2433), 0);
        break;
    case 38: // Dice & Coin: two dice
        gfx_round_rect(cx - 15, cy - 9, 18, 18, 4, C_WHITE); gfx_circle(cx - 10, cy - 4, 2, C_RED); gfx_circle(cx - 3, cy + 3, 2, C_RED);
        gfx_round_rect(cx + 1, cy - 13, 15, 15, 3, C_YELLOW); gfx_circle(cx + 8, cy - 6, 2, C_SEL_TEXT);
        break;
    case 39: // AI Vision: a face in scanner brackets
        gfx_circle(cx, cy, 9, HEX(0xF2C9A0));
        gfx_circle(cx - 3, cy - 2, 1, C_SEL_TEXT); gfx_circle(cx + 3, cy - 2, 1, C_SEL_TEXT);
        gfx_circle(cx, cy + 3, 3, C_SEL_TEXT); gfx_rect(cx - 3, cy, 7, 3, HEX(0xF2C9A0));
        gfx_rect(cx - 15, cy - 14, 7, 2, C_ACCENT); gfx_rect(cx - 15, cy - 14, 2, 7, C_ACCENT);
        gfx_rect(cx + 8, cy - 14, 7, 2, C_ACCENT); gfx_rect(cx + 13, cy - 14, 2, 7, C_ACCENT);
        gfx_rect(cx - 15, cy + 12, 7, 2, C_ACCENT); gfx_rect(cx - 15, cy + 7, 2, 7, C_ACCENT);
        gfx_rect(cx + 8, cy + 12, 7, 2, C_ACCENT); gfx_rect(cx + 13, cy + 7, 2, 7, C_ACCENT);
        break;
    case 18: // Drum Machine: a grid of pads
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 4; c++)
            {
                bool on = (r == 0 && (c == 0 || c == 2)) || (r == 1 && c == 1) || (r == 2 && c != 1);
                gfx_rect(cx - 15 + c * 8, cy - 11 + r * 8, 6, 6, on ? (r == 0 ? C_RED : r == 1 ? C_YELLOW : C_GREEN) : C_DIM);
            }
        break;
    case 40: // Runner: a little runner jumping over a crate, speed lines
        gfx_rect(cx + 3, cy + 5, 11, 10, HEX(0xA8743A)); gfx_rect(cx + 3, cy + 9, 11, 1, HEX(0x6B4A22)); gfx_rect(cx + 8, cy + 5, 1, 10, HEX(0x6B4A22));
        gfx_circle(cx - 5, cy - 9, 4, fg);
        gfx_round_rect(cx - 8, cy - 5, 7, 9, 3, fg);
        gfx_triangle(cx - 8, cy + 3, cx - 3, cy + 3, cx - 12, cy + 9, fg);
        gfx_triangle(cx - 4, cy + 3, cx, cy + 3, cx + 2, cy + 8, fg);
        gfx_rect(cx - 16, cy - 6, 5, 2, fg); gfx_rect(cx - 15, cy - 1, 4, 2, fg);
        break;
    case 41: // Tilt Racer: a road and the back of a red car
        gfx_triangle(cx - 4, cy - 14, cx + 4, cy - 14, cx + 15, cy + 14, HEX(0x50565E));
        gfx_triangle(cx - 4, cy - 14, cx - 15, cy + 14, cx + 15, cy + 14, HEX(0x50565E));
        gfx_rect(cx - 1, cy - 12, 2, 4, fg); gfx_rect(cx - 1, cy - 4, 2, 5, fg);
        gfx_round_rect(cx - 9, cy + 3, 18, 10, 3, HEX(0xFF3040)); gfx_rect(cx - 6, cy + 1, 12, 4, HEX(0xFF3040));
        gfx_rect(cx - 5, cy + 2, 10, 2, HEX(0x8FD0FF)); gfx_rect(cx - 8, cy + 7, 3, 2, C_YELLOW); gfx_rect(cx + 5, cy + 7, 3, 2, C_YELLOW);
        gfx_rect(cx - 9, cy + 12, 4, 3, HEX(0x101010)); gfx_rect(cx + 5, cy + 12, 4, 3, HEX(0x101010));
        break;
    case 42: // Air Hockey: two mallets and a puck
        gfx_rect(cx - 1, cy - 14, 2, 28, HEX(0xBFE4FF));
        gfx_circle(cx - 10, cy + 4, 6, HEX(0xFF4A4A)); gfx_circle(cx - 10, cy + 4, 3, HEX(0xFF9090));
        gfx_circle(cx + 10, cy - 5, 6, HEX(0x4AA8FF)); gfx_circle(cx + 10, cy - 5, 3, HEX(0x9AD0FF));
        gfx_circle(cx + 1, cy + 9, 4, HEX(0x101010));
        break;
    case 44: // Quick Draw: a burst with "!"
        for (int k = 0; k < 8; k++) { int dx = (k % 4 == 0) ? 0 : (k < 4 ? 1 : -1), dy = (k % 4 == 2) ? 0 : (k > 2 && k < 6 ? 1 : -1); gfx_triangle(cx, cy, cx + dx * 15 - dy * 3, cy + dy * 15 + dx * 3, cx + dx * 15 + dy * 3, cy + dy * 15 - dx * 3, C_YELLOW); }
        gfx_circle(cx, cy, 9, HEX(0xFF6A2A));
        gfx_rect(cx - 1, cy - 6, 3, 8, fg); gfx_rect(cx - 1, cy + 4, 3, 3, fg);
        break;
    case 45: // Pet: a round little creature
        gfx_circle(cx, cy + 2, 13, HEX(0xFFC4DE));
        gfx_circle(cx - 9, cy - 9, 4, HEX(0xFFC4DE)); gfx_circle(cx + 9, cy - 9, 4, HEX(0xFFC4DE));
        gfx_circle(cx - 5, cy, 2, HEX(0x202030)); gfx_circle(cx + 5, cy, 2, HEX(0x202030));
        gfx_circle(cx - 9, cy + 5, 2, HEX(0xFF7EA6)); gfx_circle(cx + 9, cy + 5, 2, HEX(0xFF7EA6));
        gfx_rect(cx - 2, cy + 6, 5, 2, HEX(0x202030));
        break;
    case 46: // Pixel Art: a pixel heart
    {
        static const char *heart[] = {".XX.XX.", "XXXXXXX", "XXXXXXX", ".XXXXX.", "..XXX..", "...X..."};
        for (int r = 0; r < 6; r++)
            for (int c = 0; c < 7; c++)
                if (heart[r][c] == 'X') gfx_rect(cx - 14 + c * 4, cy - 12 + r * 4, 4, 4, (r + c) % 3 ? HEX(0xFF4A6A) : HEX(0xFF90A8));
        gfx_rect(cx - 14, cy + 13, 28, 1, fg);
        break;
    }
    case 47: // Photo Booth: a photo strip
        gfx_rect(cx - 8, cy - 15, 16, 30, fg);
        for (int k = 0; k < 3; k++)
        {
            gfx_rect(cx - 6, cy - 13 + k * 9, 12, 7, k == 1 ? HEX(0xFFB454) : HEX(0x5AA9FF));
            gfx_circle(cx, cy - 10 + k * 9, 2, HEX(0xFFE0C0));
        }
        gfx_circle(cx + 12, cy - 10, 3, C_YELLOW);
        break;
    case 48: // Code Lab: puzzle blocks
        gfx_round_rect(cx - 13, cy - 13, 22, 7, 2, HEX(0xFFB454)); gfx_rect(cx - 8, cy - 7, 5, 2, HEX(0xFFB454));
        gfx_round_rect(cx - 9, cy - 4, 22, 7, 2, HEX(0x5AA9FF)); gfx_rect(cx - 4, cy + 2, 5, 2, HEX(0x5AA9FF));
        gfx_round_rect(cx - 9, cy + 5, 22, 7, 2, HEX(0xB98CFF));
        gfx_rect(cx - 13, cy - 6, 3, 18, HEX(0xFFB454)); gfx_round_rect(cx - 13, cy + 11, 12, 4, 2, HEX(0xFFB454));
        break;
    case 49: // Spin It!: a lucky wheel with a pointer
    {
        static const unsigned SC[6] = {0xFF5A5F, 0xFFB400, 0x3DC46B, 0x2E9BFF, 0xA66BFF, 0xFF7EB6};
        gfx_circle(cx, cy + 2, 15, HEX(0xE8B030));
        for (int k = 0; k < 6; k++)
        {
            float a0 = k * 1.0472f, a1 = a0 + 1.0472f;
            for (int q = 0; q < 3; q++)
            {
                float b0 = a0 + (a1 - a0) * q / 3, b1 = a0 + (a1 - a0) * (q + 1) / 3;
                gfx_triangle(cx, cy + 2, cx + (int)(cosf(b0) * 13), cy + 2 + (int)(sinf(b0) * 13), cx + (int)(cosf(b1) * 13), cy + 2 + (int)(sinf(b1) * 13),
                             HEX(SC[k]));
            }
        }
        gfx_circle(cx, cy + 2, 3, HEX(0xFFF3C4));
        gfx_triangle(cx - 5, cy - 16, cx + 5, cy - 16, cx, cy - 8, HEX(0xFF3048));
        break;
    }
    case 51: // Retro Games: an old game controller with a cable
        gfx_rect(cx - 1, cy - 16, 2, 8, HEX(0x303030));
        gfx_round_rect(cx - 16, cy - 8, 32, 17, 4, HEX(0xD8D8DC));
        gfx_rect(cx - 16, cy - 8, 32, 4, HEX(0x9A9AA4));
        gfx_rect(cx - 12, cy, 8, 2, HEX(0x101010)); gfx_rect(cx - 9, cy - 3, 2, 8, HEX(0x101010));
        gfx_circle(cx + 6, cy + 2, 3, HEX(0xE02030)); gfx_circle(cx + 12, cy + 1, 3, HEX(0xE02030));
        gfx_rect(cx - 3, cy + 3, 5, 2, HEX(0x505050));
        break;
    case 52: // Wolfenstein 3D: a stone wall with a blue door
        gfx_rect(cx - 16, cy - 12, 32, 24, HEX(0x6E6E78));
        for (int r = 0; r < 4; r++)
            for (int k = 0; k < 4; k++)
                gfx_rect(cx - 16 + k * 8 + (r & 1) * 4, cy - 12 + r * 6, 7, 5, HEX(((r * 3 + k) & 1) ? 0x8A8A96 : 0x7A7A86));
        gfx_rect(cx - 6, cy - 8, 12, 20, HEX(0x2A8A9A)); gfx_rect(cx - 1, cy - 8, 2, 20, HEX(0x1A6070));
        break;
    case 50: // Fizz Tap: a fizzy glass with foam and a straw
        gfx_rect(cx + 3, cy - 17, 2, 12, HEX(0xFF5A8A));
        gfx_triangle(cx - 10, cy - 8, cx + 10, cy - 8, cx + 7, cy + 14, HEX(0x6A2C10));
        gfx_triangle(cx - 10, cy - 8, cx + 7, cy + 14, cx - 7, cy + 14, HEX(0x6A2C10));
        gfx_round_rect(cx - 11, cy - 12, 22, 7, 3, HEX(0xF4E6CC));
        gfx_circle(cx - 6, cy - 12, 3, HEX(0xF4E6CC)); gfx_circle(cx + 1, cy - 13, 4, HEX(0xF4E6CC)); gfx_circle(cx + 7, cy - 12, 3, HEX(0xF4E6CC));
        gfx_circle(cx - 3, cy + 2, 1, HEX(0xC08A60)); gfx_circle(cx + 2, cy + 7, 1, HEX(0xC08A60)); gfx_circle(cx + 1, cy - 2, 1, HEX(0xC08A60));
        gfx_rect(cx - 7, cy - 4, 2, 14, HEX(0x9A5A30));
        break;
    case 53: // Math Music: a sawtooth sound wave coming out of "t"
        gfx_round_rect(cx - 15, cy - 13, 30, 26, 5, HEX(0x1A1030));
        for (int x = 0; x < 24; x++)
        {
            int v = ((x * 5) & 15) - 8;   // a saw wave, like t & 15
            gfx_rect(cx - 12 + x, cy + 2 - v, 1, 2, x < 12 ? C_YELLOW : C_PINK);
        }
        gfx_text(cx - 12, cy - 14, "t", F_BOLD_S, C_WHITE, 0);
        gfx_text(cx - 2, cy - 14, ">>", F_BOLD_S, HEX(0x9AE0FF), 0);
        break;
    case 63: // Voice Recorder: a microphone
        gfx_round_rect(cx - 6, cy - 15, 12, 19, 6, C_WHITE);
        for (int k = 0; k < 3; k++) gfx_rect(cx - 3, cy - 10 + k * 4, 6, 1, HEX(0xB02A3A));
        gfx_rect(cx - 10, cy - 3, 2, 7, C_WHITE); gfx_rect(cx + 8, cy - 3, 2, 7, C_WHITE);
        gfx_rect(cx - 8, cy + 4, 2, 3, C_WHITE); gfx_rect(cx + 6, cy + 4, 2, 3, C_WHITE);
        gfx_rect(cx - 6, cy + 7, 12, 2, C_WHITE);
        gfx_rect(cx - 1, cy + 9, 2, 5, C_WHITE); gfx_rect(cx - 6, cy + 14, 12, 2, C_WHITE);
        break;
    case 72: // Beat Stars: an arrow in a ring and a note
        gfx_ring(cx - 4, cy + 3, 11, 2, C_WHITE);
        gfx_triangle(cx - 10, cy + 1, cx + 2, cy + 1, cx - 4, cy + 9, C_YELLOW); gfx_rect(cx - 6, cy - 4, 4, 6, C_YELLOW);
        gfx_circle(cx + 9, cy - 4, 3, C_WHITE); gfx_line(cx + 11, cy - 4, cx + 11, cy - 15, 2, C_WHITE); gfx_line(cx + 11, cy - 15, cx + 15, cy - 11, 2, C_WHITE);
        break;
    case 66: // Sand Lab: sand falling on a heap, next to water
        gfx_circle(cx - 6, cy + 13, 9, HEX(0xFFE08A)); gfx_rect(cx - 16, cy + 8, 32, 7, HEX(0x3A8CF0));
        gfx_triangle(cx - 16, cy + 14, cx + 6, cy + 14, cx - 5, cy - 2, HEX(0xFFE08A));
        for (int k = 0; k < 6; k++) gfx_rect(cx - 6 + (k * 3) % 4, cy - 15 + k * 2, 2, 2, HEX(0xFFF0B0));
        gfx_triangle(cx + 6, cy - 2, cx + 14, cy - 2, cx + 10, cy - 14, HEX(0xFF6A20)); gfx_circle(cx + 10, cy - 3, 4, HEX(0xFF9A30)); gfx_circle(cx + 10, cy - 2, 2, HEX(0xFFE070));
        break;
    case 67: // Star Flight: a ring with a ship flying through
        gfx_rect(cx - 14, cy - 12, 2, 2, C_WHITE); gfx_rect(cx + 13, cy - 8, 2, 2, C_WHITE); gfx_rect(cx - 15, cy + 8, 1, 1, C_WHITE); gfx_rect(cx + 12, cy + 12, 1, 1, C_WHITE);
        gfx_ring(cx, cy, 14, 3, C_YELLOW);
        gfx_triangle(cx - 12, cy + 10, cx + 12, cy + 10, cx, cy - 8, HEX(0xE8EEFF));
        gfx_triangle(cx - 4, cy + 10, cx + 4, cy + 10, cx, cy - 8, HEX(0x9AB0FF));
        gfx_circle(cx - 6, cy + 11, 2, C_ORANGE); gfx_circle(cx + 6, cy + 11, 2, C_ORANGE);
        break;
    case 68: // Loud Bird: the bird and its sound
        gfx_circle(cx - 4, cy + 2, 11, HEX(0xFFF0B0)); gfx_circle(cx + 1, cy - 3, 4, C_WHITE); gfx_circle(cx + 2, cy - 3, 2, HEX(0x101010));
        gfx_triangle(cx + 5, cy + 1, cx + 13, cy - 2, cx + 5, cy + 4, HEX(0xE0401A)); gfx_triangle(cx + 5, cy + 5, cx + 11, cy + 9, cx + 4, cy + 8, HEX(0xE0401A));
        gfx_triangle(cx - 12, cy + 1, cx - 2, cy + 2, cx - 10, cy + 9, HEX(0xE8A030));
        gfx_arc(cx + 4, cy + 1, 13, 2, 35, 85, C_WHITE); gfx_arc(cx + 4, cy - 2, 18, 2, 30, 65, C_WHITE);
        break;
    case 69: // Time-lapse: a clock in a film strip
        gfx_round_rect(cx - 16, cy - 12, 32, 24, 3, HEX(0x0E2A34));
        for (int k = 0; k < 5; k++) { gfx_rect(cx - 13 + k * 6, cy - 10, 3, 2, C_WHITE); gfx_rect(cx - 13 + k * 6, cy + 8, 3, 2, C_WHITE); }
        gfx_circle(cx, cy, 7, C_WHITE); gfx_line(cx, cy, cx, cy - 4, 2, C_RED); gfx_line(cx, cy, cx + 3, cy + 1, 2, HEX(0x101010));
        break;
    case 70: // Room Monitor: a thermometer and a line
        gfx_round_rect(cx - 12, cy - 15, 8, 22, 4, C_WHITE); gfx_circle(cx - 8, cy + 9, 6, C_WHITE);
        gfx_circle(cx - 8, cy + 9, 4, HEX(0xFF3048)); gfx_rect(cx - 9, cy - 7, 3, 14, HEX(0xFF3048));
        gfx_line(cx + 1, cy + 8, cx + 5, cy - 1, 2, C_YELLOW); gfx_line(cx + 5, cy - 1, cx + 9, cy + 3, 2, C_YELLOW); gfx_line(cx + 9, cy + 3, cx + 14, cy - 9, 2, C_YELLOW);
        break;
    case 71: // Space Synth: a planet with a ring and a note
        gfx_circle(cx - 2, cy + 3, 9, HEX(0xFF8AD0)); gfx_circle(cx - 5, cy, 4, HEX(0xFFC0E8));
        gfx_line(cx - 15, cy + 8, cx + 11, cy - 2, 2, HEX(0xFFE8A0));
        gfx_circle(cx + 6, cy - 6, 2, C_WHITE); gfx_circle(cx + 13, cy - 8, 2, C_WHITE);
        gfx_line(cx + 8, cy - 6, cx + 8, cy - 15, 2, C_WHITE); gfx_line(cx + 15, cy - 8, cx + 15, cy - 16, 2, C_WHITE); gfx_line(cx + 8, cy - 15, cx + 15, cy - 16, 2, C_WHITE);
        break;
    case 64: // Sound Show: colored bars
    {
        static const uint8_t H[7] = {10, 20, 14, 27, 18, 24, 9};
        const uint16_t K[7] = {HEX(0xFF5C5C), HEX(0xFFA040), HEX(0xFFE040), HEX(0x50E080), HEX(0x40C8FF), HEX(0x7A8CFF), HEX(0xE070FF)};
        for (int k = 0; k < 7; k++) gfx_round_rect(cx - 14 + k * 4, cy + 13 - H[k], 3, H[k], 1, K[k]);
        break;
    }
    case 65: // Tuner: a dial with a needle
        for (int k = -4; k <= 4; k++)
        {
            float a = k * 0.26f;
            gfx_rect(cx + (int)(sinf(a) * 15) - 1, cy + 8 - (int)(cosf(a) * 17) - 1, 3, 3, k == 0 ? C_GREEN : C_WHITE);
        }
        for (int k = 0; k < 13; k++) gfx_rect(cx - 1 + k / 4, cy + 8 - k, 2, 2, C_YELLOW);
        gfx_circle(cx, cy + 9, 3, C_YELLOW);
        break;
    case 54: // Metronome: a wooden pyramid with a swinging arm
        gfx_triangle(cx - 12, cy + 13, cx + 12, cy + 13, cx - 5, cy - 14, HEX(0xC8843A));
        gfx_triangle(cx + 12, cy + 13, cx + 5, cy - 14, cx - 5, cy - 14, HEX(0xC8843A));
        gfx_rect(cx - 8, cy + 3, 16, 3, HEX(0x6B3A1A));
        for (int i = 0; i < 9; i++) gfx_rect(cx - 1 + i, cy + 4 - i * 2, 2, 2, fg);
        gfx_rect(cx + 3, cy - 6, 5, 3, C_YELLOW);
        break;
    case 55: // To-Do: a list with ticks
        gfx_round_rect(cx - 13, cy - 14, 26, 28, 4, C_WHITE);
        for (int r = 0; r < 3; r++)
        {
            int y = cy - 9 + r * 8;
            gfx_rect(cx - 9, y, 5, 5, r < 2 ? C_GREEN : C_DIM);
            if (r < 2) gfx_rect(cx - 8, y + 1, 3, 3, C_WHITE), gfx_rect(cx - 7, y + 2, 1, 1, C_GREEN);
            gfx_rect(cx - 2, y + 2, 11, 2, r < 2 ? HEX(0xA0A8B4) : HEX(0x404854));
        }
        break;
    case 56: // Converter: two arrows, there and back
        gfx_rect(cx - 12, cy - 6, 18, 3, fg); gfx_triangle(cx + 6, cy - 10, cx + 6, cy + 1, cx + 13, cy - 5, fg);
        gfx_rect(cx - 6, cy + 4, 18, 3, C_YELLOW); gfx_triangle(cx - 6, cy, cx - 6, cy + 11, cx - 13, cy + 5, C_YELLOW);
        break;
    case 57: // Flashlight: a torch and its beam
        gfx_triangle(cx - 2, cy - 4, cx + 15, cy - 15, cx + 15, cy + 7, HEX(0xFFF3B0));
        gfx_round_rect(cx - 15, cy - 4, 14, 9, 2, HEX(0x30343A));
        gfx_rect(cx - 3, cy - 6, 4, 13, HEX(0x50565E));
        gfx_rect(cx - 11, cy - 1, 3, 3, C_RED);
        break;
    case 58: // Morse Code: dots and dashes
        gfx_circle(cx - 10, cy - 7, 3, fg); gfx_round_rect(cx - 4, cy - 9, 14, 5, 2, fg);
        gfx_round_rect(cx - 13, cy + 1, 14, 5, 2, C_YELLOW); gfx_circle(cx + 6, cy + 3, 3, C_YELLOW); gfx_circle(cx + 13, cy + 3, 2, C_YELLOW);
        gfx_circle(cx - 6, cy + 12, 2, fg); gfx_circle(cx + 1, cy + 12, 2, fg);
        break;
    case 59: // Life: a little glider in a grid
    {
        static const char *g[5] = {".X...", "..X..", "XXX..", ".....", "...XX"};
        for (int r = 0; r < 5; r++)
            for (int c = 0; c < 5; c++)
                gfx_rect(cx - 14 + c * 6, cy - 14 + r * 6, 5, 5, g[r][c] == 'X' ? C_GREEN : HEX(0x174A3C));
        break;
    }
    case 60: // Fractals: the famous apple man shape
        gfx_circle(cx + 3, cy, 10, HEX(0x101040));
        gfx_circle(cx - 9, cy, 5, HEX(0x101040));
        gfx_circle(cx - 15, cy, 2, HEX(0x101040));
        for (int k = 0; k < 8; k++) gfx_circle(cx + 3 + (int)(11 * cosf(k * 0.785f)), cy + (int)(11 * sinf(k * 0.785f)), 2, k % 2 ? C_ORANGE : C_YELLOW);
        gfx_circle(cx - 9, cy - 5, 1, C_PINK); gfx_circle(cx - 9, cy + 5, 1, C_PINK);
        break;
    case 62: // Data Music: colored squares of data turning into a sound wave
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 4; c++)
                gfx_rect(cx - 15 + c * 6, cy - 12 + r * 6, 5, 5, (r * 4 + c) % 3 == 0 ? HEX(0xFF5A8A) : (r * 4 + c) % 3 == 1 ? HEX(0xFFD23A) : HEX(0x5AE0FF));
        for (int k = 0; k < 8; k++) gfx_rect(cx + 6 + k * 1, cy - 2 - (int)(6 * sinf(k * 0.9f)), 2, 2, C_WHITE);
        for (int k = 0; k < 16; k++) gfx_rect(cx - 15 + k * 2, cy + 8 - (int)(4 * sinf(k * 0.8f)), 2, 2, C_WHITE);
        break;
    case 73: // Quick Math: plus, minus, times, equals
        gfx_rect(cx - 13, cy - 8, 11, 3, fg); gfx_rect(cx - 9, cy - 12, 3, 11, fg);
        gfx_rect(cx + 3, cy - 8, 11, 3, C_YELLOW);
        gfx_line(cx - 12, cy + 4, cx - 4, cy + 12, 3, C_YELLOW); gfx_line(cx - 4, cy + 4, cx - 12, cy + 12, 3, C_YELLOW);
        gfx_rect(cx + 3, cy + 5, 11, 3, fg); gfx_rect(cx + 3, cy + 10, 11, 3, fg);
        break;
    case 74: // Code Breaker: a lock with a code
        gfx_ring(cx, cy - 6, 8, 3, fg);
        gfx_round_rect(cx - 13, cy - 4, 26, 18, 4, C_YELLOW);
        for (int k = 0; k < 4; k++) gfx_rect(cx - 10 + k * 5 + k / 2, cy + 3, 4, 4, HEX(0x3A2A08));
        break;
    case 75: // Lights Out: 9 lamps, some are on
        for (int k = 0; k < 9; k++) gfx_round_rect(cx - 14 + k % 3 * 10, cy - 14 + k / 3 * 10, 8, 8, 2, (0x0BA >> k & 1) ? HEX(0xFFE066) : HEX(0x3A3410));
        break;
    case 76: // Drum Pad: 16 pads, one lights up
        for (int k = 0; k < 16; k++) gfx_round_rect(cx - 15 + k % 4 * 8, cy - 15 + k / 4 * 8, 7, 7, 2, k == 5 ? C_WHITE : k == 10 ? C_YELLOW : k % 3 ? HEX(0xFF7AA8) : HEX(0xFFB3CC));
        break;
    case 61: // Chill: a fish with bubbles
        gfx_circle(cx - 2, cy + 2, 9, HEX(0xFF9A3A));
        gfx_triangle(cx + 6, cy + 2, cx + 15, cy - 6, cx + 15, cy + 10, HEX(0xFF9A3A));
        gfx_circle(cx - 6, cy, 2, C_WHITE); gfx_circle(cx - 6, cy, 1, HEX(0x101010));
        gfx_circle(cx - 12, cy - 10, 2, HEX(0x9AE0FF)); gfx_circle(cx - 8, cy - 14, 1, HEX(0x9AE0FF));
        break;
    }
}

