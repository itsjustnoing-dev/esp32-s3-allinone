// Gem Match: swap two gems next to each other to make a line of 3 or more of the same.
// 4 in a line makes a striped gem (clears a whole row or column), 5 makes a rainbow gem
// (swap it with any gem to clear every gem of that colour). Reach the score before the moves run out.
//   Stick: move   Click/A: pick a gem, then push the stick (or click a neighbour) to swap   B: back
//   Touch: tap a gem, then tap the one next to it
#include "games.h"
#include "fx.h"
#include "touch.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

#define W SCREEN_W
#define N 8
#define CS 26
#define BX 6
#define BY 28
#define NT 6

enum { SP_NONE, SP_ROW, SP_COL, SP_RAINBOW };
typedef struct { int8_t t, sp; float oy; bool mark; } gem_t;
static EXT_RAM_BSS_ATTR gem_t g[N][N];
static int score, level, moves, target, cascade, cur_r, cur_c, sel_r = -1, sel_c = -1;
static int sw_r1, sw_c1, sw_r2, sw_c2;
enum { ST_IDLE, ST_SWAP, ST_BACK, ST_CLEAR, ST_FALL };
static int state;
static float st_t, idle_t;
static int pops_x[40], pops_y[40], npops;
static float pops_t;

static const uint16_t gcol[NT] = {HEX(0xFF4A5A), HEX(0xFF9A30), HEX(0xFFE040), HEX(0x50D870), HEX(0x4AA0FF), HEX(0xB870FF)};
static const uint16_t glite[NT] = {HEX(0xFFB0B8), HEX(0xFFD8A8), HEX(0xFFF6B0), HEX(0xB8F4C8), HEX(0xB8DCFF), HEX(0xE4C8FF)};

static int newtype(void) { return rnd(NT); }

static bool run_at(int r, int c)
{
    int t = g[r][c].t;
    if (t < 0 || g[r][c].sp == SP_RAINBOW) return false;
    if (c >= 2 && g[r][c - 1].t == t && g[r][c - 2].t == t && g[r][c - 1].sp != SP_RAINBOW && g[r][c - 2].sp != SP_RAINBOW) return true;
    if (r >= 2 && g[r - 1][c].t == t && g[r - 2][c].t == t && g[r - 1][c].sp != SP_RAINBOW && g[r - 2][c].sp != SP_RAINBOW) return true;
    return false;
}

static void fill_board(void)
{
    for (int r = 0; r < N; r++)
        for (int c = 0; c < N; c++)
        {
            g[r][c] = (gem_t){newtype(), SP_NONE, 0, false};
            while (run_at(r, c)) g[r][c].t = newtype();
        }
}

static inline bool same(int r1, int c1, int r2, int c2)
{
    return g[r1][c1].t >= 0 && g[r1][c1].t == g[r2][c2].t && g[r1][c1].sp != SP_RAINBOW && g[r2][c2].sp != SP_RAINBOW;
}

// mark the lines of 3+; make striped / rainbow gems for long lines
static int find_matches(bool make_specials)
{
    int found = 0;
    for (int r = 0; r < N; r++) for (int c = 0; c < N; c++) g[r][c].mark = false;
    typedef struct { int r, c, len; bool horiz; } run_t;
    run_t runs[32];
    int nr = 0;
    for (int r = 0; r < N; r++)
        for (int c = 0; c < N;)
        {
            int e = c + 1;
            while (e < N && same(r, c, r, e)) e++;
            if (e - c >= 3 && nr < 32) runs[nr++] = (run_t){r, c, e - c, true};
            c = e;
        }
    for (int c = 0; c < N; c++)
        for (int r = 0; r < N;)
        {
            int e = r + 1;
            while (e < N && same(r, c, e, c)) e++;
            if (e - r >= 3 && nr < 32) runs[nr++] = (run_t){r, c, e - r, false};
            r = e;
        }
    for (int i = 0; i < nr; i++)
        for (int k = 0; k < runs[i].len; k++)
        {
            int r = runs[i].r + (runs[i].horiz ? 0 : k), c = runs[i].c + (runs[i].horiz ? k : 0);
            if (!g[r][c].mark) found++;
            g[r][c].mark = true;
        }
    if (make_specials)
        for (int i = 0; i < nr; i++)
        {
            if (runs[i].len < 4) continue;
            // where: the gem you moved, or the middle of the line
            int mr = runs[i].r + (runs[i].horiz ? 0 : runs[i].len / 2), mc = runs[i].c + (runs[i].horiz ? runs[i].len / 2 : 0);
            for (int k = 0; k < runs[i].len; k++)
            {
                int r = runs[i].r + (runs[i].horiz ? 0 : k), c = runs[i].c + (runs[i].horiz ? k : 0);
                if ((r == sw_r1 && c == sw_c1) || (r == sw_r2 && c == sw_c2)) { mr = r; mc = c; }
            }
            if (g[mr][mc].sp != SP_NONE) continue;
            g[mr][mc].mark = false;
            found--;
            g[mr][mc].sp = runs[i].len >= 5 ? SP_RAINBOW : runs[i].horiz ? SP_ROW : SP_COL;
            fx_playv(FX_DING, 0.6f, runs[i].len >= 5 ? 1.5f : 1.0f);
        }
    return found;
}

// striped gems that get cleared take their row / column with them
static void spread_specials(void)
{
    bool again = true;
    while (again)
    {
        again = false;
        for (int r = 0; r < N; r++)
            for (int c = 0; c < N; c++)
            {
                if (!g[r][c].mark || g[r][c].sp == SP_NONE || g[r][c].sp == 9) continue;
                int sp = g[r][c].sp;
                g[r][c].sp = 9;   // done
                fx_play(FX_ZAP);
                for (int k = 0; k < N; k++)
                {
                    int rr = sp == SP_ROW ? r : k, cc = sp == SP_ROW ? k : c;
                    if (sp == SP_RAINBOW) { rr = r; cc = c; }
                    if (!g[rr][cc].mark && g[rr][cc].t >= 0) { g[rr][cc].mark = true; again = true; }
                }
            }
    }
}

static void clear_marked(void)
{
    npops = 0;
    int n = 0;
    for (int r = 0; r < N; r++)
        for (int c = 0; c < N; c++)
            if (g[r][c].mark)
            {
                if (npops < 40) { pops_x[npops] = BX + c * CS + CS / 2; pops_y[npops] = BY + r * CS + CS / 2; npops++; }
                g[r][c].t = -1;
                g[r][c].sp = SP_NONE;
                g[r][c].mark = false;
                n++;
            }
    score += n * 10 * cascade;
    pops_t = 0.3f;
}

// gems fall down into the holes, new ones come from the top
static void gravity(void)
{
    for (int c = 0; c < N; c++)
    {
        int w = N - 1;
        for (int r = N - 1; r >= 0; r--)
            if (g[r][c].t >= 0)
            {
                if (w != r) { g[w][c] = g[r][c]; g[w][c].oy = -(w - r) * CS; g[r][c].t = -1; }
                w--;
            }
        int k = 0;
        for (int r = w; r >= 0; r--, k++)
            g[r][c] = (gem_t){newtype(), SP_NONE, (float)(-(w + 1) * CS - k * 4), false};
    }
}

static bool any_move(int *hr, int *hc)
{
    for (int r = 0; r < N; r++)
        for (int c = 0; c < N; c++)
        {
            if (g[r][c].sp == SP_RAINBOW) { *hr = r; *hc = c; return true; }
            for (int d = 0; d < 2; d++)
            {
                int r2 = r + d, c2 = c + 1 - d;
                if (r2 >= N || c2 >= N) continue;
                gem_t t = g[r][c]; g[r][c] = g[r2][c2]; g[r2][c2] = t;
                bool ok = find_matches(false) > 0;
                t = g[r][c]; g[r][c] = g[r2][c2]; g[r2][c2] = t;
                if (ok) { *hr = r; *hc = c; for (int a = 0; a < N; a++) for (int b = 0; b < N; b++) g[a][b].mark = false; return true; }
            }
        }
    return false;
}

static void draw_gem(int cx, int cy, int t, int sp, float scale, bool hl)
{
    int s = (int)(10 * scale);
    if (s < 1) return;
    uint16_t c = gcol[t], l = glite[t];
    if (sp == SP_RAINBOW)
    {
        static const uint16_t rb[6] = {HEX(0xFF4A5A), HEX(0xFF9A30), HEX(0xFFE040), HEX(0x50D870), HEX(0x4AA0FF), HEX(0xB870FF)};
        int off = millis() / 120;
        for (int i = 5; i >= 0; i--) gfx_circle(cx, cy, s * (i + 2) / 7, rb[(i + off) % 6]);
        gfx_circle(cx - s / 3, cy - s / 3, s / 5 + 1, C_WHITE);
        return;
    }
    switch (t)
    {
    case 0: gfx_circle(cx, cy, s, c); gfx_circle(cx - s / 3, cy - s / 3, s / 3, l); break;
    case 1: gfx_round_rect(cx - s, cy - s, s * 2, s * 2, s / 2, c); gfx_rect(cx - s + 3, cy - s + 3, s / 2 + 1, s / 2 + 1, l); break;
    case 2: gfx_triangle(cx, cy - s - 1, cx - s - 1, cy, cx + s + 1, cy, c); gfx_triangle(cx - s - 1, cy, cx + s + 1, cy, cx, cy + s + 1, c);
            gfx_triangle(cx, cy - s + 3, cx - s / 2, cy - 1, cx, cy - 1, l); break;
    case 3: gfx_round_rect(cx - s, cy - s * 3 / 4, s * 2, s * 3 / 2, s / 3, c); gfx_round_rect(cx - s * 3 / 4, cy - s, s * 3 / 2, s * 2, s / 3, c);
            gfx_circle(cx - s / 3, cy - s / 3, s / 4 + 1, l); break;
    case 4: gfx_triangle(cx, cy - s - 1, cx - s - 1, cy + s, cx + s + 1, cy + s, c); gfx_triangle(cx, cy - s + 4, cx - s / 3, cy + 1, cx, cy + 1, l); break;
    default:
        for (int i = 0; i < 5; i++)
        {
            float a = -1.5708f + i * 1.2566f;
            gfx_triangle(cx, cy, cx + (int)(cosf(a) * s * 1.2f), cy + (int)(sinf(a) * s * 1.2f), cx + (int)(cosf(a + 1.2566f) * s * 1.2f), cy + (int)(sinf(a + 1.2566f) * s * 1.2f), c);
        }
        gfx_circle(cx, cy, s * 2 / 3, c);
        gfx_circle(cx - s / 4, cy - s / 4, s / 4 + 1, l);
        break;
    }
    if (sp == SP_ROW) { gfx_rect(cx - s, cy - 2, s * 2, 2, C_WHITE); gfx_rect(cx - s, cy + 2, s * 2, 2, C_WHITE); }
    if (sp == SP_COL) { gfx_rect(cx - 2, cy - s, 2, s * 2, C_WHITE); gfx_rect(cx + 2, cy - s, 2, s * 2, C_WHITE); }
    (void)hl;
}

static void draw(int hint_r, int hint_c)
{
    gfx_clear(HEX(0x140C24));
    gfx_text(BX, 6, "GEM MATCH", F_BOLD, HEX(0xE4C8FF), 0);
    // board
    gfx_round_rect(BX - 3, BY - 3, N * CS + 6, N * CS + 6, 8, HEX(0x2A1C44));
    for (int r = 0; r < N; r++)
        for (int c = 0; c < N; c++)
            if ((r + c) & 1) gfx_rect(BX + c * CS, BY + r * CS, CS, CS, HEX(0x34245A));
    float p = state == ST_SWAP || state == ST_BACK ? fminf(1, st_t / 0.15f) : 0;
    if (state == ST_BACK) p = 1 - p;
    for (int r = 0; r < N; r++)
        for (int c = 0; c < N; c++)
        {
            gem_t *e = &g[r][c];
            if (e->t < 0) continue;
            float x = BX + c * CS + CS / 2, y = BY + r * CS + CS / 2 + e->oy;
            if (state == ST_SWAP || state == ST_BACK)
            {
                if (r == sw_r1 && c == sw_c1) { x += (sw_c2 - sw_c1) * CS * p; y += (sw_r2 - sw_r1) * CS * p; }
                else if (r == sw_r2 && c == sw_c2) { x += (sw_c1 - sw_c2) * CS * p; y += (sw_r1 - sw_r2) * CS * p; }
            }
            if (y < BY - 4) continue;
            float sc = 1;
            if (state == ST_CLEAR && e->mark) sc = 1 - fminf(1, st_t / 0.22f);
            if (r == hint_r && c == hint_c && (millis() / 250) % 2) sc = 1.15f;
            draw_gem((int)x, (int)y, e->t, e->sp, sc, false);
        }
    // pops
    if (pops_t > 0)
        for (int i = 0; i < npops; i++)
        {
            int rr = (int)((0.3f - pops_t) * 60);
            for (int k = 0; k < 6; k++)
            {
                float a = k * 1.047f + i;
                gfx_rect(pops_x[i] + (int)(cosf(a) * rr), pops_y[i] + (int)(sinf(a) * rr), 2, 2, C_WHITE);
            }
        }
    // cursor and selection
    if (sel_r >= 0) gfx_frame(BX + sel_c * CS, BY + sel_r * CS, CS, CS, 2, C_YELLOW);
    gfx_frame(BX + cur_c * CS - 1, BY + cur_r * CS - 1, CS + 2, CS + 2, 1, C_WHITE);
    // side panel
    int x = BX + N * CS + 12;
    char s[32];
    gfx_text(x, 34, "LEVEL", F_SMALL, C_MUTED, 0);
    snprintf(s, sizeof(s), "%d", level);
    gfx_text(x, 48, s, F_BOLD, C_WHITE, 0);
    gfx_text(x, 72, "SCORE", F_SMALL, C_MUTED, 0);
    snprintf(s, sizeof(s), "%d", score);
    gfx_text(x, 86, s, F_BOLD, C_YELLOW, 0);
    snprintf(s, sizeof(s), "goal %d", target);
    gfx_text(x, 104, s, F_SMALL, C_MUTED, 0);
    int bw = W - x - 8;
    gfx_rect(x, 120, bw, 6, HEX(0x2A1C44));
    gfx_rect(x, 120, bw * (score > target ? target : score) / target, 6, C_GREEN);
    gfx_text(x, 138, "MOVES", F_SMALL, C_MUTED, 0);
    snprintf(s, sizeof(s), "%d", moves);
    gfx_text(x, 152, s, F_BOLD, moves <= 3 ? C_RED : C_WHITE, 0);
    if (cascade > 1 && state != ST_IDLE)
    {
        snprintf(s, sizeof(s), "x%d combo!", cascade);
        gfx_text(x, 180, s, F_BOLD_S, C_PINK, 0);
    }
    gfx_text(x, 214, "B: back", F_SMALL, C_DIM, 0);
}

static void new_level(void)
{
    moves = 20;
    target = 600 + level * 400;
    score = 0;
    fill_board();
    state = ST_IDLE;
    sel_r = -1;
}

static void try_swap(int r1, int c1, int r2, int c2)
{
    if (abs(r1 - r2) + abs(c1 - c2) != 1) return;
    sw_r1 = r1; sw_c1 = c1; sw_r2 = r2; sw_c2 = c2;
    state = ST_SWAP;
    st_t = 0;
    sel_r = -1;
    fx_play(FX_SWOOSH);
}

static void after_swap(void)
{
    gem_t t = g[sw_r1][sw_c1]; g[sw_r1][sw_c1] = g[sw_r2][sw_c2]; g[sw_r2][sw_c2] = t;
    cascade = 1;
    // a rainbow gem: clear every gem of the other colour
    gem_t *a = &g[sw_r1][sw_c1], *b = &g[sw_r2][sw_c2];
    if (a->sp == SP_RAINBOW || b->sp == SP_RAINBOW)
    {
        gem_t *rb = a->sp == SP_RAINBOW ? a : b, *o = a->sp == SP_RAINBOW ? b : a;
        int col = o->t;
        for (int r = 0; r < N; r++) for (int c = 0; c < N; c++) g[r][c].mark = g[r][c].t == col || &g[r][c] == rb;
        if (o->sp == SP_RAINBOW) for (int r = 0; r < N; r++) for (int c = 0; c < N; c++) g[r][c].mark = true;
        rb->sp = SP_NONE;
        moves--;
        fx_play(FX_BOOM);
        spread_specials();
        state = ST_CLEAR; st_t = 0;
        return;
    }
    if (find_matches(true) > 0 || 1 == 0)
    {
        moves--;
        spread_specials();
        fx_playv(FX_MATCH, 1, 1);
        state = ST_CLEAR; st_t = 0;
    }
    else
    {
        // no line: swap back
        t = g[sw_r1][sw_c1]; g[sw_r1][sw_c1] = g[sw_r2][sw_c2]; g[sw_r2][sw_c2] = t;
        fx_play(FX_BAD);
        state = ST_BACK; st_t = 0;
    }
}

void game_gems(void)
{
    level = 1;
    cur_r = cur_c = 3;
    new_level();
    fx_start();
    int best = score_load("gems", 0);
    int64_t last = millis();
    int hint_r = -1, hint_c = -1;
    while (1)
    {
        int64_t now = millis();
        float dt = (now - last) / 1000.0f;
        last = now;
        if (dt > 0.05f) dt = 0.05f;
        input_event_t ev = game_input();
        int tx, ty;
        bool tap = touch_enabled() && touch_tap(&tx, &ty);
        if (ev == EV_STOP) break;
        if (ev == EV_SELECT_LONG)
        {
            fx_stop();
            pause_result_t pr = game_pause_menu("GEM MATCH");
            fx_start();
            if (pr == PAUSE_QUIT) break;
            if (pr == PAUSE_RESTART) { level = 1; new_level(); }
            last = millis();
            continue;
        }
        st_t += dt;
        for (int r = 0; r < N; r++)
            for (int c = 0; c < N; c++)
                if (g[r][c].oy < 0) { g[r][c].oy += dt * 420; if (g[r][c].oy > 0) g[r][c].oy = 0; }
        if (pops_t > 0) pops_t -= dt;
        switch (state)
        {
        case ST_IDLE:
            idle_t += dt;
            if (ev != EV_NONE || tap) { idle_t = 0; hint_r = -1; }
            if (idle_t > 6 && hint_r < 0) any_move(&hint_r, &hint_c);
            if (ev == EV_UP || ev == EV_DOWN || ev == EV_LEFT || ev == EV_RIGHT)
            {
                int dr = (ev == EV_DOWN) - (ev == EV_UP), dc = (ev == EV_RIGHT) - (ev == EV_LEFT);
                if (sel_r >= 0)
                {
                    int r2 = sel_r + dr, c2 = sel_c + dc;
                    if (r2 >= 0 && r2 < N && c2 >= 0 && c2 < N) { try_swap(sel_r, sel_c, r2, c2); cur_r = r2; cur_c = c2; }
                }
                else
                {
                    cur_r = (cur_r + dr + N) % N; cur_c = (cur_c + dc + N) % N;
                    fx_playv(FX_CLICK, 0.4f, 1);
                }
            }
            else if (ev == EV_SELECT)
            {
                if (sel_r < 0) { sel_r = cur_r; sel_c = cur_c; fx_play(FX_CLICK); }
                else if (sel_r == cur_r && sel_c == cur_c) sel_r = -1;
                else if (abs(sel_r - cur_r) + abs(sel_c - cur_c) == 1) try_swap(sel_r, sel_c, cur_r, cur_c);
                else { sel_r = cur_r; sel_c = cur_c; fx_play(FX_CLICK); }
            }
            if (tap && tx >= BX && tx < BX + N * CS && ty >= BY && ty < BY + N * CS)
            {
                int r = (ty - BY) / CS, c = (tx - BX) / CS;
                cur_r = r; cur_c = c;
                if (sel_r >= 0 && abs(sel_r - r) + abs(sel_c - c) == 1) try_swap(sel_r, sel_c, r, c);
                else { sel_r = r; sel_c = c; fx_play(FX_CLICK); }
            }
            break;
        case ST_SWAP:
            if (st_t >= 0.15f) after_swap();
            break;
        case ST_BACK:
            if (st_t >= 0.15f) state = ST_IDLE;
            break;
        case ST_CLEAR:
            if (st_t >= 0.22f) { clear_marked(); gravity(); state = ST_FALL; st_t = 0; }
            break;
        case ST_FALL:
        {
            bool moving = false;
            for (int r = 0; r < N; r++) for (int c = 0; c < N; c++) if (g[r][c].oy < 0) moving = true;
            if (moving) break;
            sw_r1 = sw_r2 = -1;
            if (find_matches(true) > 0)
            {
                cascade++;
                spread_specials();
                fx_playv(FX_MATCH, 1, 1 + 0.15f * cascade);
                state = ST_CLEAR; st_t = 0;
                break;
            }
            state = ST_IDLE;
            idle_t = 0;
            int hr, hc;
            if (score >= target)
            {
                draw(-1, -1); lcd_flush();
                fx_play(FX_DING);
                vTaskDelay(pdMS_TO_TICKS(300));
                char l1[40];
                snprintf(l1, sizeof(l1), "Level %d done! Moves left: %d", level, moves);
                if (level > best) { best = level; score_save("gems", best); }
                fx_stop();
                if (!game_over_panel("LEVEL CLEAR", l1, "Next level?", false)) goto out;
                fx_start();
                level++;
                new_level();
                last = millis();
            }
            else if (moves <= 0)
            {
                draw(-1, -1); lcd_flush();
                fx_play(FX_BAD);
                vTaskDelay(pdMS_TO_TICKS(400));
                char l1[40], l2[40];
                snprintf(l1, sizeof(l1), "Score %d of %d", score, target);
                snprintf(l2, sizeof(l2), "Best level: %d", best);
                fx_stop();
                if (!game_over_panel("NO MOVES LEFT", l1, l2, false)) goto out;
                fx_start();
                new_level();
                last = millis();
            }
            else if (!any_move(&hr, &hc))
            {
                fill_board();
                fx_play(FX_SWOOSH);
            }
        } break;
        }
        draw(hint_r, hint_c);
        lcd_flush();
        vTaskDelay(1);
    }
    fx_stop();
    return;
out:
    return;
}
