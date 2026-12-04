// Games: a menu of small games, plus a shortcut to DOOM.
#include "games.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "mpu.h"
#include "touch.h"
#include "topbar.h"
#include "help.h"
#include "theme.h"

typedef struct {
    const char *name;
    const char *about;
    const char *best_key;   // NULL = no score
    const char *best_fmt;   // printf format for the best score
    void (*run)(void);
    int icon;
    unsigned color;         // the tile color
    uint8_t cat;            // which tabs it shows in
    bool fresh;             // "NEW" badge
    const char *label;      // shorter name under the tile (NULL = name)
} game_t;

// Games tabs
#define T_ACT 1
#define T_PUZ 2
#define T_BRD 4
#define T_2P 8
#define T_TILT 16
#define T_FUN 32
static const char *const GAME_TABS[] = {"All", "Action", "Puzzle", "Board", "2 Players", "Tilt", "Fun"};   // (must fit in 320 px)
// Studio tabs
#define T_MAKE 1
#define T_MUS 2
#define T_CAM 4
#define T_TOOL 8
static const char *const STUDIO_TABS[] = {"All", "Make", "Music", "Camera", "Tools"};

static const game_t games[] = {
    {"Fizz Tap", "Pour drinks to the line: go for PERFECT!", "fizz", "Best: %d", game_fizz, 50, 0xE0458A, T_ACT | T_FUN, true, NULL},
    {"Spin It!", "Yes or no? What to eat? The wheel decides", NULL, NULL, game_spin, 49, 0x7A3FD0, T_FUN, true, "Spin It"},
    {"Runner", "Jump, duck and run as far as you can", "runner", "Best: %d m", game_runner, 40, 0xFF8A3D, T_ACT, true, NULL},
    {"Tilt Racer", "3D racing: tilt to steer, beat the clock", "racer", "Best: %d m", game_racer, 41, 0xE0344A, T_ACT | T_TILT, true, NULL},
    {"Pet", "Your own little pet to take care of", NULL, NULL, game_pet, 45, 0xFF7EB6, T_FUN, true, NULL},
    {"Air Hockey", "Score in the other goal: CPU or 2 players", "hockey", "Wins vs CPU: %d", game_hockey, 42, 0x2B8CD9, T_ACT | T_2P, true, NULL},
    {"Quick Draw", "Wait for DRAW!, then be the fastest", "quickms", "Fastest: %d ms", game_quickdraw, 44, 0xB8863B, T_2P | T_ACT, true, NULL},
    {"DOOM", "DOOM / DOOM II / Freedoom from the SD card", NULL, NULL, NULL, 0, 0x5A1414, T_ACT, false, NULL},
    {"Wolfenstein 3D", "The classic 3D maze shooter (game files on the SD card)", NULL, NULL, NULL, 52, 0x3E4A34, T_ACT, true, "Wolf 3D"},
    {"Retro Games", "NES, Game Boy, Sega, SNES... from the SD card", NULL, NULL, NULL, 51, 0x5A2FA8, T_ACT | T_FUN, true, "Retro"},
    {"Blocks", "Stack falling blocks, clear full rows", "blocks", "Best: %d", game_blocks, 1, 0x5B3FA8, T_PUZ | T_ACT, false, NULL},
    {"Snake", "Eat, grow longer, don't bite yourself", "snake", "Best: %d", game_snake, 2, 0x1F7A4A, T_ACT, false, NULL},
    {"Mines", "Find every safe square", "mines", "Best time: %d s", game_mines, 3, 0x4A5568, T_PUZ, false, NULL},
    {"Maze", "Find the exit, levels get bigger", "maze", "Best level: %d", game_maze, 4, 0x14555A, T_PUZ, false, NULL},
    {"Chess", "CPU easy / medium / hard, or 2 players", "chess", "Wins vs hard CPU: %d", game_chess, 34, 0x6B5236, T_BRD | T_2P, false, NULL},
    {"Reversi", "Trap and flip discs: CPU or 2 players", "reversi", "Wins vs hard CPU: %d", game_reversi, 35, 0x1E6B3A, T_BRD | T_2P, false, NULL},
    {"Whack-a-Mole", "Bonk the moles, not the bombs!", "whack", "Best: %d", game_whack, 36, 0x4E8A2A, T_ACT, false, "Whack!"},
    {"Sudoku", "Number puzzle: easy, medium, hard", NULL, NULL, game_sudoku, 37, 0x2F4D7A, T_PUZ, false, NULL},
    {"Tic Tac Toe", "CPU easy / medium / hard, or 2 players", NULL, NULL, game_tictactoe, 5, 0x3A3F8F, T_BRD | T_2P, false, "Tic Tac"},
    {"Bricks", "Bounce the ball, break every brick", "bricks", "Best: %d", game_bricks, 6, 0x9A3B2A, T_ACT | T_TILT, false, NULL},
    {"Flashcards", "Study decks from the SD card (/flashcards)", NULL, NULL, game_flashcards, 7, 0x2B5F9E, T_PUZ, false, "Cards"},
    {"Star Shooter", "Stop the alien waves, grab the power-ups", "shooter", "Best: %d", game_shooter, 10, 0x2B2466, T_ACT | T_TILT, false, "Shooter"},
    {"Tiles", "Slide and merge the numbers up to 2048", "tiles", "Best: %d", game_tiles, 11, 0xB07A2A, T_PUZ, false, NULL},
    {"Memory", "Repeat the pattern of lights and sounds", "memory", "Best round: %d", game_memory, 12, 0x3D3D5C, T_PUZ, false, NULL},
    {"Four in a Row", "Line up four discs before the CPU does", "fourrow", "Wins vs hard CPU: %d", game_fourrow, 13, 0x1F4FA8, T_BRD | T_2P, false, "4 in a Row"},
    {"Marble Maze", "Tilt the device to roll the marble home", "marble", "Best level: %d", game_marble, 14, 0x7A5432, T_TILT | T_PUZ, false, "Marble"},
    {"Sorcery Clash", "3D arena fighter: 3 fighters vs the dummy", NULL, NULL, game_sorcery, 26, 0x4B2A7A, T_ACT, false, "Sorcery"},
    {"Block World", "Dig, build and craft in a world of blocks", NULL, NULL, game_world, 27, 0x3F7A2E, T_FUN, false, "Blocks 2D"},
    {"Gem Match", "Swap gems, make lines of 3, combos!", "gems", "Best level: %d", game_gems, 28, 0x7A2A6B, T_PUZ, false, "Gems"},
    {"Ragdoll Lab", "Physics sandbox: ragdolls, melons, bombs", NULL, NULL, game_ragdoll, 29, 0x8A4A2A, T_FUN | T_TILT, false, "Ragdoll"},
};
#define GAME_COUNT_INIT (int)(sizeof(games) / sizeof(games[0]))

static void run_beatlab(void) { app_drums(0); }
static void run_band(void) { app_drums(1); }
static void run_voice(void) { app_drums(2); }
static void run_chip(void) { app_drums(3); }

// Studio: the "make things" apps (opened from the Boot Manager)
static const game_t studio[] = {
    {"Pixel Art", "Draw pixel pictures, make your Runner hero", NULL, NULL, app_pixel, 46, 0xE0457B, T_MAKE, true, NULL},
    {"Code Lab", "Program a robot with blocks, draw with code", "codelab", "Levels done: %d", app_codelab, 48, 0x2E9E6B, T_MAKE, true, NULL},
    {"Photo Booth", "4 photos, cool filters, a photo strip", NULL, NULL, app_booth, 47, 0xD94A8C, T_CAM, true, "Booth"},
    {"Camera", "Photos, video, slow-mo, time-lapse (camera board)", NULL, NULL, app_camera, 33, 0x2C3440, T_CAM, false, NULL},
    {"AI Vision", "Tiny AI: faces + mood, hand gestures (camera board)", NULL, NULL, app_aivision, 39, 0x1F4E5A, T_CAM, false, NULL},
    {"Paint", "Draw and save PNG pictures on the SD card", NULL, NULL, app_paint, 17, 0xB0763A, T_MAKE, false, NULL},
    {"Notepad", "Type texts, saved in /texts on the SD card", NULL, NULL, app_notes, 19, 0x3A5A8A, T_MAKE, false, NULL},
    {"Beat Lab", "Electronic drum machine: beats and songs", NULL, NULL, run_beatlab, 18, 0x2A2A3A, T_MUS, false, NULL},
    {"Band Machine", "Drums, bass, guitar, piano, organ, strings", NULL, NULL, run_band, 20, 0x8A3A2A, T_MUS, false, "Band"},
    {"Voice Box", "Beatbox and choir: every sound is a voice", NULL, NULL, run_voice, 21, 0x6A2A7A, T_MUS, false, NULL},
    {"Chip Tune", "8-bit music like old game consoles", NULL, NULL, run_chip, 22, 0x2A6A3A, T_MUS, false, NULL},
    {"Melody Maker", "Piano roll like FL Studio: 4 instruments", NULL, NULL, app_melody, 23, 0x2A4A8A, T_MUS, false, "Melody"},
    {"Piano", "Play 16 instruments, or learn a song", NULL, NULL, app_piano, 24, 0x2A2A2A, T_MUS, false, NULL},
    {"Calculator", "Plus, minus, times, divided by", NULL, NULL, app_calc, 25, 0x4A4A5A, T_TOOL, false, "Calc"},
    {"Dice & Coin", "Roll dice, flip a coin, spin a wheel", NULL, NULL, app_dice, 38, 0x8A2A3A, T_TOOL, false, "Dice"},
    {"Text Reader", "Read the .txt files in /texts", NULL, NULL, app_reader, 31, 0x5A4A3A, T_TOOL, false, "Reader"},
};
#define STUDIO_COUNT (int)(sizeof(studio) / sizeof(studio[0]))

// the menu on screen: the games or the studio
static const game_t *list = games;
static int list_n = GAME_COUNT_INIT;
static const char *list_title = "GAMES";
static const char *last_key = "last";
static const char *const *tabs = GAME_TABS;
static int tab_n = 7;

// ------------------------------------------------------------------ tile icons

static void icon(int i, int cx, int cy, uint16_t fg, uint16_t bg)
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
    }
}

// ------------------------------------------------------------------ the menu
// A header, a row of tabs (All, Action, Puzzle...), a grid of colored tiles (4 across, it scrolls)
// and an info bar about the chosen game. START = how to play. Tap a tile = play it.

#define HDR_H 22
#define TAB_Y 25
#define TAB_H 18
#define GRID_Y 48
#define COLS 4
#define CELL_W 78
#define CELL_H 54
#define VIS_ROWS 3
#define TILE 38
#define INFO_Y 210

static int vis[64], vis_n;   // the games of the chosen tab (numbers in list[])
static int tab, sel, top_row;
static bool tab_focus;       // the joystick is on the tabs
static int tab_x[8], tab_w[8];

static void filter(void)
{
    vis_n = 0;
    int bit = tab == 0 ? 0xFF : 1 << (tab - 1);
    for (int i = 0; i < list_n; i++)
        if (list[i].cat & bit) vis[vis_n++] = i;
}

static uint16_t mix(unsigned rgb, int f)   // f 0..256: 0 = black, 256 = the color, more = lighter
{
    int r = rgb >> 16 & 255, g = rgb >> 8 & 255, b = rgb & 255;
    if (f <= 256) { r = r * f >> 8; g = g * f >> 8; b = b * f >> 8; }
    else { int k = f - 256; r += (255 - r) * k >> 8; g += (255 - g) * k >> 8; b += (255 - b) * k >> 8; }
    return HEX(r << 16 | g << 8 | b);
}

static void draw_tile(int i, int x, int y, bool s)
{
    const game_t *g = &list[i];
    uint16_t bg = HEX(g->color);
    if (s) gfx_round_rect(x - 3, y - 3, TILE + 6, TILE + 6, 13, th.bright);
    gfx_round_rect(x + 1, y + 3, TILE, TILE, 11, th.light ? HEX(0xC3CCD8) : HEX(0x03070D));      // shadow
    gfx_round_rect(x, y, TILE, TILE, 11, bg);
    gfx_round_rect(x + 3, y + 2, TILE - 6, TILE / 2 - 2, 9, mix(g->color, 300));   // a soft shine on the top half
    gfx_rect(x + 3, y + TILE / 2 - 6, TILE - 6, 6, mix(g->color, 300));
    gfx_rect(x + 2, y + TILE / 2, TILE - 4, TILE / 2 - 4, bg);
    gfx_round_rect(x + 2, y + TILE / 2, TILE - 4, TILE / 2 - 2, 9, bg);
    icon(g->icon, x + TILE / 2, y + TILE / 2, HEX(0xFFFFFF), bg);
    if (g->fresh)
    {
        gfx_round_rect(x + TILE - 22, y - 5, 26, 11, 5, HEX(0xFF3B5C));
        gfx_text(x + TILE - 19, y - 6, "NEW", F_BOLD_S, HEX(0xFFFFFF), 0);
    }
}

static void draw_menu(void)
{
    bool studio_list = list != games;
    uint16_t theme = studio_list ? C_PURPLE : th.accent;   // (Dark / Light + accent: Boot Manager > Settings)
    uint16_t gold = th.light ? HEX(0xB07800) : C_YELLOW;
    gfx_clear(th.bg);
    // a soft glow behind the header
    for (int k = 0; k < 4; k++) gfx_circle(40 + k * 90, -30, 70 - k * 6, th.light ? (k % 2 ? HEX(0xE4EAF2) : HEX(0xE9EEF5)) : (k % 2 ? HEX(0x0C1A2C) : HEX(0x0E1D31)));
    gfx_text(10, 3, list_title, F_BOLD, th.bright, 0);
    char t[48];
    int idx = vis_n ? sel : 0;
    snprintf(t, sizeof(t), "%d / %d", vis_n ? idx + 1 : 0, vis_n);
    gfx_text(16 + gfx_text_width(list_title, F_BOLD), 5, t, F_SMALL, th.dim, 0);
    const char *snd = sfx_enabled() ? "Sound on" : "Sound off";
    int sw = gfx_text_width(snd, F_SMALL) + 14;
    gfx_round_rect(SCREEN_W - 6 - sw, 3, sw, 16, 8, sfx_enabled() ? (th.light ? HEX(0xD3F2E2) : HEX(0x1E4A36)) : th.card);
    gfx_text(SCREEN_W + 1 - sw, 4, snd, F_SMALL, sfx_enabled() ? C_GREEN : th.muted, 0);
    gfx_text(SCREEN_W - 14 - sw - gfx_text_width("MENU: help", F_SMALL), 5, "MENU: help", F_SMALL, th.dim, 0);

    // tabs
    int x = 6;
    for (int i = 0; i < tab_n; i++)
    {
        int w = gfx_text_width(tabs[i], F_BOLD_S) + 9;
        tab_x[i] = x; tab_w[i] = w;
        bool on = i == tab;
        if (on && tab_focus) gfx_round_rect(x - 2, TAB_Y - 2, w + 4, TAB_H + 4, 11, th.bright);
        gfx_round_rect(x, TAB_Y, w, TAB_H, 9, on ? theme : th.card);
        gfx_text(x + 5, TAB_Y + 2, tabs[i], F_BOLD_S, on ? (studio_list ? HEX(0x0B0F17) : th.on_accent) : th.muted, 0);
        x += w + 3;
    }

    // the tiles (the grid scrolls so the chosen one is always on the screen)
    int rows = (vis_n + COLS - 1) / COLS;
    if (sel / COLS < top_row) top_row = sel / COLS;
    if (sel / COLS > top_row + VIS_ROWS - 1) top_row = sel / COLS - VIS_ROWS + 1;
    if (top_row > rows - VIS_ROWS) top_row = rows - VIS_ROWS > 0 ? rows - VIS_ROWS : 0;
    for (int k = top_row * COLS; k < vis_n && k < (top_row + VIS_ROWS) * COLS; k++)
    {
        int i = vis[k];
        int cx = 4 + (k % COLS) * CELL_W + CELL_W / 2, y = GRID_Y + (k / COLS - top_row) * CELL_H + 2;
        bool s = k == sel && !tab_focus;
        draw_tile(i, cx - TILE / 2, y - (s ? 1 : 0), s);
        const char *lab = list[i].label ? list[i].label : list[i].name;
        gfx_text_center(cx, y + TILE + 1, lab, s ? F_BOLD_S : F_SMALL, s ? th.bright : th.muted);
    }
    if (rows > VIS_ROWS)
    {
        int track = VIS_ROWS * CELL_H - 6, bh = track * VIS_ROWS / rows;
        gfx_round_rect(SCREEN_W - 4, GRID_Y + 2, 3, track, 1, th.card2);
        gfx_round_rect(SCREEN_W - 4, GRID_Y + 2 + (track - bh) * top_row / (rows - VIS_ROWS), 3, bh, 1, theme);
    }

    // the info bar
    gfx_rect(0, INFO_Y, SCREEN_W, SCREEN_H - INFO_Y, th.bar);
    gfx_rect(0, INFO_Y, SCREEN_W, 1, th.line);
    if (vis_n)
    {
        const game_t *g = &list[vis[sel]];
        gfx_round_rect(6, INFO_Y + 5, 4, 22, 2, HEX(g->color) == 0 ? theme : mix(g->color, 380));
        gfx_text(16, INFO_Y + 2, g->name, F_BOLD_S, th.bright, 150);
        gfx_text(16, INFO_Y + 16, g->about, F_SMALL, th.muted, 296);
        if (g->best_key)
        {
            int v = score_load(g->best_key, -1);
            if (v >= 0)
            {
                snprintf(t, sizeof(t), g->best_fmt, v);
                int tw = gfx_text_width(t, F_BOLD_S);
                gfx_triangle(SCREEN_W - 18 - tw, INFO_Y + 12, SCREEN_W - 14 - tw, INFO_Y + 4, SCREEN_W - 10 - tw, INFO_Y + 12, gold);
                gfx_text(SCREEN_W - 6 - tw, INFO_Y + 2, t, F_BOLD_S, gold, 0);
            }
        }
    }
    lcd_flush();
}

// start a game; the motion sensor is only switched on for the games that use it
static void run_game(const game_t *g)
{
    score_save(last_key, (int)(g - list));
    if (!g->run)   // these are other programs on the flash
    {
        if (!strcmp(g->name, "Wolfenstein 3D")) launch_partition("wolf3d", "Wolfenstein 3D");
        else if (!strcmp(g->name, "Retro Games"))
        {
            // the console + game picker is in the Boot Manager: it opens it right away
            nvs_handle_t h;
            if (nvs_open("bootmenu", NVS_READWRITE, &h) == ESP_OK) { nvs_set_i32(h, "goto_retro", 1); nvs_commit(h); nvs_close(h); }
            exit_to_bootmenu();
        }
        else launch_partition("prboom-go", "DOOM");
        return;
    }
    help_current = g->name;
    help_color = mix(g->color, 420);
    help_first_time(g->name, help_color);
    if (g->run == game_marble || g->run == game_ragdoll || g->run == game_spin || g->run == game_fizz ||
        g->run == app_dice || g->run == game_racer || g->run == game_pet) mpu_on();
    g->run();
    mpu_off();
    tilt_steer = false;
    help_current = NULL;
    // throw away anything pressed while leaving the game
    for (int i = 0; i < 20; i++) { input_poll(); vTaskDelay(pdMS_TO_TICKS(5)); }
}

static void set_tab(int t, int keep)
{
    tab = (t + tab_n) % tab_n;
    filter();
    sel = 0;
    for (int k = 0; k < vis_n; k++) if (vis[k] == keep) sel = k;
    top_row = 0;
}

void app_main(void)
{
    // Next power-on goes back to the Boot Manager
    const esp_partition_t *bm = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
    if (bm && esp_ota_get_boot_partition() != bm)
        esp_ota_set_boot_partition(bm);

    if (nvs_flash_init() != ESP_OK) { nvs_flash_erase(); nvs_flash_init(); }
    topbar_init();
    lcd_init();
    input_init();
    sfx_init();
    sfx_set_enabled(score_load("sound", 1));
    mpu_init();   // motion sensor (optional): tilt + shake
    touch_init(); // touch screen (optional)

    // one time (2026-12-02): forget what the tests on the build PC left behind (scores, the test pet,
    // "how to play" already seen, the camera left in slow-mo), so everything starts fresh
    if (!score_load("cln1202", 0))
    {
        static const char *const keys[] = {"runner", "racer", "codelab", "hockey", "quickms", "px_slot", "booth_f",
                                           "cam_mode", "ctl_racer", "hk_opp", "tug_opp", "qd_mode", "last", "last_s", "tab", "tab_s"};
        static const char *const seen[] = {"Sorcery Clash", "Circuit Lab", "Runner", "Tilt Racer", "Pet", "Pixel Art",
                                           "Code Lab", "Photo Booth", "Beat Lab", "Camera", "Air Hockey", "Tug of War", "Quick Draw"};
        nvs_handle_t c;
        if (nvs_open("games", NVS_READWRITE, &c) == ESP_OK)
        {
            for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) nvs_erase_key(c, keys[i]);
            for (unsigned i = 0; i < sizeof(seen) / sizeof(seen[0]); i++)
            {
                uint32_t hh = 5381;
                for (const char *q = seen[i]; *q; q++) hh = hh * 33 + (unsigned char)*q;
                char k[12];
                snprintf(k, sizeof(k), "h%08lx", (unsigned long)(hh & 0x0FFFFFFF));
                nvs_erase_key(c, k);
            }
            nvs_set_i32(c, "cln1202", 1);
            nvs_commit(c);
            nvs_close(c);
        }
        if (nvs_open("pet", NVS_READWRITE, &c) == ESP_OK) { nvs_erase_key(c, "st"); nvs_commit(c); nvs_close(c); }
    }

    // which menu? The Boot Manager tells us: 0 = Games, 1 = Studio
    nvs_handle_t h;
    int32_t mode = 0;
    if (nvs_open("bootmenu", NVS_READWRITE, &h) == ESP_OK)
    {
        nvs_get_i32(h, "mode", &mode);
        nvs_erase_key(h, "mode");
        nvs_commit(h);
        nvs_close(h);
    }
    // straight into one app (from the Boot Manager home screen): 2 = Camera, 3 = touch screen setup
    if (mode == 2) { sd_mount(); app_camera(); exit_to_bootmenu(); }
    if (mode == 3) { touch_setup(); exit_to_bootmenu(); }
    if (mode == 1) { list = studio; list_n = STUDIO_COUNT; list_title = "STUDIO"; last_key = "last_s"; tabs = STUDIO_TABS; tab_n = 5; }

    int last = score_load(last_key, 0);
    if (last < 0 || last >= list_n) last = 0;
    set_tab(score_load(mode == 1 ? "tab_s" : "tab", 0), last);
    bool dirty = true;
    while (1)
    {
        input_event_t ev = game_input();
        int old = sel, old_tab = tab;
        bool old_focus = tab_focus;
        if (tab_focus)
        {
            if (ev == EV_LEFT) set_tab(tab - 1, vis_n ? vis[sel] : 0);
            else if (ev == EV_RIGHT) set_tab(tab + 1, vis_n ? vis[sel] : 0);
            else if ((ev == EV_DOWN || ev == EV_SELECT) && vis_n) tab_focus = false;
            else if (ev == EV_STOP) exit_to_bootmenu();
        }
        else
        {
            if (ev == EV_LEFT && vis_n) sel = (sel + vis_n - 1) % vis_n;
            else if (ev == EV_RIGHT && vis_n) sel = (sel + 1) % vis_n;
            else if (ev == EV_UP) { if (sel >= COLS) sel -= COLS; else tab_focus = true; }
            else if (ev == EV_DOWN) sel = sel + COLS < vis_n ? sel + COLS : (sel / COLS < (vis_n - 1) / COLS ? vis_n - 1 : sel);
            else if (ev == EV_STOP) exit_to_bootmenu();   // GPIO3 or B = back to the Boot Manager
            else if (ev == EV_SELECT_LONG && vis_n) { help_show(list[vis[sel]].name, mix(list[vis[sel]].color, 420)); dirty = true; }
            else if (ev == EV_SELECT && vis_n) { SFX_SELECT(); run_game(&list[vis[sel]]); dirty = true; }
        }
        if (ev == EV_OPTION) dirty = true;   // SELECT already switched the sound in game_input()

        // touch: tap a tab, tap a tile = play it, tap the info bar = how to play
        int tx, ty;
        if (touch_tap(&tx, &ty))
        {
            if (ty >= TAB_Y - 3 && ty < TAB_Y + TAB_H + 3)
            {
                for (int i = 0; i < tab_n; i++)
                    if (tx >= tab_x[i] && tx < tab_x[i] + tab_w[i]) set_tab(i, vis_n ? vis[sel] : 0);
            }
            else if (ty >= GRID_Y && ty < GRID_Y + VIS_ROWS * CELL_H)
            {
                int c = (tx - 4) / CELL_W, r = (ty - GRID_Y) / CELL_H, k = (top_row + r) * COLS + c;
                if (c >= 0 && c < COLS && k < vis_n)
                {
                    sel = k;
                    tab_focus = false;
                    draw_menu();
                    SFX_SELECT();
                    run_game(&list[vis[sel]]);
                    dirty = true;
                }
            }
            else if (ty >= INFO_Y && vis_n) { help_show(list[vis[sel]].name, mix(list[vis[sel]].color, 420)); dirty = true; }
            else if (ty < TAB_Y - 3 && top_row > 0) { sel -= COLS; if (sel < 0) sel = 0; }
        }
        if (tab != old_tab) score_save(mode == 1 ? "tab_s" : "tab", tab);
        if (sel != old || tab != old_tab || tab_focus != old_focus) { SFX_MOVE(); dirty = true; }
        if (dirty) { draw_menu(); dirty = false; }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
