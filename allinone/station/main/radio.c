// Internet radio: choose a country, then a station. The list of stations comes from radio-browser.info (free, made by
// people who love radio). The music is MP3: it waits in a big buffer, so a hiccup of the WiFi is not heard.
//   keys 1..9 = your favorites   D = heart (favorite)   A = play / pause   C = next station   B = back
#include "station.h"
#include "sfx.h"
#include "syscfg.h"
#include "flags.h"
#include "pad.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <errno.h>
#include <sys/socket.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_tls.h"
#include "esp_crt_bundle.h"
#include "cJSON.h"
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_NO_SIMD
#include "minimp3.h"

static const char *TAG = "radio";
#define PINK HEX(0xFF5C93)

typedef struct { char name[52], url[220], tags[44], cc[3]; short kbps; } st_t;
typedef struct { char name[34], cc[3]; int n; } land_t;

// ------------------------------------------------------------------ the player
// net task: the stream -> ring buffer.   sound task: ring buffer -> MP3 decoder -> speaker

#define RING (512 * 1024)
enum { R_STOP, R_CONNECT, R_BUFFER, R_PLAY, R_ERROR };
static uint8_t *ring;
static volatile uint32_t r_in, r_out;          // (they only count up)
static volatile int state, gen;                // gen goes up with every new station
static volatile bool paused, decoder_reset;
static volatile int level, in_rate;
static st_t playing;
static char song[100], err[40];
static SemaphoreHandle_t song_lock;

static uint32_t ring_fill(void) { return r_in - r_out; }

// text from a station: UTF-8, or the old European letters (then every letter gets converted)
static void to_utf8(char *out, int len, const char *in)
{
    bool utf = true;
    for (const uint8_t *p = (const uint8_t *)in; *p && utf; p++)
    {
        int n = *p < 0x80 ? 0 : (*p & 0xE0) == 0xC0 ? 1 : (*p & 0xF0) == 0xE0 ? 2 : (*p & 0xF8) == 0xF0 ? 3 : -1;
        if (n < 0) utf = false;
        while (utf && n-- > 0) if ((p[1] & 0xC0) != 0x80) utf = false; else p++;
    }
    int o = 0;
    for (const uint8_t *p = (const uint8_t *)in; *p && o < len - 3; p++)
    {
        if (utf || *p < 0x80) out[o++] = *p;
        else { out[o++] = 0xC0 | *p >> 6; out[o++] = 0x80 | (*p & 0x3F); }
    }
    out[o] = 0;
}

static void set_song(const char *meta)          // StreamTitle='Queen - Radio Ga Ga';StreamUrl='';
{
    const char *a = strstr(meta, "StreamTitle='");
    if (!a) return;
    a += 13;
    const char *e = strstr(a, "';");
    char t[100];
    int n = e ? (int)(e - a) : (int)strlen(a);
    if (n > 99) n = 99;
    memcpy(t, a, n);
    t[n] = 0;
    xSemaphoreTake(song_lock, portMAX_DELAY);
    to_utf8(song, sizeof(song), t);
    xSemaphoreGive(song_lock);
}

// "the next byte of the answer", with the "chunked" packing taken off
typedef struct { esp_tls_t *t; uint8_t buf[2048]; int n, at; bool chunked; int chunk; int my; } in_t;
static int raw(in_t *s)
{
    if (s->at < s->n) return s->buf[s->at++];
    int quiet = 0;
    while (s->my == gen)
    {
        int r = esp_tls_conn_read(s->t, s->buf, sizeof(s->buf));
        if (r > 0) { s->n = r; s->at = 1; return s->buf[0]; }
        bool wait = r == ESP_TLS_ERR_SSL_WANT_READ || r == ESP_TLS_ERR_SSL_WANT_WRITE || r == ESP_TLS_ERR_SSL_TIMEOUT ||
                    (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
        if (!wait || ++quiet > 12) return -1;                    // (every try waits up to a second: see SO_RCVTIMEO)
        vTaskDelay(1);
    }
    return -1;
}
static int line_in(in_t *s, char *o, int len)
{
    int n = 0, c;
    while ((c = raw(s)) >= 0 && c != '\n') if (c != '\r' && n < len - 1) o[n++] = c;
    o[n] = 0;
    return c < 0 ? -1 : n;
}
static int body(in_t *s)
{
    if (s->chunked)
    {
        if (!s->chunk)
        {
            char l[24];
            int n = line_in(s, l, sizeof(l));
            if (n == 0) n = line_in(s, l, sizeof(l));            // (the empty line after the last piece)
            if (n <= 0 || (s->chunk = strtol(l, NULL, 16)) <= 0) return -1;
        }
        s->chunk--;
    }
    return raw(s);
}

static void ring_put(int c, int my)
{
    while (ring_fill() >= RING - 4 && my == gen) vTaskDelay(pdMS_TO_TICKS(20));
    ring[r_in % RING] = c;
    r_in++;
}

// one connection. true = it played a while (then: simply connect again)
static bool stream_once(const char *first_url, int my)
{
    static EXT_RAM_BSS_ATTR char url[400], l[700];
    strlcpy(url, first_url, sizeof(url));
    in_t *s = heap_caps_calloc(1, sizeof(in_t), MALLOC_CAP_SPIRAM);
    bool played = false;
    for (int hop = 0; hop < 6 && s && my == gen; hop++)
    {
        bool tls = !strncasecmp(url, "https://", 8);
        const char *h = strstr(url, "://");
        if (!h) break;
        h += 3;
        char host[130];
        int hn = strcspn(h, "/?");
        snprintf(host, sizeof(host), "%.*s", hn, h);
        char *colon = strrchr(host, ':');
        int port = colon ? atoi(colon + 1) : tls ? 443 : 80;
        int name_len = colon ? (int)(colon - host) : (int)strlen(host);
        const char *path = h + hn;
        esp_tls_cfg_t c = {.timeout_ms = 10000, .is_plain_tcp = !tls};
        if (tls) c.crt_bundle_attach = esp_crt_bundle_attach;
        memset(s, 0, sizeof(*s));
        s->my = my;
        s->t = esp_tls_init();
        if (esp_tls_conn_new_sync(host, name_len, port, &c, s->t) != 1)
        {
            strlcpy(err, "The station doesn't answer", sizeof(err));
            esp_tls_conn_destroy(s->t);
            break;
        }
        int sock = -1;
        struct timeval tv = {.tv_sec = 1};
        if (esp_tls_get_conn_sockfd(s->t, &sock) == ESP_OK) setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        int n = snprintf(l, sizeof(l), "GET %s%s HTTP/1.0\r\nHost: %s\r\nUser-Agent: esp-allinone/1.0\r\nIcy-MetaData: 1\r\nAccept: */*\r\nConnection: close\r\n\r\n",
                         *path == '/' ? "" : "/", path, host);
        for (int at = 0; at < n;) { int w = esp_tls_conn_write(s->t, l + at, n - at); if (w <= 0) break; at += w; }
        int status = 0, metaint = 0;
        bool plist = false, moved = false;
        while ((n = line_in(s, l, sizeof(l))) > 0)
        {
            if (!status) { char *sp = strchr(l, ' '); status = sp ? atoi(sp + 1) : -1; continue; }   // "HTTP/1.0 200 OK" or "ICY 200 OK"
            char *v = strchr(l, ':');
            if (!v) continue;
            *v++ = 0;
            while (*v == ' ') v++;
            if (!strcasecmp(l, "location") && status >= 300 && status < 400)
            {
                if (*v == '/') { char t[400]; snprintf(t, sizeof(t), "%s://%s%s", tls ? "https" : "http", host, v); strlcpy(url, t, sizeof(url)); }
                else strlcpy(url, v, sizeof(url));
                moved = true;
            }
            else if (!strcasecmp(l, "icy-metaint")) metaint = atoi(v);
            else if (!strcasecmp(l, "transfer-encoding")) s->chunked = !strncasecmp(v, "chunked", 7);
            else if (!strcasecmp(l, "content-type")) plist = strstr(v, "mpegurl") || strstr(v, "mpegURL") || strstr(v, "scpls");
        }
        if (moved) { esp_tls_conn_destroy(s->t); continue; }
        if (status == 200 && plist)                              // a play list: the first address in it
        {
            s->chunked = false;
            while (line_in(s, l, sizeof(l)) >= 0)
            {
                char *u = strstr(l, "http");
                if (u && l[0] != '#') { strlcpy(url, u, sizeof(url)); moved = true; break; }
            }
            esp_tls_conn_destroy(s->t);
            if (moved) continue;
            strlcpy(err, "Nothing to play here", sizeof(err));
            break;
        }
        if (status != 200)
        {
            ESP_LOGW(TAG, "answer %d", status);
            if (status == 404) strlcpy(err, "This station moved away", sizeof(err));
            else snprintf(err, sizeof(err), "The station says no (%d)", status);
            esp_tls_conn_destroy(s->t);
            break;
        }
        ESP_LOGI(TAG, "stream open, song names every %d bytes%s", metaint, s->chunked ? ", chunked" : "");
        uint32_t start = r_in;
        int left = metaint, b;
        while (my == gen && (b = body(s)) >= 0)
        {
            ring_put(b, my);
            if (metaint && !--left)
            {
                int ml = body(s) * 16;
                char *m = ml > 0 ? malloc(ml + 1) : NULL;
                for (int i = 0; i < ml; i++) { b = body(s); if (m) m[i] = b; }
                if (m) { m[ml] = 0; set_song(m); free(m); }
                left = metaint;
            }
        }
        played = r_in - start > 60000;
        if (!played) strlcpy(err, "The station stopped", sizeof(err));
        esp_tls_conn_destroy(s->t);
        break;
    }
    free(s);
    return played;
}

static void radio_net_task(void *arg)
{
    int done = 0;
    while (1)
    {
        if (done == gen || state == R_STOP) { vTaskDelay(pdMS_TO_TICKS(30)); continue; }
        int my = done = gen, bad = 0;
        static char url[220];
        strlcpy(url, playing.url, sizeof(url));
        while (my == gen && bad < 3)
        {
            if (stream_once(url, my)) bad = 0;
            else bad++;
            if (my == gen) vTaskDelay(pdMS_TO_TICKS(600));
        }
        if (my == gen) state = R_ERROR;
    }
}

static void radio_sound_task(void *arg)
{
    static EXT_RAM_BSS_ATTR mp3dec_t dec;
    static EXT_RAM_BSS_ATTR uint8_t lin[8192];
    static EXT_RAM_BSS_ATTR int16_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME * 2];
    int have = 0;
    mp3dec_init(&dec);
    while (1)
    {
        if (decoder_reset) { have = 0; mp3dec_init(&dec); r_out = r_in; level = 0; decoder_reset = false; }
        if (state == R_STOP || state == R_ERROR || paused)
        {
            if (paused && ring_fill() > RING - 40000) r_out += 20000;   // paused for long: skip, it's live radio
            level = 0;
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        if (state == R_CONNECT || state == R_BUFFER)
        {
            uint32_t want = (playing.kbps > 20 ? playing.kbps : 128) * 125 * 2;    // two seconds of music in store, then go
            if (want > 90000) want = 90000;
            if (ring_fill() > 2000) state = R_BUFFER;
            if (ring_fill() < want) { vTaskDelay(pdMS_TO_TICKS(20)); continue; }
            state = R_PLAY;
        }
        while (have < (int)sizeof(lin) && ring_fill()) { lin[have++] = ring[r_out % RING]; r_out++; }
        if (have < 1500) { state = R_BUFFER; level = 0; continue; }                // ran dry: collect some first
        mp3dec_frame_info_t fi;
        int n = mp3dec_decode_frame(&dec, lin, have, pcm, &fi);
        if (fi.frame_bytes <= 0) { have = 0; continue; }
        have -= fi.frame_bytes;
        memmove(lin, lin + fi.frame_bytes, have);
        if (n <= 0) continue;
        if (fi.channels == 1) for (int i = n - 1; i >= 0; i--) pcm[i * 2] = pcm[i * 2 + 1] = pcm[i];
        int pk = 0, vol = sys_on(SYS_SOUND) ? (int)(256 * sys_volume_gain()) : 0;
        for (int i = 0; i < n * 2; i++)
        {
            int v = pcm[i], a = v < 0 ? -v : v;
            if (a > pk) pk = a;
            pcm[i] = v * vol >> 8;
        }
        level = pk / 328;
        if (fi.hz != in_rate) { in_rate = fi.hz; sfx_stream(fi.hz); ESP_LOGI(TAG, "%d Hz, %d channels, %d kbit/s", fi.hz, fi.channels, fi.bitrate_kbps); }
        playing.kbps = fi.bitrate_kbps;
        sfx_stream_write(pcm, n);
    }
}

static void radio_play(const st_t *s)
{
    st_t want = *s;                              // (it may point into 'playing')
    state = R_STOP;
    gen++;                                       // the old stream stops
    vTaskDelay(pdMS_TO_TICKS(40));
    playing = want;
    xSemaphoreTake(song_lock, portMAX_DELAY);
    song[0] = 0;
    xSemaphoreGive(song_lock);
    err[0] = 0;
    paused = false;
    decoder_reset = true;
    while (decoder_reset) vTaskDelay(1);
    gen++;
    state = R_CONNECT;
    ESP_LOGI(TAG, "play: %s", want.name);
}
static void radio_stop(void)
{
    gen++;
    state = R_STOP;
    vTaskDelay(pdMS_TO_TICKS(80));
    sfx_stream(0);
    in_rate = 0;
}

// ------------------------------------------------------------------ favorites: /flash/radio.txt

#define FAVS 18
static st_t *favs;
static int fav_n;
static char last_cc[3] = "";
#define FAV_FILE "/flash/radio.txt"

static void favs_save(void)
{
    FILE *f = fopen(FAV_FILE, "w");
    if (!f) return;
    fprintf(f, "volume\t%d\t%s\n", sys_volume(), last_cc);
    for (int i = 0; i < fav_n; i++) fprintf(f, "%s\t%s\t%s\t%d\t%s\n", favs[i].name, favs[i].url, favs[i].cc, favs[i].kbps, favs[i].tags);
    fclose(f);
}

static void favs_load(void)
{
    FILE *f = fopen(FAV_FILE, "r");
    if (!f) return;
    static EXT_RAM_BSS_ATTR char l[400];
    while (fgets(l, sizeof(l), f) && fav_n < FAVS)
    {
        l[strcspn(l, "\r\n")] = 0;
        char *p = l, *c[5] = {0};
        for (int i = 0; i < 5 && p; i++) c[i] = strsep(&p, "\t");
        if (!c[1]) continue;
        if (!strcmp(c[0], "volume")) { if (c[2]) strlcpy(last_cc, c[2], 3); continue; }
        st_t *s = &favs[fav_n++];
        memset(s, 0, sizeof(*s));
        strlcpy(s->name, c[0], sizeof(s->name));
        strlcpy(s->url, c[1], sizeof(s->url));
        if (c[2]) strlcpy(s->cc, c[2], 3);
        if (c[3]) s->kbps = atoi(c[3]);
        if (c[4]) strlcpy(s->tags, c[4], sizeof(s->tags));
    }
    fclose(f);
}

static int fav_find(const char *url) { for (int i = 0; i < fav_n; i++) if (!strcmp(favs[i].url, url)) return i; return -1; }
static void fav_toggle(const st_t *s)
{
    int i = fav_find(s->url);
    if (i >= 0) { memmove(&favs[i], &favs[i + 1], (--fav_n - i) * sizeof(st_t)); toast("Not a favorite any more"); }
    else if (fav_n == FAVS) toast("That's 18 favorites: remove one first");
    else
    {
        char t[48];
        favs[fav_n++] = *s;
        if (fav_n <= 9) snprintf(t, sizeof(t), "Favorite! Key %d plays it", fav_n);
        else strcpy(t, "Favorite!");
        toast(t);
    }
    favs_save();
}

// ------------------------------------------------------------------ the lists from radio-browser.info

static land_t *lands;
static int land_n;
static st_t *list;                               // the stations of the chosen country
static int list_n;
static bool list_more;
#define LIST_MAX 400
#define PAGE_N 100

static char *rb_fetch(const char *path, int cap)
{
    static const char *const srv[3] = {"de1", "de2", "all"};     // the directory has several servers: try the next one
    static int good;
    for (int i = 0; i < 3; i++)
    {
        static char url[400];
        snprintf(url, sizeof(url), "http://%s.api.radio-browser.info/json/%s", srv[(good + i) % 3], path);
        char *b = net_fetch(url, cap);
        if (b) { good = (good + i) % 3; return b; }
    }
    return NULL;
}

static void land_name(land_t *l, const char *n)
{
    static const char *const fix[][2] = {
        {"US", "United States"}, {"GB", "United Kingdom"}, {"RU", "Russia"}, {"KR", "South Korea"}, {"KP", "North Korea"}, {"VE", "Venezuela"},
        {"MD", "Moldova"}, {"TZ", "Tanzania"}, {"MK", "North Macedonia"}, {"CD", "Congo (Kinshasa)"}, {"CG", "Congo (Brazzaville)"}, {"LA", "Laos"},
        {"VA", "Vatican"}, {"SH", "Saint Helena"}, {"FK", "Falkland Islands"}, {"BO", "Bolivia"}, {"IR", "Iran"}, {"SY", "Syria"}, {"TW", "Taiwan"},
        {"BN", "Brunei"}, {"FM", "Micronesia"}, {"TR", "Turkey"}, {"VC", "Saint Vincent"}, {"UM", "US Minor Islands"}, {"IO", "Indian Ocean Territory"}};
    for (int i = 0; i < (int)(sizeof(fix) / sizeof(fix[0])); i++) if (!strcmp(fix[i][0], l->cc)) n = fix[i][1];
    if (!strncmp(n, "The ", 4)) n += 4;
    strlcpy(l->name, n, sizeof(l->name));
}

static bool load_lands(void)
{
    char *b = rb_fetch("countries?hidebroken=true&order=stationcount&reverse=true", 40000);
    cJSON *root = b ? cJSON_Parse(b) : NULL, *it;
    free(b);
    land_n = 0;
    cJSON_ArrayForEach(it, root)
    {
        cJSON *n = cJSON_GetObjectItem(it, "name"), *c = cJSON_GetObjectItem(it, "iso_3166_1"), *k = cJSON_GetObjectItem(it, "stationcount");
        if (land_n == 250 || !cJSON_IsString(n) || !cJSON_IsString(c) || strlen(c->valuestring) != 2 || !cJSON_IsNumber(k)) continue;
        land_t *l = &lands[land_n++];
        strlcpy(l->cc, c->valuestring, 3);
        land_name(l, n->valuestring);
        l->n = k->valueint;
    }
    cJSON_Delete(root);
    return land_n > 0;
}

static int load_stations(const char *filter, bool more)
{
    static char path[300];
    static int offset;
    if (!more) list_n = offset = 0;
    snprintf(path, sizeof(path), "stations/search?%s&codec=MP3&hidebroken=true&order=clickcount&reverse=true&limit=%d&offset=%d", filter, PAGE_N, offset);
    char *b = rb_fetch(path, 512 * 1024);
    cJSON *root = b ? cJSON_Parse(b) : NULL, *it;
    free(b);
    if (!root) return -1;
    int got = 0, before = list_n;
    cJSON_ArrayForEach(it, root)
    {
        got++;
        cJSON *n = cJSON_GetObjectItem(it, "name"), *u = cJSON_GetObjectItem(it, "url_resolved"), *t = cJSON_GetObjectItem(it, "tags"),
              *c = cJSON_GetObjectItem(it, "countrycode"), *k = cJSON_GetObjectItem(it, "bitrate"), *hls = cJSON_GetObjectItem(it, "hls");
        if (list_n >= LIST_MAX || !cJSON_IsString(n) || !cJSON_IsString(u) || strncmp(u->valuestring, "http", 4) || strlen(u->valuestring) >= sizeof(list[0].url)) continue;
        if (cJSON_IsNumber(hls) && hls->valueint) continue;
        st_t *s = &list[list_n];
        memset(s, 0, sizeof(*s));
        const char *nm = n->valuestring;
        while (*nm == ' ' || *nm == '\t' || *nm == '\n' || *nm == '\r') nm++;
        strlcpy(s->name, *nm ? nm : "(no name)", sizeof(s->name));
        for (char *p = s->name; *p; p++) if (*p == '\t' || *p == '\n' || *p == '\r') *p = ' ';
        strlcpy(s->url, u->valuestring, sizeof(s->url));
        if (cJSON_IsString(c)) strlcpy(s->cc, c->valuestring, 3);
        s->kbps = cJSON_IsNumber(k) ? k->valueint : 0;
        if (cJSON_IsString(t))                                   // "pop,rock,80s" -> "pop, rock, 80s"
        {
            int o = 0;
            const char *p = t->valuestring;
            for (; *p && o < (int)sizeof(s->tags) - 3; p++) { s->tags[o++] = *p < 32 && *p > 0 ? ' ' : *p; if (*p == ',' && p[1] != ' ') s->tags[o++] = ' '; }
            s->tags[o] = 0;
            char *cut = *p ? strrchr(s->tags, ',') : NULL;       // (no half words at the end)
            if (cut) *cut = 0;
        }
        bool twice = false;
        for (int i = before > 40 ? before - 40 : 0; i < list_n; i++) if (!strcmp(list[i].url, s->url)) twice = true;
        if (!twice) list_n++;
    }
    cJSON_Delete(root);
    offset += got;
    list_more = got == PAGE_N && list_n < LIST_MAX;
    return list_n;
}

// ------------------------------------------------------------------ the screens

static void loading(const char *title, const char *what)
{
    gfx_clear(C_BG);
    draw_header(title, PINK);
    gfx_rect(SCREEN_W / 2 - 1, 92, 3, 26, PINK);                 // an antenna that sends
    gfx_circle(SCREEN_W / 2, 91, 4, PINK);
    for (int r = 1; r <= 2; r++)
    {
        gfx_arc(SCREEN_W / 2, 91, 6 + r * 6, 2, 55, 125, PINK);
        gfx_arc(SCREEN_W / 2, 91, 6 + r * 6, 2, -125, -55, PINK);
    }
    gfx_text_center(SCREEN_W / 2, 142, what, F_NORMAL, C_MUTED);
    lcd_flush();
}

static void heart(int cx, int cy, uint16_t c)
{
    gfx_circle(cx - 3, cy - 2, 4, c);
    gfx_circle(cx + 3, cy - 2, 4, c);
    gfx_triangle(cx - 7, cy, cx + 7, cy, cx, cy + 7, c);
}

static void change_volume(int d)
{
    sys_volume_set(sys_volume() + d);        // (the volume of the whole device)
}

static void bars(int x, int y, int h, int n, uint16_t c)         // dancing bars (from the loudness)
{
    int t = (int)(now_ms() / 70);
    for (int i = 0; i < n; i++)
    {
        int v = state == R_PLAY && !paused ? level * (40 + ((i * 37 + t * (13 + i % 5)) % 60)) / 100 * h / 100 : 0;
        if (v < 2) v = 2;
        if (v > h) v = h;
        gfx_round_rect(x + i * 7, y + h - v, 5, v, 2, c);
    }
}

// what plays now, at the bottom of the lists
static void mini_bar(void)
{
    if (state == R_STOP) return;
    gfx_rect(0, 203, SCREEN_W, 21, C_CARD2);
    bars(6, 206, 14, 3, PINK);
    char t[160];
    xSemaphoreTake(song_lock, portMAX_DELAY);
    snprintf(t, sizeof(t), "%s%s%s", playing.name, song[0] ? "  -  " : "", song);
    xSemaphoreGive(song_lock);
    gfx_text(32, 206, state == R_ERROR ? err : t, F_SMALL, C_WHITE, SCREEN_W - 40);
}

static const char *state_text(void)
{
    return state == R_ERROR ? err : paused ? "Paused" : state == R_CONNECT ? "Tuning in..." : state == R_BUFFER ? "Filling the buffer..." : "On air";
}

static void song_line(int y, const char *t, const font_t *f, uint16_t c)
{
    int w = gfx_text_width(t, f);
    if (w <= SCREEN_W - 20) { gfx_text_center(SCREEN_W / 2, y, t, f, c); return; }
    // too long: it slides from right to left, waits a moment at both ends
    int over = w - (SCREEN_W - 20), p = (int)(now_ms() / 30) % (over * 2 + 160);
    int off = p < 80 ? 0 : p < 80 + over ? p - 80 : p < 160 + over ? over : over * 2 + 160 - p;
    gfx_text(10 - off, y, t, f, c, 0);
}

// src / n / i = the list it came from, for "next station". i = -1: only show what plays
static void play_screen(st_t *src, int n, int i)
{
    if (i >= 0 && (strcmp(src[i].url, playing.url) || state == R_STOP || state == R_ERROR)) radio_play(&src[i]);
    int64_t vol_until = 0;
    key_c_own = true;
    while (1)
    {
        gfx_clear(C_BG);
        draw_header("RADIO", PINK);
        // the station: a big card with its flag
        gfx_round_rect(8, 30, SCREEN_W - 16, 70, 14, C_CARD);
        gfx_round_rect(18, 44, 44, 40, 10, C_CARD2);
        if (!flag_draw(playing.cc, 30, 56)) { gfx_rect(39, 58, 3, 18, PINK); gfx_circle(40, 56, 4, PINK); }
        gfx_text(72, 38, playing.name, F_BOLD, C_WHITE, SCREEN_W - 116);
        gfx_text(72, 59, playing.tags[0] ? playing.tags : "all kinds of music", F_SMALL, C_MUTED, SCREEN_W - 90);
        char t[110];
        if (playing.kbps && state == R_PLAY) snprintf(t, sizeof(t), "%s   %d kbit/s", state_text(), playing.kbps);
        else strlcpy(t, state_text(), sizeof(t));
        gfx_circle(76, 85, 3, state == R_PLAY && !paused ? C_GREEN : state == R_ERROR ? C_RED : C_ORANGE);
        gfx_text(84, 78, t, F_SMALL, C_TEXT, 0);
        heart(SCREEN_W - 28, 48, fav_find(playing.url) >= 0 ? PINK : C_LINE);
        // the song: "artist - title"
        xSemaphoreTake(song_lock, portMAX_DELAY);
        strlcpy(t, song, sizeof(t));
        xSemaphoreGive(song_lock);
        char *dash = strstr(t, " - ");
        if (dash) { *dash = 0; song_line(106, dash + 3, F_BOLD, C_WHITE); song_line(127, t, F_NORMAL, PINK); }
        else if (t[0]) song_line(114, t, F_BOLD, C_WHITE);
        bars(SCREEN_W / 2 - 98, 148, 26, 28, state == R_PLAY ? PINK : C_LINE);
        // the buttons: previous, play, next + the volume
        for (int k = 0; k < 3; k++)
        {
            int cx = 36 + k * 44, cy = 200;
            gfx_circle(cx, cy, k == 1 ? 19 : 15, k == 1 ? PINK : C_CARD2);
            uint16_t w = k == 1 ? HEX(0xFFFFFF) : C_WHITE;
            if (k == 1 && !paused) { gfx_rect(cx - 6, cy - 7, 4, 14, w); gfx_rect(cx + 2, cy - 7, 4, 14, w); }
            else if (k == 1) gfx_triangle(cx - 5, cy - 8, cx - 5, cy + 8, cx + 8, cy, w);
            else { int d = k ? 1 : -1; gfx_triangle(cx - 4 * d, cy - 6, cx - 4 * d, cy + 6, cx + 4 * d, cy, w); gfx_rect(cx + (d > 0 ? 4 : -6), cy - 6, 2, 12, w); }
        }
        gfx_text(160, 180, "Volume", F_SMALL, C_MUTED, 0);
        int volume = sys_volume();
        snprintf(t, sizeof(t), "%d%%", volume);
        gfx_text(SCREEN_W - 12 - gfx_text_width(t, F_BOLD_S), 179, t, F_BOLD_S, now_ms() < vol_until ? PINK : C_TEXT, 0);
        gfx_round_rect(160, 198, 148, 8, 4, C_LINE);
        gfx_round_rect(160, 198, 8 + 140 * volume / 100, 8, 4, PINK);
        gfx_circle(164 + 140 * volume / 100, 202, 7, C_WHITE);
        draw_footer("1-9: favorites   A: pause   C: next   D: heart   B: back");
        draw_toast();
        lcd_flush();

        pad_typing();                                            // (the digits are the favorites here; the stick moves)
        input_event_t ev = EV_NONE;
        int key = 0;
        for (int w = 0; w < 4 && ev == EV_NONE && !key; w++) { ev = get_input(); key = pad_char(); if (ev == EV_NONE) vTaskDelay(pdMS_TO_TICKS(10)); }
        int step = 0;
        if (key >= '1' && key <= '9')
        {
            if (key - '1' < fav_n) { i = key - '1'; src = favs; n = fav_n; radio_play(&favs[i]); }
            else toast("No favorite on this key yet (D = heart)");
        }
        if (ev == EV_TAP)
        {
            if (tap_in(SCREEN_W - 60, 28, 60, 44)) fav_toggle(&playing);
            else if (tap_in(150, 176, 170, 44)) { sys_volume_set((tap_x - 164) * 100 / 140); vol_until = now_ms() + 900; }
            else if (tap_in(14, 176, 44, 48)) step = -1;
            else if (tap_in(58, 176, 44, 48)) paused = !paused;
            else if (tap_in(102, 176, 46, 48)) step = 1;
        }
        if (ev == EV_RIGHT || ev == EV_LEFT) { change_volume(ev == EV_RIGHT ? 5 : -5); vol_until = now_ms() + 900; }
        if (ev == EV_UP) step = -1;
        if (ev == EV_DOWN || ev == EV_C) step = 1;
        if (ev == EV_STOP) { favs_save(); key_c_own = false; return; }
        if (ev == EV_SELECT) { if (state == R_ERROR) radio_play(&playing); else paused = !paused; }
        if (ev == EV_OPTION) fav_toggle(&playing);
        if (src == favs) n = fav_n;
        if (step && n > 0) { i = ((i < 0 ? 0 : i) + step + n) % n; radio_play(&src[i]); }
    }
}

static void station_row(const st_t *s, int y, bool hl, int nr)
{
    bool on = state != R_STOP && !strcmp(s->url, playing.url);
    gfx_round_rect(6, y, SCREEN_W - 18, 32, 9, hl ? C_ACCENT : C_CARD);
    uint16_t a = hl ? C_SEL_TEXT : C_WHITE, b = hl ? C_SEL_TEXT : C_MUTED;
    int x = 14;
    if (nr) { char k[3] = {'0' + nr, 0}; gfx_text(13, y + 8, k, F_BOLD, hl ? C_SEL_TEXT : PINK, 0); x = 30; }
    if (flag_draw(s->cc, x, y + 9)) x += 28;
    gfx_text(x, y + 2, s->name, F_BOLD_S, on && !hl ? PINK : a, SCREEN_W - x - 42);
    char t[70];
    if (s->kbps) snprintf(t, sizeof(t), "%d k  %s", s->kbps, s->tags);
    else strlcpy(t, s->tags, sizeof(t));
    gfx_text(x, y + 17, t, F_SMALL, b, SCREEN_W - x - 42);
    if (fav_find(s->url) >= 0) heart(SCREEN_W - 26, y + 15, hl ? C_SEL_TEXT : PINK);
}

static void scroll_bar(int sel, int n, int rows, int y, int h)
{
    if (n <= rows) return;
    int bh = h * rows / n < 14 ? 14 : h * rows / n;
    gfx_round_rect(SCREEN_W - 7, y, 4, h, 2, C_LINE);
    gfx_round_rect(SCREEN_W - 7, y + (h - bh) * sel / (n - 1), 4, bh, 2, PINK);
}

static void station_list(const char *title, const char *filter)  // filter NULL = the favorites
{
    st_t *src = filter ? list : favs;
    if (filter)
    {
        loading(title, "Looking for stations...");
        int r = load_stations(filter, false);
        if (r <= 0) { show_message(r ? "No answer" : "Nothing found", r ? "The radio directory didn't answer" : "No MP3 stations here", "Try again in a moment", C_ORANGE, 2200); return; }
    }
    int sel = 0, top = 0;
    const int ROWS = 5, RH = 35;
    while (1)
    {
        int real = filter ? list_n : fav_n, n = real + (filter && list_more);
        if (!n) { show_message("No favorites yet", "Play a station and press D (the heart)", NULL, PINK, 2200); return; }
        if (sel >= n) sel = n - 1;
        if (sel < top) top = sel;
        if (sel >= top + ROWS) top = sel - ROWS + 1;
        gfx_clear(C_BG);
        draw_header(title, PINK);
        for (int r = 0; r < ROWS && top + r < n; r++)
        {
            int i = top + r, y = 27 + r * RH;
            if (i == real)
            {
                gfx_round_rect(6, y, SCREEN_W - 18, 32, 9, i == sel ? C_ACCENT : C_CARD);
                gfx_text_center(SCREEN_W / 2, y + 8, "More stations...", F_BOLD, i == sel ? C_SEL_TEXT : C_TEXT);
            }
            else station_row(&src[i], y, i == sel, !filter && i < 9 ? i + 1 : 0);
        }
        scroll_bar(sel, n, ROWS, 27, ROWS * RH - 4);
        mini_bar();
        draw_footer(filter ? "A or tap: play   D: heart   < >: page   B: back" : "1-9 or A: play   D: remove   B: back");
        draw_toast();
        lcd_flush();
        input_event_t ev = EV_NONE;
        int key = 0;
        if (!filter) pad_typing();
        for (int w = 0; w < 10 && ev == EV_NONE && !key; w++) { ev = get_input(); if (!filter) key = pad_char(); if (ev == EV_NONE) vTaskDelay(pdMS_TO_TICKS(10)); }
        if (key >= '1' && key <= '9' && key - '1' < fav_n) { sel = key - '1'; ev = EV_SELECT; }
        if (ev == EV_TAP && tap_in(0, 27, SCREEN_W, ROWS * RH) && top + (tap_y - 27) / RH < n) { sel = top + (tap_y - 27) / RH; ev = EV_SELECT; }
        else if (ev == EV_TAP && tap_y >= 200 && state != R_STOP) { play_screen(src, real, -1); continue; }
        if (ev == EV_UP) { sel = (sel + n - 1) % n; snd_move(); }
        if (ev == EV_DOWN) { sel = (sel + 1) % n; snd_move(); }
        if (ev == EV_LEFT) sel = sel > ROWS ? sel - ROWS : 0;
        if (ev == EV_RIGHT) sel = sel + ROWS < n ? sel + ROWS : n - 1;
        if (ev == EV_STOP || ev == EV_START) { snd_back(); return; }
        if (ev == EV_OPTION && sel < real) fav_toggle(&src[sel]);
        if (ev == EV_SELECT)
        {
            if (sel == real) { loading(title, "More stations..."); load_stations(filter, true); }
            else play_screen(src, real, sel);
        }
    }
}

static int by_name(const void *a, const void *b) { return strcasecmp(((const land_t *)a)->name, ((const land_t *)b)->name); }
static int by_count(const void *a, const void *b) { return ((const land_t *)b)->n - ((const land_t *)a)->n; }

void radio_app(void)
{
    if (!wait_for_wifi("RADIO")) exit_to_bootmenu();
    esp_wifi_set_ps(WIFI_PS_NONE);               // (no WiFi naps: the music needs a steady stream)
    ring = heap_caps_malloc(RING, MALLOC_CAP_SPIRAM);
    lands = heap_caps_calloc(250, sizeof(land_t), MALLOC_CAP_SPIRAM);
    list = heap_caps_calloc(LIST_MAX, sizeof(st_t), MALLOC_CAP_SPIRAM);
    favs = heap_caps_calloc(FAVS + 1, sizeof(st_t), MALLOC_CAP_SPIRAM);
    song_lock = xSemaphoreCreateMutex();
    if (!ring || !lands || !list || !favs) { show_message("Not enough memory", NULL, NULL, C_RED, 2000); exit_to_bootmenu(); }
    favs_load();
    xTaskCreatePinnedToCore(radio_net_task, "radionet", 10240, NULL, 5, NULL, 0);
    xTaskCreatePinnedToCore(radio_sound_task, "radiosnd", 24576, NULL, 7, NULL, 1);
    loading("RADIO", "Asking which countries have radio...");
    if (!load_lands() && !load_lands())
    {
        show_message("No answer", "The radio directory (radio-browser.info)", "doesn't answer. Try again later.", C_ORANGE, 3000);
        if (!fav_n) exit_to_bootmenu();
    }
    const int HEAD = 3, ROWS = 7, RH = 25;       // first: favorites, the world, search
    int sel = fav_n ? 0 : HEAD, top = 0;
    bool az = false;
    for (int i = 0; i < land_n; i++) if (!fav_n && !strcmp(lands[i].cc, last_cc)) sel = HEAD + i;
    while (1)
    {
        int n = HEAD + land_n;
        if (sel >= n) sel = n - 1;
        if (sel < top) top = sel;
        if (sel >= top + ROWS) top = sel - ROWS + 1;
        gfx_clear(C_BG);
        draw_header("COUNTRIES", PINK);
        for (int r = 0; r < ROWS && top + r < n; r++)
        {
            int i = top + r, y = 27 + r * RH;
            bool hl = i == sel;
            gfx_round_rect(6, y, SCREEN_W - 18, RH - 2, 8, hl ? C_ACCENT : C_CARD);
            uint16_t a = hl ? C_SEL_TEXT : C_WHITE, b = hl ? C_SEL_TEXT : C_MUTED;
            char t[40] = "";
            const char *name;
            if (i == 0) { heart(24, y + 10, hl ? C_SEL_TEXT : PINK); name = "My favorites"; snprintf(t, sizeof(t), "%d", fav_n); }
            else if (i == 1)
            {
                gfx_circle(24, y + 11, 8, hl ? C_SEL_TEXT : C_BLUE);
                gfx_circle(21, y + 9, 3, C_GREEN); gfx_circle(27, y + 13, 3, C_GREEN);
                name = "Top of the whole world";
            }
            else if (i == 2) { gfx_circle(22, y + 9, 6, b); gfx_circle(22, y + 9, 4, hl ? C_ACCENT : C_CARD); gfx_line(26, y + 13, 31, y + 18, 2.5f, b); name = "Search by name..."; }
            else
            {
                land_t *l = &lands[i - HEAD];
                if (!flag_draw(l->cc, 14, y + 4)) gfx_round_rect(14, y + 6, 20, 12, 2, C_LINE);
                name = l->name;
                snprintf(t, sizeof(t), "%d station%s", l->n, l->n == 1 ? "" : "s");
            }
            gfx_text(44, y + 3, name, F_NORMAL, a, 180);
            gfx_text(SCREEN_W - 22 - gfx_text_width(t, F_SMALL), y + 5, t, F_SMALL, b, 0);
        }
        scroll_bar(sel, n, ROWS, 27, ROWS * RH - 2);
        mini_bar();
        draw_footer(az ? "A or tap: open   D: most stations first   B: home" : "A or tap: open   D: sort A-Z   B: home");
        draw_toast();
        lcd_flush();
        input_event_t ev = EV_NONE;
        for (int w = 0; w < 10 && ev == EV_NONE; w++) { ev = get_input(); if (ev == EV_NONE) vTaskDelay(pdMS_TO_TICKS(10)); }
        if (ev == EV_TAP && tap_in(0, 27, SCREEN_W, ROWS * RH) && top + (tap_y - 27) / RH < n) { sel = top + (tap_y - 27) / RH; ev = EV_SELECT; }
        else if (ev == EV_TAP && tap_y >= 200 && state != R_STOP) { play_screen(list, list_n, -1); continue; }
        if (ev == EV_UP) { sel = (sel + n - 1) % n; snd_move(); }
        if (ev == EV_DOWN) { sel = (sel + 1) % n; snd_move(); }
        if (ev == EV_LEFT) sel = sel > ROWS ? sel - ROWS : 0;
        if (ev == EV_RIGHT) sel = sel + ROWS < n ? sel + ROWS : n - 1;
        if (ev == EV_OPTION) { az = !az; qsort(lands, land_n, sizeof(land_t), az ? by_name : by_count); sel = HEAD; top = 0; }
        if (ev == EV_STOP) { radio_stop(); favs_save(); snd_back(); exit_to_bootmenu(); }
        if (ev == EV_SELECT)
        {
            snd_select();
            if (sel == 0) station_list("MY FAVORITES", NULL);
            else if (sel == 1) station_list("TOP OF THE WORLD", "has_geo_info=both");
            else if (sel == 2)
            {
                char text[40] = "", f[140] = "name=";
                if (!keyboard_input("SEARCH", "A station, a town, a kind of music...", text, 36, "name of the station", false) || !text[0]) continue;
                int o = strlen(f);
                for (const uint8_t *p = (const uint8_t *)text; *p && o < 130; p++)
                    o += sprintf(f + o, (*p >= '0' && *p <= '9') || ((*p | 32) >= 'a' && (*p | 32) <= 'z') ? "%c" : "%%%02X", *p);
                station_list("SEARCH", f);
            }
            else
            {
                land_t *l = &lands[sel - HEAD];
                char f[24], t[46];
                snprintf(f, sizeof(f), "countrycode=%s", l->cc);
                snprintf(t, sizeof(t), "%s", l->name);
                strlcpy(last_cc, l->cc, 3);
                station_list(t, f);
            }
        }
    }
}
