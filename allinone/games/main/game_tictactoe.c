// Tic Tac Toe: you are X. Choose CPU easy / medium / hard (never loses) or 2 players.
#include "games.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>

static int8_t b[9];          // 0 empty, 1 = X, 2 = O
static int cur, mode = OPP_MEDIUM, turn;  // OPP_EASY .. OPP_2P
static int wins_x, wins_o, draws;

static int winner(const int8_t *s)
{
    static const int8_t L[8][3] = {{0,1,2},{3,4,5},{6,7,8},{0,3,6},{1,4,7},{2,5,8},{0,4,8},{2,4,6}};
    for (int i = 0; i < 8; i++)
        if (s[L[i][0]] && s[L[i][0]] == s[L[i][1]] && s[L[i][1]] == s[L[i][2]]) return s[L[i][0]];
    for (int i = 0; i < 9; i++) if (!s[i]) return 0;
    return 3; // draw
}

static int minimax(int8_t *s, int player, int depth)
{
    int w = winner(s);
    if (w == 2) return 10 - depth;
    if (w == 1) return depth - 10;
    if (w == 3) return 0;
    int bestv = player == 2 ? -100 : 100;
    for (int i = 0; i < 9; i++)
        if (!s[i])
        {
            s[i] = player;
            int v = minimax(s, 3 - player, depth + 1);
            s[i] = 0;
            if (player == 2 ? v > bestv : v < bestv) bestv = v;
        }
    return bestv;
}

static int cpu_move(void)
{
    int free_cells[9], n = 0;
    for (int i = 0; i < 9; i++) if (!b[i]) free_cells[n++] = i;
    if ((mode == OPP_EASY && rnd(100) < 55) || (mode == OPP_MEDIUM && rnd(100) < 22))
        return free_cells[rnd(n)];   // easy: often random, medium: sometimes
    int best_i = free_cells[0], bestv = -100;
    for (int k = 0; k < n; k++)
    {
        int i = free_cells[k];
        b[i] = 2;
        int v = minimax(b, 1, 0);
        b[i] = 0;
        if (v > bestv || (v == bestv && rnd(2))) { bestv = v; best_i = i; }
    }
    return best_i;
}

static void draw(const char *msg)
{
    gfx_clear(C_BG);
    gfx_text(10, 6, "TIC TAC TOE", F_BOLD, C_ACCENT, 0);
    static const char *modes[] = {"vs CPU (easy)", "vs CPU (medium)", "vs CPU (hard)", "2 players"};
    gfx_text(310 - gfx_text_width(modes[mode], F_SMALL), 9, modes[mode], F_SMALL, C_MUTED, 0);
    int gx = 16, gy = 36, cs = 62;
    for (int i = 0; i < 9; i++)
    {
        int x = gx + (i % 3) * (cs + 4), y = gy + (i / 3) * (cs + 4);
        bool s = i == cur && !winner(b);
        gfx_round_rect(x, y, cs, cs, 10, s ? C_WHITE : C_CARD2);
        int mx = x + cs / 2, my = y + cs / 2;
        if (b[i] == 1)
            for (int t = -2; t <= 2; t++)
                for (int k = -18; k <= 18; k++)
                {
                    gfx_rect(mx + k + t, my + k, 1, 1, C_PINK);
                    gfx_rect(mx + k + t, my - k, 1, 1, C_PINK);
                }
        if (b[i] == 2)
        {
            gfx_circle(mx, my, 19, C_BLUE);
            gfx_circle(mx, my, 14, s ? C_WHITE : C_CARD2);
        }
    }
    // score board
    int sx = 226;
    char t[24];
    gfx_round_rect(sx, 36, 86, 130, 10, C_CARD);
    gfx_text(sx + 10, 44, "X (you)", F_SMALL, C_PINK, 0);
    snprintf(t, sizeof(t), "%d", wins_x); gfx_text(sx + 10, 58, t, F_BOLD, C_WHITE, 0);
    gfx_text(sx + 10, 82, mode == OPP_2P ? "O (friend)" : "O (CPU)", F_SMALL, C_BLUE, 0);
    snprintf(t, sizeof(t), "%d", wins_o); gfx_text(sx + 10, 96, t, F_BOLD, C_WHITE, 0);
    gfx_text(sx + 10, 120, "Draws", F_SMALL, C_MUTED, 0);
    snprintf(t, sizeof(t), "%d", draws); gfx_text(sx + 10, 134, t, F_BOLD, C_WHITE, 0);
    if (msg)
    {
        gfx_round_rect(sx - 4, 174, 94, 26, 8, C_WHITE);
        gfx_text_center(sx + 43, 178, msg, F_BOLD_S, C_SEL_TEXT);
    }
    else
        gfx_text(sx, 182, mode == OPP_2P ? (turn == 1 ? "X's turn" : "O's turn") : "Your turn", F_NORMAL, turn == 1 ? C_PINK : C_BLUE, 0);
    gfx_text(sx, 210, "Click: place", F_SMALL, C_DIM, 0);
    gfx_text(sx, 224, "Hold: menu", F_SMALL, C_DIM, 0);
    game_frame();
}

static bool choose_mode(void)
{
    int r = choose_opponent("TIC TAC TOE", C_ACCENT, mode, true);
    if (r < 0) return false;
    mode = r;
    return true;
}

void game_tictactoe(void)
{
    if (!choose_mode()) return;
    wins_x = wins_o = draws = 0;
    int starter = 1;
    while (1)
    {
        memset(b, 0, sizeof(b));
        cur = 4;
        turn = starter;
        starter = 3 - starter; // take turns starting
        int w = 0;
        while (!(w = winner(b)))
        {
            if (turn == 2 && mode != OPP_2P)
            {
                draw(NULL);
                vTaskDelay(pdMS_TO_TICKS(350));
                b[cpu_move()] = 2;
                SFX_HIT();
                turn = 1;
                continue;
            }
            draw(NULL);
            input_event_t ev = game_input();
            if (ev == EV_SELECT_LONG)
            {
                pause_result_t r = game_pause_menu("TIC TAC TOE");
                if (r == PAUSE_QUIT) return;
                if (r == PAUSE_RESTART) { memset(b, 0, sizeof(b)); turn = 1; }
                continue;
            }
            int old = cur;
            if (ev == EV_LEFT && cur % 3) cur--;
            if (ev == EV_RIGHT && cur % 3 < 2) cur++;
            if (ev == EV_UP && cur >= 3) cur -= 3;
            if (ev == EV_DOWN && cur < 6) cur += 3;
            if (cur != old) SFX_MOVE();
            if (ev == EV_SELECT)
            {
                if (b[cur]) sfx_tone(150, 40);
                else { b[cur] = turn; SFX_SELECT(); turn = 3 - turn; }
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        const char *msg = w == 3 ? "DRAW" : w == 1 ? (mode == OPP_2P ? "X WINS!" : "YOU WIN!") : (mode == OPP_2P ? "O WINS!" : "CPU WINS");
        if (w == 1) wins_x++;
        else if (w == 2) wins_o++;
        else draws++;
        sfx_play(w == 1 || (w == 2 && mode == OPP_2P) ? SFX_WIN : w == 3 ? SFX_LEVEL : SFX_LOSE);
        // wait for a click to play the next round
        int64_t t0 = millis();
        while (1)
        {
            draw(msg);
            input_event_t ev = game_input();
            if (millis() - t0 > 400 && ev == EV_SELECT) break;
            if (ev == EV_SELECT_LONG || ev == EV_STOP)
            {
                pause_result_t r = game_pause_menu("TIC TAC TOE");
                if (r == PAUSE_QUIT) return;
                if (r == PAUSE_RESTART) { wins_x = wins_o = draws = 0; }
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(15));
        }
    }
}
