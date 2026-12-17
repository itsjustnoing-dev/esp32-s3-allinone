// Shared helpers for all the games.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "esp_attr.h"      // EXT_RAM_BSS_ATTR = this table lives in the big memory (PSRAM)
#include "board.h"
#include "lcd.h"
#include "gfx.h"
#include "theme.h"
#include "input.h"
#include "sfx.h"

// Colors (same palette as the media player)
#define C_BG       HEX(TH_BG)
#define C_HEADER   HEX(TH_BAR)
#define C_CARD     HEX(TH_CARD)
#define C_CARD2    HEX(TH_CARD2)
#define C_ACCENT   HEX(0x2EE6C5)
#define C_WHITE    HEX(0xFFFFFF)
#define C_MUTED    HEX(TH_MUTED)
#define C_DIM      HEX(TH_DIM)
#define C_GREEN    HEX(0x4ADE80)
#define C_RED      HEX(0xFF5D73)
#define C_ORANGE   HEX(0xFF9F43)
#define C_YELLOW   HEX(0xFFD84D)
#define C_BLUE     HEX(0x4DA3FF)
#define C_PURPLE   HEX(0xA78BFA)
#define C_PINK     HEX(0xFF6FB5)
#define C_LINE     HEX(TH_LINE)
#define C_SEL_TEXT HEX(TH_BG)

#define F_SMALL  (&font_small)
#define F_NORMAL (&font_normal)
#define F_BOLD   (&font_bold)
#define F_BOLD_S (&font_bold_s)

typedef enum { PAUSE_RESUME, PAUSE_RESTART, PAUSE_QUIT } pause_result_t;

int64_t millis(void);
void game_frame(void);                         // send the frame to the screen
input_event_t game_input(void);                // input_poll + handles GPIO3+SW (exit to Boot Manager)
pause_result_t game_pause_menu(const char *title);
bool game_over_panel(const char *title, const char *line1, const char *line2, bool new_best); // true = play again
int score_load(const char *key, int fallback);
void score_save(const char *key, int value);
void exit_to_bootmenu(void);
void launch_partition(const char *label, const char *name);
int rnd(int n);                                // random 0..n-1
// "Who do you play against?": 0 = CPU easy, 1 = CPU medium, 2 = CPU hard, 3 = 2 players, -1 = back
enum { OPP_EASY, OPP_MEDIUM, OPP_HARD, OPP_2P };
int choose_opponent(const char *title, uint16_t color, int sel, bool two_players);
int choose_level(const char *title, uint16_t color, const char *const *names, int n, int sel);   // -1 = back
bool sd_mount(void);                           // the SD card at /sd (true = ready)

// The games
void game_fizz(void);
void game_spin(void);
void game_runner(void);
void game_racer(void);
void game_pet(void);
void game_hockey(void);
void game_quickdraw(void);
void app_pixel(void);
void app_codelab(void);
void app_booth(void);
// Pixel Art's hero for the Runner: 16x16, 0 = see-through (true = there is one)
bool hero_load(uint16_t *px, uint8_t *alpha);   // px[256] colors, alpha[256] 1 = drawn
void game_blocks(void);
void game_snake(void);
void game_mines(void);
void game_maze(void);
void game_tictactoe(void);
void game_chess(void);
void game_reversi(void);
void game_whack(void);
void game_sudoku(void);
void app_dice(void);
void app_aivision(void);
void game_bricks(void);
void game_flashcards(void);
void game_shooter(void);
void game_tiles(void);
void game_memory(void);
void game_fourrow(void);
void game_marble(void);
void game_sorcery(void);
void game_world(void);
void game_gems(void);
void game_ragdoll(void);
void app_reader(void);
void app_camera(void);
bool tilt_setup(void);
void app_paint(void);
void app_drums(int kit);                       // 0 Beat Lab, 1 Band, 2 Voice Box, 3 Chip Tune
void app_melody(void);
void app_piano(void);
void app_calc(void);
void app_notes(void);
// new apps (2026-12-09)
void app_mathmusic(void);
void app_datamusic(void);
void app_todo(void);
void app_convert(void);
void app_light(void);
void app_metronome(void);
void app_morse(void);
void game_life(void);
void app_fractal(void);
void app_chill(void);
// with the microphone (only the ESP32-P4 board, 2026-12-13)
void app_recorder(void);
void app_soundshow(void);
void app_tuner(void);
void game_loudbird(void);
void app_timelapse(void);
// new apps (2026-12-13)
void game_sand(void);
void game_flight(void);
void game_beat(void);
void app_room(void);
void app_synth(void);
// with the keypad (app_keys.c, 2026-12-17)
void game_quickmath(void);
void game_codebreak(void);
void game_lightsout(void);
void app_drumpad(void);
// "Joystick or tilt?" screen. Returns 1 = tilt, 0 = joystick, -1 = back. No sensor: 0 without asking.
int control_choose(const char *title, const char *key, const char *tilt_text, const char *joy_text);                         // 3-step motion sensor setup (true = done)
