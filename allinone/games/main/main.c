// Games: a menu of small games, plus a shortcut to DOOM.
#include "games.h"
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "mpu.h"
#include "touch.h"
#include "topbar.h"

typedef struct {
    const char *name;
    const char *about;
    const char *best_key;   // NULL = no score
    const char *best_fmt;   // printf format for the best score
    void (*run)(void);
    int icon;
} game_t;

static const game_t games[] = {
    {"DOOM", "DOOM / DOOM II / Freedoom from the SD card", NULL, NULL, NULL, 0},
    {"Blocks", "Stack falling blocks, clear full rows", "blocks", "Best: %d", game_blocks, 1},
    {"Snake", "Eat, grow longer, don't bite yourself", "snake", "Best: %d", game_snake, 2},
    {"Mines", "Find every safe square", "mines", "Best time: %d s", game_mines, 3},
    {"Maze", "Find the exit, levels get bigger", "maze", "Best level: %d", game_maze, 4},
    {"Chess", "CPU easy / medium / hard, or 2 players", "chess", "Wins vs hard CPU: %d", game_chess, 34},
    {"Reversi", "Trap and flip discs: CPU or 2 players", "reversi", "Wins vs hard CPU: %d", game_reversi, 35},
    {"Whack-a-Mole", "Bonk the moles, not the bombs!", "whack", "Best: %d", game_whack, 36},
    {"Sudoku", "Number puzzle: easy, medium, hard", NULL, NULL, game_sudoku, 37},
    {"Tic Tac Toe", "CPU easy / medium / hard, or 2 players", NULL, NULL, game_tictactoe, 5},
    {"Bricks", "Bounce the ball, break every brick", "bricks", "Best: %d", game_bricks, 6},
    {"Flashcards", "Study decks from the SD card (/flashcards)", NULL, NULL, game_flashcards, 7},
    {"Paddle", "Table tennis against the CPU, first to 7", "paddle", "Wins: %d", game_paddle, 8},
    {"Hopper", "Hop through the gaps between the pillars", "hopper", "Best: %d", game_hopper, 9},
    {"Star Shooter", "Stop the alien waves, grab the power-ups", "shooter", "Best: %d", game_shooter, 10},
    {"Tiles", "Slide and merge the numbers up to 2048", "tiles", "Best: %d", game_tiles, 11},
    {"Memory", "Repeat the pattern of lights and sounds", "memory", "Best round: %d", game_memory, 12},
    {"Four in a Row", "Line up four discs before the CPU does", "fourrow", "Wins vs hard CPU: %d", game_fourrow, 13},
    {"Marble Maze", "Tilt the device to roll the marble home", "marble", "Best level: %d", game_marble, 14},
    {"Fortune Ball", "Ask a question and shake for the answer", NULL, NULL, game_fortune, 15},
    {"Spirit Level", "A bubble level - is your desk straight?", NULL, NULL, game_level, 16},
    {"Sorcery Clash", "3D arena fighter: 3 fighters vs the dummy", NULL, NULL, game_sorcery, 26},
    {"Block World", "Dig, build and craft in a world of blocks", NULL, NULL, game_world, 27},
    {"Gem Match", "Swap gems, make lines of 3, combos!", "gems", "Best level: %d", game_gems, 28},
    {"Ragdoll Lab", "Physics sandbox: ragdolls, melons, bombs", NULL, NULL, game_ragdoll, 29},
    {"Circuit Lab", "Build circuits: LEDs, motors, buzzers", NULL, NULL, game_circuit, 30},
};
#define GAME_COUNT_INIT (int)(sizeof(games) / sizeof(games[0]))

static void run_beatlab(void) { app_drums(0); }
static void run_band(void) { app_drums(1); }
static void run_voice(void) { app_drums(2); }
static void run_chip(void) { app_drums(3); }

// Studio: the "make things" apps (opened from the Boot Manager)
static const game_t studio[] = {
    {"Camera", "Photos, video, slow-mo, time-lapse (camera board)", NULL, NULL, app_camera, 33},
    {"AI Vision", "Tiny AI: faces + mood, hand gestures (camera board)", NULL, NULL, app_aivision, 39},
    {"Paint", "Draw and save PNG pictures on the SD card", NULL, NULL, app_paint, 17},
    {"Notepad", "Type texts, saved in /texts on the SD card", NULL, NULL, app_notes, 19},
    {"Beat Lab", "Electronic drum machine: beats and songs", NULL, NULL, run_beatlab, 18},
    {"Band Machine", "Drums, bass, guitar, piano, organ, strings", NULL, NULL, run_band, 20},
    {"Voice Box", "Beatbox and choir: every sound is a voice", NULL, NULL, run_voice, 21},
    {"Chip Tune", "8-bit music like old game consoles", NULL, NULL, run_chip, 22},
    {"Melody Maker", "Piano roll like FL Studio: 4 instruments", NULL, NULL, app_melody, 23},
    {"Piano", "Play 16 instruments, or learn a song", NULL, NULL, app_piano, 24},
    {"Calculator", "Plus, minus, times, divided by", NULL, NULL, app_calc, 25},
    {"Dice & Coin", "Roll dice, flip a coin, spin a wheel", NULL, NULL, app_dice, 38},
    {"Text Reader", "Read the .txt files in /texts", NULL, NULL, app_reader, 31},
    {"IR Remote", "Test the infrared remote (receiver on GPIO17)", NULL, NULL, app_irremote, 32},
};
#define STUDIO_COUNT (int)(sizeof(studio) / sizeof(studio[0]))

// the menu on screen: the games or the studio
static const game_t *list = games;
static int list_n = GAME_COUNT_INIT;
static const char *list_title = "GAMES";
static const char *last_key = "last";
#define COLS 3
#define TILE_W 98
#define TILE_H 54
#define GRID_X 9
#define GRID_Y 38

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
    case 8: // Paddle
        gfx_rect(cx - 9, cy - 12, 18, 4, C_PINK);
        gfx_rect(cx - 9, cy + 8, 18, 4, C_ACCENT);
        gfx_circle(cx + 4, cy - 1, 3, fg);
        for (int x = -12; x < 12; x += 6) gfx_rect(cx + x, cy + 1, 3, 1, C_DIM);
        break;
    case 9: // Hopper
        gfx_rect(cx + 6, cy - 14, 8, 9, C_GREEN);
        gfx_rect(cx + 6, cy + 6, 8, 9, C_GREEN);
        gfx_circle(cx - 6, cy, 6, C_YELLOW);
        gfx_rect(cx - 12, cy - 1, 6, 4, C_ORANGE);
        gfx_triangle(cx, cy, cx + 4, cy + 1, cx, cy + 3, C_RED);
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
    case 15: // Fortune Ball
        gfx_circle(cx, cy, 13, HEX(0x15151C));
        gfx_circle(cx, cy, 7, HEX(0x0A0F3A));
        gfx_triangle(cx - 5, cy - 3, cx + 5, cy - 3, cx, cy + 5, HEX(0x2F48D6));
        gfx_circle(cx - 6, cy - 7, 2, HEX(0x3A3A48));
        break;
    case 16: // Spirit Level: a bar with a bubble
        gfx_round_rect(cx - 15, cy - 6, 30, 12, 5, HEX(0x6E8F2A));
        gfx_circle(cx + 2, cy, 4, HEX(0xF2FFE0));
        gfx_rect(cx - 6, cy - 6, 1, 12, HEX(0x4E6A20));
        gfx_rect(cx + 7, cy - 6, 1, 12, HEX(0x4E6A20));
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
    case 30: // Circuit Lab: a battery and a glowing LED
        gfx_rect(cx - 14, cy - 12, 28, 2, C_WHITE); gfx_rect(cx - 14, cy + 10, 28, 2, C_WHITE);
        gfx_rect(cx - 14, cy - 12, 2, 24, C_WHITE); gfx_rect(cx + 12, cy - 12, 2, 24, C_WHITE);
        gfx_round_rect(cx - 19, cy - 6, 12, 14, 2, HEX(0x303844)); gfx_rect(cx - 15, cy - 9, 4, 3, C_RED);
        gfx_circle(cx + 13, cy, 7, HEX(0xFF5050)); gfx_circle(cx + 13, cy, 3, C_WHITE);
        break;
    case 31: // Text Reader: an open book
        gfx_triangle(cx - 15, cy - 10, cx, cy - 7, cx, cy + 12, HEX(0xF6F1E4)); gfx_triangle(cx - 15, cy - 10, cx - 15, cy + 9, cx, cy + 12, HEX(0xF6F1E4));
        gfx_triangle(cx + 15, cy - 10, cx, cy - 7, cx, cy + 12, HEX(0xE8E0CC)); gfx_triangle(cx + 15, cy - 10, cx + 15, cy + 9, cx, cy + 12, HEX(0xE8E0CC));
        for (int i = 0; i < 4; i++) { gfx_rect(cx - 12, cy - 5 + i * 4, 9, 1, C_DIM); gfx_rect(cx + 3, cy - 5 + i * 4, 9, 1, C_DIM); }
        break;
    case 32: // IR Remote: a small black remote with buttons
        gfx_round_rect(cx - 9, cy - 15, 18, 30, 5, HEX(0x1C1C20));
        gfx_circle(cx - 4, cy - 10, 2, C_RED);
        for (int r = 0; r < 4; r++) for (int c = 0; c < 3; c++) gfx_rect(cx - 6 + c * 5, cy - 4 + r * 4, 3, 2, C_WHITE);
        for (int i = 0; i < 3; i++) gfx_rect(cx + 11 + i * 3, cy - 12 - i * 2, 1, 4 + i * 4, C_RED);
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
    }
}

static int top_row;   // first visible row of tiles

static void draw_menu(int sel)
{
    bool studio_list = list != games;
    uint16_t theme = studio_list ? C_PURPLE : C_ACCENT;
    gfx_clear(C_BG);
    // header: a badge, the title, which tile of how many, and the sound switch
    gfx_rect(0, 0, SCREEN_W, 30, C_HEADER);
    gfx_rect(0, 30, SCREEN_W, 2, theme);
    gfx_circle(16, 15, 11, theme);
    if (studio_list) { gfx_circle(16, 15, 7, C_HEADER); gfx_circle(13, 12, 2, C_RED); gfx_circle(19, 12, 2, C_YELLOW); gfx_circle(16, 19, 2, C_BLUE); }
    else { gfx_round_rect(8, 11, 16, 9, 4, C_HEADER); gfx_rect(11, 15, 5, 1, theme); gfx_rect(13, 13, 1, 5, theme); gfx_circle(20, 15, 1, theme); }
    gfx_text(32, 7, list_title, F_BOLD, C_WHITE, 0);
    char cnt[16];
    snprintf(cnt, sizeof(cnt), "%d / %d", sel + 1, list_n);
    gfx_text(40 + gfx_text_width(list_title, F_BOLD), 9, cnt, F_SMALL, C_DIM, 0);
    const char *snd = sfx_enabled() ? "Sound ON" : "Sound OFF";
    int sw = gfx_text_width(snd, F_SMALL) + 14;
    gfx_round_rect(SCREEN_W - 8 - sw, 7, sw, 17, 8, sfx_enabled() ? HEX(0x1E4A36) : C_CARD);
    gfx_text(SCREEN_W - 1 - sw, 8, snd, F_SMALL, sfx_enabled() ? C_GREEN : C_MUTED, 0);

    // 3 rows are shown; the list scrolls so the selected game is always visible
    int sel_row = sel / COLS, rows = (list_n + COLS - 1) / COLS;
    if (sel_row < top_row) top_row = sel_row;
    if (sel_row > top_row + 2) top_row = sel_row - 2;
    if (rows > 3)
    {
        int bh = 172 * 3 / rows, by = GRID_Y + (172 - bh) * top_row / (rows - 3);
        gfx_rect(SCREEN_W - 4, GRID_Y, 3, 172, C_CARD);
        gfx_rect(SCREEN_W - 4, by, 3, bh, theme);
    }
    for (int i = top_row * COLS; i < list_n && i < (top_row + 3) * COLS; i++)
    {
        int x = GRID_X + (i % COLS) * (TILE_W + 4);
        int y = GRID_Y + (i / COLS - top_row) * (TILE_H + 4);
        bool s = i == sel;
        if (s) y -= 2;   // the chosen tile lifts up a little
        gfx_round_rect(x + 2, y + 3, TILE_W, TILE_H, 9, HEX(0x050B14));   // shadow
        if (s) gfx_round_rect(x - 2, y - 2, TILE_W + 4, TILE_H + 4, 11, theme);
        uint16_t bg = s ? C_WHITE : C_CARD2;
        gfx_round_rect(x, y, TILE_W, TILE_H, 9, bg);
        if (!s) gfx_rect(x + 9, y + 1, TILE_W - 18, 1, HEX(0x2A4466));   // a soft shine on top
        icon(list[i].icon, x + TILE_W / 2, y + 19, s ? C_SEL_TEXT : C_WHITE, bg);
        gfx_text_center(x + TILE_W / 2, y + 35, list[i].name, s ? F_BOLD_S : F_SMALL, s ? C_SEL_TEXT : C_WHITE);
    }

    // info about the selected game
    gfx_rect(0, 211, SCREEN_W, 29, C_HEADER);
    gfx_rect(0, 211, SCREEN_W, 1, C_LINE);
    gfx_text(8, 213, list[sel].about, F_SMALL, C_MUTED, 304);
    char best[48] = "Click/A: open   SELECT: sound";
    bool has_best = false;
    if (list[sel].best_key)
    {
        int v = score_load(list[sel].best_key, -1);
        if (v >= 0) { snprintf(best, sizeof(best), list[sel].best_fmt, v); has_best = true; }
    }
    int bx = 8;
    if (has_best)
    {
        gfx_triangle(bx + 5, 227, bx + 1, 236, bx + 9, 236, C_YELLOW);
        gfx_triangle(bx, 230, bx + 10, 230, bx + 5, 238, C_YELLOW);
        bx += 14;
    }
    gfx_text(bx, 226, best, F_SMALL, has_best ? C_YELLOW : C_DIM, 0);
    gfx_text(312 - gfx_text_width("B: Boot Manager", F_SMALL), 226, "B: Boot Manager", F_SMALL, C_DIM, 0);
    lcd_flush();
}

// start a game; the motion sensor is only switched on for the games that use it
static void run_game(const game_t *g)
{
    if (g->run == game_marble || g->run == game_fortune || g->run == game_level || g->run == game_ragdoll || g->run == app_dice) mpu_on();
    g->run();
    mpu_off();
    tilt_steer = false;
    // throw away anything pressed while leaving the game
    for (int i = 0; i < 20; i++) { input_poll(); vTaskDelay(pdMS_TO_TICKS(5)); }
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
    if (mode == 1) { list = studio; list_n = STUDIO_COUNT; list_title = "STUDIO"; last_key = "last_s"; }

    int sel = score_load(last_key, list == games ? 1 : 0);
    if (sel < 0 || sel >= list_n) sel = 0;
    bool dirty = true;
    while (1)
    {
        input_event_t ev = game_input();
        int old = sel;
        if (ev == EV_LEFT) sel = (sel + list_n - 1) % list_n;
        else if (ev == EV_RIGHT) sel = (sel + 1) % list_n;
        else if (ev == EV_UP) sel = sel - COLS >= 0 ? sel - COLS : sel;
        else if (ev == EV_DOWN) sel = sel + COLS < list_n ? sel + COLS : (sel / COLS < (list_n - 1) / COLS ? list_n - 1 : sel);
        else if (ev == EV_STOP) // GPIO3 or B = back to the Boot Manager
            exit_to_bootmenu();
        else if (ev == EV_OPTION) // SELECT already switched the sound in game_input()
            dirty = true;
        else if (ev == EV_SELECT)
        {
            SFX_SELECT();
            score_save(last_key, sel);
            if (!list[sel].run)
                launch_partition("prboom-go", "DOOM");
            else run_game(&list[sel]);
            dirty = true;
        }
        // touch: tap a tile to choose it, tap it again to start it
        int tx, ty;
        bool tap = touch_tap(&tx, &ty);
        if (tap && ty < GRID_Y && sel >= COLS) sel -= COLS;                          // tap the top bar = scroll up
        else if (tap && ty >= 212 && sel + COLS < list_n) sel += COLS;           // tap the bottom bar = scroll down
        else if (tap && ty >= GRID_Y && ty < GRID_Y + 3 * (TILE_H + 4))
        {
            int c = (tx - GRID_X) / (TILE_W + 4), r = (ty - GRID_Y) / (TILE_H + 4);
            int i = (top_row + r) * COLS + c;
            if (c >= 0 && c < COLS && i < list_n)
            {
                if (i == sel)
                {
                    // second tap on the same tile = start it
                    SFX_SELECT();
                    score_save(last_key, sel);
                    if (!list[sel].run) launch_partition("prboom-go", "DOOM");
                    else run_game(&list[sel]);
                    dirty = true;
                }
                else sel = i;
            }
        }
        if (sel != old) { SFX_MOVE(); dirty = true; }
        if (dirty) { draw_menu(sel); dirty = false; }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
