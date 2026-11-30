// IR Remote: a picture of the remote that lights up the button you press, with its code.
// Good for checking the wiring:  receiver (dome facing you) DATA -> GPIO17, GND -> GND, VCC -> 3V3.
// Exit: B / GPIO3 on the device, or hold BACK on the remote.
#include "games.h"
#include "ir.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>

extern bool ir_raw_mode;

// the buttons as they sit on the remote: 3 across, 7 down (the top middle spot is empty)
static const ir_key_t layout[7][3] = {
    {IR_POWER, IR_NONE, IR_MENU},
    {IR_TEST, IR_PLUS, IR_BACK},
    {IR_PREV, IR_PLAY, IR_NEXT},
    {IR_0, IR_MINUS, IR_C},
    {IR_1, IR_2, IR_3},
    {IR_4, IR_5, IR_6},
    {IR_7, IR_8, IR_9},
};

static const char *what_it_does(ir_key_t k)
{
    switch (k)
    {
    case IR_2: return "Up";
    case IR_8: return "Down";
    case IR_4: return "Left";
    case IR_6: return "Right";
    case IR_5: return "OK / click";
    case IR_PLAY: return "OK (Player: play / pause)";
    case IR_PREV: return "Left (Player: back)";
    case IR_NEXT: return "Right (Player: next song)";
    case IR_PLUS: return "Up (Player: volume +)";
    case IR_MINUS: return "Down (Player: volume -)";
    case IR_BACK: case IR_C: return "Back";
    case IR_MENU: return "Menu / pause (START)";
    case IR_TEST: return "SELECT (sound on/off)";
    case IR_POWER: return "Back to the Boot Manager";
    case IR_0: return "Fire / B in games";
    default: return "(free for games)";
    }
}

static void draw_button(int cx, int cy, ir_key_t k, bool lit)
{
    uint16_t body = k == IR_POWER ? HEX(0xD83030) : (k == IR_PLUS || k == IR_MINUS || k == IR_PREV || k == IR_NEXT) ? HEX(0x101010) : HEX(0xE8E8E8);
    uint16_t txt = body == HEX(0xE8E8E8) ? HEX(0x101010) : C_WHITE;
    if (lit) { gfx_circle(cx, cy, 13, C_YELLOW); body = C_YELLOW; txt = HEX(0x101010); }
    gfx_circle(cx, cy, 10, body);
    const char *n = ir_name(k);
    if (k == IR_PLAY) gfx_triangle(cx - 3, cy - 5, cx - 3, cy + 5, cx + 5, cy, txt);
    else if (k == IR_PREV) { gfx_triangle(cx + 4, cy - 4, cx + 4, cy + 4, cx, cy, txt); gfx_triangle(cx, cy - 4, cx, cy + 4, cx - 4, cy, txt); }
    else if (k == IR_NEXT) { gfx_triangle(cx - 4, cy - 4, cx - 4, cy + 4, cx, cy, txt); gfx_triangle(cx, cy - 4, cx, cy + 4, cx + 4, cy, txt); }
    else if (k == IR_POWER) { gfx_circle(cx, cy + 1, 5, C_WHITE); gfx_circle(cx, cy + 1, 3, lit ? C_YELLOW : body); gfx_rect(cx - 1, cy - 6, 3, 6, C_WHITE); }
    else if (k == IR_MENU || k == IR_TEST || k == IR_BACK) gfx_text_center(cx, cy - 6, k == IR_BACK ? "<-" : k == IR_MENU ? "MN" : "TS", F_BOLD_S, txt);
    else gfx_text_center(cx, cy - 7, n, F_BOLD, txt);
}

void app_irremote(void)
{
    ir_init();
    ir_raw_mode = true;
    { bool r; while (ir_get(&r) != IR_NONE) {} }
    ir_key_t last = IR_NONE;
    uint32_t last_code = 0;
    int presses = 0;
    int64_t lit_until = 0, back_since = 0;
    while (1)
    {
        bool rep = false;
        ir_key_t k = ir_get(&rep);
        int64_t now = millis();
        if (k != IR_NONE)
        {
            last = k;
            last_code = ir_last_code();
            lit_until = now + 180;
            if (!rep)
            {
                presses++;
                sfx_tone(k == IR_UNKNOWN ? 220 : 500 + (int)k * 40, 40);
            }
            if (k == IR_BACK) { if (!rep) back_since = now; else if (now - back_since > 900) break; }
        }
        ir_key_t held = now < lit_until ? last : IR_NONE;

        gfx_clear(C_BG);
        gfx_rect(0, 0, SCREEN_W, 24, C_HEADER);
        gfx_text(10, 4, "IR REMOTE", F_BOLD, C_ACCENT, 0);
        gfx_text(SCREEN_W - 8 - gfx_text_width("receiver on GPIO17", F_SMALL), 6, "receiver on GPIO17", F_SMALL, C_DIM, 0);
        // the remote
        gfx_round_rect(14, 30, 100, 206, 14, HEX(0x1C1C20));
        for (int r = 0; r < 7; r++)
            for (int c = 0; c < 3; c++)
                if (layout[r][c] != IR_NONE) draw_button(34 + c * 30, 46 + r * 28, layout[r][c], held == layout[r][c]);
        // what was pressed
        int x = 130;
        if (!presses)
        {
            gfx_text(x, 40, "Point the remote at the", F_SMALL, C_WHITE, 0);
            gfx_text(x, 56, "receiver and press a button.", F_SMALL, C_WHITE, 0);
            gfx_text(x, 86, "Nothing happens? Check:", F_BOLD_S, C_ORANGE, 0);
            gfx_text(x, 104, "DATA -> GPIO17", F_SMALL, C_MUTED, 0);
            gfx_text(x, 120, "GND  -> GND", F_SMALL, C_MUTED, 0);
            gfx_text(x, 136, "VCC  -> 3V3", F_SMALL, C_MUTED, 0);
            gfx_text(x, 152, "(dome facing you: DATA,", F_SMALL, C_DIM, 0);
            gfx_text(x, 166, " GND, VCC from the left)", F_SMALL, C_DIM, 0);
        }
        else
        {
            gfx_text(x, 34, "Button", F_SMALL, C_MUTED, 0);
            const char *name = last == IR_UNKNOWN ? "other remote" : ir_name(last);
            gfx_text_big(x, 50, name, F_BOLD, held != IR_NONE ? C_YELLOW : C_WHITE, last == IR_UNKNOWN ? 1 : 2);
            char s[48];
            snprintf(s, sizeof(s), "code %06lX", (unsigned long)(last_code & 0xFFFFFF));
            gfx_text(x, 88, s, F_SMALL, C_DIM, 0);
            gfx_text(x, 112, "Does:", F_SMALL, C_MUTED, 0);
            gfx_text(x, 128, what_it_does(last), F_SMALL, C_GREEN, SCREEN_W - x - 6);
            snprintf(s, sizeof(s), "presses: %d", presses);
            gfx_text(x, 156, s, F_SMALL, C_DIM, 0);
        }
        gfx_text(x, 196, "Hold BACK on the remote", F_SMALL, C_DIM, 0);
        gfx_text(x, 212, "or press B to leave", F_SMALL, C_DIM, 0);
        lcd_flush();
        input_event_t ev = game_input();
        if (ev == EV_STOP) break;
        vTaskDelay(pdMS_TO_TICKS(15));
    }
    ir_raw_mode = false;
}
