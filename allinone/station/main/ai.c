// AI Assistant "Sparky": a chat over WiFi.
//  - The AI Brain (esp/brain, a program on the computer): no waiting time, looks at photos of the camera and at files,
//    reads its answers out loud. Used whenever the computer is on and the program runs.
//  - No ai.txt: the FREE AI from Pollinations (https://pollinations.ai) - no key, no account,
//    but only one question every 45 seconds and no guarantee it's always online.
//  - ai.txt with a Claude key: Claude (Anthropic Messages API), fast and without waiting:
//        key: sk-ant-...
//        model: claude-opus-5-5        (optional)
#include "station.h"
#include "sfx.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <strings.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "cJSON.h"
#include "brain.h"
#include "link.h"
#include "webui.h"
#include "syscfg.h"
#include "nvs.h"
#include "esp_jpeg_dec.h"
#include "freertos/semphr.h"
#include <dirent.h>
#include <sys/stat.h>

static const char *TAG = "ai";
#define DEFAULT_MODEL "claude-opus-5-5"
#define MAX_MSGS 12          // remembers the last 6 questions + answers
#define MAX_Q 200            // longest question you can type
#define LINE_H 17
#define FREE_URL "https://text.pollinations.ai/"
#define FREE_GAP_MS 46000    // the free AI allows one question every 45 seconds
static int64_t free_last_ms = -FREE_GAP_MS;
static bool use_free(void);
static bool use_brain(void) { return brain_chat(); }
#define CHAT_TOP 26
#define ON_YELLOW HEX(0x101826)    // letters on a yellow bar
#define CHAT_BOTTOM 198

typedef struct { bool user; char *text; } msg_t;
static msg_t msgs[MAX_MSGS];
static int nmsg;
static char api_key[160], model[48];

// ---------------------------------------------------------------- ai.txt

static bool load_key(void)
{
    static const char *files[] = {"/sd/ai.txt", "/flash/ai.txt"};
    strcpy(model, DEFAULT_MODEL);
    api_key[0] = 0;
    for (int i = 0; i < 2 && !api_key[0]; i++)
    {
        FILE *f = fopen(files[i], "r");
        if (!f) continue;
        char line[200];
        while (fgets(line, sizeof(line), f))
        {
            line[strcspn(line, "\r\n")] = 0;
            char *v = strchr(line, ':');
            if (!v) continue;
            *v++ = 0;
            while (*v == ' ' || *v == '\t') v++;
            char *end = v + strlen(v);
            while (end > v && (end[-1] == ' ' || end[-1] == '\t')) *--end = 0;
            if (!strcasecmp(line, "key")) strlcpy(api_key, v, sizeof(api_key));
            else if (!strcasecmp(line, "model") && *v) strlcpy(model, v, sizeof(model));
        }
        fclose(f);
    }
    return api_key[0] != 0;
}

// ---------------------------------------------------------------- chat memory

static void add_msg(bool user, const char *text)
{
    if (nmsg == MAX_MSGS)
    {
        // forget the oldest question + answer
        free(msgs[0].text);
        free(msgs[1].text);
        memmove(msgs, msgs + 2, (MAX_MSGS - 2) * sizeof(msg_t));
        nmsg -= 2;
    }
    msgs[nmsg].user = user;
    msgs[nmsg].text = strdup(text);
    nmsg++;
}

static void clear_chat(void)
{
    for (int i = 0; i < nmsg; i++) free(msgs[i].text);
    nmsg = 0;
}

// Makes the answer fit our font: curly quotes -> straight, dashes -> '-', markdown removed (emoji stay: gfx draws them).
static void clean_text(char *s)
{
    char *out = s;
    const unsigned char *p = (const unsigned char *)s;
    while (*p)
    {
        uint32_t c = *p;
        int n = 1;
        if (c >= 0xC0 && c < 0xE0 && (p[1] & 0xC0) == 0x80) { c = ((c & 0x1F) << 6) | (p[1] & 0x3F); n = 2; }
        else if (c >= 0xE0 && c < 0xF0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80)
        { c = ((c & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); n = 3; }
        else if (c >= 0xF0) { n = 1; while ((p[n] & 0xC0) == 0x80 && n < 4) n++; c = 0x10000; }   // emoji: keep as it is
        const unsigned char *src = p;
        p += n;
        const char *rep = NULL;
        switch (c)
        {
        case 0x2018: case 0x2019: case 0x201B: rep = "'"; break;
        case 0x201C: case 0x201D: rep = "\""; break;
        case 0x2013: case 0x2014: case 0x2212: rep = "-"; break;
        case 0x2026: rep = "..."; break;
        case 0x2022: case 0x25CF: rep = "-"; break;
        case 0x00A0: case 0x202F: rep = " "; break;
        case '*': case '#': case '`': rep = ""; break;   // markdown
        case '\r': rep = ""; break;
        }
        if (rep) { while (*rep) *out++ = *rep++; continue; }
        if (c == 0) continue;
        if (c > 0xFF) { for (int i = 0; i < n; i++) *out++ = (char)src[i]; continue; }   // emoji / symbols: gfx shows them
        if (c < 0x80) *out++ = (char)c;
        else { *out++ = (char)(0xC0 | (c >> 6)); *out++ = (char)(0x80 | (c & 0x3F)); }
    }
    *out = 0;
}

// ---------------------------------------------------------------- talking to Claude (runs in its own task)

static volatile bool busy;          // waiting for this answer
static volatile bool task_running;  // a question is still on its way (maybe cancelled)
static volatile bool orphan;        // the user cancelled: throw the answer away when it comes
static char *answer;                // malloc'd result (or error text)
static volatile bool answer_is_error;

static char *build_request(bool brain)
{
    // a little bit about "now", so Sparky knows the time, place and weather
    char now[200] = "";
    const country_t *c = country_current();
    weather_t w;
    if (time_valid())
    {
        time_t t = time(NULL);
        struct tm tm;
        localtime_r(&t, &tm);
        strftime(now, sizeof(now), "It is %A %d %B %Y, %H:%M. ", &tm);
    }
    if (weather_get(&w))
    {
        char x[120];
        snprintf(x, sizeof(x), "Weather in %s, %s: %s, %.0f C (high %.0f, low %.0f). ", c->city, c->name,
                 weather_text(w.code), w.temp, w.tmax[0], w.tmin[0]);
        strlcat(now, x, sizeof(now));
    }
    static EXT_RAM_BSS_ATTR char system[1200];
    snprintf(system, sizeof(system),
             "You are Sparky, a friendly AI helper living inside a homemade ESP32 gadget with a tiny 320x240 screen "
             "and a joystick, built by a young student who lives in %s. "
             "Answer in the same language the user writes in (often English, Dutch or French). "
             "Keep every answer short - at most about %d words - because the screen is tiny and the user types with a joystick. "
             "Write plain text only: no markdown, no lists with symbols, no tables. You may add one or two fitting emoji. "
             "Be kind, encouraging and a little funny, and keep everything suitable for kids. "
             "For homework, explain simply with an example instead of only giving the answer. "
             "For French words, give the word with le/la/l' and a short example sentence. %s",
             c->name, use_brain() ? 110 : 70, now);

    cJSON *root = cJSON_CreateObject();
    if (brain)
    {
        cJSON_AddStringToObject(root, "system", system);
        cJSON *arr = cJSON_AddArrayToObject(root, "messages");
        for (int i = 0; i < nmsg; i++)
        {
            cJSON *m = cJSON_CreateObject();
            cJSON_AddStringToObject(m, "role", msgs[i].user ? "user" : "assistant");
            cJSON_AddStringToObject(m, "content", msgs[i].text);
            cJSON_AddItemToArray(arr, m);
        }
        char *body = cJSON_PrintUnformatted(root);
        cJSON_Delete(root);
        return body;
    }
    if (use_free())
    {
        // Pollinations: OpenAI-style messages, the system prompt is the first message
        cJSON *arr = cJSON_AddArrayToObject(root, "messages");
        cJSON *sm = cJSON_CreateObject();
        cJSON_AddStringToObject(sm, "role", "system");
        cJSON_AddStringToObject(sm, "content", system);
        cJSON_AddItemToArray(arr, sm);
        for (int i = 0; i < nmsg; i++)
        {
            cJSON *m = cJSON_CreateObject();
            cJSON_AddStringToObject(m, "role", msgs[i].user ? "user" : "assistant");
            cJSON_AddStringToObject(m, "content", msgs[i].text);
            cJSON_AddItemToArray(arr, m);
        }
        cJSON_AddBoolToObject(root, "private", true);   // don't show our questions in their public feed
        char *body = cJSON_PrintUnformatted(root);
        cJSON_Delete(root);
        return body;
    }
    cJSON_AddStringToObject(root, "model", model);
    cJSON_AddNumberToObject(root, "max_tokens", 4000);
    cJSON_AddStringToObject(root, "system", system);
    cJSON *oc = cJSON_AddObjectToObject(root, "output_config");
    cJSON_AddStringToObject(oc, "effort", "low");   // quick answers
    // If the safety check declines a question, let the API retry it with a fitting model ("default" fallbacks).
    static const char *with_fallbacks[] = {"claude-opus-5-5", "claude-opus-5", "claude-fable-5-2", "claude-fable-5-1", "claude-sonnet-5-5"};
    for (int i = 0; i < 5; i++)
        if (!strcmp(model, with_fallbacks[i])) cJSON_AddStringToObject(root, "fallbacks", "default");
    cJSON *arr = cJSON_AddArrayToObject(root, "messages");
    for (int i = 0; i < nmsg; i++)
    {
        cJSON *m = cJSON_CreateObject();
        cJSON_AddStringToObject(m, "role", msgs[i].user ? "user" : "assistant");
        cJSON_AddStringToObject(m, "content", msgs[i].text);
        cJSON_AddItemToArray(arr, m);
    }
    char *body = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return body;
}

static char *parse_answer(const char *json, int status, bool *is_error)
{
    *is_error = true;
    cJSON *root = cJSON_Parse(json);
    char *out = NULL;
    if (!root) return strdup(status ? "The answer got lost on the way. Try again?" : "No answer - is the internet working?");
    if (status == 200)
    {
        cJSON *stop = cJSON_GetObjectItem(root, "stop_reason");
        if (cJSON_IsString(stop) && !strcmp(stop->valuestring, "refusal"))
            out = strdup("Hmm, I can't help with that one. Let's talk about something else!");
        else
        {
            // join all text blocks (thinking blocks are skipped)
            size_t total = 0;
            cJSON *content = cJSON_GetObjectItem(root, "content"), *b;
            cJSON_ArrayForEach(b, content)
            {
                cJSON *t = cJSON_GetObjectItem(b, "type"), *x = cJSON_GetObjectItem(b, "text");
                if (cJSON_IsString(t) && !strcmp(t->valuestring, "text") && cJSON_IsString(x)) total += strlen(x->valuestring) + 1;
            }
            if (total)
            {
                out = calloc(1, total + 1);
                cJSON_ArrayForEach(b, content)
                {
                    cJSON *t = cJSON_GetObjectItem(b, "type"), *x = cJSON_GetObjectItem(b, "text");
                    if (cJSON_IsString(t) && !strcmp(t->valuestring, "text") && cJSON_IsString(x)) strcat(out, x->valuestring);
                }
                *is_error = false;
            }
            else
                out = strdup("I thought so hard I forgot to answer. Ask again?");
        }
    }
    else
    {
        cJSON *err = cJSON_GetObjectItem(root, "error");
        cJSON *msg = err ? cJSON_GetObjectItem(err, "message") : NULL;
        char buf[220];
        if (status == 401) snprintf(buf, sizeof(buf), "My API key doesn't work. Check the key in ai.txt.");
        else if (status == 429) snprintf(buf, sizeof(buf), "Too many questions at once! Wait a minute and try again.");
        else if (status >= 500) snprintf(buf, sizeof(buf), "The AI is very busy right now. Try again in a moment.");
        else snprintf(buf, sizeof(buf), "Error %d: %.30s", status, cJSON_IsString(msg) ? msg->valuestring : "something went wrong");
        out = strdup(buf);
    }
    cJSON_Delete(root);
    return out;
}

// The free AI answers with plain text (or sometimes OpenAI-style JSON).
static char *parse_free_answer(const char *text, int status, bool *is_error)
{
    *is_error = true;
    if (status == 402 || status == 429) return strdup("The free AI needs a short break. Try again in a minute!");
    if (status == 0) return strdup("No answer - is the internet working?");
    if (status >= 500) return strdup("The free AI is busy or sleeping. Try again later.");
    if (status != 200)
    {
        char b[64];
        snprintf(b, sizeof(b), "The free AI said error %d. Try again later.", status);
        return strdup(b);
    }
    while (*text == ' ' || *text == '\n') text++;
    if (*text == '{')
    {
        cJSON *root = cJSON_Parse(text);
        cJSON *ch = root ? cJSON_GetArrayItem(cJSON_GetObjectItem(root, "choices"), 0) : NULL;
        cJSON *msg = ch ? cJSON_GetObjectItem(ch, "message") : NULL;
        cJSON *content = msg ? cJSON_GetObjectItem(msg, "content") : NULL;
        char *out = cJSON_IsString(content) && content->valuestring[0] ? strdup(content->valuestring) : NULL;
        cJSON_Delete(root);
        if (out) { *is_error = false; return out; }
        return strdup("The free AI sent something strange. Ask again?");
    }
    if (!*text) return strdup("I thought so hard I forgot to answer. Ask again?");
    *is_error = false;
    return strdup(text);
}

// ---------------------------------------------------------------- files for the question (only the AI Brain takes them)

#define ATT_MAX 4
static brain_file_t att[ATT_MAX];
static volatile int natt;
static void att_clear(void)
{
    for (int i = 0; i < natt; i++) free(att[i].data);
    natt = 0;
}
static bool att_add(const char *name, uint8_t *data, int len)    // (data is ours now)
{
    if (natt == ATT_MAX || !data || len <= 0) { free(data); return false; }
    strlcpy(att[natt].name, name, sizeof(att[0].name));
    att[natt].data = data;
    att[natt].len = len;
    natt++;
    return true;
}

static SemaphoreHandle_t live_mx;
static char *live;                  // the answer so far, while it is being written
static char *live_copy(void)
{
    xSemaphoreTake(live_mx, portMAX_DELAY);
    char *t = live ? strdup(live) : NULL;
    xSemaphoreGive(live_mx);
    return t;
}
static void live_set(char *t)
{
    xSemaphoreTake(live_mx, portMAX_DELAY);
    free(live);
    live = t;
    xSemaphoreGive(live_mx);
}

static void ask_brain(char *body)
{
    bool ok = brain_ask(body, att, natt);
    free(body);
    char *t = NULL;
    int st = -1;
    int64_t last = now_ms();
    size_t had = 0;
    while (ok && !orphan)
    {
        st = brain_answer(&t);
        if (st) break;
        if (strlen(t) != had) { had = strlen(t); last = now_ms(); }
        clean_text(t);
        live_set(t);
        t = NULL;
        if (now_ms() - last > 240000) { st = -1; break; }        // (the first answer loads the model: that takes a while)
        vTaskDelay(pdMS_TO_TICKS(80));
    }
    if (orphan) { brain_cancel(); free(t); orphan = false; }
    else
    {
        if (!t || !*t) { free(t); t = strdup("The computer gave no answer. Look at its window."); st = -1; }
        clean_text(t);
        answer = t;
        answer_is_error = st < 0;
    }
    live_set(NULL);
    busy = false;
    task_running = false;
    vTaskDelete(NULL);
}

static void ask_task(void *arg)
{
    bool brain = use_brain();
    char *body = build_request(brain);
    if (brain) ask_brain(body);      // (doesn't come back)
    bool free_ai = use_free();
    esp_http_client_config_t hc = {
        .url = free_ai ? FREE_URL : "https://api.anthropic.com/v1/messages",
        .method = HTTP_METHOD_POST,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 90000,
        .buffer_size = 4096,
        .buffer_size_tx = 2048,
    };
    esp_http_client_handle_t h = esp_http_client_init(&hc);
    esp_http_client_set_header(h, "content-type", "application/json");
    if (!free_ai)
    {
        esp_http_client_set_header(h, "x-api-key", api_key);
        esp_http_client_set_header(h, "anthropic-version", "2026-10-21");
        esp_http_client_set_header(h, "anthropic-beta", "server-side-fallback-2026-07-01");
    }
    const int cap = 64 * 1024;
    char *buf = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
    int status = 0, len = 0;
    if (buf && body && esp_http_client_open(h, strlen(body)) == ESP_OK)
    {
        esp_http_client_write(h, body, strlen(body));
        esp_http_client_fetch_headers(h);
        status = esp_http_client_get_status_code(h);
        int n;
        while (len < cap - 1 && (n = esp_http_client_read(h, buf + len, cap - 1 - len)) > 0) len += n;
        esp_http_client_close(h);
    }
    if (buf) buf[len] = 0;
    esp_http_client_cleanup(h);
    ESP_LOGI(TAG, "HTTP %d, %d bytes", status, len);
    bool is_err;
    char *a = free_ai ? parse_free_answer(buf ? buf : "", status, &is_err) : parse_answer(buf ? buf : "", status, &is_err);
    if (free_ai) free_last_ms = now_ms();   // the 45 seconds count from the answer
    clean_text(a);
    free(buf);
    free(body);
    if (orphan) { free(a); orphan = false; }
    else { answer = a; answer_is_error = is_err; }
    busy = false;
    task_running = false;
    vTaskDelete(NULL);
}

// ---------------------------------------------------------------- drawing the chat

// Splits text into lines of at most `w` pixels. Calls back for each line (s, len).
static int wrap(const char *text, int w, void (*line_cb)(const char *s, int len, int i, void *ctx), void *ctx)
{
    int lines = 0;
    const char *p = text;
    char tmp[200];
    while (*p)
    {
        if (*p == '\n') { if (line_cb) line_cb(p, 0, lines, ctx); lines++; p++; continue; }
        int len = 0, last_space = -1, width = 0;
        while (p[len] && p[len] != '\n' && len < (int)sizeof(tmp) - 8)
        {
            int cl = 1;   // bytes in this letter (UTF-8)
            while (((unsigned char)p[len + cl] & 0xC0) == 0x80) cl++;
            char ch[8];
            memcpy(ch, p + len, cl);
            ch[cl] = 0;
            int cw = gfx_text_width(ch, F_NORMAL);
            if (width + cw > w && len > 0) break;
            if (p[len] == ' ') last_space = len;
            width += cw;
            len += cl;
        }
        if (p[len] && p[len] != '\n' && last_space > 0) len = last_space;
        if (line_cb) line_cb(p, len, lines, ctx);
        lines++;
        p += len;
        while (*p == ' ') p++;
        if (*p == '\n') p++;
    }
    return lines ? lines : 1;
}

typedef struct { int x, y; uint16_t c; } draw_ctx_t;
static void draw_line_cb(const char *s, int len, int i, void *ctx)
{
    draw_ctx_t *d = ctx;
    int y = d->y + i * LINE_H;
    if (y < CHAT_TOP - LINE_H || y > CHAT_BOTTOM) return;
    char tmp[200];
    memcpy(tmp, s, len);
    tmp[len] = 0;
    gfx_text(d->x, y, tmp, F_NORMAL, d->c, 0);
}

#define BUBBLE_W_USER 230
#define BUBBLE_W_AI 280

static int msg_height(int i)
{
    int w = msgs[i].user ? BUBBLE_W_USER : BUBBLE_W_AI;
    return wrap(msgs[i].text, w - 16, NULL, NULL) * LINE_H + 10;
}

static int chat_height(void)
{
    int h = 6;
    for (int i = 0; i < nmsg; i++) h += msg_height(i) + 6;
    char *lv = live_copy();
    if (lv && *lv) h += wrap(lv, BUBBLE_W_AI - 16, NULL, NULL) * LINE_H + 10 - 28;
    free(lv);
    return h;
}

static void draw_chat(int scroll, bool thinking, const char *think_line)
{
    gfx_clear(C_BG);
    int y = CHAT_TOP + 6 - scroll;
    if (nmsg == 0 && !thinking)
    {
        draw_weather_icon(0, true, 54, 96, 22, C_BG);   // a friendly sun as Sparky's face
        gfx_circle(48, 92, 2, C_SEL_TEXT);
        gfx_circle(60, 92, 2, C_SEL_TEXT);
        gfx_rect(49, 101, 10, 2, C_SEL_TEXT);
        gfx_text(96, 56, "Hi! I'm Sparky.", F_BOLD, C_ACCENT, 0);
        gfx_text(96, 78, "Ask me anything:", F_NORMAL, C_TEXT, 0);
        gfx_text(96, 98, "jokes, facts, homework,", F_SMALL, C_MUTED, 0);
        gfx_text(96, 113, "French words, stories...", F_SMALL, C_MUTED, 0);
        gfx_text(20, 146, use_brain() ? "Add = show me a photo or a file!" : "Click Ask to type, or pick one of my Ideas.", F_SMALL, C_YELLOW, 0);
        char t[90];
        if (use_brain()) { snprintf(t, sizeof(t), "AI Brain on %s: no waiting time", brain_pc()); gfx_text(20, 164, t, F_SMALL, C_GREEN, 290); }
        else if (brain_online()) gfx_text(20, 164, "The AI Brain needs the key of LM Studio: see its window.", F_SMALL, C_ORANGE, 290);
        else if (brain_refused()) gfx_text(20, 164, "Another computer wants to be my brain: see More.", F_SMALL, C_ORANGE, 290);
        else if (use_free())
        {
            gfx_text(20, 164, "Free AI: one question every 45 seconds.", F_SMALL, C_DIM, 0);
            gfx_text(20, 180, "No waiting: start the AI Brain on your computer.", F_SMALL, C_DIM, 0);
        }
    }
    for (int i = 0; i < nmsg; i++)
    {
        int h = msg_height(i);
        bool u = msgs[i].user;
        int w = u ? BUBBLE_W_USER : BUBBLE_W_AI;
        if (u)
        {
            // make short questions a small bubble
            int lines = (h - 10) / LINE_H, tw = gfx_text_width(msgs[i].text, F_NORMAL) + 16;
            if (lines == 1 && tw < w) w = tw;
        }
        int x = u ? SCREEN_W - 8 - w : 8;
        if (y + h > CHAT_TOP - 10 && y < CHAT_BOTTOM + 10)
        {
            gfx_round_rect(x, y, w, h, 10, u ? C_ACCENT : C_CARD);
            draw_ctx_t d = {x + 8, y + 5, u ? C_SEL_TEXT : C_TEXT};
            wrap(msgs[i].text, w - 16, draw_line_cb, &d);
        }
        y += h + 6;
    }
    char *lv = thinking ? live_copy() : NULL;
    if (lv && *lv)
    {
        int h = wrap(lv, BUBBLE_W_AI - 16, NULL, NULL) * LINE_H + 10;
        gfx_round_rect(8, y, BUBBLE_W_AI, h, 10, C_CARD);
        draw_ctx_t d = {16, y + 5, C_TEXT};
        wrap(lv, BUBBLE_W_AI - 16, draw_line_cb, &d);
        thinking = false;
    }
    free(lv);
    if (thinking)
    {
        gfx_round_rect(8, y, 200, 26, 10, C_CARD);
        draw_spinner(24, y + 13, 7, C_ACCENT);
        gfx_text(40, y + 6, think_line, F_SMALL, C_MUTED, 164);
    }
}

enum { BTN_ASK, BTN_ADD, BTN_IDEAS, BTN_MORE, BTN_N };
static void draw_bar(int focus, int scroll, int max_scroll)
{
    // header on top of the chat
    draw_header(use_brain() ? "SPARKY: AI Brain" : use_free() ? "SPARKY: free AI" : "SPARKY: Claude", C_ACCENT);
    if (max_scroll > 0)
    {
        int track = CHAT_BOTTOM - CHAT_TOP - 8, bh = track * (CHAT_BOTTOM - CHAT_TOP) / (CHAT_BOTTOM - CHAT_TOP + max_scroll);
        if (bh < 12) bh = 12;
        gfx_round_rect(SCREEN_W - 4, CHAT_TOP + 4, 3, track, 1, C_LINE);
        gfx_round_rect(SCREEN_W - 4, CHAT_TOP + 4 + (track - bh) * scroll / max_scroll, 3, bh, 1, C_ACCENT);
    }
    gfx_rect(0, CHAT_BOTTOM, SCREEN_W, SCREEN_H - CHAT_BOTTOM, C_HEADER);
    static const char *labels[BTN_N] = {"Ask", "Add", "Ideas", "More"};
    for (int i = 0; i < BTN_N; i++)
    {
        bool hl = i == focus;
        int x = 5 + i * 79;
        gfx_round_rect(x, CHAT_BOTTOM + 3, 73, 22, 9, hl ? C_ACCENT : C_CARD2);
        gfx_text_center(x + 36, CHAT_BOTTOM + 6, labels[i], F_BOLD_S, hl ? C_SEL_TEXT : C_TEXT);
    }
    char st[110];
    if (natt)
    {
        snprintf(st, sizeof(st), "With your question: %s%s", att[natt - 1].name, natt > 1 ? " and more" : "");
        gfx_text(8, SCREEN_H - 15, st, F_SMALL, C_YELLOW, SCREEN_W - 16);
    }
    else if (brain_status(st, sizeof(st))) gfx_text_center(SCREEN_W / 2, SCREEN_H - 15, st, F_SMALL, C_MUTED);
    else gfx_text_center(SCREEN_W / 2, SCREEN_H - 15, "Up/Down: scroll   Left/Right: choose   B: back", F_SMALL, C_DIM);
}

// ---------------------------------------------------------------- screens

static bool ideas(char *out, int len)
{
    static const char *items[] = {
        "Tell me a joke",
        "Tell me a fun fact",
        "Give me a riddle",
        "Quiz me on 3 French words",
        "What should I wear today?",
        "Tell me a very short story",
        "Help me with my homework: ",
        "What can you do?",
    };
    const int n = sizeof(items) / sizeof(items[0]);
    int sel = 0;
    while (1)
    {
        gfx_clear(C_BG);
        draw_header("IDEAS", C_YELLOW);
        for (int i = 0; i < n; i++)
        {
            int y = 30 + i * 24;
            bool hl = i == sel;
            if (hl) gfx_round_rect(6, y, SCREEN_W - 12, 22, 8, C_YELLOW);
            gfx_text(16, y + 3, items[i], F_NORMAL, hl ? ON_YELLOW : C_TEXT, 0);
        }
        draw_footer("Click: ask Sparky   B: back");
        lcd_flush();
        input_event_t ev;
        while ((ev = get_input()) == EV_NONE) vTaskDelay(pdMS_TO_TICKS(10));
        if (ev == EV_TAP && tap_y >= 30 && tap_y < 30 + n * 24) { sel = (tap_y - 30) / 24; ev = EV_SELECT; }
        if (ev == EV_UP) { sel = (sel + n - 1) % n; snd_move(); }
        else if (ev == EV_DOWN) { sel = (sel + 1) % n; snd_move(); }
        else if (ev == EV_STOP) { snd_back(); return false; }
        else if (ev == EV_SELECT)
        {
            snd_select();
            strlcpy(out, items[sel], len);
            // "homework" needs the rest typed in
            if (items[sel][strlen(items[sel]) - 1] == ' ')
                return keyboard_input("YOUR QUESTION", "What's the homework about?", out, MAX_Q, "", false);
            return true;
        }
    }
}

static bool use_free(void) { return api_key[0] == 0; }

// waits for WiFi (connects to the saved network by itself); false = the user left
static bool need_wifi(void) { return wait_for_wifi("AI ASSISTANT"); }

static const char *thinking_line(int slot)
{
    static const char *L[] = {"Thinking really hard...", "Asking my brain cells...", "Hmm, good question...",
                              "Flying to the cloud...", "Polishing my answer...", "Almost got it..."};
    return L[(unsigned)slot % 6];
}

// a small list to choose from; -1 = back
static int choose(const char *title, const char *const *items, int n, int sel)
{
    while (1)
    {
        gfx_clear(C_BG);
        draw_header(title, C_YELLOW);
        for (int i = 0; i < n; i++)
        {
            int y = 34 + i * 32;
            gfx_round_rect(8, y, SCREEN_W - 16, 28, 10, i == sel ? C_YELLOW : C_CARD);
            gfx_text(20, y + 6, items[i], F_NORMAL, i == sel ? ON_YELLOW : C_TEXT, SCREEN_W - 40);
        }
        draw_footer("Click: choose   B: back");
        lcd_flush();
        input_event_t ev;
        while ((ev = get_input()) == EV_NONE) vTaskDelay(pdMS_TO_TICKS(10));
        if (ev == EV_TAP) { int i = (tap_y - 34) / 32; if (tap_y < 34 || i >= n) continue; sel = i; ev = EV_SELECT; }
        if (ev == EV_UP) { sel = (sel + n - 1) % n; snd_move(); }
        if (ev == EV_DOWN) { sel = (sel + 1) % n; snd_move(); }
        if (ev == EV_STOP) { snd_back(); return -1; }
        if (ev == EV_SELECT || ev == EV_START) { snd_select(); return sel; }
    }
}

// look through the camera, A = take the photo (it goes to the question, not onto the SD card)
static bool take_photo(void)
{
    if (!link_start(1200) && !link_ping(NULL))
    {
        show_message("No camera board", "It doesn't answer.", "Check its 4 wires (TX, RX, 5V, GND).", C_ORANGE, 2500);
        return false;
    }
    const int MAX = 96 * 1024;
    uint8_t *jpg = heap_caps_malloc(MAX, MALLOC_CAP_SPIRAM);
    uint8_t *pic = jpeg_calloc_align(SCREEN_W * SCREEN_H * 2, 16);
    jpeg_dec_config_t cfg = DEFAULT_JPEG_DEC_CONFIG();
    cfg.output_type = JPEG_PIXEL_FORMAT_RGB565_BE;
    jpeg_dec_handle_t dec = NULL;
    bool ok = false;
    uint32_t num = 0;
    if (jpg && pic && jpeg_dec_open(&cfg, &dec) == JPEG_ERR_OK)
        while (1)
        {
            input_event_t ev = get_input();
            if (ev == EV_STOP) break;
            if (ev == EV_SELECT || ev == EV_START || ev == EV_TAP)
            {
                snd_select();
                lk_frame_t fi;
                int n = 0;
                gfx_round_rect(90, 100, 140, 36, 14, C_ACCENT);
                gfx_text_center(160, 110, "Hold still...", F_BOLD_S, C_SEL_TEXT);
                lcd_flush();
                // a photo of 800x600: sharp enough for the AI, quick to send
                if (link_call(LK_PHOTO_RAM, LKP_MEDIUM, NULL, 0, &fi, sizeof(fi), &n, NULL, 8000) == 0 && n == sizeof(fi) && fi.size && fi.size < 2000000)
                {
                    uint8_t *d = heap_caps_malloc(fi.size, MALLOC_CAP_SPIRAM);
                    uint32_t got = 0;
                    while (d && got < fi.size)
                    {
                        int part = 0, want = fi.size - got > LK_MAX_DATA ? LK_MAX_DATA : fi.size - got;
                        if (link_call(LK_CAM_CHUNK, got, NULL, 0, d + got, want, &part, NULL, 1000) != 0 || part <= 0) break;
                        got += part;
                    }
                    if (d && got == fi.size) { char nm[24]; snprintf(nm, sizeof(nm), "photo%d.jpg", natt + 1); ok = att_add(nm, d, got); }
                    else free(d);
                }
                if (!ok) show_message("That didn't work", "The camera gave no photo. Try again.", NULL, C_ORANGE, 1800);
                break;
            }
            int n = link_cam_frame(jpg, MAX, &num, NULL);
            if (n > 0)
            {
                jpeg_dec_io_t io = {.inbuf = jpg, .inbuf_len = n, .outbuf = pic};
                jpeg_dec_header_info_t hi;
                if (jpeg_dec_parse_header(dec, &io, &hi) == JPEG_ERR_OK && hi.width == SCREEN_W && hi.height == SCREEN_H) jpeg_dec_process(dec, &io);
                memcpy(lcd_framebuffer(), pic, SCREEN_W * SCREEN_H * 2);
                gfx_round_rect(40, 208, 240, 26, 13, HEX(0x000000));
                gfx_text_center(160, 213, "A or tap = take the photo   B = back", F_SMALL, HEX(0xFFFFFF));
                lcd_flush();
            }
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    if (dec) jpeg_dec_close(dec);
    if (pic) jpeg_free_align(pic);
    free(jpg);
    return ok;
}

// choose a file on the SD card
typedef struct { char name[128]; bool dir; } pick_t;
static int pick_cmp(const void *a, const void *b)
{
    const pick_t *x = a, *y = b;
    return x->dir != y->dir ? y->dir - x->dir : strcasecmp(x->name, y->name);
}
static bool pick_file(void)
{
    const int MAX = 300, ROWS = 8;
    if (!sd_mount()) { show_message("No SD card", "Send a file from your phone or PC instead:", "Add > From my phone or computer.", C_ORANGE, 3000); return false; }
    pick_t *l = heap_caps_malloc(MAX * sizeof(pick_t), MALLOC_CAP_SPIRAM);
    char dir[300] = "/sd";
    bool ok = false, leave = false;
    while (l && !leave)
    {
        int n = 0, sel = 0, top = 0;
        DIR *d = opendir(dir);
        struct dirent *e;
        while (d && (e = readdir(d)) && n < MAX)
            if (e->d_name[0] != '.') { strlcpy(l[n].name, e->d_name, sizeof(l[0].name)); l[n++].dir = e->d_type == DT_DIR; }
        if (d) closedir(d);
        qsort(l, n, sizeof(pick_t), pick_cmp);
        while (1)
        {
            if (sel < top) top = sel;
            if (sel >= top + ROWS) top = sel - ROWS + 1;
            gfx_clear(C_BG);
            draw_header(dir + 1, C_YELLOW);
            if (!n) gfx_text_center(160, 100, "Nothing in this folder", F_NORMAL, C_MUTED);
            for (int i = top; i < n && i < top + ROWS; i++)
            {
                int y = 28 + (i - top) * 24;
                if (i == sel) gfx_round_rect(6, y, SCREEN_W - 12, 23, 8, C_YELLOW);
                char t[136];
                snprintf(t, sizeof(t), "%s%s", l[i].name, l[i].dir ? "/" : "");
                gfx_text(16, y + 4, t, F_NORMAL, i == sel ? ON_YELLOW : l[i].dir ? C_ACCENT : C_TEXT, SCREEN_W - 32);
            }
            draw_footer("Pictures, texts, PDF, Word");
            lcd_flush();
            input_event_t ev;
            while ((ev = get_input()) == EV_NONE) vTaskDelay(pdMS_TO_TICKS(10));
            if (ev == EV_TAP && tap_y >= 28 && (tap_y - 28) / 24 < ROWS && top + (tap_y - 28) / 24 < n) { sel = top + (tap_y - 28) / 24; ev = EV_SELECT; }
            if (ev == EV_UP && n) { sel = (sel + n - 1) % n; snd_move(); }
            if (ev == EV_DOWN && n) { sel = (sel + 1) % n; snd_move(); }
            if (ev == EV_STOP)
            {
                snd_back();
                char *sl = strrchr(dir, '/');
                if (sl > dir) *sl = 0; else leave = true;
                break;
            }
            if ((ev == EV_SELECT || ev == EV_START) && n)
            {
                snd_select();
                char full[440];
                snprintf(full, sizeof(full), "%s/%s", dir, l[sel].name);
                if (l[sel].dir) { strlcpy(dir, full, sizeof(dir)); break; }
                struct stat st;
                if (stat(full, &st) || st.st_size == 0 || st.st_size > 8000000) { show_message("Too big", "A file for the AI can have 8 MB.", NULL, C_ORANGE, 1800); continue; }
                uint8_t *b = heap_caps_malloc(st.st_size, MALLOC_CAP_SPIRAM);
                FILE *f = b ? fopen(full, "rb") : NULL;
                int got = f ? fread(b, 1, st.st_size, f) : 0;
                if (f) fclose(f);
                if (got == st.st_size) ok = att_add(l[sel].name, b, got);
                else { free(b); show_message("Can't read it", l[sel].name, NULL, C_ORANGE, 1800); }
                leave = true;
                break;
            }
        }
    }
    free(l);
    return ok;
}

// ---------------------------------------------------------------- from the web page (tab "AI"): questions and files

static SemaphoreHandle_t web_mx;
static char *web_q;                                  // a question that waits
static brain_file_t web_f[ATT_MAX];
static volatile int web_nf;
bool webui_ai_file(const char *name, uint8_t *data, int len)     // (task of the web server)
{
    if (!web_mx || !brain_chat()) return false;
    xSemaphoreTake(web_mx, portMAX_DELAY);
    bool ok = web_nf < ATT_MAX;
    if (ok) { strlcpy(web_f[web_nf].name, name, sizeof(web_f[0].name)); web_f[web_nf].data = data; web_f[web_nf].len = len; web_nf++; }
    xSemaphoreGive(web_mx);
    return ok;
}
bool webui_ai_ask(const char *q)
{
    if (!web_mx || busy || web_q) return false;
    xSemaphoreTake(web_mx, portMAX_DELAY);
    web_q = strdup(q);
    xSemaphoreGive(web_mx);
    return true;
}
static char *web_last;                               // the last answer, for the page
static uint32_t web_n;
bool webui_ai_state(webui_ai_t *o)
{
    if (!web_mx) return false;
    o->brain = brain_chat();
    o->busy = busy || web_q;
    char *l = live_copy();
    xSemaphoreTake(web_mx, portMAX_DELAY);
    o->text = strdup(o->busy ? (l ? l : "") : web_last ? web_last : "");
    o->n = web_n;
    o->files = web_nf + natt;
    xSemaphoreGive(web_mx);
    free(l);
    return o->text != NULL;
}
static void web_answer(const char *t)
{
    xSemaphoreTake(web_mx, portMAX_DELAY);
    free(web_last);
    web_last = strdup(t);
    web_n++;
    xSemaphoreGive(web_mx);
}
static bool web_take(char *q, int len)               // files: into the question; true = there is a question too
{
    if (!web_q && !web_nf) return false;
    bool r = false;
    xSemaphoreTake(web_mx, portMAX_DELAY);
    for (int i = 0; i < web_nf; i++) att_add(web_f[i].name, web_f[i].data, web_f[i].len);
    web_nf = 0;
    if (web_q) { strlcpy(q, web_q, len); free(web_q); web_q = NULL; r = true; }
    xSemaphoreGive(web_mx);
    return r;
}

// ---------------------------------------------------------------- reading the answer out loud

static bool voice_on;
static volatile bool voice_stop, voice_busy;
static void voice_task(void *arg)
{
    int16_t *pcm = NULL, buf[512];
    int n = 0;
    for (int i = 0; i < 150 && !voice_stop && !(n = brain_voice(&pcm)); i++) vTaskDelay(pdMS_TO_TICKS(100));
    if (n && !voice_stop && sys_on(SYS_SOUND))
    {
        sfx_stream(22050);
        for (int i = 0; i < n && !voice_stop; i += 256)
        {
            for (int k = 0; k < 256; k++) buf[k * 2] = buf[k * 2 + 1] = i + k < n ? pcm[i + k] : 0;
            sfx_stream_write(buf, 256);
        }
        sfx_stream(0);
    }
    free(pcm);
    voice_busy = false;
    vTaskDelete(NULL);
}
static void voice_quiet(void)
{
    voice_stop = true;
    while (voice_busy) vTaskDelay(pdMS_TO_TICKS(10));
    voice_stop = false;
}
static void voice_say(const char *t)
{
    voice_quiet();
    int16_t *old = NULL;
    if (brain_voice(&old)) free(old);
    if (!voice_on || !brain_say(t)) return;
    voice_busy = true;
    if (xTaskCreatePinnedToCore(voice_task, "voice", 5120, NULL, 6, NULL, 1) != pdPASS) voice_busy = false;
}
static void voice_setting(bool save)
{
    nvs_handle_t h;
    uint8_t v = 1;
    if (nvs_open("brain", NVS_READWRITE, &h) != ESP_OK) return;
    if (save) { nvs_set_u8(h, "voice", voice_on); nvs_commit(h); }
    else { nvs_get_u8(h, "voice", &v); voice_on = v; }
    nvs_close(h);
}

static void add_menu(void)
{
    if (!use_brain())
    {
        if (brain_online()) show_message("LM Studio needs its key", "The window of the AI Brain on the", "computer tells you how.", C_ORANGE, 3500);
        else show_message("The computer does this", "Start \"Start AI Brain\" in the folder", "esp\\brain on your computer.", C_ORANGE, 3500);
        return;
    }
    static const char *const M[] = {"Take a photo", "A file of the SD card", "From my phone or computer", "Take the files away"};
    int c = choose("SHOW ME...", M, natt ? 4 : 3, 0);
    if (c == 0) take_photo();
    else if (c == 1) pick_file();
    else if (c == 2)
    {
        char u[64];
        snprintf(u, sizeof(u), "Open http://%s and choose \"AI\".", net_ip());
        show_message("On your phone or PC", u, "(the same WiFi; the code is in the app Remote)", C_ACCENT, 6000);
    }
    else if (c == 3) att_clear();
}

static void more_menu(void)
{
    const char *m[] = {"New chat", voice_on ? "Read answers out loud: ON" : "Read answers out loud: OFF", "Forget the computer (AI Brain)"};
    int c = choose("MORE", m, 3, 0);
    if (c == 0) { clear_chat(); att_clear(); tune_hello(); }
    else if (c == 1) { voice_on = !voice_on; voice_setting(true); }
    else if (c == 2) { brain_forget(); show_message("OK", "The next computer that runs the AI Brain", "will be remembered.", C_GREEN, 2500); }
}

void ai_app(void)
{
    load_key();   // no key = the free AI
    live_mx = xSemaphoreCreateMutex();
    web_mx = xSemaphoreCreateMutex();
    voice_setting(false);
    brain_start();
    int focus = 0, scroll = 0;
    bool stick_bottom = true;
    char q[MAX_Q + 1];
    while (1)
    {
        if (!net_connected() && !need_wifi()) exit_to_bootmenu();
        int max_scroll = chat_height() - (CHAT_BOTTOM - CHAT_TOP);
        if (max_scroll < 0) max_scroll = 0;
        if (stick_bottom || scroll > max_scroll) scroll = max_scroll;
        draw_chat(scroll, false, NULL);
        draw_bar(focus, scroll, max_scroll);
        lcd_flush();

        // a key, a tap, or something from the web page
        input_event_t ev;
        bool was_online = brain_chat(), was_here = brain_online(), send = false;
        int had = natt;
        char st0[64], st1[64];
        brain_status(st0, sizeof(st0));
        while ((ev = get_input()) == EV_NONE && !(send = web_take(q, sizeof(q))) && natt == had && brain_chat() == was_online && brain_online() == was_here)
        {
            brain_status(st1, sizeof(st1));
            if (strcmp(st0, st1)) break;
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        if (ev == EV_NONE && !send) continue;
        if (!send)
        {
            if (ev == EV_STOP) { voice_quiet(); snd_back(); vTaskDelay(pdMS_TO_TICKS(60)); exit_to_bootmenu(); }
            if (ev == EV_LEFT) { focus = (focus + BTN_N - 1) % BTN_N; snd_move(); continue; }
            if (ev == EV_RIGHT) { focus = (focus + 1) % BTN_N; snd_move(); continue; }
            if (ev == EV_UP) { scroll -= LINE_H * 2; if (scroll < 0) scroll = 0; stick_bottom = false; continue; }
            if (ev == EV_DOWN) { scroll += LINE_H * 2; stick_bottom = scroll >= max_scroll; continue; }
            if (ev == EV_TAP)
            {
                if (tap_y < CHAT_BOTTOM) { voice_quiet(); continue; }
                focus = tap_x / 80 < BTN_N ? tap_x / 80 : BTN_N - 1;
                ev = EV_SELECT;
            }
            if (ev != EV_SELECT && ev != EV_START) continue;
            voice_quiet();
            snd_select();
            q[0] = 0;
            if (focus == BTN_ASK)
                send = keyboard_input("ASK SPARKY", "Type your question, # = send", q, MAX_Q, natt ? "what about it? (empty = tell me)" : "type your question...", false) && (q[0] || natt);
            else if (focus == BTN_IDEAS) send = ideas(q, sizeof(q)) && q[0];
            else if (focus == BTN_ADD) { add_menu(); if (natt > had) focus = BTN_ASK; }
            else more_menu();
        }
        if (!send) continue;
        if (!q[0]) strlcpy(q, "Tell me about this.", sizeof(q));

        if (task_running)
        {
            show_message("One moment...", "I'm still finishing my last answer.", NULL, C_ORANGE, 1500);
            continue;
        }
        // ask!
        if (natt && use_brain())                     // (the names of the files are part of the question)
        {
            char full[MAX_Q + 300] = "";
            for (int i = 0; i < natt; i++) { strlcat(full, "[", sizeof(full)); strlcat(full, att[i].name, sizeof(full)); strlcat(full, "] ", sizeof(full)); }
            strlcat(full, q, sizeof(full));
            add_msg(true, full);
        }
        else add_msg(true, q);
        stick_bottom = true;
        // the free AI wants 45 seconds between questions: count down (B = cancel)
        bool gave_up = false;
        while (!use_brain() && use_free() && now_ms() - free_last_ms < FREE_GAP_MS)
        {
            char line[48];
            int left = (int)((FREE_GAP_MS - (now_ms() - free_last_ms) + 999) / 1000);
            snprintf(line, sizeof(line), "Free AI break... %d s", left);
            int ms = chat_height() + 34 - (CHAT_BOTTOM - CHAT_TOP);
            draw_chat(ms > 0 ? ms : 0, true, line);
            draw_bar(-1, 0, 0);
            lcd_flush();
            for (int i = 0; i < 10 && !gave_up; i++)
            {
                if (get_input() == EV_STOP) gave_up = true;
                vTaskDelay(pdMS_TO_TICKS(10));
            }
            if (gave_up) break;
        }
        if (gave_up) { free(msgs[--nmsg].text); snd_back(); continue; }
        busy = true;
        task_running = true;
        orphan = false;
        answer = NULL;
        sfx_tone(1200, 20);
        sfx_tone(1600, 30);
        xTaskCreatePinnedToCore(ask_task, "ask", 12 * 1024, NULL, 5, NULL, 0);
        int64_t start = now_ms();
        bool cancelled = false;
        while (busy)
        {
            int ms = chat_height() + 34 - (CHAT_BOTTOM - CHAT_TOP);
            char bs[64];
            draw_chat(ms > 0 ? ms : 0, true, brain_status(bs, sizeof(bs)) ? bs : thinking_line((int)((now_ms() - start) / 2500)));
            draw_bar(-1, 0, 0);
            lcd_flush();
            for (int i = 0; i < 6; i++)
            {
                if (get_input() == EV_STOP) cancelled = true;
                vTaskDelay(pdMS_TO_TICKS(10));
            }
            if (cancelled) break;
        }
        if (cancelled)
        {
            // the answer still arrives in the background; it is thrown away
            orphan = true;
            if (!task_running && answer) { free(answer); answer = NULL; }
            free(msgs[--nmsg].text);
            snd_back();
            continue;
        }
        if (answer_is_error)
        {
            // errors are shown, but not remembered as part of the chat
            free(msgs[--nmsg].text);
            web_answer(answer);
            tune_wrong();
            show_message("Oops!", "Sparky couldn't answer", answer, C_ORANGE, 3500);
            free(answer);
            continue;
        }
        add_msg(false, answer);
        web_answer(answer);
        att_clear();
        voice_say(answer);
        free(answer);
        sfx_play((const int[]){880, 50, 1175, 70, 0});
    }
}
