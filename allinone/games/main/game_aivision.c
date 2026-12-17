// AI Vision (Studio): the AI looks through the camera and tells what it sees.
//   ALL   mode: the AI Brain on the computer (esp/brain, with YOLO) names people, things and tools, which fingers are up
//               and the emotion of a face - and says it out loud.
//   FACE  mode: finds faces, marks the eyes / nose / mouth and guesses the mood (happy, surprised, laughing...)
//   HANDS mode: finds hands and tells the gesture (one, peace, three, four, high five, thumbs up / down, ok, call)
// FACE and HANDS work without a computer: that thinking happens on the camera board (ESP-DL models in its flash).
// Left / right = mode, click = learn my "normal face" again (FACE), 1 = voice on / off, B = back.
#include "games.h"
#include "link.h"
#include "brain.h"
#include "wlan.h"
#include "pad.h"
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

// ------------------------------------------------------------------ the voice (sound that the computer made)

static int16_t *volatile say_pcm;
static volatile int say_n, say_pos;
static void say_render(int16_t *buf, int frames)
{
    for (int i = 0; i < frames; i++)
    {
        int16_t v = say_pos < say_n ? say_pcm[say_pos++] : 0;
        buf[i * 2] = buf[i * 2 + 1] = v;
    }
}
static void say_stop(void)
{
    if (!say_pcm) return;
    sfx_set_render(NULL);
    vTaskDelay(pdMS_TO_TICKS(40));                  // (the sound task may be in the middle of it)
    free(say_pcm);
    say_pcm = NULL;
    say_n = say_pos = 0;
}
static void say_poll(void)                          // a new sentence came in, or the old one is over
{
    int16_t *pcm = NULL;
    int n = brain_voice(&pcm);
    if (n)
    {
        say_stop();
        say_pcm = pcm;
        say_pos = 0;
        say_n = n;
        sfx_set_render(say_render);
    }
    else if (say_pcm && say_pos >= say_n) say_stop();
}

// ------------------------------------------------------------------ what the computer sees

enum { V_ALL, V_FACE, V_HAND, V_N };
static const uint32_t KIND_COL[] = {0x5AA9FF, 0x55DB9A, 0xFFB454, 0xFF7EB6, 0xFFE066};   // thing, person, hand, face, tool

static void draw_seen(const brain_seen_t *r)
{
    int taken[BRAIN_MAX][3], nt = 0;                // the labels so far: they don't cover each other
    for (int i = 0; i < r->count; i++)
    {
        const brain_obj_t *o = &r->obj[i];
        uint16_t c = HEX(KIND_COL[o->kind % 5]);
        int x0 = o->x0 < 0 ? 0 : o->x0, y0 = o->y0 < 0 ? 0 : o->y0;
        int x1 = o->x1 > SCREEN_W - 1 ? SCREEN_W - 1 : o->x1, y1 = o->y1 > SCREEN_H - 1 ? SCREEN_H - 1 : o->y1;
        if (x1 - x0 < 6 || y1 - y0 < 6) continue;
        box(x0, y0, x1, y1, c);
    }
    for (int i = 0; i < r->count; i++)
    {
        const brain_obj_t *o = &r->obj[i];
        char t[48];
        snprintf(t, sizeof(t), "%s %d%%", o->name, o->percent);
        int w = gfx_text_width(t, F_SMALL) + 14, x = o->x0 < 2 ? 2 : o->x0, y = o->y0 - 17;
        if (x + w > SCREEN_W - 2) x = SCREEN_W - 2 - w;
        if (y < 30) y = 30;
        for (int tries = 0; tries < 10; tries++)
        {
            bool hit = false;
            for (int k = 0; k < nt; k++) if (y < taken[k][2] + 16 && y + 16 > taken[k][2] && x < taken[k][1] && x + w > taken[k][0]) hit = true;
            if (!hit) break;
            y += 17;
        }
        if (y > 188) continue;
        taken[nt][0] = x; taken[nt][1] = x + w; taken[nt++][2] = y;
        gfx_round_rect(x, y, w, 16, 8, HEX(KIND_COL[o->kind % 5]));
        gfx_text(x + 7, y + 1, t, F_SMALL, HEX(0x101826), 0);
    }
}

static bool key_1(void)                             // the key 1 of the keypad goes down
{
    static bool was;
    bool now = pad_keys() & (1u << (strchr(PAD_CHARS, '1') - PAD_CHARS)), r = now && !was;
    was = now;
    return r;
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
    brain_start();
    int view = V_ALL, mode = LKA_OFF;
    link_ai_set(mode);
    static EXT_RAM_BSS_ATTR brain_seen_t seen;
    memset(&seen, 0, sizeof(seen));
    bool voice = score_load("vis_voice", 1), waiting = false, new_seen = false;
    int64_t sent_ms = 0, seen_ms = 0, said_ms = 0, rate_ms = millis();
    char last_text[152] = "", said[152] = "";
    int same = 0, looks = 0, per_s = 0;
    topbar_suppress(true);   // full screen camera: no top bar over the buttons
    lk_ai_t ai = {0};
    int64_t next_ai = 0, cheer_until = 0;
    int last_label = -1;
    uint32_t num = 0;
    while (1)
    {
        input_event_t ev = game_input();
        if (ev == EV_STOP) break;
        int go = -1;
        if (ev == EV_LEFT) go = (view + V_N - 1) % V_N;
        if (ev == EV_RIGHT) go = (view + 1) % V_N;
        bool flip_voice = key_1();
        if (ev == EV_SELECT && view == V_ALL) flip_voice = true;
        else if (ev == EV_SELECT) { link_ai_set(LKA_OFF); link_ai_set(mode); SFX_MOVE(); }   // learn the normal face again
        int tx, ty;
        if (touch_tap(&tx, &ty) && ty < 34)
        {
            if (tx < 46) break;
            if (tx > 272) flip_voice = true;
            else go = (tx - 50) / 74 < V_N ? (tx - 50) / 74 : V_N - 1;
        }
        if (go >= 0 && go != view)
        {
            view = go;
            mode = view == V_FACE ? LKA_FACE : view == V_HAND ? LKA_HAND : LKA_OFF;
            link_ai_set(mode);
            memset(&ai, 0, sizeof(ai));
            seen.count = 0;
            seen.text[0] = said[0] = 0;
            SFX_SELECT();
        }
        if (flip_voice) { voice = !voice; score_save("vis_voice", voice); said[0] = 0; if (!voice) say_stop(); SFX_MOVE(); }
        // the live picture
        lk_frame_t fi;
        int n = link_cam_frame(jpg, JPG_MAX, &num, &fi);
        if (n > 0)
        {
            jpeg_dec_io_t io = {.inbuf = jpg, .inbuf_len = n, .outbuf = (uint8_t *)pic};
            jpeg_dec_header_info_t hi;
            if (jpeg_dec_parse_header(dec, &io, &hi) == JPEG_ERR_OK && hi.width == SCREEN_W && hi.height == SCREEN_H)
                jpeg_dec_process(dec, &io);
            // a copy goes to the computer, as soon as it's done with the last one
            if (view == V_ALL && brain_online() && (!waiting || millis() - sent_ms > 4000))
            {
                waiting = brain_look(jpg, n, num);
                sent_ms = millis();
            }
        }
        if (brain_seen(&seen)) { waiting = false; new_seen = true; seen_ms = millis(); looks++; }
        if (millis() - rate_ms > 2000) { per_s = looks * 1000 / (int)(millis() - rate_ms); looks = 0; rate_ms = millis(); }
        if (seen_ms && millis() - seen_ms > 3000) seen.count = 0, seen.text[0] = 0;   // (an old answer)
        say_poll();
        // say it: when the same things are there 3 times in a row, and it's something new
        if (view == V_ALL && new_seen)
        {
            new_seen = false;
            same = strcmp(seen.text, last_text) ? 0 : same + 1;
            strlcpy(last_text, seen.text, sizeof(last_text));
            if (voice && same == 2 && seen.text[0] && strcmp(seen.text, said) && !say_pcm && millis() - said_ms > 2500)
            {
                brain_say(seen.text);
                strlcpy(said, seen.text, sizeof(said));
                said_ms = millis();
            }
            else if (same >= 2 && strcmp(seen.text, said)) same = 1;                  // (not yet: try again at the next one)
        }
        // the newest answer of the AI (5 times a second is enough)
        if (view != V_ALL && millis() > next_ai)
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

        if (view == V_ALL) draw_seen(&seen);

        // top bar: back, the modes, the voice
        gfx_round_rect(4, 4, 30, 22, 11, HEX(0x000000));
        gfx_triangle(13, 15, 21, 9, 21, 21, C_WHITE);
        static const char *const VN[V_N] = {"ALL", "FACE", "HANDS"};
        for (int m = 0; m < V_N; m++)
        {
            int x = 50 + m * 74;
            gfx_round_rect(x, 4, 70, 22, 11, m == view ? C_ACCENT : HEX(0x000000));
            gfx_text_center(x + 35, 8, VN[m], F_BOLD_S, m == view ? C_SEL_TEXT : C_WHITE);
        }
        if (view == V_ALL)
        {
            gfx_round_rect(278, 4, 38, 22, 11, voice ? C_ACCENT : HEX(0x000000));
            uint16_t vc = voice ? C_SEL_TEXT : C_WHITE;
            gfx_rect(287, 12, 5, 6, vc);
            gfx_triangle(289, 15, 297, 8, 297, 22, vc);
            if (voice) { gfx_rect(300, 12, 2, 6, vc); gfx_rect(304, 10, 2, 10, vc); }
            else for (int k = 0; k < 8; k++) { gfx_rect(300 + k, 11 + k, 2, 2, HEX(0xFF6868)); gfx_rect(307 - k, 11 + k, 2, 2, HEX(0xFF6868)); }
        }
        // bottom: what the AI thinks
        char line[160], ms[24] = "";
        if (view == V_ALL)
        {
            char st[64];
            if (!net_connected()) strcpy(line, "Waiting for WiFi...");
            else if (!brain_online()) strcpy(line, brain_refused() ? "Another computer: AI Chat > More > Forget" : "Start the AI Brain on your computer");
            else if (brain_status(st, sizeof(st))) strlcpy(line, st, sizeof(line));
            else strlcpy(line, seen.text[0] ? seen.text : seen_ms ? "Show me something!" : "Waking up the eyes...", sizeof(line));
            if (brain_online() && per_s) snprintf(ms, sizeof(ms), "%d/s", per_s);
        }
        else
        {
            if (!ai.count) snprintf(line, sizeof(line), mode == LKA_FACE ? "Looking for a face..." : "Show me your hand!");
            else if (mode == LKA_FACE) snprintf(line, sizeof(line), "%d face%s  -  %s", ai.count, ai.count > 1 ? "s" : "", MOOD[ai.obj[best].label & 3]);
            else snprintf(line, sizeof(line), "%d hand%s  -  %s", ai.count, ai.count > 1 ? "s" : "", GEST[ai.obj[best].label < 11 ? ai.obj[best].label : 10]);
            snprintf(ms, sizeof(ms), "%d ms", ai.ms);
        }
        // (a long sentence gets two lines)
        char *second = NULL;
        int room = SCREEN_W - 40 - gfx_text_width(ms, F_SMALL);
        if (gfx_text_width(line, F_BOLD_S) > room)
            for (char *q = line + strlen(line); q > line; q--)
                if (*q == ' ') { *q = 0; bool fits = gfx_text_width(line, F_BOLD_S) <= room; if (fits) { second = q + 1; break; } *q = ' '; }
        int by = second ? 196 : 210;
        gfx_round_rect(6, by, SCREEN_W - 12, 236 - by, 13, HEX(0x000000));
        gfx_text(16, by + 5, line, F_BOLD_S, C_WHITE, room);
        if (second) gfx_text(16, by + 21, second, F_BOLD_S, C_WHITE, SCREEN_W - 32);
        gfx_text(SCREEN_W - 20 - gfx_text_width(ms, F_SMALL), by + 6, ms, F_SMALL, C_MUTED, 0);
        game_frame();
        vTaskDelay(pdMS_TO_TICKS(5));
    }
out:
    say_stop();
    topbar_suppress(false);
    link_ai_set(LKA_OFF);
    if (dec) jpeg_dec_close(dec);
    if (pic) jpeg_free_align(pic);
    free(jpg);
}
