// AI Assistant "Sparky": a chat over WiFi.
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

static const char *TAG = "ai";
#define DEFAULT_MODEL "claude-opus-5-5"
#define MAX_MSGS 12          // remembers the last 6 questions + answers
#define MAX_Q 200            // longest question you can type
#define LINE_H 17
#define FREE_URL "https://text.pollinations.ai/"
#define FREE_GAP_MS 46000    // the free AI allows one question every 45 seconds
static int64_t free_last_ms = -FREE_GAP_MS;
static bool use_free(void);
#define CHAT_TOP 26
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

static char *build_request(void)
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
    static char system[1200];
    snprintf(system, sizeof(system),
             "You are Sparky, a friendly AI helper living inside a homemade ESP32 gadget with a tiny 320x240 screen "
             "and a joystick, built by a young student who lives in %s. "
             "Answer in the same language the user writes in (often English, Dutch or French). "
             "Keep every answer short - at most about 70 words - because the screen is tiny and the user types with a joystick. "
             "Write plain text only: no markdown, no lists with symbols, no tables. You may add one or two fitting emoji. "
             "Be kind, encouraging and a little funny, and keep everything suitable for kids. "
             "For homework, explain simply with an example instead of only giving the answer. "
             "For French words, give the word with le/la/l' and a short example sentence. %s",
             c->name, now);

    cJSON *root = cJSON_CreateObject();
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

static void ask_task(void *arg)
{
    char *body = build_request();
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
        gfx_text(20, 150, "Click Ask to type, or pick one of my Ideas.", F_SMALL, C_YELLOW, 0);
        if (use_free()) gfx_text(20, 170, "Free AI: one question every 45 seconds.", F_SMALL, C_DIM, 0);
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
    if (thinking)
    {
        gfx_round_rect(8, y, 200, 26, 10, C_CARD);
        draw_spinner(24, y + 13, 7, C_ACCENT);
        gfx_text(40, y + 6, think_line, F_SMALL, C_MUTED, 164);
    }
}

static void draw_bar(int focus, int scroll, int max_scroll)
{
    // header on top of the chat
    draw_header(use_free() ? "SPARKY  -  free AI" : "SPARKY  -  Claude", C_ACCENT);
    if (max_scroll > 0)
    {
        int track = CHAT_BOTTOM - CHAT_TOP - 8, bh = track * (CHAT_BOTTOM - CHAT_TOP) / (CHAT_BOTTOM - CHAT_TOP + max_scroll);
        if (bh < 12) bh = 12;
        gfx_round_rect(SCREEN_W - 4, CHAT_TOP + 4, 3, track, 1, C_LINE);
        gfx_round_rect(SCREEN_W - 4, CHAT_TOP + 4 + (track - bh) * scroll / max_scroll, 3, bh, 1, C_ACCENT);
    }
    gfx_rect(0, CHAT_BOTTOM, SCREEN_W, SCREEN_H - CHAT_BOTTOM, C_HEADER);
    static const char *labels[3] = {"Ask", "Ideas", "New chat"};
    int x = 6;
    for (int i = 0; i < 3; i++)
    {
        int w = i == 0 ? 100 : i == 1 ? 90 : 110;
        bool hl = i == focus;
        gfx_round_rect(x, CHAT_BOTTOM + 4, w, 22, 8, hl ? C_ACCENT : C_CARD2);
        gfx_text_center(x + w / 2, CHAT_BOTTOM + 7, labels[i], F_BOLD_S, hl ? C_SEL_TEXT : C_TEXT);
        x += w + 6;
    }
    gfx_text_center(SCREEN_W / 2, SCREEN_H - 13, "Up/Down: scroll   Left/Right: choose   C: back", F_SMALL, C_DIM);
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
            gfx_text(16, y + 3, items[i], F_NORMAL, hl ? C_SEL_TEXT : C_TEXT, 0);
        }
        draw_footer("Click: ask Sparky   C: back");
        lcd_flush();
        input_event_t ev;
        while ((ev = get_input()) == EV_NONE) vTaskDelay(pdMS_TO_TICKS(10));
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

void ai_app(void)
{
    load_key();   // no key = the free AI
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

        input_event_t ev;
        while ((ev = get_input()) == EV_NONE) vTaskDelay(pdMS_TO_TICKS(10));
        if (ev == EV_STOP) { snd_back(); vTaskDelay(pdMS_TO_TICKS(60)); exit_to_bootmenu(); }
        if (ev == EV_LEFT) { focus = (focus + 2) % 3; snd_move(); continue; }
        if (ev == EV_RIGHT) { focus = (focus + 1) % 3; snd_move(); continue; }
        if (ev == EV_UP) { scroll -= LINE_H * 2; if (scroll < 0) scroll = 0; stick_bottom = false; continue; }
        if (ev == EV_DOWN) { scroll += LINE_H * 2; stick_bottom = scroll >= max_scroll; continue; }
        if (ev != EV_SELECT && ev != EV_START) continue;
        snd_select();

        bool send = false;
        q[0] = 0;
        if (focus == 0) send = keyboard_input("ASK SPARKY", "Type your question, MENU = send", q, MAX_Q, "type your question...", false) && q[0];
        else if (focus == 1) send = ideas(q, sizeof(q)) && q[0];
        else
        {
            clear_chat();
            tune_hello();
            continue;
        }
        if (!send) continue;

        if (task_running)
        {
            show_message("One moment...", "I'm still finishing my last answer.", NULL, C_ORANGE, 1500);
            continue;
        }
        // ask!
        add_msg(true, q);
        stick_bottom = true;
        // the free AI wants 45 seconds between questions: count down (B = cancel)
        bool gave_up = false;
        while (use_free() && now_ms() - free_last_ms < FREE_GAP_MS)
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
            draw_chat(ms > 0 ? ms : 0, true, thinking_line((int)((now_ms() - start) / 2500)));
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
            tune_wrong();
            show_message("Oops!", "Sparky couldn't answer", answer, C_ORANGE, 3500);
            free(answer);
            continue;
        }
        add_msg(false, answer);
        free(answer);
        sfx_play((const int[]){880, 50, 1175, 70, 0});
    }
}
