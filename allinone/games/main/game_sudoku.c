// Sudoku: fill the 9x9 grid so every row, column and 3x3 box has 1..9 once.
// Joystick moves, click opens the number pad (or tap a cell), B clears a cell, hold = menu.
// Easy / medium / hard = how many numbers are given. Wrong numbers turn red (3 mistakes is OK, it just counts).
#include "games.h"
#include "touch.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>

#define CS 24
#define GX 6
#define GY 6
static int8_t sol[81], grid[81];
static bool given[81];
static int cur = 40, diff = 0, mistakes;
static int64_t t_start;

static bool ok_at(const int8_t *g, int i, int v)
{
    int r = i / 9, c = i % 9, br = r / 3 * 3, bc = c / 3 * 3;
    for (int k = 0; k < 9; k++)
    {
        if (g[r * 9 + k] == v || g[k * 9 + c] == v) return false;
        if (g[(br + k / 3) * 9 + bc + k % 3] == v) return false;
    }
    return true;
}

static bool fill(int8_t *g, int i)
{
    if (i == 81) return true;
    if (g[i]) return fill(g, i + 1);
    int order[9];
    for (int k = 0; k < 9; k++) order[k] = k + 1;
    for (int k = 8; k > 0; k--) { int j = rnd(k + 1), t = order[k]; order[k] = order[j]; order[j] = t; }
    for (int k = 0; k < 9; k++)
        if (ok_at(g, i, order[k]))
        {
            g[i] = order[k];
            if (fill(g, i + 1)) return true;
            g[i] = 0;
        }
    return false;
}

// counts solutions (stops at 2) - to keep the puzzle with only one answer
static int solutions(int8_t *g, int i, int limit)
{
    while (i < 81 && g[i]) i++;
    if (i == 81) return 1;
    int n = 0;
    for (int v = 1; v <= 9 && n < limit; v++)
        if (ok_at(g, i, v))
        {
            g[i] = v;
            n += solutions(g, i + 1, limit - n);
            g[i] = 0;
        }
    return n;
}

static void make_puzzle(void)
{
    memset(sol, 0, sizeof(sol));
    fill(sol, 0);
    memcpy(grid, sol, 81);
    int remove = diff == 0 ? 36 : diff == 1 ? 46 : 54, removed = 0;
    int order[81];
    for (int k = 0; k < 81; k++) order[k] = k;
    for (int k = 80; k > 0; k--) { int j = rnd(k + 1), t = order[k]; order[k] = order[j]; order[j] = t; }
    for (int k = 0; k < 81 && removed < remove; k++)
    {
        int i = order[k], keep = grid[i];
        grid[i] = 0;
        int8_t tmp[81];
        memcpy(tmp, grid, 81);
        if (solutions(tmp, 0, 2) != 1) grid[i] = keep;   // would have 2 answers: keep this number
        else removed++;
        if ((k & 7) == 7) vTaskDelay(1);
    }
    for (int i = 0; i < 81; i++) given[i] = grid[i] != 0;
    mistakes = 0;
    cur = 40;
    t_start = millis();
}

static void draw(int pad_sel)
{
    gfx_clear(C_BG);
    gfx_rect(GX - 2, GY - 2, 9 * CS + 4, 9 * CS + 4, C_MUTED);
    int cv = grid[cur];
    for (int i = 0; i < 81; i++)
    {
        int r = i / 9, c = i % 9, x = GX + c * CS, y = GY + r * CS;
        bool same_line = r == cur / 9 || c == cur % 9 || (r / 3 == cur / 27 && c / 3 == cur % 9 / 3);
        uint16_t bg = i == cur ? HEX(0xFFE58A) : (cv && grid[i] == cv) ? HEX(0xBFE3FF) : same_line ? HEX(0xE6EEF7) : C_WHITE;
        gfx_rect(x, y, CS - 1, CS - 1, bg);
        if (grid[i])
        {
            char t[2] = {'0' + grid[i], 0};
            bool wrong = !given[i] && grid[i] != sol[i];
            gfx_text_center(x + CS / 2, y + 4, t, F_BOLD, given[i] ? HEX(0x1A2433) : wrong ? C_RED : HEX(0x2563C9));
        }
    }
    for (int k = 0; k <= 3; k++)   // thick lines between the 3x3 boxes
    {
        gfx_rect(GX - 2 + k * 3 * CS, GY - 2, 2, 9 * CS + 4, HEX(0x1A2433));
        gfx_rect(GX - 2, GY - 2 + k * 3 * CS, 9 * CS + 4, 2, HEX(0x1A2433));
    }
    int px = GX + 9 * CS + 10;
    gfx_text(px, 6, "SUDOKU", F_BOLD, C_PURPLE, 0);
    static const char *dn[3] = {"Easy", "Medium", "Hard"};
    gfx_text(px, 24, dn[diff], F_SMALL, C_MUTED, 0);
    int s = (int)((millis() - t_start) / 1000);
    char t[24];
    snprintf(t, sizeof(t), "%d:%02d", s / 60, s % 60);
    gfx_text(px, 46, t, F_BOLD, C_WHITE, 0);
    snprintf(t, sizeof(t), "Mistakes %d", mistakes);
    gfx_text(px, 70, t, F_SMALL, mistakes ? C_ORANGE : C_DIM, 0);
    // how many of each number are still missing
    for (int v = 1; v <= 9; v++)
    {
        int n = 0;
        for (int i = 0; i < 81; i++) if (grid[i] == v && grid[i] == sol[i]) n++;
        char d[2] = {'0' + v, 0};
        int x = px + (v - 1) % 3 * 26, y = 92 + (v - 1) / 3 * 22;
        gfx_text(x, y, d, F_BOLD_S, n == 9 ? C_DIM : C_WHITE, 0);
        if (n == 9) gfx_rect(x - 1, y + 6, 10, 2, C_GREEN);
    }
    gfx_text(px, 168, "click: number", F_SMALL, C_DIM, 0);
    gfx_text(px, 182, "B: clear", F_SMALL, C_DIM, 0);
    gfx_text(px, 196, "hold: menu", F_SMALL, C_DIM, 0);
    if (pad_sel >= 0)
    {
        // the number pad over the board
        int bx = 60, by = 50;
        gfx_round_rect(bx - 6, by - 6, 3 * 36 + 12, 4 * 36 + 12, 12, C_ACCENT);
        gfx_round_rect(bx - 3, by - 3, 3 * 36 + 6, 4 * 36 + 6, 10, C_HEADER);
        for (int k = 0; k < 10; k++)
        {
            int x = bx + (k < 9 ? k % 3 : 1) * 36, y = by + (k < 9 ? k / 3 : 3) * 36;
            gfx_round_rect(x, y, 32, 32, 8, k == pad_sel ? C_ACCENT : C_CARD2);
            char d[2] = {k < 9 ? '1' + k : 'X', 0};
            gfx_text_center(x + 16, y + 8, d, F_BOLD, k == pad_sel ? C_SEL_TEXT : C_WHITE);
        }
    }
    game_frame();
}

// making a puzzle goes very deep (a function calling itself 81 times): it runs in its own task with a big stack
static volatile bool gen_done;
static void gen_task(void *arg)
{
    make_puzzle();
    gen_done = true;
    vTaskDelete(NULL);
}

static void new_puzzle(void)
{
    gfx_clear(C_BG);
    gfx_text_center(SCREEN_W / 2, 100, "Making a puzzle...", F_BOLD, C_WHITE);
    gfx_text_center(SCREEN_W / 2, 126, "every puzzle has exactly one answer", F_SMALL, C_DIM);
    game_frame();
    gen_done = false;
    if (xTaskCreatePinnedToCore(gen_task, "sudoku", 16384, NULL, 3, NULL, 1) != pdPASS) { make_puzzle(); return; }
    while (!gen_done) vTaskDelay(pdMS_TO_TICKS(20));
}

// the number pad: returns 1..9, 0 = clear, -1 = cancelled
static int number_pad(void)
{
    int sel = grid[cur] ? grid[cur] - 1 : 4;
    while (1)
    {
        draw(sel);
        input_event_t ev = game_input();
        if (ev == EV_LEFT && sel < 9 && sel % 3) sel--;
        if (ev == EV_RIGHT && sel < 9 && sel % 3 < 2) sel++;
        if (ev == EV_UP) sel = sel == 9 ? 7 : sel >= 3 ? sel - 3 : sel;
        if (ev == EV_DOWN) sel = sel >= 6 ? 9 : sel + 3;
        if (ev == EV_SELECT) return sel == 9 ? 0 : sel + 1;
        if (ev == EV_STOP) return -1;
        int tx, ty;
        if (touch_tap(&tx, &ty))
        {
            int c = (tx - 60) / 36, r = (ty - 50) / 36;
            if (tx < 60 || ty < 50 || c > 2 || r > 3) return -1;
            if (r == 3) return c == 1 ? 0 : -1;
            return r * 3 + c + 1;
        }
        vTaskDelay(pdMS_TO_TICKS(12));
    }
}

void game_sudoku(void)
{
    static const char *const ans[3] = {"Easy", "Medium", "Hard"};
    int d = choose_level("SUDOKU", C_PURPLE, ans, 3, diff);
    if (d < 0) return;
    diff = d;
    new_puzzle();
    while (1)
    {
        bool done = true;
        for (int i = 0; i < 81; i++) if (grid[i] != sol[i]) done = false;
        if (done)
        {
            draw(-1);
            int s = (int)((millis() - t_start) / 1000);
            char key[12], l1[32], l2[40];
            snprintf(key, sizeof(key), "sudoku%d", diff);
            int best = score_load(key, 0);
            bool nb = !best || s < best;
            if (nb) score_save(key, s);
            snprintf(l1, sizeof(l1), "Solved in %d:%02d", s / 60, s % 60);
            if (nb) snprintf(l2, sizeof(l2), "New best time! (%d mistakes)", mistakes);
            else snprintf(l2, sizeof(l2), "Best: %d:%02d", best / 60, best % 60);
            sfx_play(SFX_WIN);
            if (!game_over_panel("SOLVED!", l1, l2, nb)) return;
            new_puzzle();
        }
        draw(-1);
        input_event_t ev = game_input();
        int old = cur;
        if (ev == EV_LEFT && cur % 9) cur--;
        if (ev == EV_RIGHT && cur % 9 < 8) cur++;
        if (ev == EV_UP && cur >= 9) cur -= 9;
        if (ev == EV_DOWN && cur < 72) cur += 9;
        if (cur != old) SFX_MOVE();
        int tx, ty;
        bool tap = touch_tap(&tx, &ty) && tx >= GX && tx < GX + 9 * CS && ty >= GY && ty < GY + 9 * CS;
        if (tap) cur = (ty - GY) / CS * 9 + (tx - GX) / CS;
        if ((ev == EV_SELECT || tap) && !given[cur])
        {
            int v = number_pad();
            if (v > 0)
            {
                grid[cur] = v;
                if (v != sol[cur]) { mistakes++; sfx_tone(170, 60); }
                else SFX_SELECT();
            }
            else if (v == 0) grid[cur] = 0;
        }
        else if ((ev == EV_SELECT || tap) && given[cur]) sfx_tone(150, 30);
        if (ev == EV_STOP && !given[cur]) grid[cur] = 0;
        if (ev == EV_SELECT_LONG)
        {
            pause_result_t r = game_pause_menu("SUDOKU");
            if (r == PAUSE_QUIT) return;
            if (r == PAUSE_RESTART) new_puzzle();
        }
        vTaskDelay(pdMS_TO_TICKS(12));
    }
}
