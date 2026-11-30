// Four in a Row: drop discs into the 7 columns; four of your color in a line (across, down or slanted)
// wins. Joystick left/right picks the column, click drops. CPU easy / medium / hard or 2 players.
#include "games.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>

#define COLS 7
#define ROWS 6
#define CS 30
#define BX 10
#define BY 46

static int8_t b[ROWS][COLS];   // 0 empty, 1 you (yellow), 2 CPU / player 2 (red)
static int cur, turn, mode = OPP_MEDIUM, wins1, wins2;
static int win_r[4], win_c[4];

static int drop_row(int c) { for (int r = ROWS - 1; r >= 0; r--) if (!b[r][c]) return r; return -1; }

static int winner(bool mark)
{
    static const int D[4][2] = {{0, 1}, {1, 0}, {1, 1}, {1, -1}};
    for (int r = 0; r < ROWS; r++)
        for (int c = 0; c < COLS; c++)
        {
            int p = b[r][c];
            if (!p) continue;
            for (int d = 0; d < 4; d++)
            {
                int k = 1;
                while (k < 4)
                {
                    int rr = r + D[d][0] * k, cc = c + D[d][1] * k;
                    if (rr < 0 || rr >= ROWS || cc < 0 || cc >= COLS || b[rr][cc] != p) break;
                    k++;
                }
                if (k == 4)
                {
                    if (mark) for (int i = 0; i < 4; i++) { win_r[i] = r + D[d][0] * i; win_c[i] = c + D[d][1] * i; }
                    return p;
                }
            }
        }
    for (int c = 0; c < COLS; c++) if (!b[0][c]) return 0;
    return 3; // board full = draw
}

// score a window of 4 cells for the CPU (player 2)
static int window_score(int a, int bb, int c, int d)
{
    int w[4] = {a, bb, c, d}, me = 0, you = 0;
    for (int i = 0; i < 4; i++) { if (w[i] == 2) me++; else if (w[i] == 1) you++; }
    if (me && you) return 0;
    static const int S[5] = {0, 1, 8, 60, 10000};
    return me ? S[me] : -S[you] * 12 / 10;
}

static int evaluate(void)
{
    int s = 0;
    for (int r = 0; r < ROWS; r++) s += (b[r][3] == 2 ? 4 : b[r][3] == 1 ? -4 : 0);   // the middle is strong
    for (int r = 0; r < ROWS; r++)
        for (int c = 0; c < COLS; c++)
        {
            if (c + 3 < COLS) s += window_score(b[r][c], b[r][c + 1], b[r][c + 2], b[r][c + 3]);
            if (r + 3 < ROWS) s += window_score(b[r][c], b[r + 1][c], b[r + 2][c], b[r + 3][c]);
            if (r + 3 < ROWS && c + 3 < COLS) s += window_score(b[r][c], b[r + 1][c + 1], b[r + 2][c + 2], b[r + 3][c + 3]);
            if (r + 3 < ROWS && c - 3 >= 0) s += window_score(b[r][c], b[r + 1][c - 1], b[r + 2][c - 2], b[r + 3][c - 3]);
        }
    return s;
}

static int minimax(int depth, int alpha, int beta, bool cpu)
{
    int w = winner(false);
    if (w == 2) return 100000 + depth;
    if (w == 1) return -100000 - depth;
    if (w == 3) return 0;
    if (depth == 0) return evaluate();
    static const int order[COLS] = {3, 2, 4, 1, 5, 0, 6};
    int best = cpu ? -1000000 : 1000000;
    for (int i = 0; i < COLS; i++)
    {
        int c = order[i], r = drop_row(c);
        if (r < 0) continue;
        b[r][c] = cpu ? 2 : 1;
        int v = minimax(depth - 1, alpha, beta, !cpu);
        b[r][c] = 0;
        if (cpu) { if (v > best) best = v; if (best > alpha) alpha = best; }
        else { if (v < best) best = v; if (best < beta) beta = best; }
        if (alpha >= beta) break;
    }
    return best;
}

static int cpu_move(void)
{
    int depth = mode == OPP_EASY ? 2 : mode == OPP_MEDIUM ? 3 : 5;
    if ((mode == OPP_EASY && rnd(100) < 30) || (mode == OPP_MEDIUM && rnd(100) < 8))   // sometimes just random
    {
        int c;
        do c = rnd(COLS); while (drop_row(c) < 0);
        return c;
    }
    int best_c = 3, best_v = -2000000;
    static const int order[COLS] = {3, 2, 4, 1, 5, 0, 6};
    for (int i = 0; i < COLS; i++)
    {
        int c = order[i], r = drop_row(c);
        if (r < 0) continue;
        b[r][c] = 2;
        int v = minimax(depth - 1, -1000000, 1000000, false);
        b[r][c] = 0;
        if (v > best_v) { best_v = v; best_c = c; }
    }
    return best_c;
}

static void draw(const char *msg, int anim_c, int anim_y, int anim_p, bool show_win)
{
    gfx_clear(C_BG);
    gfx_rect(0, 0, SCREEN_W, 24, C_HEADER);
    gfx_rect(0, 24, SCREEN_W, 2, C_YELLOW);
    gfx_text(10, 4, "FOUR IN A ROW", F_BOLD, C_YELLOW, 0);
    static const char *modes[] = {"vs CPU (easy)", "vs CPU (medium)", "vs CPU (hard)", "2 players"};
    gfx_text(310 - gfx_text_width(modes[mode], F_SMALL), 6, modes[mode], F_SMALL, C_MUTED, 0);
    // the disc you're about to drop
    if (!msg && anim_c < 0)
        gfx_circle(BX + cur * CS + CS / 2, BY - 12, 11, turn == 1 ? C_YELLOW : C_RED);
    if (anim_c >= 0) gfx_circle(BX + anim_c * CS + CS / 2, anim_y, 12, anim_p == 1 ? C_YELLOW : C_RED);
    // board
    gfx_round_rect(BX - 4, BY - 4, COLS * CS + 8, ROWS * CS + 8, 8, HEX(0x2457B8));
    for (int r = 0; r < ROWS; r++)
        for (int c = 0; c < COLS; c++)
        {
            int x = BX + c * CS + CS / 2, y = BY + r * CS + CS / 2;
            uint16_t col = b[r][c] == 1 ? C_YELLOW : b[r][c] == 2 ? C_RED : C_BG;
            gfx_circle(x, y, 12, col);
            if (b[r][c]) gfx_circle(x - 3, y - 3, 3, b[r][c] == 1 ? HEX(0xFFF2B0) : HEX(0xFFB0B0));
        }
    if (show_win)
        for (int i = 0; i < 4; i++) { gfx_circle(BX + win_c[i] * CS + CS / 2, BY + win_r[i] * CS + CS / 2, 6, C_WHITE); }
    // score board
    int sx = 238;
    char t[24];
    gfx_round_rect(sx, 46, 74, 104, 8, C_CARD);
    gfx_circle(sx + 14, 60, 6, C_YELLOW);
    gfx_text(sx + 26, 52, mode == OPP_2P ? "P1" : "You", F_SMALL, C_WHITE, 0);
    snprintf(t, sizeof(t), "%d", wins1); gfx_text(sx + 10, 70, t, F_BOLD, C_WHITE, 0);
    gfx_circle(sx + 14, 102, 6, C_RED);
    gfx_text(sx + 26, 94, mode == OPP_2P ? "P2" : "CPU", F_SMALL, C_WHITE, 0);
    snprintf(t, sizeof(t), "%d", wins2); gfx_text(sx + 10, 112, t, F_BOLD, C_WHITE, 0);
    if (msg) { gfx_round_rect(sx - 4, 160, 82, 26, 8, C_WHITE); gfx_text_center(sx + 37, 165, msg, F_BOLD_S, C_SEL_TEXT); }
    else gfx_text(sx, 166, mode == OPP_2P ? (turn == 1 ? "P1's turn" : "P2's turn") : (turn == 1 ? "Your turn" : "CPU..."), F_NORMAL, turn == 1 ? C_YELLOW : C_RED, 0);
    gfx_text(sx, 198, "Click: drop", F_SMALL, C_DIM, 0);
    gfx_text(sx, 214, "Hold: menu", F_SMALL, C_DIM, 0);
    game_frame();
}

static void drop_disc(int c, int p)
{
    int r = drop_row(c);
    if (r < 0) return;
    int target = BY + r * CS + CS / 2;
    for (float y = BY - 12, v = 2; y < target; v += 1.2f, y += v)
        draw(NULL, c, (int)y, p, false);
    b[r][c] = p;
    sfx_tone(p == 1 ? 520 : 390, 30);
}

static bool choose_mode(void)
{
    int r = choose_opponent("FOUR IN A ROW", C_YELLOW, mode, true);
    if (r < 0) return false;
    mode = r;
    return true;
}

void game_fourrow(void)
{
    if (!choose_mode()) return;
    wins1 = wins2 = 0;
    int starter = 1;
    while (1)
    {
        memset(b, 0, sizeof(b));
        cur = 3;
        turn = starter;
        starter = 3 - starter;
        int w = 0;
        while (!(w = winner(false)))
        {
            if (turn == 2 && mode != OPP_2P)
            {
                draw(NULL, -1, 0, 0, false);
                int c = cpu_move();
                vTaskDelay(pdMS_TO_TICKS(250));
                drop_disc(c, 2);
                turn = 1;
                continue;
            }
            draw(NULL, -1, 0, 0, false);
            input_event_t ev = game_input();
            if (ev == EV_SELECT_LONG)
            {
                pause_result_t r = game_pause_menu("FOUR IN A ROW");
                if (r == PAUSE_QUIT) return;
                if (r == PAUSE_RESTART) { memset(b, 0, sizeof(b)); turn = 1; }
                continue;
            }
            if (ev == EV_LEFT && cur > 0) { cur--; SFX_MOVE(); }
            if (ev == EV_RIGHT && cur < COLS - 1) { cur++; SFX_MOVE(); }
            if (ev == EV_SELECT)
            {
                if (drop_row(cur) < 0) sfx_tone(150, 40);
                else { drop_disc(cur, turn); turn = 3 - turn; }
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        winner(true);
        const char *msg = w == 3 ? "DRAW" : w == 1 ? (mode == OPP_2P ? "P1 WINS!" : "YOU WIN!") : (mode == OPP_2P ? "P2 WINS!" : "CPU WINS");
        if (w == 1) wins1++; else if (w == 2) wins2++;
        if (w == 1 && mode == OPP_HARD) score_save("fourrow", score_load("fourrow", 0) + 1);   // wins against the hard CPU
        sfx_play(w == 1 || (w == 2 && mode == OPP_2P) ? SFX_WIN : w == 3 ? SFX_LEVEL : SFX_LOSE);
        int64_t t0 = millis();
        while (1)
        {
            draw(msg, -1, 0, 0, w != 3 && (millis() / 300) % 2);
            input_event_t ev = game_input();
            if (millis() - t0 > 500 && ev == EV_SELECT) break;
            if (ev == EV_SELECT_LONG || ev == EV_STOP)
            {
                pause_result_t r = game_pause_menu("FOUR IN A ROW");
                if (r == PAUSE_QUIT) return;
                if (r == PAUSE_RESTART) wins1 = wins2 = 0;
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
}
