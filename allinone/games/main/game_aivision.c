// AI Vision (Studio): a tiny AI looks through the camera.
//   FACE  mode: finds faces, marks the eyes / nose / mouth and guesses the mood (happy, surprised, laughing...)
//   HANDS mode: finds hands and tells the gesture (one, peace, three, four, high five, thumbs up / down, ok, call)
// The thinking happens on the camera board (ESP-DL models in its flash); this screen shows the picture + results.
// Left / right = face or hands, click = learn my "normal face" again, B = back.
#include "games.h"
#include "link.h"
#include "touch.h"
#include "ui.h"
#include "topbar.h"
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_jpeg_dec.h"

#define JPG_MAX (96 * 1024)

static const char *MOOD[] = {"Neutral", "Happy!", "Surprised!", "Laughing!"};
static const uint32_t MOOD_COL[] = {0x5AA9FF, 0x55DB9A, 0xFFB454, 0xFFE066};
static const char *GEST[] = {"One", "Peace / two", "Three", "Four", "High five!", "Thumbs up!", "OK!", "Fist / other",
                             "Call me!", "Thumbs down", "-"};
static const uint32_t GEST_COL[] = {0x5AA9FF, 0xB98CFF, 0x39D6C2, 0xFF7EB6, 0xFFE066, 0x55DB9A, 0x55DB9A, 0x91A9C2,
                                    0xFFB454, 0xFF6868, 0x91A9C2};

// little faces for the moods
static void mood_face(int cx, int cy, int mood, uint16_t c)
{
    gfx_circle(cx, cy, 9, c);
    uint16_t k = HEX(0x101826);
    gfx_circle(cx - 3, cy - 2, 1, k);
    gfx_circle(cx + 3, cy - 2, 1, k);
    if (mood == 1) { gfx_circle(cx, cy + 2, 4, k); gfx_rect(cx - 4, cy - 2, 9, 4, c); }        // smile
    else if (mood == 2) gfx_circle(cx, cy + 4, 2, k);                                           // "o"
    else if (mood == 3) { gfx_circle(cx, cy + 3, 4, k); gfx_rect(cx - 4, cy - 1, 9, 3, c); gfx_rect(cx - 3, cy + 3, 7, 1, HEX(0xFF6868)); }
    else gfx_rect(cx - 3, cy + 4, 7, 2, k);                                                     // straight
}

// little hand pictures for the gestures
static void gesture_icon(int cx, int cy, int g, uint16_t c)
{
    if (g == 5 || g == 9)
    {
        // thumbs up / down: a fist with a thumb
        int d = g == 5 ? -1 : 1;
        gfx_round_rect(cx - 6, cy - 3, 12, 10, 3, c);
        gfx_round_rect(cx - 5, cy + (d < 0 ? -10 : 6), 5, 8, 2, c);
        return;
    }
    if (g <= 4)
    {
        // fingers up: 1..5
        gfx_round_rect(cx - 6, cy, 12, 8, 3, c);
        for (int f = 0; f <= g; f++) gfx_round_rect(cx - 6 + f * 3, cy - 8, 2, 9, 1, c);
        return;
    }
    if (g == 6) { gfx_circle(cx - 3, cy, 4, c); gfx_circle(cx - 3, cy, 2, HEX(0x101826)); gfx_round_rect(cx + 1, cy - 8, 2, 8, 1, c); gfx_round_rect(cx + 4, cy - 7, 2, 7, 1, c); return; }
    if (g == 8) { gfx_round_rect(cx - 4, cy - 3, 8, 8, 2, c); gfx_rect(cx - 8, cy - 6, 3, 6, c); gfx_rect(cx + 5, cy + 2, 4, 3, c); return; }
    gfx_round_rect(cx - 6, cy - 5, 12, 11, 4, c);   // fist / other
}

static void box(int x0, int y0, int x1, int y1, uint16_t c)
{
    int w = x1 - x0, h = y1 - y0, l = (w < h ? w : h) / 4 + 4;
    // corner brackets (looks like a scanner)
    gfx_rect(x0, y0, l, 3, c); gfx_rect(x0, y0, 3, l, c);
    gfx_rect(x1 - l, y0, l, 3, c); gfx_rect(x1 - 2, y0, 3, l, c);
    gfx_rect(x0, y1 - 2, l, 3, c); gfx_rect(x0, y1 - l, 3, l, c);
    gfx_rect(x1 - l, y1 - 2, l, 3, c); gfx_rect(x1 - 2, y1 - l, 3, l, c);
}

void app_aivision(void)
{
    sd_mount();   // starts the link to the camera board
    lk_info_t info = {0};
    if (!link_ping(&info) || !info.cam_ok)
    {
        ui_message("No camera board", "AI Vision needs the camera board (link wires)", C_ORANGE);
        vTaskDelay(pdMS_TO_TICKS(2500));
        return;
    }
    uint16_t *pic = jpeg_calloc_align(SCREEN_W * SCREEN_H * 2, 16);
    uint8_t *jpg = heap_caps_malloc(JPG_MAX, MALLOC_CAP_SPIRAM);
    jpeg_dec_handle_t dec = NULL;
    jpeg_dec_config_t cfg = DEFAULT_JPEG_DEC_CONFIG();
    cfg.output_type = JPEG_PIXEL_FORMAT_RGB565_BE;
    if (!pic || !jpg || jpeg_dec_open(&cfg, &dec) != JPEG_ERR_OK)
    {
        ui_message("Not enough memory", NULL, C_RED);
        vTaskDelay(pdMS_TO_TICKS(1500));
        goto out;
    }
    int mode = LKA_FACE;
    link_ai_set(mode);
    topbar_suppress(true);   // full screen camera: no top bar over the buttons
    lk_ai_t ai = {0};
    int64_t next_ai = 0, cheer_until = 0;
    int last_label = -1;
    uint32_t num = 0;
    while (1)
    {
        input_event_t ev = game_input();
        if (ev == EV_STOP) break;
        if (ev == EV_LEFT || ev == EV_RIGHT)
        {
            mode = mode == LKA_FACE ? LKA_HAND : LKA_FACE;
            link_ai_set(mode);
            memset(&ai, 0, sizeof(ai));
            SFX_SELECT();
        }
        if (ev == EV_SELECT) { link_ai_set(LKA_OFF); link_ai_set(mode); SFX_MOVE(); }   // learn the normal face again
        int tx, ty;
        if (touch_tap(&tx, &ty) && ty < 30)
        {
            if (tx < 60) break;
            mode = tx < SCREEN_W / 2 + 40 ? LKA_FACE : LKA_HAND;
            link_ai_set(mode);
        }
        // the live picture
        lk_frame_t fi;
        int n = link_cam_frame(jpg, JPG_MAX, &num, &fi);
        if (n > 0)
        {
            jpeg_dec_io_t io = {.inbuf = jpg, .inbuf_len = n, .outbuf = (uint8_t *)pic};
            jpeg_dec_header_info_t hi;
            if (jpeg_dec_parse_header(dec, &io, &hi) == JPEG_ERR_OK && hi.width == SCREEN_W && hi.height == SCREEN_H)
                jpeg_dec_process(dec, &io);
        }
        // the newest answer of the AI (5 times a second is enough)
        if (millis() > next_ai)
        {
            next_ai = millis() + 200;
            lk_ai_t a;
            if (link_ai_result(&a) && a.mode == mode) ai = a;
        }
        memcpy(lcd_framebuffer(), pic, SCREEN_W * SCREEN_H * 2);

        // results on top of the picture
        int best = -1;
        for (int i = 0; i < ai.count && i < LK_AI_MAX; i++)
        {
            lk_ai_obj_t *o = &ai.obj[i];
            uint16_t c = HEX(mode == LKA_FACE ? MOOD_COL[o->label & 3] : GEST_COL[o->label < 11 ? o->label : 10]);
            box(o->x0, o->y0, o->x1, o->y1, c);
            if (mode == LKA_FACE)
                for (int k = 0; k < 5; k++) if (o->kp[k * 2]) gfx_circle(o->kp[k * 2], o->kp[k * 2 + 1], 2, k < 2 ? C_WHITE : k == 2 ? C_YELLOW : C_PINK);
            // a label above the box
            const char *t = mode == LKA_FACE ? MOOD[o->label & 3] : GEST[o->label < 11 ? o->label : 10];
            int w = gfx_text_width(t, F_BOLD_S) + 30, lx = o->x0, ly = o->y0 - 22;
            if (ly < 30) ly = o->y1 + 4;
            if (lx + w > SCREEN_W) lx = SCREEN_W - w;
            gfx_round_rect(lx, ly, w, 19, 9, c);
            if (mode == LKA_FACE) mood_face(lx + 11, ly + 9, o->label & 3, HEX(0x101826));
            else gesture_icon(lx + 11, ly + 10, o->label, HEX(0x101826));
            gfx_text(lx + 23, ly + 3, t, F_BOLD_S, HEX(0x101826), 0);
            if (best < 0 || o->score > ai.obj[best].score) best = i;
        }
        // a little party for thumbs up and big smiles
        if (best >= 0)
        {
            int lab = ai.obj[best].label;
            bool cheer = (mode == LKA_HAND && (lab == LKG_LIKE || lab == LKG_FIVE)) || (mode == LKA_FACE && (lab == LKM_HAPPY || lab == LKM_LAUGH));
            if (cheer && lab != last_label) { cheer_until = millis() + 1200; sfx_play((const int[]){880, 50, 1175, 50, 1568, 90, 0}); }
            last_label = lab;
        }
        else last_label = -1;
        if (millis() < cheer_until)
            for (int s = 0; s < 14; s++)
            {
                int x = (int)((s * 73 + millis() / 7) % SCREEN_W), y = 40 + (int)((s * 41 + millis() / 11) % 160);
                gfx_circle(x, y, 2, s % 3 ? C_YELLOW : C_PINK);
            }

        // top bar: back, the two modes
        gfx_round_rect(4, 4, 30, 22, 11, HEX(0x000000));
        gfx_triangle(13, 15, 21, 9, 21, 21, C_WHITE);
        for (int m = 0; m < 2; m++)
        {
            bool s = (m == 0) == (mode == LKA_FACE);
            int x = 96 + m * 92;
            gfx_round_rect(x, 4, 86, 22, 11, s ? C_ACCENT : HEX(0x000000));
            gfx_text_center(x + 43, 8, m == 0 ? "FACE" : "HANDS", F_BOLD_S, s ? C_SEL_TEXT : C_WHITE);
        }
        // bottom: what the AI thinks
        char line[64];
        if (!ai.count) snprintf(line, sizeof(line), mode == LKA_FACE ? "Looking for a face..." : "Show me your hand!");
        else if (mode == LKA_FACE) snprintf(line, sizeof(line), "%d face%s  -  %s", ai.count, ai.count > 1 ? "s" : "", MOOD[ai.obj[best].label & 3]);
        else snprintf(line, sizeof(line), "%d hand%s  -  %s", ai.count, ai.count > 1 ? "s" : "", GEST[ai.obj[best].label < 11 ? ai.obj[best].label : 10]);
        gfx_round_rect(6, 210, SCREEN_W - 12, 26, 13, HEX(0x000000));
        gfx_text(16, 215, line, F_BOLD_S, C_WHITE, 200);
        char ms[24];
        snprintf(ms, sizeof(ms), "%d ms", ai.ms);
        gfx_text(SCREEN_W - 20 - gfx_text_width(ms, F_SMALL), 216, ms, F_SMALL, C_MUTED, 0);
        game_frame();
        vTaskDelay(pdMS_TO_TICKS(5));
    }
out:
    topbar_suppress(false);
    link_ai_set(LKA_OFF);
    if (dec) jpeg_dec_close(dec);
    if (pic) jpeg_free_align(pic);
    free(jpg);
}
