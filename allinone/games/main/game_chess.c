// Chess: play against the CPU (easy / medium / hard) or with a friend on the same device.
// Joystick moves the yellow square, click picks a piece (its moves show as dots), click again to move it.
// B = put the piece back / undo a move. Hold click = menu. You can also tap the squares.
// All the rules: castling, en passant, promotion (to a queen), check, checkmate, stalemate, draws.
#include "games.h"
#include "touch.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

enum { EMPTY, P, N, B, R, Q, K };
#define WHITE 1
#define BLACK (-1)
#define MATE 100000
#define MAXPLY 32
#define MAXMOVES 220

// board: index = row * 8 + col, row 0 = black's back rank (top of the screen), row 7 = white's
typedef struct { int8_t from, to, promo, flags; } move_t;   // flags: 1 capture, 2 en passant, 4 castle, 8 double step
typedef struct { int8_t captured, castle, ep, half; } undo_t;

static int8_t bd[64];
static int side, castle, ep, half;   // castle bits: 1 white short, 2 white long, 4 black short, 8 black long
static int kpos[2];
#define KI(s) ((s) == WHITE ? 0 : 1)
static uint8_t cmask[64];

static const int8_t KN[8][2] = {{-2, -1}, {-2, 1}, {-1, -2}, {-1, 2}, {1, -2}, {1, 2}, {2, -1}, {2, 1}};
static const int8_t KG[8][2] = {{-1, -1}, {-1, 0}, {-1, 1}, {0, -1}, {0, 1}, {1, -1}, {1, 0}, {1, 1}};
static const int8_t DIAG[4][2] = {{-1, -1}, {-1, 1}, {1, -1}, {1, 1}};
static const int8_t ORTH[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
static const int VAL[7] = {0, 100, 320, 330, 500, 900, 0};

static void setup_board(void)
{
    static const int8_t back[8] = {R, N, B, Q, K, B, N, R};
    memset(bd, 0, sizeof(bd));
    for (int c = 0; c < 8; c++)
    {
        bd[c] = -back[c];
        bd[8 + c] = -P;
        bd[48 + c] = P;
        bd[56 + c] = back[c];
    }
    side = WHITE;
    castle = 15;
    ep = -1;
    half = 0;
    kpos[0] = 60;
    kpos[1] = 4;
    for (int i = 0; i < 64; i++) cmask[i] = 15;
    cmask[60] = 12; cmask[63] = 14; cmask[56] = 13;
    cmask[4] = 3; cmask[7] = 11; cmask[0] = 7;
}

static inline bool on(int r, int c) { return r >= 0 && r < 8 && c >= 0 && c < 8; }

// is square sq attacked by the pieces of 'by'?
static bool attacked(int sq, int by)
{
    int r = sq / 8, c = sq % 8;
    int pr = r + (by == WHITE ? 1 : -1);
    for (int dc = -1; dc <= 1; dc += 2)
        if (on(pr, c + dc) && bd[pr * 8 + c + dc] == by * P) return true;
    for (int i = 0; i < 8; i++)
    {
        int nr = r + KN[i][0], nc = c + KN[i][1];
        if (on(nr, nc) && bd[nr * 8 + nc] == by * N) return true;
        nr = r + KG[i][0]; nc = c + KG[i][1];
        if (on(nr, nc) && bd[nr * 8 + nc] == by * K) return true;
    }
    for (int d = 0; d < 4; d++)
    {
        for (int nr = r + DIAG[d][0], nc = c + DIAG[d][1]; on(nr, nc); nr += DIAG[d][0], nc += DIAG[d][1])
        {
            int p = bd[nr * 8 + nc];
            if (!p) continue;
            if (p == by * B || p == by * Q) return true;
            break;
        }
        for (int nr = r + ORTH[d][0], nc = c + ORTH[d][1]; on(nr, nc); nr += ORTH[d][0], nc += ORTH[d][1])
        {
            int p = bd[nr * 8 + nc];
            if (!p) continue;
            if (p == by * R || p == by * Q) return true;
            break;
        }
    }
    return false;
}

static bool in_check(int s) { return attacked(kpos[KI(s)], -s); }

static int add(move_t *ml, int n, int from, int to, int flags)
{
    int promo = abs(bd[from]) == P && (to / 8 == 0 || to / 8 == 7) ? Q : 0;
    ml[n] = (move_t){from, to, promo, flags | (bd[to] ? 1 : 0)};
    return n + 1;
}

// all moves of the side to move (some may leave the own king in check: filtered later)
static int gen(move_t *ml, bool captures_only)
{
    int n = 0;
    for (int sq = 0; sq < 64; sq++)
    {
        int p = bd[sq];
        if (p * side <= 0) continue;
        int t = abs(p), r = sq / 8, c = sq % 8;
        if (t == P)
        {
            int dir = side == WHITE ? -1 : 1, nr = r + dir;
            if (!on(nr, c)) continue;
            bool promo_row = nr == 0 || nr == 7;
            if (!bd[nr * 8 + c] && (!captures_only || promo_row))
            {
                n = add(ml, n, sq, nr * 8 + c, 0);
                int start = side == WHITE ? 6 : 1;
                if (!captures_only && r == start && !bd[(r + 2 * dir) * 8 + c]) n = add(ml, n, sq, (r + 2 * dir) * 8 + c, 8);
            }
            for (int dc = -1; dc <= 1; dc += 2)
            {
                if (!on(nr, c + dc)) continue;
                int to = nr * 8 + c + dc;
                if (bd[to] * side < 0) n = add(ml, n, sq, to, 0);
                else if (to == ep) n = add(ml, n, sq, to, 2 | 1);
            }
        }
        else if (t == N || t == K)
        {
            const int8_t(*off)[2] = t == N ? KN : KG;
            for (int i = 0; i < 8; i++)
            {
                int nr = r + off[i][0], nc = c + off[i][1];
                if (!on(nr, nc)) continue;
                int to = nr * 8 + nc;
                if (bd[to] * side > 0 || (captures_only && !bd[to])) continue;
                n = add(ml, n, sq, to, 0);
            }
            if (t == K && !captures_only)
            {
                if (side == WHITE && sq == 60)
                {
                    if ((castle & 1) && !bd[61] && !bd[62] && bd[63] == R && !attacked(60, BLACK) && !attacked(61, BLACK) && !attacked(62, BLACK))
                        n = add(ml, n, 60, 62, 4);
                    if ((castle & 2) && !bd[59] && !bd[58] && !bd[57] && bd[56] == R && !attacked(60, BLACK) && !attacked(59, BLACK) && !attacked(58, BLACK))
                        n = add(ml, n, 60, 58, 4);
                }
                if (side == BLACK && sq == 4)
                {
                    if ((castle & 4) && !bd[5] && !bd[6] && bd[7] == -R && !attacked(4, WHITE) && !attacked(5, WHITE) && !attacked(6, WHITE))
                        n = add(ml, n, 4, 6, 4);
                    if ((castle & 8) && !bd[3] && !bd[2] && !bd[1] && bd[0] == -R && !attacked(4, WHITE) && !attacked(3, WHITE) && !attacked(2, WHITE))
                        n = add(ml, n, 4, 2, 4);
                }
            }
        }
        else
        {
            for (int pass = 0; pass < 2; pass++)
            {
                if (pass == 0 && t == R) continue;
                if (pass == 1 && t == B) continue;
                const int8_t(*dirs)[2] = pass == 0 ? DIAG : ORTH;
                for (int d = 0; d < 4; d++)
                    for (int nr = r + dirs[d][0], nc = c + dirs[d][1]; on(nr, nc); nr += dirs[d][0], nc += dirs[d][1])
                    {
                        int to = nr * 8 + nc;
                        if (bd[to] * side > 0) break;
                        if (!captures_only || bd[to]) n = add(ml, n, sq, to, 0);
                        if (bd[to]) break;
                    }
            }
        }
    }
    return n;
}

static void make(move_t m, undo_t *u)
{
    u->captured = bd[m.to];
    u->castle = castle;
    u->ep = ep;
    u->half = half;
    int p = bd[m.from];
    bd[m.to] = m.promo ? m.promo * side : p;
    bd[m.from] = 0;
    if (m.flags & 2)
    {
        int cap = m.to + (side == WHITE ? 8 : -8);
        u->captured = bd[cap];
        bd[cap] = 0;
    }
    if (m.flags & 4)
    {
        if (m.to == 62) { bd[61] = bd[63]; bd[63] = 0; }
        else if (m.to == 58) { bd[59] = bd[56]; bd[56] = 0; }
        else if (m.to == 6) { bd[5] = bd[7]; bd[7] = 0; }
        else if (m.to == 2) { bd[3] = bd[0]; bd[0] = 0; }
    }
    if (abs(p) == K) kpos[KI(side)] = m.to;
    castle &= cmask[m.from] & cmask[m.to];
    ep = (m.flags & 8) ? (m.from + m.to) / 2 : -1;
    half = (abs(p) == P || u->captured) ? 0 : half + 1;
    side = -side;
}

static void unmake(move_t m, const undo_t *u)
{
    side = -side;
    int p = m.promo ? P * side : bd[m.to];
    bd[m.from] = p;
    if (m.flags & 2)
    {
        bd[m.to] = 0;
        bd[m.to + (side == WHITE ? 8 : -8)] = u->captured;
    }
    else bd[m.to] = u->captured;
    if (m.flags & 4)
    {
        if (m.to == 62) { bd[63] = bd[61]; bd[61] = 0; }
        else if (m.to == 58) { bd[56] = bd[59]; bd[59] = 0; }
        else if (m.to == 6) { bd[7] = bd[5]; bd[5] = 0; }
        else if (m.to == 2) { bd[0] = bd[3]; bd[3] = 0; }
    }
    if (abs(p) == K) kpos[KI(side)] = m.from;
    castle = u->castle;
    ep = u->ep;
    half = u->half;
}

static int legal_moves(move_t *out)
{
    move_t ml[MAXMOVES];
    int n = gen(ml, false), k = 0;
    for (int i = 0; i < n; i++)
    {
        undo_t u;
        make(ml[i], &u);
        if (!in_check(-side)) out[k++] = ml[i];
        unmake(ml[i], &u);
    }
    return k;
}

// ------------------------------------------------------------------ the CPU's brain

// where each piece likes to stand (white's view, row 0 = the far side)
static const int8_t PST[7][64] = {
    {0},
    {0, 0, 0, 0, 0, 0, 0, 0, 50, 50, 50, 50, 50, 50, 50, 50, 10, 10, 20, 30, 30, 20, 10, 10, 5, 5, 10, 25, 25, 10, 5, 5,
     0, 0, 0, 20, 20, 0, 0, 0, 5, -5, -10, 0, 0, -10, -5, 5, 5, 10, 10, -20, -20, 10, 10, 5, 0, 0, 0, 0, 0, 0, 0, 0},
    {-50, -40, -30, -30, -30, -30, -40, -50, -40, -20, 0, 0, 0, 0, -20, -40, -30, 0, 10, 15, 15, 10, 0, -30, -30, 5, 15, 20, 20, 15, 5, -30,
     -30, 0, 15, 20, 20, 15, 0, -30, -30, 5, 10, 15, 15, 10, 5, -30, -40, -20, 0, 5, 5, 0, -20, -40, -50, -40, -30, -30, -30, -30, -40, -50},
    {-20, -10, -10, -10, -10, -10, -10, -20, -10, 0, 0, 0, 0, 0, 0, -10, -10, 0, 5, 10, 10, 5, 0, -10, -10, 5, 5, 10, 10, 5, 5, -10,
     -10, 0, 10, 10, 10, 10, 0, -10, -10, 10, 10, 10, 10, 10, 10, -10, -10, 5, 0, 0, 0, 0, 5, -10, -20, -10, -10, -10, -10, -10, -10, -20},
    {0, 0, 0, 0, 0, 0, 0, 0, 5, 10, 10, 10, 10, 10, 10, 5, -5, 0, 0, 0, 0, 0, 0, -5, -5, 0, 0, 0, 0, 0, 0, -5,
     -5, 0, 0, 0, 0, 0, 0, -5, -5, 0, 0, 0, 0, 0, 0, -5, -5, 0, 0, 0, 0, 0, 0, -5, 0, 0, 0, 5, 5, 0, 0, 0},
    {-20, -10, -10, -5, -5, -10, -10, -20, -10, 0, 0, 0, 0, 0, 0, -10, -10, 0, 5, 5, 5, 5, 0, -10, -5, 0, 5, 5, 5, 5, 0, -5,
     0, 0, 5, 5, 5, 5, 0, -5, -10, 5, 5, 5, 5, 5, 0, -10, -10, 0, 5, 0, 0, 0, 0, -10, -20, -10, -10, -5, -5, -10, -10, -20},
    {-30, -40, -40, -50, -50, -40, -40, -30, -30, -40, -40, -50, -50, -40, -40, -30, -30, -40, -40, -50, -50, -40, -40, -30, -30, -40, -40, -50, -50, -40, -40, -30,
     -20, -30, -30, -40, -40, -30, -30, -20, -10, -20, -20, -20, -20, -20, -20, -10, 20, 20, 0, 0, 0, 0, 20, 20, 20, 30, 10, 0, 0, 10, 30, 20},
};

static int eval(void)   // + = good for white
{
    int s = 0;
    for (int sq = 0; sq < 64; sq++)
    {
        int p = bd[sq];
        if (!p) continue;
        int t = abs(p);
        if (p > 0) s += VAL[t] + PST[t][sq];
        else s -= VAL[t] + PST[t][(7 - sq / 8) * 8 + sq % 8];
    }
    return s;
}

static int nodes;
static int64_t deadline;
static bool stop;
static EXT_RAM_BSS_ATTR move_t mls[MAXPLY][MAXMOVES];

static void tick(void)
{
    if ((++nodes & 2047) == 0)
    {
        if (deadline && millis() > deadline) stop = true;
        vTaskDelay(1);   // let the rest of the system breathe (watchdog)
    }
}

static void order(move_t *ml, int n, move_t first)
{
    int score[MAXMOVES];
    for (int i = 0; i < n; i++)
    {
        int v = 0;
        if (ml[i].from == first.from && ml[i].to == first.to) v = 100000;
        else if (ml[i].flags & 1) v = 1000 + 10 * VAL[abs(bd[ml[i].to]) ? abs(bd[ml[i].to]) : P] - VAL[abs(bd[ml[i].from])] / 10;
        if (ml[i].promo) v += 900;
        score[i] = v;
    }
    for (int i = 0; i < n; i++)   // selection sort, best first
    {
        int b = i;
        for (int j = i + 1; j < n; j++) if (score[j] > score[b]) b = j;
        if (b != i)
        {
            move_t tm = ml[i]; ml[i] = ml[b]; ml[b] = tm;
            int ts = score[i]; score[i] = score[b]; score[b] = ts;
        }
    }
}

static int quiesce(int alpha, int beta, int ply, int qdepth)
{
    tick();
    int stand = eval() * side;
    if (stand >= beta) return beta;
    if (stand > alpha) alpha = stand;
    if (qdepth <= 0 || ply >= MAXPLY - 1) return alpha;
    move_t *ml = mls[ply];
    int n = gen(ml, true);
    order(ml, n, (move_t){-1, -1, 0, 0});
    for (int i = 0; i < n; i++)
    {
        undo_t u;
        make(ml[i], &u);
        if (in_check(-side)) { unmake(ml[i], &u); continue; }
        int v = -quiesce(-beta, -alpha, ply + 1, qdepth - 1);
        unmake(ml[i], &u);
        if (stop) return 0;
        if (v >= beta) return beta;
        if (v > alpha) alpha = v;
    }
    return alpha;
}

static bool use_quiesce;

static int search(int depth, int alpha, int beta, int ply)
{
    if (depth <= 0) return use_quiesce ? quiesce(alpha, beta, ply, 6) : eval() * side;
    tick();
    if (half >= 100) return 0;
    move_t *ml = mls[ply];
    int n = gen(ml, false), legal = 0;
    order(ml, n, (move_t){-1, -1, 0, 0});
    for (int i = 0; i < n; i++)
    {
        undo_t u;
        make(ml[i], &u);
        if (in_check(-side)) { unmake(ml[i], &u); continue; }
        legal++;
        int v = -search(depth - 1, -beta, -alpha, ply + 1);
        unmake(ml[i], &u);
        if (stop) return 0;
        if (v >= beta) return beta;
        if (v > alpha) alpha = v;
    }
    if (!legal) return in_check(side) ? -MATE + ply : 0;
    return alpha;
}

static move_t cpu_pick(int level)
{
    move_t root[MAXMOVES];
    int n = legal_moves(root);
    move_t best = root[0];
    nodes = 0;
    stop = false;
    if (level == OPP_EASY)
    {
        // easy: looks 1 move ahead, makes mistakes on purpose
        use_quiesce = false;
        deadline = 0;
        if (rnd(100) < 30) return root[rnd(n)];
        int bestv = -MATE * 2;
        for (int i = 0; i < n; i++)
        {
            undo_t u;
            make(root[i], &u);
            int v = -search(0, -MATE * 2, MATE * 2, 1) + rnd(120);
            unmake(root[i], &u);
            if (v > bestv) { bestv = v; best = root[i]; }
        }
        return best;
    }
    // medium: 2 moves ahead (+ the captures after that); hard: deeper, as deep as it can in ~2.5 s
    use_quiesce = true;
    int max_depth = level == OPP_MEDIUM ? 2 : 6;
    deadline = level == OPP_HARD ? millis() + 2500 : 0;
    for (int depth = 1; depth <= max_depth; depth++)
    {
        order(root, n, best);
        int alpha = -MATE * 2, bestv = -MATE * 2;
        move_t depth_best = root[0];
        for (int i = 0; i < n; i++)
        {
            undo_t u;
            make(root[i], &u);
            // medium: every move gets its exact score (then a little variety is fair); hard: the fast way
            int v = level == OPP_MEDIUM ? -search(depth - 1, -MATE * 2, MATE * 2, 1) : -search(depth - 1, -MATE * 2, -alpha, 1);
            unmake(root[i], &u);
            if (stop) break;
            if (level == OPP_MEDIUM) v += rnd(15);
            if (v > bestv) { bestv = v; depth_best = root[i]; }
            if (v > alpha) alpha = v;
        }
        if (stop) break;   // this depth wasn't finished: keep the last full answer
        best = depth_best;
        if (bestv > MATE - 100) break;   // found a checkmate
    }
    printf("chess: cpu level %d searched %d positions\n", level, nodes);
    return best;
}

// ------------------------------------------------------------------ drawing

#define SQ 29
#define BX 4
#define BY 4
#define LIGHT HEX(0xEED6AE)
#define DARK HEX(0xB2865B)

static void piece_shape(int t, int cx, int cy, int g, uint16_t c)
{
    gfx_round_rect(cx - 9 - g, cy + 7 - g, 18 + 2 * g, 5 + 2 * g, 2, c);   // foot
    switch (t)
    {
    case P:
        gfx_circle(cx, cy - 5, 4 + g, c);
        gfx_round_rect(cx - 4 - g, cy - 1 - g, 8 + 2 * g, 9 + 2 * g, 2, c);
        break;
    case R:
        gfx_rect(cx - 5 - g, cy - 4 - g, 10 + 2 * g, 12 + 2 * g, c);
        gfx_rect(cx - 7 - g, cy - 10 - g, 14 + 2 * g, 6 + 2 * g, c);
        break;
    case N:
        gfx_rect(cx - 4 - g, cy - 2 - g, 9 + 2 * g, 10 + 2 * g, c);
        gfx_triangle(cx - 8 - g, cy + 1 + g, cx + 5 + g, cy - 11 - g, cx + 5 + g, cy + 1 + g, c);
        gfx_triangle(cx - 1, cy - 9 - g, cx + 2, cy - 14 - g, cx + 5 + g, cy - 9, c);   // ear
        break;
    case B:
        gfx_circle(cx, cy - 2, 5 + g, c);
        gfx_triangle(cx - 5 - g, cy - 3, cx + 5 + g, cy - 3, cx, cy - 11 - g, c);
        gfx_circle(cx, cy - 12, 2 + g, c);
        gfx_rect(cx - 3 - g, cy + 2, 6 + 2 * g, 6 + g, c);
        break;
    case Q:
        gfx_round_rect(cx - 6 - g, cy - 4 - g, 12 + 2 * g, 12 + 2 * g, 3, c);
        gfx_triangle(cx - 8 - g, cy - 11 - g, cx + 8 + g, cy - 11 - g, cx, cy - 1 + g, c);
        for (int k = -1; k <= 1; k++) gfx_circle(cx + k * 7, cy - 11, 2 + g, c);
        break;
    case K:
        gfx_round_rect(cx - 6 - g, cy - 5 - g, 12 + 2 * g, 13 + 2 * g, 3, c);
        gfx_rect(cx - 1 - g, cy - 14 - g, 3 + 2 * g, 10 + 2 * g, c);
        gfx_rect(cx - 4 - g, cy - 12 - g, 9 + 2 * g, 3 + 2 * g, c);
        break;
    }
}

static void draw_piece(int p, int cx, int cy)
{
    bool w = p > 0;
    piece_shape(abs(p), cx, cy, 1, w ? HEX(0x3A2A1C) : HEX(0xF0E6D2));
    piece_shape(abs(p), cx, cy, 0, w ? HEX(0xFBF4E6) : HEX(0x26262E));
    if (abs(p) == N) gfx_circle(cx + 1, cy - 6, 1, w ? HEX(0x3A2A1C) : HEX(0xF0E6D2));   // eye
    if (abs(p) == R) { uint16_t c = w ? HEX(0x3A2A1C) : HEX(0xF0E6D2); gfx_rect(cx - 3, cy - 10, 2, 3, c); gfx_rect(cx + 2, cy - 10, 2, 3, c); }
}

static int mode = OPP_MEDIUM, cur = 52, sel_sq = -1, last_from = -1, last_to = -1;
static EXT_RAM_BSS_ATTR move_t legal[MAXMOVES];
static int nlegal;
static EXT_RAM_BSS_ATTR move_t hist[600];
static EXT_RAM_BSS_ATTR undo_t hundo[600];
static int hn;
static const char *note;

static void square_name(int sq, char *out) { out[0] = 'a' + sq % 8; out[1] = '8' - sq / 8; out[2] = 0; }

static void draw(bool thinking)
{
    gfx_clear(C_BG);
    int check_sq = in_check(side) ? kpos[KI(side)] : -1;
    for (int sq = 0; sq < 64; sq++)
    {
        int r = sq / 8, c = sq % 8, x = BX + c * SQ, y = BY + r * SQ;
        uint16_t col = (r + c) % 2 ? DARK : LIGHT;
        if (sq == last_from || sq == last_to) col = (r + c) % 2 ? HEX(0xB9A64A) : HEX(0xE6DA84);
        if (sq == sel_sq) col = HEX(0x6FBF5A);
        if (sq == check_sq) col = HEX(0xE04848);
        gfx_rect(x, y, SQ, SQ, col);
        if (bd[sq]) draw_piece(bd[sq], x + SQ / 2, y + SQ / 2 - 1);
    }
    // where the picked piece can go
    if (sel_sq >= 0)
        for (int i = 0; i < nlegal; i++)
            if (legal[i].from == sel_sq)
            {
                int to = legal[i].to, x = BX + to % 8 * SQ + SQ / 2, y = BY + to / 8 * SQ + SQ / 2;
                if (bd[to]) { gfx_frame(x - SQ / 2 + 1, y - SQ / 2 + 1, SQ - 2, SQ - 2, 2, HEX(0x2E8B57)); }
                else gfx_circle(x, y, 4, HEX(0x2E8B57));
            }
    // cursor
    {
        int x = BX + cur % 8 * SQ, y = BY + cur / 8 * SQ;
        gfx_frame(x, y, SQ, SQ, 3, C_YELLOW);
    }
    // the side panel
    int px = BX + 8 * SQ + 6, pw = SCREEN_W - px - 4;
    gfx_text(px, 4, "CHESS", F_BOLD, C_ACCENT, 0);
    static const char *mname[4] = {"CPU easy", "CPU medium", "CPU hard", "2 players"};
    gfx_text(px, 22, mname[mode], F_SMALL, C_MUTED, pw);
    gfx_round_rect(px, 42, pw, 44, 8, C_CARD);
    gfx_circle(px + 12, 56, 7, side == WHITE ? HEX(0xFBF4E6) : HEX(0x26262E));
    gfx_circle(px + 12, 56, 7 - 1, side == WHITE ? HEX(0xFBF4E6) : HEX(0x26262E));
    const char *who = mode == OPP_2P ? (side == WHITE ? "White" : "Black") : (side == WHITE ? "You" : "CPU");
    gfx_text(px + 24, 49, who, F_BOLD_S, C_WHITE, pw - 26);
    gfx_text(px + 6, 66, thinking ? "thinking..." : check_sq >= 0 ? "CHECK!" : "to move", F_SMALL,
             thinking ? C_YELLOW : check_sq >= 0 ? C_RED : C_MUTED, pw - 8);
    // who is ahead (material)
    int mat = 0;
    for (int sq = 0; sq < 64; sq++) if (bd[sq] && abs(bd[sq]) != K) mat += (bd[sq] > 0 ? 1 : -1) * VAL[abs(bd[sq])] / 100;
    char t[32];
    if (mat) snprintf(t, sizeof(t), "%s +%d", mat > 0 ? "White" : "Black", abs(mat));
    else snprintf(t, sizeof(t), "Even");
    gfx_text(px, 94, t, F_SMALL, mat ? C_YELLOW : C_MUTED, pw);
    if (hn > 0)
    {
        char a[3], b[3];
        square_name(hist[hn - 1].from, a);
        square_name(hist[hn - 1].to, b);
        snprintf(t, sizeof(t), "Last: %s-%s", a, b);
        gfx_text(px, 110, t, F_SMALL, C_MUTED, pw);
    }
    if (note) gfx_text(px, 130, note, F_BOLD_S, C_ORANGE, pw);
    gfx_text(px, 178, "click: pick", F_SMALL, C_DIM, pw);
    gfx_text(px, 192, "B: undo", F_SMALL, C_DIM, pw);
    gfx_text(px, 206, "hold: menu", F_SMALL, C_DIM, pw);
    game_frame();
}

// ------------------------------------------------------------------ the game

static void do_move(move_t m)
{
    if (hn >= 600) return;
    bool cap = bd[m.to] || (m.flags & 2);
    hist[hn] = m;
    make(m, &hundo[hn]);
    hn++;
    last_from = m.from;
    last_to = m.to;
    sel_sq = -1;
    nlegal = legal_moves(legal);
    if (in_check(side)) sfx_tone(880, 60);
    else if (cap) SFX_HIT();
    else SFX_MOVE();
    note = NULL;
}

static void undo_one(void)
{
    if (hn <= 0) return;
    hn--;
    unmake(hist[hn], &hundo[hn]);
    last_from = hn ? hist[hn - 1].from : -1;
    last_to = hn ? hist[hn - 1].to : -1;
    nlegal = legal_moves(legal);
}

static bool only_kings(void)
{
    int minor = 0;
    for (int sq = 0; sq < 64; sq++)
    {
        int t = abs(bd[sq]);
        if (t == P || t == R || t == Q) return false;
        if (t == N || t == B) minor++;
    }
    return minor <= 1;   // king + (knight or bishop) can't checkmate
}

static void new_game(void)
{
    setup_board();
    hn = 0;
    cur = 52;
    sel_sq = last_from = last_to = -1;
    note = NULL;
    nlegal = legal_moves(legal);
}

static void click_square(int sq)
{
    if (sel_sq >= 0)
    {
        for (int i = 0; i < nlegal; i++)
            if (legal[i].from == sel_sq && legal[i].to == sq) { do_move(legal[i]); return; }
    }
    if (bd[sq] * side > 0)
    {
        bool any = false;
        for (int i = 0; i < nlegal; i++) if (legal[i].from == sq) any = true;
        sel_sq = any ? sq : -1;
        if (any) SFX_SELECT();
        else { sfx_tone(150, 40); note = "It can't move"; }
    }
    else if (sel_sq >= 0) { sel_sq = -1; sfx_tone(150, 40); }
}

void game_chess(void)
{
    int m = choose_opponent("CHESS", C_ACCENT, mode, true);
    if (m < 0) return;
    mode = m;
    new_game();
    while (1)
    {
        // game over?
        const char *end = NULL;
        bool you_won = false;
        if (nlegal == 0)
        {
            if (in_check(side))
            {
                end = "CHECKMATE!";
                you_won = mode == OPP_2P || side == BLACK;
            }
            else end = "Stalemate: draw";
        }
        else if (half >= 100) end = "Draw (50 moves)";
        else if (only_kings()) end = "Draw: no one can win";
        if (end)
        {
            draw(false);
            vTaskDelay(pdMS_TO_TICKS(700));
            char l1[40], l2[40] = "";
            if (nlegal == 0 && in_check(side))
                snprintf(l1, sizeof(l1), "%s", mode == OPP_2P ? (side == BLACK ? "White wins!" : "Black wins!") : (you_won ? "You beat the CPU!" : "The CPU wins"));
            else snprintf(l1, sizeof(l1), "Nobody wins this time");
            if (you_won && mode == OPP_HARD)
            {
                int w = score_load("chess", 0) + 1;
                score_save("chess", w);
                snprintf(l2, sizeof(l2), "Wins vs hard CPU: %d", w);
            }
            sfx_play(you_won ? SFX_WIN : SFX_LOSE);
            if (!game_over_panel(end, l1, l2[0] ? l2 : NULL, you_won && mode == OPP_HARD)) return;
            new_game();
            continue;
        }
        // the CPU plays black
        if (mode != OPP_2P && side == BLACK)
        {
            draw(true);
            int64_t t0 = millis();
            move_t mv = cpu_pick(mode);
            if (millis() - t0 < 400) vTaskDelay(pdMS_TO_TICKS(400 - (millis() - t0)));   // not instantly: looks like it thinks
            do_move(mv);
            continue;
        }
        draw(false);
        input_event_t ev = game_input();
        if (ev == EV_LEFT && cur % 8) cur--;
        if (ev == EV_RIGHT && cur % 8 < 7) cur++;
        if (ev == EV_UP && cur >= 8) cur -= 8;
        if (ev == EV_DOWN && cur < 56) cur += 8;
        if (ev == EV_SELECT) click_square(cur);
        if (ev == EV_STOP)
        {
            if (sel_sq >= 0) sel_sq = -1;
            else if (hn > 0)
            {
                undo_one();
                if (mode != OPP_2P && side == BLACK) undo_one();   // vs the CPU: take back its move too
                note = "Undone";
                SFX_MOVE();
            }
        }
        if (ev == EV_SELECT_LONG)
        {
            pause_result_t r = game_pause_menu("CHESS");
            if (r == PAUSE_QUIT) return;
            if (r == PAUSE_RESTART) new_game();
        }
        int tx, ty;
        if (touch_tap(&tx, &ty) && tx >= BX && tx < BX + 8 * SQ && ty >= BY && ty < BY + 8 * SQ)
        {
            cur = (ty - BY) / SQ * 8 + (tx - BX) / SQ;
            click_square(cur);
        }
        vTaskDelay(pdMS_TO_TICKS(12));
    }
}
