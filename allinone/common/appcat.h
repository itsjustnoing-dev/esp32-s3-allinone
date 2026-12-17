// The list of every game and Studio app, shared by the Games program (its menus) and the Boot Manager (App Store,
// recent apps). One line per app:
//   X(name, short label or NULL, what it is, high score key or NULL, score text, function, icon, tile color, tabs, NEW badge)
// The function name only matters in the Games program (the Boot Manager leaves it out).
// Apps you remove in the App Store are hidden everywhere (see app_removed). Their saved games stay.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// Games tabs
#define T_ACT 1
#define T_PUZ 2
#define T_BRD 4
#define T_2P 8
#define T_TILT 16
#define T_FUN 32
// Studio tabs
#define T_MAKE 1
#define T_MUS 2
#define T_CAM 4
#define T_TOOL 8

// the big games that are programs of their own: not on the ESP32-P4 board yet
#include "sdkconfig.h"
#if CONFIG_IDF_TARGET_ESP32P4
#define PORT_LIST(X)
#else
#define PORT_LIST(X) \
    X("DOOM", NULL, "DOOM / DOOM II / Freedoom from the SD card", NULL, NULL, NULL, 0, 0x5A1414, T_ACT, false) \
    X("Wolfenstein 3D", "Wolf 3D", "The classic 3D maze shooter (game files on the SD card)", NULL, NULL, NULL, 52, 0x3E4A34, T_ACT, false) \
    X("Retro Games", "Retro", "NES, Game Boy, Sega, SNES... from the SD card", NULL, NULL, NULL, 51, 0x5A2FA8, T_ACT | T_FUN, false)
#endif

#if CONFIG_IDF_TARGET_ESP32P4
#define MICGAME_LIST(X) \
    X("Loud Bird", NULL, "Your voice flies the bird: loud = up!", "loudbird", "Best: %d gates", game_loudbird, 68, 0xF09A18, T_ACT | T_FUN, true)
#else
#define MICGAME_LIST(X)
#endif

// with the 4x4 keypad (the joystick and touch work too)
#define GAME_LIST(X) \
    X("Quick Math", NULL, "60 seconds of sums: type the answers", "qmathtop", "Best: %d", game_quickmath, 73, 0xD0801A, T_ACT | T_PUZ, true) \
    X("Code Breaker", "Code", "Crack the secret number in 10 tries", "codebrk", "Best: %d tries", game_codebreak, 74, 0x1A6E9A, T_PUZ, true) \
    X("Lights Out", "Lights", "Switch every light off with the 16 keys", "lightsout", "Best level: %d", game_lightsout, 75, 0x6A5A10, T_PUZ, true) \
    X("Star Flight", NULL, "3D space flight: rings, rocks and a laser", "flight", "Best: %d", game_flight, 67, 0x2A3A9A, T_ACT | T_TILT, true) \
    X("Beat Stars", NULL, "Hit the arrows on the beat of the music", "beat", "Best: %d", game_beat, 72, 0xC23A80, T_ACT | T_FUN, true) \
    X("Sand Lab", NULL, "Sand, water, fire, lava: mix and see!", NULL, NULL, game_sand, 66, 0xB8863B, T_FUN | T_PUZ, true) \
    MICGAME_LIST(X) \
    X("Life", NULL, "Draw cells and watch them live, grow and die", NULL, NULL, game_life, 59, 0x1F8A70, T_FUN | T_PUZ, false) \
    X("Fractals", NULL, "Zoom forever into math pictures", NULL, NULL, app_fractal, 60, 0x2A2A8A, T_FUN, false) \
    X("Chill", NULL, "Aquarium, fireworks, lava lamp, rain, stars", NULL, NULL, app_chill, 61, 0x1A5A8A, T_FUN, false) \
    X("Fizz Tap", NULL, "Pour drinks to the line: go for PERFECT!", "fizz", "Best: %d", game_fizz, 50, 0xE0458A, T_ACT | T_FUN, false) \
    X("Spin It!", "Spin It", "Yes or no? What to eat? The wheel decides", NULL, NULL, game_spin, 49, 0x7A3FD0, T_FUN, false) \
    X("Runner", NULL, "Jump, duck and run as far as you can", "runner", "Best: %d m", game_runner, 40, 0xFF8A3D, T_ACT, false) \
    X("Tilt Racer", NULL, "3D racing: tilt to steer, beat the clock", "racer", "Best: %d m", game_racer, 41, 0xE0344A, T_ACT | T_TILT, false) \
    X("Pet", NULL, "Your own little pet to take care of", NULL, NULL, game_pet, 45, 0xFF7EB6, T_FUN, false) \
    X("Air Hockey", NULL, "Score in the other goal: CPU or 2 players", "hockey", "Wins vs CPU: %d", game_hockey, 42, 0x2B8CD9, T_ACT | T_2P, false) \
    X("Quick Draw", NULL, "Wait for DRAW!, then be the fastest", "quickms", "Fastest: %d ms", game_quickdraw, 44, 0xB8863B, T_2P | T_ACT, false) \
    PORT_LIST(X) \
    X("Blocks", NULL, "Stack falling blocks, clear full rows", "blocks", "Best: %d", game_blocks, 1, 0x5B3FA8, T_PUZ | T_ACT, false) \
    X("Snake", NULL, "Eat, grow longer, don't bite yourself", "snake", "Best: %d", game_snake, 2, 0x1F7A4A, T_ACT, false) \
    X("Mines", NULL, "Find every safe square", "mines", "Best time: %d s", game_mines, 3, 0x4A5568, T_PUZ, false) \
    X("Maze", NULL, "Find the exit, levels get bigger", "maze", "Best level: %d", game_maze, 4, 0x14555A, T_PUZ, false) \
    X("Chess", NULL, "CPU easy / medium / hard, or 2 players", "chess", "Wins vs hard CPU: %d", game_chess, 34, 0x6B5236, T_BRD | T_2P, false) \
    X("Reversi", NULL, "Trap and flip discs: CPU or 2 players", "reversi", "Wins vs hard CPU: %d", game_reversi, 35, 0x1E6B3A, T_BRD | T_2P, false) \
    X("Whack-a-Mole", "Whack!", "Bonk the moles, not the bombs!", "whack", "Best: %d", game_whack, 36, 0x4E8A2A, T_ACT, false) \
    X("Sudoku", NULL, "Number puzzle: easy, medium, hard", NULL, NULL, game_sudoku, 37, 0x2F4D7A, T_PUZ, false) \
    X("Tic Tac Toe", "Tic Tac", "CPU easy / medium / hard, or 2 players", NULL, NULL, game_tictactoe, 5, 0x3A3F8F, T_BRD | T_2P, false) \
    X("Bricks", NULL, "Bounce the ball, break every brick", "bricks", "Best: %d", game_bricks, 6, 0x9A3B2A, T_ACT | T_TILT, false) \
    X("Flashcards", "Cards", "Study decks from the SD card (/flashcards)", NULL, NULL, game_flashcards, 7, 0x2B5F9E, T_PUZ, false) \
    X("Star Shooter", "Shooter", "Stop the alien waves, grab the power-ups", "shooter", "Best: %d", game_shooter, 10, 0x2B2466, T_ACT | T_TILT, false) \
    X("Tiles", NULL, "Slide and merge the numbers up to 2048", "tiles", "Best: %d", game_tiles, 11, 0xB07A2A, T_PUZ, false) \
    X("Memory", NULL, "Repeat the pattern of lights and sounds", "memory", "Best round: %d", game_memory, 12, 0x3D3D5C, T_PUZ, false) \
    X("Four in a Row", "4 in a Row", "Line up four discs before the CPU does", "fourrow", "Wins vs hard CPU: %d", game_fourrow, 13, 0x1F4FA8, T_BRD | T_2P, false) \
    X("Marble Maze", "Marble", "Tilt the device to roll the marble home", "marble", "Best level: %d", game_marble, 14, 0x7A5432, T_TILT | T_PUZ, false) \
    X("Sorcery Clash", "Sorcery", "3D arena fighter: 3 fighters vs the dummy", NULL, NULL, game_sorcery, 26, 0x4B2A7A, T_ACT, false) \
    X("Block World", "Blocks 2D", "Dig, build and craft in a world of blocks", NULL, NULL, game_world, 27, 0x3F7A2E, T_FUN, false) \
    X("Gem Match", "Gems", "Swap gems, make lines of 3, combos!", "gems", "Best level: %d", game_gems, 28, 0x7A2A6B, T_PUZ, false) \
    X("Ragdoll Lab", "Ragdoll", "Physics sandbox: ragdolls, melons, bombs", NULL, NULL, game_ragdoll, 29, 0x8A4A2A, T_FUN | T_TILT, false)

// apps that need the microphone: only on the ESP32-P4 board
#if CONFIG_IDF_TARGET_ESP32P4
#define MIC_LIST(X) \
    X("Voice Recorder", "Recorder", "Record your voice, play it as a robot or chipmunk", NULL, NULL, app_recorder, 63, 0xB02A3A, T_MUS | T_TOOL, true) \
    X("Sound Show", NULL, "Music becomes light: 6 looks, with the microphone", NULL, NULL, app_soundshow, 64, 0x3A1A7A, T_MUS, true) \
    X("Tuner", NULL, "Tune a guitar, ukulele, bass or violin", NULL, NULL, app_tuner, 65, 0x1F5A9E, T_MUS | T_TOOL, true) \
    X("Time-lapse", NULL, "Hours become a short film, or guard your room", NULL, NULL, app_timelapse, 69, 0x1A6A7A, T_CAM, true)
#else
#define MIC_LIST(X)
#endif

// the Room Monitor needs the temperature sensor: only on the old board
#if CONFIG_IDF_TARGET_ESP32P4
#define ROOM_LIST(X)
#else
#define ROOM_LIST(X) \
    X("Room Monitor", "Room", "Temperature, humidity and noise, with graphs", NULL, NULL, app_room, 70, 0xD9603A, T_TOOL, true)
#endif

#define STUDIO_LIST(X) \
    X("Drum Pad", NULL, "16 keys, 16 sounds: play and record a loop", NULL, NULL, app_drumpad, 76, 0xA02A5A, T_MUS | T_MAKE, true) \
    ROOM_LIST(X) \
    X("Space Synth", "Synth", "Play music in the air: slide and it sings", NULL, NULL, app_synth, 71, 0x5A34C0, T_MUS, true) \
    MIC_LIST(X) \
    X("Data Music", NULL, "Hear any file, the flash or the RAM: sound + colors", NULL, NULL, app_datamusic, 62, 0x0E7A9A, T_MUS | T_MAKE, false) \
    X("Math Music", NULL, "Songs made from one line of math (bytebeat)", NULL, NULL, app_mathmusic, 53, 0x7A2AD0, T_MUS | T_MAKE, false) \
    X("To-Do", NULL, "Your list of things to do, tick them off", NULL, NULL, app_todo, 55, 0x2A8A5A, T_TOOL, false) \
    X("Converter", NULL, "Length, weight, temperature, speed, time...", NULL, NULL, app_convert, 56, 0x3A6AB0, T_TOOL, false) \
    X("Flashlight", "Light", "A bright screen: lamp, colors, disco, SOS", NULL, NULL, app_light, 57, 0xC89A20, T_TOOL, false) \
    X("Metronome", NULL, "Tick-tock for playing music in time", NULL, NULL, app_metronome, 54, 0x8A3A5A, T_MUS, false) \
    X("Morse Code", "Morse", "Type a message, hear and see it in Morse", NULL, NULL, app_morse, 58, 0x3A4A5A, T_TOOL | T_MUS, false) \
    X("Pixel Art", NULL, "Draw pixel pictures, make your Runner hero", NULL, NULL, app_pixel, 46, 0xE0457B, T_MAKE, false) \
    X("Code Lab", NULL, "Blocks, a robot, turtle drawing and real Python", "codelab", "Levels done: %d", app_codelab, 48, 0x2E9E6B, T_MAKE, false) \
    X("Photo Booth", "Booth", "4 photos, cool filters, a photo strip", NULL, NULL, app_booth, 47, 0xD94A8C, T_CAM, false) \
    X("Camera", NULL, "Photos, video, slow-mo, time-lapse (camera board)", NULL, NULL, app_camera, 33, 0x2C3440, T_CAM, false) \
    X("AI Vision", NULL, "Tiny AI: faces + mood, hand gestures (camera board)", NULL, NULL, app_aivision, 39, 0x1F4E5A, T_CAM, false) \
    X("Paint", NULL, "Draw and save PNG pictures on the SD card", NULL, NULL, app_paint, 17, 0xB0763A, T_MAKE, false) \
    X("Notepad", NULL, "Type texts, saved in /texts on the SD card", NULL, NULL, app_notes, 19, 0x3A5A8A, T_MAKE, false) \
    X("Beat Lab", NULL, "Electronic drum machine: beats and songs", NULL, NULL, run_beatlab, 18, 0x2A2A3A, T_MUS, false) \
    X("Band Machine", "Band", "Drums, bass, guitar, piano, organ, strings", NULL, NULL, run_band, 20, 0x8A3A2A, T_MUS, false) \
    X("Voice Box", NULL, "Beatbox and choir: every sound is a voice", NULL, NULL, run_voice, 21, 0x6A2A7A, T_MUS, false) \
    X("Chip Tune", NULL, "8-bit music like old game consoles", NULL, NULL, run_chip, 22, 0x2A6A3A, T_MUS, false) \
    X("Melody Maker", "Melody", "Piano roll like FL Studio: 4 instruments", NULL, NULL, app_melody, 23, 0x2A4A8A, T_MUS, false) \
    X("Piano", NULL, "Play 16 instruments, or learn a song", NULL, NULL, app_piano, 24, 0x2A2A2A, T_MUS, false) \
    X("Calculator", "Calc", "Plus, minus, times, divided by", NULL, NULL, app_calc, 25, 0x4A4A5A, T_TOOL, false) \
    X("Dice & Coin", "Dice", "Roll dice, flip a coin, spin a wheel", NULL, NULL, app_dice, 38, 0x8A2A3A, T_TOOL, false) \
    X("Text Reader", "Reader", "Read the .txt files in /texts", NULL, NULL, app_reader, 31, 0x5A4A3A, T_TOOL, false)

// ---- removed apps (App Store) and recent apps, saved in NVS namespace "apps"
bool app_removed(const char *name);
void app_set_removed(const char *name, bool removed);
void app_recent_add(const char *name);                      // the newest goes first
int app_recent_list(char names[][28], int max);             // returns how many
void app_recent_forget(const char *name);

// the little pictures of the games and Studio apps (common/gameicons.c), centered on cx, cy in a 38 px tile
void game_icon(int i, int cx, int cy, uint16_t fg, uint16_t bg);
