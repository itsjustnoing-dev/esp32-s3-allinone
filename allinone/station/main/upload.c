// PC Transfer: a little website on the ESP. Open it on a phone or computer in the same WiFi and drop
// songs, videos, pictures, DOOM WADs... onto the SD card (they go into the right folder by themselves).
// You can also download, make folders and delete. B = stop (back to the Boot Manager).
#include "station.h"
#include "sfx.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_http_server.h"
#include "esp_wifi.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "qrcode.h"

// what the screen shows (the web server task writes, the screen reads)
static volatile int64_t got_bytes, want_bytes, start_ms;
static volatile int files_done, files_failed;
static char cur_name[64], last_name[64];
static volatile bool busy;

// ---------------------------------------------------------------- helpers

static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static void url_decode(char *s)
{
    char *o = s;
    for (; *s; s++)
    {
        if (*s == '%' && hexv(s[1]) >= 0 && hexv(s[2]) >= 0) { *o++ = (char)(hexv(s[1]) * 16 + hexv(s[2])); s += 2; }
        else if (*s == '+') *o++ = ' ';
        else *o++ = *s;
    }
    *o = 0;
}

// the path from "?p=..." (must stay inside /sd, no "..")
static bool get_path(httpd_req_t *req, char *out, int len)
{
    char q[300];
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) != ESP_OK) return false;
    if (httpd_query_key_value(q, "p", out, len) != ESP_OK) return false;
    url_decode(out);
    if (strncmp(out, "/sd", 3) || (out[3] && out[3] != '/') || strstr(out, "..")) return false;
    int n = strlen(out);
    while (n > 3 && out[n - 1] == '/') out[--n] = 0;
    return true;
}

static void json_str(char *o, int len, const char *s)
{
    int k = 0;
    o[k++] = '"';
    for (; *s && k < len - 8; s++)
    {
        unsigned char c = *s;
        if (c == '"' || c == '\\') { o[k++] = '\\'; o[k++] = c; }
        else if (c < 32) o[k++] = ' ';
        else o[k++] = c;
    }
    o[k++] = '"';
    o[k] = 0;
}

static void mkdirs(const char *path)   // make every folder of a file path
{
    char p[256];
    strlcpy(p, path, sizeof(p));
    for (char *s = p + 4; *s; s++)
        if (*s == '/') { *s = 0; mkdir(p, 0775); *s = '/'; }
}

// ---------------------------------------------------------------- the web page

// which videos the Media Player of this board can play
#if CONFIG_IDF_TARGET_ESP32P4
#define UP_VIDEOS ".mp4"
#define UP_MP4 "'mp4',"
#define UP_WARN ""
#else
#define UP_VIDEOS ".mjpeg + .mp3"
#define UP_MP4 ""
#define UP_WARN "mp4|"
#endif

static const char PAGE[] =
"<!doctype html><html><head><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
"<title>ESP32 Transfer</title><style>"
":root{--bg:#0b1220;--card:#16243a;--card2:#1d2f4a;--t:#dce6f2;--m:#91a9c2;--a:#39d6c2;--r:#ff6868}"
"*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--t);font:15px system-ui,sans-serif}"
"header{padding:16px 18px;background:#111c2e;border-bottom:2px solid var(--a)}h1{margin:0;font-size:20px}"
"header p{margin:4px 0 0;color:var(--m);font-size:13px}main{max-width:820px;margin:auto;padding:14px}"
"#drop{border:2px dashed var(--a);border-radius:16px;padding:26px;text-align:center;background:var(--card);cursor:pointer}"
"#drop.on{background:#123b3a}#drop b{font-size:18px}#drop small{display:block;color:var(--m);margin-top:6px}"
".row{display:flex;gap:8px;flex-wrap:wrap;margin:12px 0}.chip{background:var(--card2);border:0;color:var(--t);"
"padding:7px 12px;border-radius:99px;cursor:pointer;font-size:14px}.chip.on{background:var(--a);color:#06231f}"
"#path{color:var(--m);margin:10px 2px}#list{background:var(--card);border-radius:14px;overflow:hidden}"
".f{display:flex;align-items:center;gap:10px;padding:9px 12px;border-bottom:1px solid #26364b}"
".f:last-child{border:0}.f .n{flex:1;word-break:break-all;cursor:pointer}.f .s{color:var(--m);font-size:13px}"
".f a,.f button{background:none;border:0;color:var(--m);cursor:pointer;font-size:16px;text-decoration:none}"
".f button:hover{color:var(--r)}#q div{background:var(--card);border-radius:10px;padding:8px 12px;margin:6px 0}"
"progress{width:100%;height:8px;accent-color:var(--a)}label{color:var(--m);font-size:14px}"
"</style></head><body><header><h1>ESP32 Transfer</h1><p>Drop files: they go straight onto the device's SD card</p></header><main>"
"<div id=drop><b>Drop files here</b><small>or click to choose. Songs, videos (" UP_VIDEOS "), pictures, WADs, texts...</small></div>"
"<input type=file id=pick multiple hidden>"
"<div class=row><label><input type=checkbox id=auto checked> In Home, files go into the right folder by themselves</label></div>"
"<div id=q></div>"
"<div class=row id=sc></div><div id=path></div><div class=row><button class=chip onclick=mk()>+ New folder</button>"
"<button class=chip onclick=up()>&#8593; Up</button></div><div id=list></div></main><script>"
"let cur='/sd';const $=i=>document.getElementById(i);"
"const SC=[['Home','/sd'],['Songs','/sd/songs'],['Videos','/sd/videos'],['Pictures','/sd/pictures'],['DOOM','/sd/roms/doom'],"
"['Texts','/sd/texts'],['Flashcards','/sd/flashcards'],['Wallpapers','/sd/wallpapers']];"
"$('sc').innerHTML=SC.map(s=>`<button class=chip onclick=\"go('${s[1]}')\">${s[0]}</button>`).join('');"
"function where(n){const e=n.split('.').pop().toLowerCase();"
"if(['mp3','wav','mid','midi','ogg','flac','aac','m4a'].includes(e))return e=='mp3'&&has(n.replace(/\\.mp3$/i,'.mjpeg'))?'/sd/videos':'/sd/songs';"
"if([" UP_MP4 "'mjpeg','mjpg','fps'].includes(e))return'/sd/videos';if(['jpg','jpeg','png','gif','bmp'].includes(e))return'/sd/pictures';"
"if(['wad','deh'].includes(e))return'/sd/roms/doom';if(e=='txt')return'/sd/texts';return cur}"
"let batch=[];function has(n){return batch.some(f=>f.name.toLowerCase()==n.toLowerCase())}"
"function size(b){return b>1e6?(b/1e6).toFixed(1)+' MB':b>1e3?(b/1e3).toFixed(0)+' KB':b+' B'}"
"function icon(n,d){if(d)return'&#128193;';const e=n.split('.').pop().toLowerCase();"
"return['mp3','wav','mid','midi','flac','m4a'].includes(e)?'&#127925;':['mp4','mjpeg','mjpg'].includes(e)?'&#127916;':['jpg','jpeg','png','gif','bmp'].includes(e)?'&#128444;':e=='wad'?'&#128126;':'&#128196;'}"
"let L=[];function esc(s){return s.replace(/[&<>\"]/g,c=>'&#'+c.charCodeAt(0)+';')}"
"async function go(p){cur=p;$('path').textContent=p;let r=await fetch('/api/ls?p='+encodeURIComponent(p));L=await r.json();"
"L.sort((a,b)=>b.d-a.d||a.n.localeCompare(b.n));$('list').innerHTML=L.length?L.map((f,i)=>`<div class=f><span>${icon(f.n,f.d)}</span>"
"<span class=n onclick=op(${i})>${esc(f.n)}</span><span class=s>${f.d?'':size(f.s)}</span>"
"${f.d?'':`<a href=\"/api/get?p=${encodeURIComponent(p+'/'+f.n)}\" download=\"${esc(f.n)}\">&#8595;</a>`}"
"<button onclick=rm(${i})>&#10005;</button></div>`).join(''):'<div class=f><span class=n>Empty folder</span></div>'}"
"function op(i){if(L[i].d)go(cur+'/'+L[i].n)}"
"function up(){if(cur!='/sd')go(cur.substring(0,cur.lastIndexOf('/'))||'/sd')}"
"async function mk(){let n=prompt('Folder name');if(n){await fetch('/api/mkdir?p='+encodeURIComponent(cur+'/'+n),{method:'POST'});go(cur)}}"
"async function rm(i){const p=cur+'/'+L[i].n;if(confirm('Delete '+L[i].n+'?')){let r=await fetch('/api/rm?p='+encodeURIComponent(p),{method:'POST'});"
"if(!r.ok)alert('Could not delete (a folder must be empty)');go(cur)}}"
"function send(f){return new Promise(ok=>{const dir=$('auto').checked&&cur=='/sd'?where(f.name):cur;const d=document.createElement('div');"
"d.innerHTML=`${f.name} &rarr; ${dir}<progress max=1 value=0></progress>`;$('q').prepend(d);const x=new XMLHttpRequest();"
"x.open('POST','/api/up?p='+encodeURIComponent(dir+'/'+f.name));x.upload.onprogress=e=>d.querySelector('progress').value=e.loaded/e.total;"
"x.onload=()=>{d.querySelector('progress').value=1;if(x.status!=200)d.innerHTML+=' <b style=color:var(--r)>failed</b>';ok()};"
"x.onerror=()=>{d.innerHTML+=' <b style=color:var(--r)>failed</b>';ok()};x.send(f)})}"
"async function files(l){batch=[...l];for(const f of batch){if(/\\.(" UP_WARN "mov|mkv|avi|webm)$/i.test(f.name)&&!confirm(f.name+"
"' is a normal video: the ESP can\\'t play it. Use the converter in the sd folder first (makes " UP_VIDEOS "). Send it anyway?'))continue;await send(f)}go(cur)}"
"const dr=$('drop');dr.onclick=()=>$('pick').click();$('pick').onchange=e=>files(e.target.files);"
"dr.ondragover=e=>{e.preventDefault();dr.classList.add('on')};dr.ondragleave=()=>dr.classList.remove('on');"
"dr.ondrop=e=>{e.preventDefault();dr.classList.remove('on');files(e.dataTransfer.files)};go('/sd')"
"</script></body></html>";

static esp_err_t h_page(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, PAGE, sizeof(PAGE) - 1);
}

static esp_err_t h_ls(httpd_req_t *req)
{
    char p[256];
    if (!get_path(req, p, sizeof(p))) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad path");
    DIR *d = opendir(p);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr_chunk(req, "[");
    int n = 0;
    if (d)
    {
        struct dirent *e;
        char full[320], name[160], line[260];
        while ((e = readdir(d)) && n < 400)
        {
            if (e->d_name[0] == '.') continue;
            snprintf(full, sizeof(full), "%s/%s", p, e->d_name);
            struct stat st = {0};
            bool dir = e->d_type == DT_DIR;
            if (!dir) stat(full, &st);
            json_str(name, sizeof(name), e->d_name);
            snprintf(line, sizeof(line), "%s{\"n\":%s,\"d\":%d,\"s\":%ld}", n ? "," : "", name, dir, (long)st.st_size);
            httpd_resp_sendstr_chunk(req, line);
            n++;
        }
        closedir(d);
    }
    httpd_resp_sendstr_chunk(req, "]");
    return httpd_resp_sendstr_chunk(req, NULL);
}

// a helper task writes to the SD card while the web server already receives the next piece
#define UP_BUFS 4
#define UP_BUF 32768
typedef struct { char *data; int len; } piece_t;
static QueueHandle_t to_writer, free_bufs;
static FILE *up_file;
static volatile bool write_failed;
static SemaphoreHandle_t writer_idle;

static volatile int64_t t_write_us;
static void writer_task(void *arg)
{
    piece_t p;
    while (1)
    {
        xQueueReceive(to_writer, &p, portMAX_DELAY);
        if (p.len < 0) { xSemaphoreGive(writer_idle); continue; }   // "all written" marker
        int64_t t0 = esp_timer_get_time();
        if (up_file && !write_failed && (int)fwrite(p.data, 1, p.len, up_file) != p.len) write_failed = true;
        t_write_us += esp_timer_get_time() - t0;
        xQueueSend(free_bufs, &p.data, portMAX_DELAY);
    }
}

static bool writer_init(void)
{
    if (to_writer) return true;
    to_writer = xQueueCreate(UP_BUFS + 1, sizeof(piece_t));
    free_bufs = xQueueCreate(UP_BUFS, sizeof(char *));
    writer_idle = xSemaphoreCreateBinary();
    for (int i = 0; i < UP_BUFS; i++)
    {
        char *b = heap_caps_malloc(UP_BUF, MALLOC_CAP_SPIRAM);
        if (!b) return false;
        xQueueSend(free_bufs, &b, 0);
    }
    return xTaskCreatePinnedToCore(writer_task, "upwrite", 4096, NULL, 6, NULL, 1) == pdPASS;
}

static esp_err_t h_up(httpd_req_t *req)
{
    char p[256];
    if (!get_path(req, p, sizeof(p))) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad path");
    const char *slash = strrchr(p, '/');
    strlcpy(cur_name, slash ? slash + 1 : p, sizeof(cur_name));
    got_bytes = 0;
    want_bytes = req->content_len;
    start_ms = now_ms();
    busy = true;
    mkdirs(p);
    FILE *f = fopen(p, "wb");
    if (f) setvbuf(f, NULL, _IONBF, 0);   // 32 KB pieces go straight to the card
    bool ok = f && writer_init();
    up_file = f;
    write_failed = false;
    int left = req->content_len, timeouts = 0;
    int64_t t_start = esp_timer_get_time(), t_wait = 0, t_recv = 0;
    t_write_us = 0;
    while (ok && left > 0)
    {
        char *buf;
        int64_t tw = esp_timer_get_time();
        xQueueReceive(free_bufs, &buf, portMAX_DELAY);
        t_wait += esp_timer_get_time() - tw;
        int64_t tr = esp_timer_get_time();
        // fill a whole 32 KB piece (or the rest), then hand it to the writer
        int fill = 0, want = left < UP_BUF ? left : UP_BUF;
        while (fill < want)
        {
            int r = httpd_req_recv(req, buf + fill, want - fill);
            if (r == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 5) continue;
            if (r <= 0) { ok = false; break; }
            timeouts = 0;
            fill += r;
            got_bytes += r;
        }
        t_recv += esp_timer_get_time() - tr;
        piece_t pc = {buf, fill};
        if (fill > 0) xQueueSend(to_writer, &pc, portMAX_DELAY);
        else xQueueSend(free_bufs, &buf, 0);
        left -= fill;
        if (write_failed) ok = false;
    }
    if (to_writer)
    {
        piece_t done = {NULL, -1};
        xQueueSend(to_writer, &done, portMAX_DELAY);
        xSemaphoreTake(writer_idle, portMAX_DELAY);   // wait until everything is on the card
    }
    if (write_failed) ok = false;
    ESP_LOGI("upload", "%s: %d bytes in %d ms (network %d ms, waiting for the card %d ms, card writing %d ms)", cur_name,
             (int)got_bytes, (int)((esp_timer_get_time() - t_start) / 1000), (int)(t_recv / 1000), (int)(t_wait / 1000), (int)(t_write_us / 1000));
    up_file = NULL;
    if (f && fclose(f) != 0) ok = false;
    busy = false;
    if (!ok)
    {
        unlink(p);
        files_failed++;
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "write failed");
    }
    files_done++;
    strlcpy(last_name, cur_name, sizeof(last_name));
    return httpd_resp_sendstr(req, "ok");
}

static esp_err_t h_get(httpd_req_t *req)
{
    char p[256];
    if (!get_path(req, p, sizeof(p))) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad path");
    FILE *f = fopen(p, "rb");
    if (!f) return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
    httpd_resp_set_type(req, "application/octet-stream");
    char *buf = heap_caps_malloc(16384, MALLOC_CAP_SPIRAM);
    int r;
    while (buf && (r = fread(buf, 1, 16384, f)) > 0)
        if (httpd_resp_send_chunk(req, buf, r) != ESP_OK) break;
    fclose(f);
    free(buf);
    return httpd_resp_send_chunk(req, NULL, 0);
}

static esp_err_t h_mkdir(httpd_req_t *req)
{
    char p[256];
    if (!get_path(req, p, sizeof(p))) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad path");
    mkdir(p, 0775);
    return httpd_resp_sendstr(req, "ok");
}

static esp_err_t h_rm(httpd_req_t *req)
{
    char p[256];
    if (!get_path(req, p, sizeof(p)) || !strcmp(p, "/sd")) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad path");
    if (unlink(p) != 0 && rmdir(p) != 0) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "can't");
    return httpd_resp_sendstr(req, "ok");
}

static httpd_handle_t start_server(void)
{
    httpd_config_t c = HTTPD_DEFAULT_CONFIG();
    c.stack_size = 8192;
    c.recv_wait_timeout = 20;
    c.send_wait_timeout = 20;
    c.max_uri_handlers = 8;
    c.lru_purge_enable = true;
    httpd_handle_t s = NULL;
    if (httpd_start(&s, &c) != ESP_OK) return NULL;
    const httpd_uri_t u[] = {
        {.uri = "/", .method = HTTP_GET, .handler = h_page},
        {.uri = "/api/ls", .method = HTTP_GET, .handler = h_ls},
        {.uri = "/api/up", .method = HTTP_POST, .handler = h_up},
        {.uri = "/api/get", .method = HTTP_GET, .handler = h_get},
        {.uri = "/api/mkdir", .method = HTTP_POST, .handler = h_mkdir},
        {.uri = "/api/rm", .method = HTTP_POST, .handler = h_rm},
    };
    for (int i = 0; i < 6; i++) httpd_register_uri_handler(s, &u[i]);
    return s;
}

// ---------------------------------------------------------------- the screen

// the QR code: made once (esp_qrcode_generate), kept as a little picture of modules
static uint8_t qr_mod[45][45];
static int qr_n;
static void qr_keep(esp_qrcode_handle_t q)
{
    qr_n = esp_qrcode_get_size(q);
    if (qr_n > 45) qr_n = 45;
    for (int y = 0; y < qr_n; y++)
        for (int x = 0; x < qr_n; x++) qr_mod[y][x] = esp_qrcode_get_module(q, x, y);
}

static void qr_draw(int qx, int qy)
{
    if (!qr_n) return;
    int px = 124 / (qr_n + 4), sz = (qr_n + 4) * px;
    gfx_round_rect(qx, qy, sz, sz, 6, C_WHITE);
    for (int y = 0; y < qr_n; y++)
        for (int x = 0; x < qr_n; x++)
            if (qr_mod[y][x]) gfx_rect(qx + (x + 2) * px, qy + (y + 2) * px, px, px, HEX(0x000000));
}

static void fmt_size(char *o, int len, int64_t b)
{
    if (b >= 1000000) snprintf(o, len, "%.1f MB", b / 1e6);
    else snprintf(o, len, "%d KB", (int)(b / 1000));
}

void upload_app(void)
{
    if (!sd_ok()) { show_message("No SD card", "The files go onto the SD card.", "Check the camera board / SD card.", C_ORANGE, 2500); exit_to_bootmenu(); }
    if (!wait_for_wifi("PC TRANSFER")) exit_to_bootmenu();
    // WiFi power saving off: in power save the chip only listens now and then = very slow uploads (15 KB/s)
    esp_wifi_set_ps(WIFI_PS_NONE);
    httpd_handle_t srv = start_server();
    if (!srv) { show_message("Oops", "The web server didn't start.", NULL, C_RED, 2500); exit_to_bootmenu(); }
    char url[48];
    snprintf(url, sizeof(url), "http://%s", net_ip());
    sfx_play((const int[]){660, 70, 880, 70, 1320, 120, 0});
    esp_qrcode_config_t qc = ESP_QRCODE_CONFIG_DEFAULT();
    qc.display_func = qr_keep;
    qc.max_qrcode_version = 4;
    qc.qrcode_ecc_level = ESP_QRCODE_ECC_LOW;
    esp_qrcode_generate(&qc, url);
    int last_done = 0;
    while (1)
    {
        gfx_clear(C_BG);
        draw_header("PC TRANSFER", C_ACCENT);
        qr_draw(10, 32);
        gfx_text_center(72, 162, "Scan with a phone", F_SMALL, C_MUTED);

        int x = 146;
        gfx_text(x, 32, "Phone or PC in the", F_SMALL, C_MUTED, 0);
        gfx_text(x, 46, "same WiFi? Open:", F_SMALL, C_MUTED, 0);
        gfx_round_rect(x - 4, 64, 172, 28, 9, C_CARD2);
        gfx_text(x + 4, 69, url + 7, F_BOLD, C_ACCENT, 162);
        gfx_text(x, 98, "Drop songs, videos,", F_SMALL, C_TEXT, 0);
        gfx_text(x, 112, "pictures, WADs there:", F_SMALL, C_TEXT, 0);
        gfx_text(x, 126, "they go into the right", F_SMALL, C_TEXT, 0);
        gfx_text(x, 140, "folder by themselves.", F_SMALL, C_TEXT, 0);

        // what's happening
        gfx_round_rect(8, 180, 304, 40, 10, C_CARD);
        char t[96], a[24], b[24];
        if (busy)
        {
            int64_t g = got_bytes, w = want_bytes, ms = now_ms() - start_ms;
            int pct = w > 0 ? (int)(g * 100 / w) : 0;
            fmt_size(a, sizeof(a), g);
            fmt_size(b, sizeof(b), ms > 200 ? g * 1000 / ms : 0);
            snprintf(t, sizeof(t), "Receiving %s", cur_name);
            gfx_text(16, 183, t, F_BOLD_S, C_WHITE, 220);
            snprintf(t, sizeof(t), "%d%%", pct);
            gfx_text(304 - gfx_text_width(t, F_BOLD_S), 183, t, F_BOLD_S, C_ACCENT, 0);
            gfx_round_rect(16, 200, 288, 6, 3, C_LINE);
            gfx_round_rect(16, 200, 288 * pct / 100 + 1, 6, 3, C_ACCENT);
            snprintf(t, sizeof(t), "%s   %s/s", a, b);
            gfx_text(16, 207, t, F_SMALL, C_MUTED, 0);
        }
        else if (files_done || files_failed)
        {
            snprintf(t, sizeof(t), "%d file%s received", files_done, files_done == 1 ? "" : "s");
            gfx_text(16, 184, t, F_BOLD_S, C_GREEN, 0);
            snprintf(t, sizeof(t), files_failed ? "Last: %s   (%d failed)" : "Last: %s", last_name, files_failed);
            gfx_text(16, 201, t, F_SMALL, C_MUTED, 288);
        }
        else
        {
            draw_spinner(28, 200, 8, C_ACCENT);
            gfx_text(46, 192, "Waiting for files...", F_BOLD_S, C_MUTED, 0);
        }
        if (files_done != last_done) { last_done = files_done; sfx_play((const int[]){1046, 50, 1568, 80, 0}); }
        draw_footer("Keep this screen open while sending    C: stop");
        lcd_flush();
        input_event_t e = get_input();
        if (e == EV_STOP)
        {
            if (busy) { show_message("Still receiving...", "Wait until the file is done.", NULL, C_ORANGE, 1200); continue; }
            httpd_stop(srv);
            snd_back();
            exit_to_bootmenu();
        }
        vTaskDelay(pdMS_TO_TICKS(busy ? 120 : 60));
    }
}
