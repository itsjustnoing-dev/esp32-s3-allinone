#include "theme.h"   // the pop-ups follow Dark / Light + accent
#include "ui.h"
#include <stdlib.h>
#include <string.h>
#include "touch.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

void ui_clear(ui_t *u) { u->n = 0; }

void ui_add(ui_t *u, int x, int y, int w, int h, int id)
{
    if (u->n >= UI_MAX) return;
    u->b[u->n++] = (ui_btn_t){x, y, w, h, id};
}

static int index_of(const ui_t *u, int id)
{
    for (int i = 0; i < u->n; i++)
        if (u->b[i].id == id) return i;
    return -1;
}

int ui_focus_id(const ui_t *u)
{
    return u->n ? u->b[u->focus < u->n ? u->focus : 0].id : -1;
}

void ui_focus(ui_t *u, int id)
{
    int i = index_of(u, id);
    if (i >= 0) u->focus = i;
}

bool ui_nav(ui_t *u, input_event_t dir)
{
    if (!u->n) return false;
    if (u->focus >= u->n) u->focus = 0;
    const ui_btn_t *f = &u->b[u->focus];
    int fx = f->x + f->w / 2, fy = f->y + f->h / 2;
    int best = -1, best_score = 1 << 30;
    for (int i = 0; i < u->n; i++)
    {
        if (i == u->focus) continue;
        const ui_btn_t *c = &u->b[i];
        int cx = c->x + c->w / 2, cy = c->y + c->h / 2;
        int along, side;   // distance in the direction we go, and sideways
        switch (dir)
        {
        case EV_LEFT:  if (c->x + c->w > f->x + 1 && cx >= fx) continue; along = fx - cx; side = abs(cy - fy); break;
        case EV_RIGHT: if (c->x < f->x + f->w - 1 && cx <= fx) continue; along = cx - fx; side = abs(cy - fy); break;
        case EV_UP:    if (c->y + c->h > f->y + 1 && cy >= fy) continue; along = fy - cy; side = abs(cx - fx); break;
        case EV_DOWN:  if (c->y < f->y + f->h - 1 && cy <= fy) continue; along = cy - fy; side = abs(cx - fx); break;
        default: return false;
        }
        if (along <= 0) continue;
        int score = along + side * 3;
        if (score < best_score) { best_score = score; best = i; }
    }
    if (best < 0) return false;
    u->focus = best;
    return true;
}

int ui_hit(const ui_t *u, int x, int y)
{
    for (int i = u->n - 1; i >= 0; i--)
    {
        const ui_btn_t *c = &u->b[i];
        if (x >= c->x && x < c->x + c->w && y >= c->y && y < c->y + c->h) return c->id;
    }
    return -1;
}

void ui_focus_frame(const ui_t *u, uint16_t color)
{
    if (!u->n) return;
    const ui_btn_t *f = &u->b[u->focus < u->n ? u->focus : 0];
    gfx_frame(f->x - 2, f->y - 2, f->w + 4, f->h + 4, 2, color);
}

static void panel_box(int x, int y, int w, int h)
{
    gfx_round_rect(x - 3, y - 3, w + 6, h + 6, 12, th.accent);
    gfx_round_rect(x, y, w, h, 10, th.bar);
}

int ui_ask(const char *q, const char *q2, const char **answers, int n)
{
    static ui_t u;
    static uint16_t *back;
    if (!back) back = heap_caps_malloc(SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);
    if (back) memcpy(back, lcd_framebuffer(), SCREEN_W * SCREEN_H * 2);
    ui_clear(&u);
    u.focus = 0;
    int bw = (n == 3) ? 80 : 100, gap = 8, total = n * bw + (n - 1) * gap, x0 = (SCREEN_W - total) / 2;
    for (int i = 0; i < n; i++) ui_add(&u, x0 + i * (bw + gap), 132, bw, 30, i);
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        if (back) memcpy(lcd_framebuffer(), back, SCREEN_W * SCREEN_H * 2);
        panel_box(30, 64, 260, 112);
        gfx_text_center(SCREEN_W / 2, 76, q, F_BOLD, th.bright);
        if (q2) gfx_text_center(SCREEN_W / 2, 100, q2, F_SMALL, th.muted);
        for (int i = 0; i < n; i++)
        {
            bool s = ui_focus_id(&u) == i;
            ui_btn_t *b = &u.b[i];
            gfx_round_rect(b->x, b->y, b->w, b->h, 7, s ? th.accent : th.card2);
            gfx_text_center(b->x + b->w / 2, b->y + 7, answers[i], F_NORMAL, s ? th.on_accent : th.bright);
        }
        lcd_flush();
        input_event_t ev = input_poll();
        if (ev == EV_EXIT) exit_to_bootmenu();
        if (ev == EV_LEFT || ev == EV_RIGHT) { if (ui_nav(&u, ev)) SFX_MOVE(); }
        else if (ev == EV_SELECT) { SFX_SELECT(); return ui_focus_id(&u); }
        else if (ev == EV_STOP) return -1;
        if (touch_tap(&tx, &ty))
        {
            int id = ui_hit(&u, tx, ty);
            if (id >= 0) { SFX_SELECT(); return id; }
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

void ui_message(const char *a, const char *b, uint16_t col)
{
    panel_box(40, 84, 240, 70);
    gfx_text_center(SCREEN_W / 2, 98, a, F_BOLD, col);
    if (b) gfx_text_center(SCREEN_W / 2, 122, b, F_SMALL, th.muted);
    lcd_flush();
}
