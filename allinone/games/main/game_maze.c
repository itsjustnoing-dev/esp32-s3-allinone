// Maze: a new random maze every level. Reach the yellow exit. Levels get bigger.
#include "games.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>

#define MAXW 40
#define MAXH 28
#define TOP 24

// walls: bit 0 = right wall, bit 1 = bottom wall; visited for generation, trail for the path you walked
static EXT_RAM_BSS_ATTR uint8_t walls[MAXH][MAXW], trail[MAXH][MAXW];
static int W, H, CS, ox, oy, px, py, level, best, steps;
static int64_t level_start;

static void generate(void)
{
    static const int sizes[] = {24, 20, 16, 14, 12, 10, 8};
    int idx = level - 1 < 6 ? level - 1 : 6;
    CS = sizes[idx];
    W = 316 / CS; H = (236 - TOP) / CS;
    if (W > MAXW) W = MAXW;
    if (H > MAXH) H = MAXH;
    ox = (SCREEN_W - W * CS) / 2;
    oy = TOP + (240 - TOP - H * CS) / 2;
    memset(walls, 3, sizeof(walls));
    memset(trail, 0, sizeof(trail));
    static EXT_RAM_BSS_ATTR uint8_t seen[MAXH][MAXW];
    static EXT_RAM_BSS_ATTR int16_t stack[MAXW * MAXH][2];
    memset(seen, 0, sizeof(seen));
    int sp = 0;
    stack[sp][0] = 0; stack[sp][1] = 0; sp++;
    seen[0][0] = 1;
    while (sp)
    {
        int x = stack[sp - 1][0], y = stack[sp - 1][1];
        int opts[4], n = 0;
        if (x > 0 && !seen[y][x - 1]) opts[n++] = 0;
        if (x < W - 1 && !seen[y][x + 1]) opts[n++] = 1;
        if (y > 0 && !seen[y - 1][x]) opts[n++] = 2;
        if (y < H - 1 && !seen[y + 1][x]) opts[n++] = 3;
        if (!n) { sp--; continue; }
        int d = opts[rnd(n)];
        int nx = x + (d == 0 ? -1 : d == 1 ? 1 : 0), ny = y + (d == 2 ? -1 : d == 3 ? 1 : 0);
        if (d == 0) walls[y][nx] &= ~1;      // remove the wall between the two cells
        if (d == 1) walls[y][x] &= ~1;
        if (d == 2) walls[ny][x] &= ~2;
        if (d == 3) walls[y][x] &= ~2;
        seen[ny][nx] = 1;
        stack[sp][0] = nx; stack[sp][1] = ny; sp++;
    }
    px = py = 0;
    trail[0][0] = 1;
    steps = 0;
    level_start = millis();
}

static bool can_move(int dx, int dy)
{
    int nx = px + dx, ny = py + dy;
    if (nx < 0 || ny < 0 || nx >= W || ny >= H) return false;
    if (dx == 1) return !(walls[py][px] & 1);
    if (dx == -1) return !(walls[py][nx] & 1);
    if (dy == 1) return !(walls[py][px] & 2);
    return !(walls[ny][px] & 2);
}

static void draw(void)
{
    gfx_clear(C_BG);
    char t[48];
    gfx_text(8, 4, "MAZE", F_BOLD, C_ACCENT, 0);
    snprintf(t, sizeof(t), "Level %d   Time %ds   Best level %d", level, (int)((millis() - level_start) / 1000),
             best > level ? best : level);
    gfx_text(70, 6, t, F_SMALL, C_MUTED, 0);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
        {
            int cx0 = ox + x * CS, cy0 = oy + y * CS;
            if (trail[y][x]) gfx_rect(cx0 + CS / 2 - 1, cy0 + CS / 2 - 1, 3, 3, C_DIM);
            if (walls[y][x] & 1) gfx_rect(cx0 + CS - 1, cy0, 2, CS + 1, C_ACCENT);
            if (walls[y][x] & 2) gfx_rect(cx0, cy0 + CS - 1, CS + 1, 2, C_ACCENT);
        }
    gfx_rect(ox - 1, oy - 1, W * CS + 2, 2, C_ACCENT);
    gfx_rect(ox - 1, oy - 1, 2, H * CS + 2, C_ACCENT);
    // exit + player
    gfx_round_rect(ox + (W - 1) * CS + 2, oy + (H - 1) * CS + 2, CS - 4, CS - 4, 3, C_YELLOW);
    gfx_circle(ox + px * CS + CS / 2, oy + py * CS + CS / 2, CS / 2 - 2 > 2 ? CS / 2 - 2 : 2, C_PINK);
    game_frame();
}

void game_maze(void)
{
    best = score_load("maze", 0);
    level = 1;
    generate();
    int64_t last_draw = 0;
    while (1)
    {
        input_event_t ev = game_input();
        bool redraw = false;
        if (ev == EV_SELECT_LONG)
        {
            int64_t paused = millis();
            pause_result_t r = game_pause_menu("MAZE");
            if (r == PAUSE_QUIT) return;
            if (r == PAUSE_RESTART) { level = 1; generate(); }
            else level_start += millis() - paused;
            redraw = true;
        }
        int dx = ev == EV_LEFT ? -1 : ev == EV_RIGHT ? 1 : 0;
        int dy = ev == EV_UP ? -1 : ev == EV_DOWN ? 1 : 0;
        if ((dx || dy))
        {
            if (can_move(dx, dy))
            {
                px += dx; py += dy;
                trail[py][px] = 1;
                steps++;
                SFX_MOVE();
            }
            else
                sfx_tone(150, 20);
            redraw = true;
        }
        if (px == W - 1 && py == H - 1)
        {
            draw();
            sfx_play(SFX_LEVEL);
            if (level > best) { best = level; score_save("maze", best); }
            level++;
            generate();
            redraw = true;
        }
        if (redraw || millis() - last_draw > 500) { draw(); last_draw = millis(); }
        vTaskDelay(pdMS_TO_TICKS(8));
    }
}
