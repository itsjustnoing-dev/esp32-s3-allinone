// Reversi: put a disc so that you trap the other color between two of yours: the trapped discs flip to your color.
// Most discs at the end wins. CPU easy / medium / hard, or 2 players. Joystick + click (or tap), B = undo, hold = menu.
#include "games.h"
#include "touch.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>

#define SQ 28
#define BX 8
#define BY 8
static int8_t b[64];               // 0 empty, 1 dark (you / player 1), 2 light (CPU / player 2)
static int turn, cur = 27, mode = OPP_MEDIUM;
static EXT_RAM_BSS_ATTR int8_t undo_b[64][64];
static int8_t undo_turn[64];
static int undo_n;
static const int8_t DIRS[8][2] = {{-1, -1}, {-1, 0}, {-1, 1}, {0, -1}, {0, 1}, {1, -1}, {1, 0}, {1, 1}};
// corners are gold, the squares next to them are dangerous
static const int8_t W[64] = {
    100, -20, 10, 5, 5, 10, -20, 100, -20, -50, -2, -2, -2, -2, -50, -20, 10, -2, 1, 1, 1, 1, -2, 10, 5, -2, 1, 0, 0, 1, -2, 5,
    5, -2, 1, 0, 0, 1, -2, 5, 10, -2, 1, 1, 1, 1, -2, 10, -20, -50, -2, -2, -2, -2, -50, -20, 100, -20, 10, 5, 5, 10, -20, 100,
};

// how many discs this move flips (0 = not allowed); apply = really flip them
static int flips(int8_t *bd, int sq, int p, bool apply)
{
    if (bd[sq]) return 0;
    int r = sq / 8, c = sq % 8, total = 0;
    for (int d = 0; d < 8; d++)
    {
        int n = 0, rr = r + DIRS[d][0], cc = c + DIRS[d][1];
        while (rr >= 0 && rr < 8 && cc >= 0 && cc < 8 && bd[rr * 8 + cc] == 3 - p) { rr += DIRS[d][0]; cc += DIRS[d][1]; n++; }
        if (n && rr >= 0 && rr < 8 && cc >= 0 && cc < 8 && bd[rr * 8 + cc] == p)
        {
            total += n;
            if (apply)
                for (int k = 1; k <= n; k++) bd[(r + DIRS[d][0] * k) * 8 + c + DIRS[d][1] * k] = p;
        }
    }
    if (apply && total) bd[sq] = p;
    return total;
}

static int moves_of(const int8_t *bd, int p, int *out)
{
    int n = 0;
    for (int sq = 0; sq < 64; sq++)
        if (flips((int8_t *)bd, sq, p, false)) { if (out) out[n] = sq; n++; }
    return n;
}

static void count(const int8_t *bd, int *a, int *c)
{
    *a = *c = 0;
    for (int i = 0; i < 64; i++) { if (bd[i] == 1) (*a)++; else if (bd[i] == 2) (*c)++; }
}

static int score_for(const int8_t *bd, int p)
{
    int s = 0, empty = 0;
    for (int i = 0; i < 64; i++)
    {
        if (bd[i] == p) s += W[i];
        else if (bd[i] == 3 - p) s -= W[i];
        else empty++;
    }
    if (empty < 12)   // near the end, only the number of discs counts
    {
        int a, c;
        count(bd, &a, &c);
        s += (p == 1 ? a - c : c - a) * 10;
    }
    s += (moves_of(bd, p, NULL) - moves_of(bd, 3 - p, NULL)) * 4;   // having choices is good
    return s;
}

static int search(int8_t *bd, int p, int depth, int alpha, int beta)
{
    if (depth == 0) return score_for(bd, p);
    int ml[64], n = moves_of(bd, p, ml);
    if (!n)
    {
        if (!moves_of(bd, 3 - p, NULL))
        {
            int a, c;
            count(bd, &a, &c);
            int diff = p == 1 ? a - c : c - a;
            return diff > 0 ? 10000 + diff : diff < 0 ? -10000 + diff : 0;
        }
        return -search(bd, 3 - p, depth - 1, -beta, -alpha);   // pass
    }
    for (int i = 0; i < n; i++)
    {
        int8_t nb[64];
        memcpy(nb, bd, 64);
        flips(nb, ml[i], p, true);
        int v = -search(nb, 3 - p, depth - 1, -beta, -alpha);
        if (v >= beta) return beta;
        if (v > alpha) alpha = v;
    }
    return alpha;
}

static int cpu_move(void)
{
    int ml[64], n = moves_of(b, 2, ml);
    if (mode == OPP_EASY && rnd(100) < 40) return ml[rnd(n)];
    int depth = mode == OPP_EASY ? 1 : mode == OPP_MEDIUM ? 2 : 5;
    int best = ml[0], bestv = -1000000;
    for (int i = 0; i < n; i++)
    {
        int8_t nb[64];
        memcpy(nb, b, 64);
        flips(nb, ml[i], 2, true);
        int v = -search(nb, 1, depth - 1, -1000000, 1000000) + rnd(mode == OPP_HARD ? 2 : 8);
        if (v > bestv) { bestv = v; best = ml[i]; }
        vTaskDelay(1);
    }
    return best;
}

static void disc(int cx, int cy, int p, int r)
{
    gfx_circle(cx + 1, cy + 2, r, HEX(0x0B3A1E));   // shadow
    gfx_circle(cx, cy, r, p == 1 ? HEX(0x22252C) : HEX(0xF4F1EA));
    gfx_circle(cx - r / 3, cy - r / 3, r / 3, p == 1 ? HEX(0x464B57) : C_WHITE);
}

static void draw(const char *msg)
{
    gfx_clear(C_BG);
    gfx_round_rect(BX - 4, BY - 4, 8 * SQ + 8, 8 * SQ + 8, 8, HEX(0x0E5A30));
    int ml[64], n = (mode == OPP_2P || turn == 1) ? moves_of(b, turn, ml) : 0;
    for (int sq = 0; sq < 64; sq++)
    {
        int x = BX + sq % 8 * SQ, y = BY + sq / 8 * SQ;
        gfx_rect(x, y, SQ - 1, SQ - 1, HEX(0x1E8C4A));
        if (b[sq]) disc(x + SQ / 2, y + SQ / 2, b[sq], 11);
    }
    for (int i = 0; i < n; i++)
    {
        int x = BX + ml[i] % 8 * SQ + SQ / 2, y = BY + ml[i] / 8 * SQ + SQ / 2;
        gfx_circle(x, y, 3, turn == 1 ? HEX(0x0E3A20) : HEX(0xB8E8C8));
    }
    gfx_frame(BX + cur % 8 * SQ - 1, BY + cur / 8 * SQ - 1, SQ + 1, SQ + 1, 2, C_YELLOW);
    int px = BX + 8 * SQ + 12, a, c;
    count(b, &a, &c);
    gfx_text(px, 6, "REVERSI", F_BOLD, C_GREEN, 0);
    static const char *mn[4] = {"CPU easy", "CPU medium", "CPU hard", "2 players"};
    gfx_text(px, 24, mn[mode], F_SMALL, C_MUTED, 0);
    char t[16];
    disc(px + 12, 58, 1, 10);
    snprintf(t, sizeof(t), "%d", a);
    gfx_text(px + 30, 50, t, F_BOLD, C_WHITE, 0);
    disc(px + 12, 88, 2, 10);
    snprintf(t, sizeof(t), "%d", c);
    gfx_text(px + 30, 80, t, F_BOLD, C_WHITE, 0);
    gfx_round_rect(px - 4, turn == 1 ? 44 : 74, 80, 28, 8, C_LINE);
    disc(px + 12, turn == 1 ? 58 : 88, turn, 10);
    snprintf(t, sizeof(t), "%d", turn == 1 ? a : c);
    gfx_text(px + 30, turn == 1 ? 50 : 80, t, F_BOLD, C_YELLOW, 0);
    if (msg) gfx_text(px - 2, 116, msg, F_BOLD_S, C_ORANGE, 82);
    gfx_text(px - 2, 180, "click: place", F_SMALL, C_DIM, 0);
    gfx_text(px - 2, 194, "B: undo", F_SMALL, C_DIM, 0);
    gfx_text(px - 2, 208, "hold: menu", F_SMALL, C_DIM, 0);
    game_frame();
}

static void new_game(void)
{
    memset(b, 0, sizeof(b));
    b[27] = b[36] = 2;
    b[28] = b[35] = 1;
    turn = 1;
    cur = 19;
    undo_n = 0;
}

static void place(int sq)
{
    if (undo_n < 64) { memcpy(undo_b[undo_n], b, 64); undo_turn[undo_n++] = turn; }
    flips(b, sq, turn, true);
    SFX_HIT();
    turn = 3 - turn;
}

void game_reversi(void)
{
    int m = choose_opponent("REVERSI", C_GREEN, mode, true);
    if (m < 0) return;
    mode = m;
    new_game();
    const char *msg = NULL;
    while (1)
    {
        if (!moves_of(b, turn, NULL))
        {
            if (!moves_of(b, 3 - turn, NULL))
            {
                int a, c;
                count(b, &a, &c);
                draw(NULL);
                vTaskDelay(pdMS_TO_TICKS(600));
                bool won = a > c;
                char l1[32];
                snprintf(l1, sizeof(l1), "%d : %d", a, c);
                const char *title = a == c ? "DRAW!" : mode == OPP_2P ? (won ? "DARK WINS!" : "LIGHT WINS!") : (won ? "YOU WIN!" : "CPU WINS");
                if (won && mode == OPP_HARD) score_save("reversi", score_load("reversi", 0) + 1);
                sfx_play(won || mode == OPP_2P ? SFX_WIN : SFX_LOSE);
                if (!game_over_panel(title, l1, won && mode == OPP_HARD ? "You beat the hard CPU!" : NULL, won && mode == OPP_HARD)) return;
                new_game();
                continue;
            }
            msg = turn == 1 ? (mode == OPP_2P ? "Dark can't move: pass" : "You can't move: pass") : (mode == OPP_2P ? "Light can't move: pass" : "CPU must pass");
            draw(msg);
            vTaskDelay(pdMS_TO_TICKS(1200));
            turn = 3 - turn;
            continue;
        }
        if (turn == 2 && mode != OPP_2P)
        {
            draw("CPU thinks...");
            int64_t t0 = millis();
            int sq = cpu_move();
            if (millis() - t0 < 500) vTaskDelay(pdMS_TO_TICKS(500 - (millis() - t0)));
            place(sq);
            msg = NULL;
            continue;
        }
        draw(msg);
        input_event_t ev = game_input();
        int old = cur;
        if (ev == EV_LEFT && cur % 8) cur--;
        if (ev == EV_RIGHT && cur % 8 < 7) cur++;
        if (ev == EV_UP && cur >= 8) cur -= 8;
        if (ev == EV_DOWN && cur < 56) cur += 8;
        if (cur != old) SFX_MOVE();
        int tx, ty;
        bool tap = touch_tap(&tx, &ty) && tx >= BX && tx < BX + 8 * SQ && ty >= BY && ty < BY + 8 * SQ;
        if (tap) cur = (ty - BY) / SQ * 8 + (tx - BX) / SQ;
        if (ev == EV_SELECT || tap)
        {
            if (flips(b, cur, turn, false)) { place(cur); msg = NULL; }
            else { sfx_tone(150, 40); msg = "Not there: use a dot"; }
        }
        if (ev == EV_STOP && undo_n)
        {
            // undo back to your last turn
            do { undo_n--; memcpy(b, undo_b[undo_n], 64); turn = undo_turn[undo_n]; }
            while (undo_n && mode != OPP_2P && turn != 1);
            msg = "Undone";
        }
        if (ev == EV_SELECT_LONG)
        {
            pause_result_t r = game_pause_menu("REVERSI");
            if (r == PAUSE_QUIT) return;
            if (r == PAUSE_RESTART) new_game();
        }
        vTaskDelay(pdMS_TO_TICKS(12));
    }
}
