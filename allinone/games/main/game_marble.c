// Marble Maze: tilt the device to roll the marble to the green goal. Don't fall into the holes!
// No motion sensor? Then the joystick tilts the board. Hold click / START = pause.
#include "games.h"
#include "mpu.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

#define COLS 16
#define ROWS 11
#define CELL 20
#define TOP 20
#define BALL_R 6
#define HOLE_R 8

// '#' wall, '.' floor, 'S' start, 'G' goal, 'O' hole
static const char *const LEVELS[][ROWS] = {
    {
        "################",
        "#S.....#.......#",
        "#......#.......#",
        "#..##..#..###..#",
        "#..#...........#",
        "#..#..#####....#",
        "#..#......#....#",
        "#..######.#.##.#",
        "#.........#..#G#",
        "#.........#..#.#",
        "################",
    },
    {
        "################",
        "#S...O.........#",
        "#.##...####..O.#",
        "#..#.O....#....#",
        "#O.#..###.#.##.#",
        "#..#....#.#..#.#",
        "#..####.#.##.#.#",
        "#.....O.#....#.#",
        "#.###...####.#O#",
        "#...O......#..G#",
        "################",
    },
    {
        "################",
        "#S.#....O....#G#",
        "#..#.##...##.#.#",
        "#O.#..#.O..#.#.#",
        "#..##.#..#.#...#",
        "#.....#O.#.###O#",
        "####..#..#.....#",
        "#O....#..####..#",
        "#..####.O...#.O#",
        "#.......O.#....#",
        "################",
    },
    {
        "################",
        "#S..O....O....O#",
        "#.O...O....O...#",
        "#...O...O.O..O.#",
        "#.O...O......O.#",
        "#...O...O.O....#",
        "#O....O....O.O.#",
        "#..O.O..O.....O#",
        "#O.....O...O...#",
        "#..O.O...O...OG#",
        "################",
    },
    {
        "################",
        "#S......#......#",
        "######..#..##..#",
        "#O...#..O..#...#",
        "#.##.#.###.#.###",
        "#.#....#G#.#...#",
        "#.#.####.#.###.#",
        "#.#......#.....#",
        "#.######O#####.#",
        "#..O...........#",
        "################",
    },
    {
        "################",
        "#S.O.....O.....#",
        "#..#.###...###.#",
        "#O.#...O.#.#.O.#",
        "#..###.#.#.#.#O#",
        "#...O..#...#.#.#",
        "###.##.#####.#.#",
        "#...#O.....#...#",
        "#.#.#..###.#.#.#",
        "#O#...O..#...#G#",
        "################",
    },
};
#define LEVEL_COUNT (int)(sizeof(LEVELS) / sizeof(LEVELS[0]))

static int level;
static float bx, by, vx, vy;
static int falls;

static char cell(int c, int r)
{
    if (c < 0 || r < 0 || c >= COLS || r >= ROWS) return '#';
    return LEVELS[level][r][c];
}

static void place_ball(void)
{
    for (int r = 0; r < ROWS; r++)
        for (int c = 0; c < COLS; c++)
            if (cell(c, r) == 'S') { bx = c * CELL + CELL / 2; by = TOP + r * CELL + CELL / 2; }
    vx = vy = 0;
}

// Push the ball out of walls; returns how hard it hit (for the "tock" sound).
static float collide(void)
{
    float hit = 0;
    int c0 = (int)((bx - BALL_R) / CELL), c1 = (int)((bx + BALL_R) / CELL);
    int r0 = (int)((by - TOP - BALL_R) / CELL), r1 = (int)((by - TOP + BALL_R) / CELL);
    for (int r = r0; r <= r1; r++)
        for (int c = c0; c <= c1; c++)
        {
            if (cell(c, r) != '#') continue;
            float x0 = c * CELL, y0 = TOP + r * CELL;
            float nx = bx < x0 ? x0 : bx > x0 + CELL ? x0 + CELL : bx;   // closest point of the wall
            float ny = by < y0 ? y0 : by > y0 + CELL ? y0 + CELL : by;
            float dx = bx - nx, dy = by - ny, d2 = dx * dx + dy * dy;
            if (d2 >= BALL_R * BALL_R) continue;
            float d = sqrtf(d2);
            if (d < 0.01f) { dx = 0; dy = -1; d = 1; }   // centre inside a wall (shouldn't happen)
            dx /= d; dy /= d;
            bx += dx * (BALL_R - d);
            by += dy * (BALL_R - d);
            float vn = vx * dx + vy * dy;   // speed into the wall
            if (vn < 0)
            {
                vx -= 1.35f * vn * dx;      // bounce back a little
                vy -= 1.35f * vn * dy;
                if (-vn > hit) hit = -vn;
            }
        }
    return hit;
}

static void draw(float ball_scale, float t_sec, bool no_sensor)
{
    gfx_clear(HEX(0x1A1410));
    // board
    for (int r = 0; r < ROWS; r++)
        for (int c = 0; c < COLS; c++)
        {
            int x = c * CELL, y = TOP + r * CELL;
            char k = cell(c, r);
            if (k == '#')
            {
                gfx_rect(x, y, CELL, CELL, HEX(0x6B4A2E));
                gfx_rect(x, y, CELL, 3, HEX(0x8C6440));          // light top edge
                gfx_rect(x, y + CELL - 2, CELL, 2, HEX(0x4A321F)); // dark bottom edge
            }
            else
            {
                gfx_rect(x, y, CELL, CELL, (r + c) & 1 ? HEX(0xD9B98C) : HEX(0xD2B285));
                if (k == 'O') { gfx_circle(x + CELL / 2, y + CELL / 2, HOLE_R, HEX(0x0E0A08)); gfx_circle(x + CELL / 2 - 1, y + CELL / 2 - 1, HOLE_R - 3, HEX(0x000000)); }
                if (k == 'G')
                {
                    gfx_circle(x + CELL / 2, y + CELL / 2, 9, C_GREEN);
                    gfx_circle(x + CELL / 2, y + CELL / 2, 6, HEX(0x1E6B4A));
                    gfx_circle(x + CELL / 2, y + CELL / 2, 3, C_GREEN);
                }
                if (k == 'S') gfx_circle(x + CELL / 2, y + CELL / 2, 3, HEX(0xB89A70));
            }
        }
    // marble (shiny metal)
    int r = (int)(BALL_R * ball_scale + 0.5f);
    if (r > 0)
    {
        gfx_circle((int)bx + 1, (int)by + 2, r, HEX(0x5C4630));   // shadow
        gfx_circle((int)bx, (int)by, r, HEX(0xA8B4C4));
        gfx_circle((int)bx - 1, (int)by - 1, r > 2 ? r - 2 : 1, HEX(0xD6DEE8));
        gfx_circle((int)bx - 2, (int)by - 2, r > 4 ? 2 : 1, C_WHITE);
    }
    // top bar
    gfx_rect(0, 0, SCREEN_W, TOP, C_HEADER);
    char t[48];
    gfx_text(6, 3, "MARBLE MAZE", F_BOLD_S, C_ORANGE, 0);
    snprintf(t, sizeof(t), "Level %d/%d   %.1f s   Falls %d", level + 1, LEVEL_COUNT, t_sec, falls);
    gfx_text(SCREEN_W - 6 - gfx_text_width(t, F_SMALL), 3, t, F_SMALL, C_WHITE, 0);
    if (no_sensor) gfx_text(112, 3, "(joystick)", F_SMALL, C_DIM, 0);
    game_frame();
}

static void banner(const char *a, const char *b, uint16_t c)
{
    gfx_round_rect(50, 84, 220, 70, 12, c);
    gfx_round_rect(53, 87, 214, 64, 10, C_HEADER);
    gfx_text_center(SCREEN_W / 2, 96, a, F_BOLD, c);
    if (b) gfx_text_center(SCREEN_W / 2, 122, b, F_SMALL, C_WHITE);
    game_frame();
}

void game_marble(void)
{
    int ctl = control_choose("MARBLE MAZE", "marble", "tilt to roll the marble", "push to tilt the board");
    if (ctl < 0) return;
    bool sensor = ctl == 1 && mpu_ready();
    int best = score_load("marble", 0);
    level = 0;
    falls = 0;
restart_level:
    place_ball();
    draw(1, 0, !sensor);
    banner(level == 0 ? "Tilt to roll!" : "Next level!", sensor ? "Get the marble to the green hole" : "Push the joystick to tilt the board", C_ORANGE);
    vTaskDelay(pdMS_TO_TICKS(1300));
    int64_t start = millis(), last = millis(), last_tock = 0;
    while (1)
    {
        input_event_t ev = game_input();
        if (ev == EV_SELECT_LONG || ev == EV_STOP)
        {
            int64_t paused_at = millis();
            pause_result_t pr = game_pause_menu("MARBLE MAZE");
            if (pr == PAUSE_QUIT) return;
            if (pr == PAUSE_RESTART) { level = 0; falls = 0; goto restart_level; }
            start += millis() - paused_at;
            last = millis();
        }
        int64_t now = millis();
        float dt = (now - last) / 1000.0f;
        if (dt > 0.05f) dt = 0.05f;
        last = now;

        // how the board is tilted
        // how the board is tilted: by the motion sensor, or by the joystick when it's pushed
        float tx = 0, ty = 0;
        if (sensor) mpu_tilt(&tx, &ty);
        if (input_dir_now() != EV_NONE) { tx = input_stick_x() / 250.0f; ty = input_stick_y() / 250.0f; }

        // physics in small steps so the marble never jumps through a wall
        int steps = 4;
        float h = dt / steps, tock = 0;
        for (int s = 0; s < steps; s++)
        {
            vx += tx * 900 * h;
            vy += ty * 900 * h;
            float f = powf(0.35f, h);   // rolling friction
            vx *= f; vy *= f;
            float sp = sqrtf(vx * vx + vy * vy);
            if (sp > 320) { vx *= 320 / sp; vy *= 320 / sp; }
            bx += vx * h;
            by += vy * h;
            float hit = collide();
            if (hit > tock) tock = hit;
        }
        if (tock > 40 && now - last_tock > 70) { sfx_tone(180 + (int)tock, 12); last_tock = now; }

        int c = (int)(bx / CELL), r = (int)((by - TOP) / CELL);
        float cx = c * CELL + CELL / 2, cy = TOP + r * CELL + CELL / 2;
        float d = sqrtf((bx - cx) * (bx - cx) + (by - cy) * (by - cy));
        char k = cell(c, r);
        float t_sec = (now - start) / 1000.0f;
        if (k == 'O' && d < HOLE_R - 1)
        {
            // fall in: the marble shrinks into the hole
            bx = cx; by = cy;
            sfx_play((const int[]){600, 60, 450, 60, 300, 60, 180, 120, 0});
            for (int i = 10; i >= 0; i--) { draw(i / 10.0f, t_sec, !sensor); vTaskDelay(pdMS_TO_TICKS(30)); }
            falls++;
            banner("Oops! You fell in", "Back to the start of this level", C_RED);
            vTaskDelay(pdMS_TO_TICKS(1000));
            place_ball();
            last = millis();
            continue;
        }
        if (k == 'G' && d < 7)
        {
            bx = cx; by = cy;
            sfx_play(SFX_WIN);
            for (int i = 10; i >= 0; i--) { draw(i / 10.0f, t_sec, !sensor); vTaskDelay(pdMS_TO_TICKS(30)); }
            char line[48];
            snprintf(line, sizeof(line), "Level %d done in %.1f s", level + 1, t_sec);
            if (level + 1 > best) { best = level + 1; score_save("marble", best); }
            if (level + 1 == LEVEL_COUNT)
            {
                snprintf(line, sizeof(line), "All %d levels! Only %d falls", LEVEL_COUNT, falls);
                if (!game_over_panel("YOU WIN!", line, "You're a marble master!", true)) return;
                level = 0;
                falls = 0;
                goto restart_level;
            }
            banner("Level complete!", line, C_GREEN);
            vTaskDelay(pdMS_TO_TICKS(1500));
            level++;
            goto restart_level;
        }
        draw(1, t_sec, !sensor);
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}
