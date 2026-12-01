// The "tiny AI" of the camera board (ESP-DL, Espressif's AI library for the ESP32-S3):
//   faces: where they are + 5 points (eyes, nose, mouth corners) -> a mood guess (there's no emotion model:
//          the mouth width and an open mouth tell "happy", "surprised", "laughing" compared to YOUR normal face)
//   hands: where they are -> which gesture (one, two, three, four, five, like, ok, call, dislike...)
// It looks at the newest 320x240 preview picture, as often as it can (a few times a second).
#include <string.h>
#include <math.h>
#include <algorithm>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "human_face_detect.hpp"
#include "hand_detect.hpp"
#include "hand_gesture_recognition.hpp"
#include "dl_image_jpeg.hpp"
#include "link_proto.h"

static const char *TAG = "AI";

extern "C" int cam_copy_latest(uint8_t *buf, int max, uint32_t *number);   // main.c

static volatile int mode = LKA_OFF;
static lk_ai_t result;
static SemaphoreHandle_t mx;
static float smile_base = 0;       // this person's normal mouth width / eye distance
static int base_n = 0;

static const char *GESTURES[] = {"one", "two", "three", "four", "five", "like", "ok", "no_gesture", "call", "dislike", "no_hand"};

static int luma(const dl::image::img_t &img, int cx, int cy, int r)
{
    int sum = 0, n = 0;
    const uint8_t *p = (const uint8_t *)img.data;
    for (int y = cy - r; y <= cy + r; y++)
        for (int x = cx - r; x <= cx + r; x++)
        {
            if (x < 0 || y < 0 || x >= img.width || y >= img.height) continue;
            const uint8_t *q = p + (y * img.width + x) * 3;
            sum += q[0] * 3 + q[1] * 6 + q[2];
            n++;
        }
    return n ? sum / n / 10 : 0;
}

// the 5 face points come as x,y pairs; sort them by height: 2 eyes on top, the nose, 2 mouth corners at the bottom
static void face_points(const std::vector<int> &kp, int out[10])
{
    int idx[5] = {0, 1, 2, 3, 4};
    std::sort(idx, idx + 5, [&](int a, int b) { return kp[a * 2 + 1] < kp[b * 2 + 1]; });
    int e0 = idx[0], e1 = idx[1], m0 = idx[3], m1 = idx[4];
    if (kp[e0 * 2] > kp[e1 * 2]) std::swap(e0, e1);
    if (kp[m0 * 2] > kp[m1 * 2]) std::swap(m0, m1);
    int order[5] = {e0, e1, idx[2], m0, m1};
    for (int i = 0; i < 5; i++) { out[i * 2] = kp[order[i] * 2]; out[i * 2 + 1] = kp[order[i] * 2 + 1]; }
}

static void mood(const dl::image::img_t &img, lk_ai_obj_t *o)
{
    float ex = o->kp[2] - o->kp[0], ey = o->kp[3] - o->kp[1];
    float eye = sqrtf(ex * ex + ey * ey);
    if (eye < 6) { o->label = LKM_NEUTRAL; o->label_score = 30; return; }
    float mx = o->kp[8] - o->kp[6], my = o->kp[9] - o->kp[7];
    float ratio = sqrtf(mx * mx + my * my) / eye;
    // an open mouth is dark between the corners (compared to the nose)
    int mcx = (o->kp[6] + o->kp[8]) / 2, mcy = (o->kp[7] + o->kp[9]) / 2 + (int)(eye * 0.12f);
    int r = (int)(eye * 0.12f) + 1;
    int dark = luma(img, mcx, mcy, r), skin = luma(img, o->kp[4], o->kp[5], r);
    bool open = skin > 20 && dark < skin * 0.55f;
    // learn this person's normal face slowly (not while smiling)
    if (base_n < 8) { smile_base = base_n ? smile_base + (ratio - smile_base) / (base_n + 1) : ratio; base_n++; }
    bool happy = base_n >= 4 && ratio > smile_base * 1.10f;
    if (!happy && !open) smile_base += (ratio - smile_base) * 0.03f;
    if (open && happy) o->label = LKM_LAUGH;
    else if (open) o->label = LKM_SURPRISED;
    else if (happy) o->label = LKM_HAPPY;
    else o->label = LKM_NEUTRAL;
    float s = happy ? (ratio / smile_base - 1) * 400 : 60;
    o->label_score = (uint8_t)std::min(99.0f, std::max(30.0f, s));
}

static void ai_task(void *arg)
{
    const int MAXJ = 64 * 1024;
    uint8_t *jpg = (uint8_t *)heap_caps_malloc(MAXJ, MALLOC_CAP_SPIRAM);
    HumanFaceDetect *face = nullptr;
    HandDetect *hand = nullptr;
    HandGestureRecognizer *gest = nullptr;
    uint32_t last_n = 0;
    while (1)
    {
        int m = mode;
        if (m == LKA_OFF || !jpg) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
        uint32_t n = 0;
        int len = cam_copy_latest(jpg, MAXJ, &n);
        if (len <= 0 || n == last_n) { vTaskDelay(pdMS_TO_TICKS(10)); continue; }
        last_n = n;
        int64_t t0 = esp_timer_get_time();
        dl::image::jpeg_img_t j = {.data = jpg, .data_len = (size_t)len};
        dl::image::img_t img = dl::image::sw_decode_jpeg(j, dl::image::DL_IMAGE_PIX_TYPE_RGB888);
        if (!img.data) { vTaskDelay(pdMS_TO_TICKS(20)); continue; }
        lk_ai_t r = {};
        r.number = n;
        r.mode = m;
        if (m == LKA_FACE)
        {
            if (!face) { face = new HumanFaceDetect(); ESP_LOGI(TAG, "face model ready"); }
            auto &res = face->run(img);
            for (auto &f : res)
            {
                if (r.count >= LK_AI_MAX) break;
                lk_ai_obj_t *o = &r.obj[r.count++];
                o->x0 = f.box[0]; o->y0 = f.box[1]; o->x1 = f.box[2]; o->y1 = f.box[3];
                o->score = (uint8_t)(f.score * 100);
                int kp[10] = {0};
                if (f.keypoint.size() >= 10) face_points(f.keypoint, kp);
                for (int i = 0; i < 10; i++) o->kp[i] = kp[i];
                if (f.keypoint.size() >= 10) mood(img, o);
            }
            if (!r.count) base_n = base_n > 0 ? base_n : 0;
        }
        else if (m == LKA_HAND)
        {
            if (!hand) { hand = new HandDetect(); gest = new HandGestureRecognizer(); ESP_LOGI(TAG, "hand models ready"); }
            auto &res = hand->run(img);
            std::vector<dl::cls::result_t> g;
            if (!res.empty()) g = gest->recognize(img, res);
            int i = 0;
            for (auto &h : res)
            {
                if (r.count >= LK_AI_MAX) break;
                lk_ai_obj_t *o = &r.obj[r.count++];
                o->x0 = h.box[0]; o->y0 = h.box[1]; o->x1 = h.box[2]; o->y1 = h.box[3];
                o->score = (uint8_t)(h.score * 100);
                o->label = LKG_OTHER;
                if (i < (int)g.size() && g[i].cat_name)
                {
                    for (int k = 0; k < 11; k++) if (!strcmp(g[i].cat_name, GESTURES[k])) o->label = k;
                    o->label_score = (uint8_t)std::min(99.0f, g[i].score * 100);
                }
                i++;
            }
        }
        heap_caps_free(img.data);
        r.ms = (uint16_t)((esp_timer_get_time() - t0) / 1000);
        xSemaphoreTake(mx, portMAX_DELAY);
        result = r;
        xSemaphoreGive(mx);
        static int64_t last_log;
        if (esp_timer_get_time() - last_log > 3000000)
        {
            last_log = esp_timer_get_time();
            ESP_LOGI(TAG, "%s: %d found, %d ms", m == LKA_FACE ? "faces" : "hands", r.count, r.ms);
        }
        vTaskDelay(1);
    }
}

extern "C" void ai_start(void)
{
    mx = xSemaphoreCreateMutex();
    xTaskCreatePinnedToCore(ai_task, "ai", 16 * 1024, NULL, 3, NULL, 1);
}

extern "C" void ai_set_mode(int m)
{
    if (m != mode) base_n = 0;   // a new session: learn the normal face again
    mode = m;
    xSemaphoreTake(mx, portMAX_DELAY);
    memset(&result, 0, sizeof(result));
    result.mode = m;
    xSemaphoreGive(mx);
}

extern "C" int ai_get(lk_ai_t *out)
{
    xSemaphoreTake(mx, portMAX_DELAY);
    *out = result;
    xSemaphoreGive(mx);
    return sizeof(*out);
}
