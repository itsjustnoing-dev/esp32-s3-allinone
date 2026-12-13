// Terminal: a little command prompt. Type commands on the on-screen keyboard (click / A),
// or pick one from the list (START). up / down = scroll, B = back to the Boot Manager.
// Commands: help, ls / dir, cd, pwd, cat / type, mkdir / md, rmdir / rd, rm / del, cp / copy, mv / move / ren,
// touch, echo (> file, >> file), df, free / mem, uptime, date / time, wifi, scan, ip, ping, wget / get,
// calc, sysinfo, ver, clear / cls, history, reboot, exit
#include "station.h"
#include "syscfg.h"
#include "link.h"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <time.h>
#include <math.h>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <netdb.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_system.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "ping/ping_sock.h"
#include "lwip/inet.h"
#include "lwip/ip_addr.h"
#include "sfx.h"

#define SCROLLBACK 300
#define COLS_PX (SCREEN_W - 10)
#define T_TOP 24
#define T_LH 15
#define T_ROWS 12

static char (*out)[64];          // the lines on the screen (a ring)
static int out_n;                // lines written so far
static int scroll_up;            // 0 = at the bottom
static char cwd[256] = "/sd";
static char hist[10][96];
static int hist_n;
static uint16_t line_col[SCROLLBACK];

// ------------------------------------------------------------------ output

static void add_line(const char *s, uint16_t col)
{
    strlcpy(out[out_n % SCROLLBACK], s, 64);
    line_col[out_n % SCROLLBACK] = col;
    out_n++;
}

// writes text, cut into lines that fit the screen
static void term_write(const char *s, uint16_t col)
{
    char line[64];
    int n = 0;
    for (;; s++)
    {
        if (*s == '\n' || *s == 0 || n == 63)
        {
            line[n] = 0;
            add_line(line, col);
            n = 0;
            if (!*s) break;
            if (*s == '\n') continue;
        }
        line[n++] = *s == '\t' ? ' ' : *s;
        line[n] = 0;
        if (gfx_text_width(line, F_SMALL) > COLS_PX)
        {
            // too wide: break before the last word
            int cut = n - 1;
            while (cut > 0 && line[cut] != ' ') cut--;
            if (cut <= 0) cut = n - 1;
            char rest[64];
            strlcpy(rest, line + cut + (line[cut] == ' '), sizeof(rest));
            line[cut] = 0;
            add_line(line, col);
            strlcpy(line, rest, sizeof(line));
            n = strlen(line);
        }
    }
}

static void tprintf(uint16_t col, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void tprintf(uint16_t col, const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    term_write(buf, col);
}

#define OUT(...) tprintf(C_TEXT, __VA_ARGS__)
#define ERR(...) tprintf(C_RED, __VA_ARGS__)
#define OK(...) tprintf(C_GREEN, __VA_ARGS__)

static void draw_term(const char *hint)
{
    gfx_clear(th.light ? th.bg : HEX(0x05080C));
    gfx_rect(0, 0, SCREEN_W, 20, C_HEADER);
    gfx_text(6, 2, "TERMINAL", F_BOLD_S, C_ACCENT, 0);
    gfx_text(80, 3, cwd, F_SMALL, C_MUTED, 200);
    if (net_connected()) wifi_bars(SCREEN_W - 24, 3, net_rssi(), C_ACCENT, C_LINE);
    int first = out_n - T_ROWS - scroll_up;
    if (first < 0) first = 0;
    if (first < out_n - SCROLLBACK) first = out_n - SCROLLBACK;
    for (int k = 0; k < T_ROWS && first + k < out_n; k++)
        gfx_text(5, T_TOP + k * T_LH, out[(first + k) % SCROLLBACK], F_SMALL, line_col[(first + k) % SCROLLBACK], 0);
    if (scroll_up) gfx_text(SCREEN_W - 60, T_TOP, "(scrolled)", F_SMALL, C_YELLOW, 0);
    draw_footer(hint ? hint : "click: type  MENU: list  ^/v: scroll  C: exit");
}

static void show_now(void)
{
    draw_term("working...");
    lcd_flush();
}

// ------------------------------------------------------------------ paths

static void full_path(const char *p, char *outp, int len)
{
    if (!p || !*p) { strlcpy(outp, cwd, len); return; }
    if (p[0] == '/') strlcpy(outp, p, len);
    else snprintf(outp, len, "%s%s%s", cwd, strcmp(cwd, "/") ? "/" : "", p);
    // clean up "." and ".."
    char tmp[256], *parts[32];
    int n = 0;
    strlcpy(tmp, outp, sizeof(tmp));
    for (char *t = strtok(tmp, "/"); t && n < 32; t = strtok(NULL, "/"))
    {
        if (!strcmp(t, ".")) continue;
        if (!strcmp(t, "..")) { if (n) n--; continue; }
        parts[n++] = t;
    }
    int o = 0;
    outp[0] = 0;
    for (int i = 0; i < n; i++) o += snprintf(outp + o, len - o, "/%s", parts[i]);
    if (!n) strlcpy(outp, "/", len);
}

static void size_text(long b, char *o, int len)
{
    if (b >= 1024 * 1024) snprintf(o, len, "%ld.%ld MB", b / 1048576, (b % 1048576) * 10 / 1048576);
    else if (b >= 1024) snprintf(o, len, "%ld KB", b / 1024);
    else snprintf(o, len, "%ld B", b);
}

// ------------------------------------------------------------------ commands

static void cmd_help(void)
{
    OK("Commands:");
    OUT("ls [dir]  cd dir  pwd  cat file  mkdir dir");
    OUT("rmdir dir  rm file  cp a b  mv a b  touch file");
    OUT("echo text [> file]  df  free  uptime  date");
    OUT("wifi  scan  ip  ping host  wget url [file]");
    OUT("calc 2*(3+4)  sysinfo  ver  history  clear");
    OUT("reboot  exit");
    OUT("Windows names work too: dir type copy move ren del md rd cls");
}

static void cmd_ls(const char *arg)
{
    char p[256];
    full_path(arg, p, sizeof(p));
    if (!strcmp(p, "/")) { OUT("sd/      (the SD card)"); OUT("flash/   (inside the ESP)"); return; }
    DIR *d = opendir(p);
    if (!d) { ERR("ls: can't open %s", p); return; }
    struct dirent *e;
    int files = 0, dirs = 0;
    long total = 0;
    while ((e = readdir(d)))
    {
        char fp[300], sz[16];
        snprintf(fp, sizeof(fp), "%s/%s", p, e->d_name);
        if (e->d_type == DT_DIR) { tprintf(C_BLUE, "%s/", e->d_name); dirs++; continue; }
        struct stat st;
        long s = stat(fp, &st) == 0 ? (long)st.st_size : 0;
        total += s;
        size_text(s, sz, sizeof(sz));
        OUT("%-28s %s", e->d_name, sz);
        files++;
        if ((files + dirs) % 10 == 0) show_now();
    }
    closedir(d);
    char sz[16];
    size_text(total, sz, sizeof(sz));
    tprintf(C_MUTED, "%d folders, %d files, %s", dirs, files, sz);
}

static void cmd_cd(const char *arg)
{
    char p[256];
    if (!arg || !*arg) { strlcpy(cwd, "/sd", sizeof(cwd)); return; }
    full_path(arg, p, sizeof(p));
    if (!strcmp(p, "/")) { strlcpy(cwd, "/", sizeof(cwd)); return; }
    struct stat st;
    DIR *d = opendir(p);
    if (d) { closedir(d); strlcpy(cwd, p, sizeof(cwd)); return; }
    if (stat(p, &st) == 0) ERR("cd: %s is a file", p);
    else ERR("cd: no folder %s", p);
}

static void cmd_cat(const char *arg)
{
    char p[256];
    if (!arg || !*arg) { ERR("cat: which file?"); return; }
    full_path(arg, p, sizeof(p));
    FILE *f = fopen(p, "r");
    if (!f) { ERR("cat: can't open %s", p); return; }
    char buf[256];
    int lines = 0;
    while (fgets(buf, sizeof(buf), f) && lines < 200)
    {
        buf[strcspn(buf, "\r\n")] = 0;
        OUT("%s", buf);
        lines++;
    }
    if (!feof(f)) tprintf(C_YELLOW, "(only the first 200 lines)");
    fclose(f);
}

static bool copy_file(const char *a, const char *b)
{
    FILE *in = fopen(a, "rb");
    if (!in) return false;
    FILE *o = fopen(b, "wb");
    if (!o) { fclose(in); return false; }
    char *buf = malloc(8192);
    size_t n;
    bool ok = buf != NULL;
    while (ok && (n = fread(buf, 1, 8192, in)) > 0)
        if (fwrite(buf, 1, n, o) != n) ok = false;
    free(buf);
    fclose(in);
    fclose(o);
    return ok;
}

static void cmd_echo(char *arg)
{
    if (!arg) { OUT(" "); return; }
    char *redir = strstr(arg, ">");
    if (!redir) { OUT("%s", arg); return; }
    bool append = redir[1] == '>';
    char *file = redir + (append ? 2 : 1);
    while (*file == ' ') file++;
    *redir = 0;
    int l = strlen(arg);
    while (l && arg[l - 1] == ' ') arg[--l] = 0;
    char p[256];
    full_path(file, p, sizeof(p));
    FILE *f = fopen(p, append ? "a" : "w");
    if (!f) { ERR("echo: can't write %s", p); return; }
    fprintf(f, "%s\n", arg);
    fclose(f);
    OK("written to %s", p);
}

static void cmd_df(void)
{
    lk_info_t info;
    if (link_ping(&info) && info.sd_ok)
        OUT("SD card: %lu MB, %lu MB free (%lu%% used)", (unsigned long)info.sd_total_mb, (unsigned long)info.sd_free_mb,
            info.sd_total_mb ? (unsigned long)((info.sd_total_mb - info.sd_free_mb) * 100 / info.sd_total_mb) : 0UL);
    else ERR("SD card: not found");
    uint32_t flash = 0;
    esp_flash_get_size(NULL, &flash);
    OUT("Flash chip: %lu MB", (unsigned long)(flash / 1048576));
}

static void cmd_free(void)
{
    OUT("RAM (fast):  %u KB free of %u KB", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
        (unsigned)(heap_caps_get_total_size(MALLOC_CAP_INTERNAL) / 1024));
    OUT("PSRAM:       %u KB free of %u KB", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
        (unsigned)(heap_caps_get_total_size(MALLOC_CAP_SPIRAM) / 1024));
}

static void cmd_wifi(void)
{
    if (net_connected()) OK("WiFi: %s, signal %d dBm, IP %s", net_ssid(), net_rssi(), net_ip());
    else ERR("WiFi: not connected (it keeps trying the saved network)");
}

static void cmd_scan(void)
{
    OUT("Looking for WiFi networks...");
    show_now();
    static ap_t aps[24];
    int n = net_scan(aps, 24);
    for (int i = 0; i < n; i++)
    {
        int bars = aps[i].rssi > -55 ? 4 : aps[i].rssi > -67 ? 3 : aps[i].rssi > -78 ? 2 : 1;
        static const char *b[5] = {"", "#...", "##..", "###.", "####"};
        tprintf(aps[i].rssi > -67 ? C_GREEN : C_TEXT, "%s %4d dBm %s %s", b[bars], aps[i].rssi, aps[i].secure ? "lock" : "open",
                aps[i].ssid[0] ? aps[i].ssid : "(hidden)");
    }
    tprintf(C_MUTED, "%d networks", n);
}

// ping
static SemaphoreHandle_t ping_done;
static void ping_ok(esp_ping_handle_t h, void *a)
{
    uint32_t t, seq;
    uint8_t ttl;
    esp_ping_get_profile(h, ESP_PING_PROF_TIMEGAP, &t, sizeof(t));
    esp_ping_get_profile(h, ESP_PING_PROF_SEQNO, &seq, sizeof(seq));
    esp_ping_get_profile(h, ESP_PING_PROF_TTL, &ttl, sizeof(ttl));
    OK("reply %lu: %lu ms (ttl %d)", (unsigned long)seq, (unsigned long)t, ttl);
    show_now();
}
static void ping_timeout(esp_ping_handle_t h, void *a)
{
    uint32_t seq;
    esp_ping_get_profile(h, ESP_PING_PROF_SEQNO, &seq, sizeof(seq));
    ERR("no reply %lu", (unsigned long)seq);
    show_now();
}
static void ping_end(esp_ping_handle_t h, void *a) { xSemaphoreGive(ping_done); }

static void cmd_ping(const char *host)
{
    if (!host || !*host) host = "google.com";
    if (!net_connected()) { ERR("ping: no WiFi"); return; }
    struct addrinfo hints = {.ai_family = AF_INET}, *res = NULL;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res) { ERR("ping: can't find %s", host); return; }
    ip_addr_t target;
    struct in_addr a4 = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
    inet_addr_to_ip4addr(ip_2_ip4(&target), &a4);
    target.type = IPADDR_TYPE_V4;
    freeaddrinfo(res);
    OUT("ping %s (%s), 4 times", host, ip4addr_ntoa(ip_2_ip4(&target)));
    show_now();
    esp_ping_config_t cfg = ESP_PING_DEFAULT_CONFIG();
    cfg.target_addr = target;
    cfg.count = 4;
    esp_ping_callbacks_t cbs = {.on_ping_success = ping_ok, .on_ping_timeout = ping_timeout, .on_ping_end = ping_end};
    esp_ping_handle_t ph;
    if (!ping_done) ping_done = xSemaphoreCreateBinary();
    if (esp_ping_new_session(&cfg, &cbs, &ph) != ESP_OK) { ERR("ping: failed"); return; }
    esp_ping_start(ph);
    xSemaphoreTake(ping_done, pdMS_TO_TICKS(15000));
    esp_ping_stop(ph);
    esp_ping_delete_session(ph);
}

// wget: show the start of a page, or save it to a file
static void cmd_wget(char *arg)
{
    if (!arg || !*arg) { ERR("wget: which address?"); return; }
    if (!net_connected()) { ERR("wget: no WiFi"); return; }
    char *file = strchr(arg, ' ');
    if (file) { *file++ = 0; while (*file == ' ') file++; }
    char url[300];
    if (strstr(arg, "://")) strlcpy(url, arg, sizeof(url));
    else snprintf(url, sizeof(url), "https://%s", arg);
    OUT("getting %s ...", url);
    show_now();
    esp_http_client_config_t hc = {.url = url, .crt_bundle_attach = esp_crt_bundle_attach, .timeout_ms = 15000,
                                   .buffer_size = 4096, .max_redirection_count = 5};
    esp_http_client_handle_t h = esp_http_client_init(&hc);
    if (esp_http_client_open(h, 0) != ESP_OK) { ERR("wget: no answer"); esp_http_client_cleanup(h); return; }
    esp_http_client_fetch_headers(h);
    int st = esp_http_client_get_status_code(h);
    FILE *f = NULL;
    char p[256];
    if (file && *file)
    {
        full_path(file, p, sizeof(p));
        f = fopen(p, "wb");
        if (!f) ERR("wget: can't write %s", p);
    }
    char buf[1024];
    int n, total = 0, shown = 0;
    while ((n = esp_http_client_read(h, buf, sizeof(buf) - 1)) > 0)
    {
        total += n;
        if (f) fwrite(buf, 1, n, f);
        else if (shown < 1500)
        {
            buf[n] = 0;
            for (int i = 0; i < n; i++) if ((unsigned char)buf[i] < 32 && buf[i] != '\n') buf[i] = ' ';
            OUT("%s", buf);
            shown += n;
        }
    }
    if (f) fclose(f);
    esp_http_client_close(h);
    esp_http_client_cleanup(h);
    char sz[16];
    size_text(total, sz, sizeof(sz));
    if (f) OK("HTTP %d, saved %s to %s", st, sz, p);
    else tprintf(C_MUTED, "HTTP %d, %s%s", st, sz, total > shown ? " (only the start shown)" : "");
}

// calc: + - * / % ^ ( ) and numbers
static const char *cp;
static double expr(void);
static double atom(void)
{
    while (*cp == ' ') cp++;
    if (*cp == '(') { cp++; double v = expr(); while (*cp == ' ') cp++; if (*cp == ')') cp++; return v; }
    if (*cp == '-') { cp++; return -atom(); }
    if (!strncmp(cp, "pi", 2)) { cp += 2; return M_PI; }
    if (!strncmp(cp, "sqrt", 4)) { cp += 4; return sqrt(atom()); }
    char *e;
    double v = strtod(cp, &e);
    cp = e;
    return v;
}
static double power(void)
{
    double v = atom();
    while (*cp == ' ') cp++;
    if (*cp == '^') { cp++; return pow(v, power()); }
    return v;
}
static double term(void)
{
    double v = power();
    for (;;)
    {
        while (*cp == ' ') cp++;
        if (*cp == '*' || *cp == 'x') { cp++; v *= power(); }
        else if (*cp == '/') { cp++; v /= power(); }
        else if (*cp == '%') { cp++; v = fmod(v, power()); }
        else return v;
    }
}
static double expr(void)
{
    double v = term();
    for (;;)
    {
        while (*cp == ' ') cp++;
        if (*cp == '+') { cp++; v += term(); }
        else if (*cp == '-') { cp++; v -= term(); }
        else return v;
    }
}

static void cmd_sysinfo(void)
{
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    OUT(BOARD_NAME " rev %d.%d, %d cores, " BOARD_MHZ, chip.revision / 100, chip.revision % 100, chip.cores);
    cmd_free();
    cmd_df();
    lk_info_t info;
    if (link_ping(&info)) OUT("Camera board: %s, camera %s, up %lu min", info.name, info.cam_ok ? info.cam_name : "-",
                              (unsigned long)(info.uptime_s / 60));
    cmd_wifi();
}

static void run(char *line)
{
    while (*line == ' ') line++;
    if (!*line) return;
    tprintf(C_ACCENT, "%s> %s", cwd, line);
    if (hist_n == 10) { memmove(hist[0], hist[1], sizeof(hist[0]) * 9); hist_n--; }
    strlcpy(hist[hist_n++], line, sizeof(hist[0]));
    char *arg = strchr(line, ' ');
    if (arg) { *arg++ = 0; while (*arg == ' ') arg++; if (!*arg) arg = NULL; }
    for (char *c = line; *c; c++) *c = tolower((unsigned char)*c);
    char p[256], q[256];
    if (!strcmp(line, "help") || !strcmp(line, "?")) cmd_help();
    else if (!strcmp(line, "ls") || !strcmp(line, "dir")) cmd_ls(arg);
    else if (!strcmp(line, "cd")) cmd_cd(arg);
    else if (!strcmp(line, "pwd")) OUT("%s", cwd);
    else if (!strcmp(line, "cat") || !strcmp(line, "type")) cmd_cat(arg);
    else if (!strcmp(line, "mkdir") || !strcmp(line, "md"))
    {
        if (!arg) { ERR("mkdir: which name?"); return; }
        full_path(arg, p, sizeof(p));
        if (mkdir(p, 0777) == 0) OK("made %s", p); else ERR("mkdir: can't make %s", p);
    }
    else if (!strcmp(line, "rmdir") || !strcmp(line, "rd"))
    {
        if (!arg) { ERR("rmdir: which folder?"); return; }
        full_path(arg, p, sizeof(p));
        if (rmdir(p) == 0) OK("removed %s", p); else ERR("rmdir: can't remove %s (is it empty?)", p);
    }
    else if (!strcmp(line, "rm") || !strcmp(line, "del"))
    {
        if (!arg) { ERR("rm: which file?"); return; }
        full_path(arg, p, sizeof(p));
        if (unlink(p) == 0) OK("deleted %s", p); else ERR("rm: can't delete %s", p);
    }
    else if (!strcmp(line, "touch"))
    {
        if (!arg) { ERR("touch: which file?"); return; }
        full_path(arg, p, sizeof(p));
        FILE *f = fopen(p, "a");
        if (f) { fclose(f); OK("ok %s", p); } else ERR("touch: can't make %s", p);
    }
    else if (!strcmp(line, "cp") || !strcmp(line, "copy") || !strcmp(line, "mv") || !strcmp(line, "move") || !strcmp(line, "ren"))
    {
        char *b = arg ? strchr(arg, ' ') : NULL;
        if (!b) { ERR("%s: needs 2 names: %s from to", line, line); return; }
        *b++ = 0;
        while (*b == ' ') b++;
        full_path(arg, p, sizeof(p));
        full_path(b, q, sizeof(q));
        bool move = line[0] == 'm' || line[0] == 'r';
        if (move && rename(p, q) == 0) OK("moved to %s", q);
        else if (copy_file(p, q)) { if (move) unlink(p); OK("%s to %s", move ? "moved" : "copied", q); }
        else ERR("%s: didn't work", line);
    }
    else if (!strcmp(line, "echo")) cmd_echo(arg);
    else if (!strcmp(line, "df")) cmd_df();
    else if (!strcmp(line, "free") || !strcmp(line, "mem")) cmd_free();
    else if (!strcmp(line, "uptime"))
    {
        int64_t s = esp_timer_get_time() / 1000000;
        OUT("running for %lld h %lld min %lld s", s / 3600, s / 60 % 60, s % 60);
    }
    else if (!strcmp(line, "date") || !strcmp(line, "time"))
    {
        if (!time_valid()) { ERR("the time isn't known yet (it comes from the internet)"); return; }
        time_t t = time(NULL);
        struct tm tm;
        localtime_r(&t, &tm);
        strftime(p, sizeof(p), "%A %d %B %Y, %H:%M:%S", &tm);
        OUT("%s", p);
    }
    else if (!strcmp(line, "wifi") || !strcmp(line, "ip")) cmd_wifi();
    else if (!strcmp(line, "scan")) cmd_scan();
    else if (!strcmp(line, "ping")) cmd_ping(arg);
    else if (!strcmp(line, "wget") || !strcmp(line, "get") || !strcmp(line, "curl")) cmd_wget(arg);
    else if (!strcmp(line, "calc") || !strcmp(line, "="))
    {
        if (!arg) { ERR("calc: like calc 2*(3+4)"); return; }
        cp = arg;
        double v = expr();
        OK("= %.10g", v);
    }
    else if (!strcmp(line, "sysinfo") || !strcmp(line, "neofetch")) cmd_sysinfo();
    else if (!strcmp(line, "ver")) OUT("All-in-one Terminal 1.0 (" BOARD_NAME ", built %s)", __DATE__);
    else if (!strcmp(line, "history")) for (int i = 0; i < hist_n; i++) OUT("%d  %s", i + 1, hist[i]);
    else if (!strcmp(line, "clear") || !strcmp(line, "cls")) { out_n = 0; scroll_up = 0; }
    else if (!strcmp(line, "reboot") || !strcmp(line, "restart")) { OK("restarting..."); show_now(); vTaskDelay(pdMS_TO_TICKS(500)); esp_restart(); }
    else if (!strcmp(line, "exit") || !strcmp(line, "quit")) exit_to_bootmenu();
    else ERR("unknown command: %s (type help)", line);
}

// START: pick a command from a list (no typing)
static void quick_list(void)
{
    static const char *cmds[] = {"help", "ls", "cd ..", "cd /sd", "df", "free", "sysinfo", "wifi", "scan",
                                 "ping google.com", "date", "uptime", "history", "clear", "reboot"};
    int n = sizeof(cmds) / sizeof(cmds[0]), sel = 0, top = 0;
    while (1)
    {
        if (sel < top) top = sel;
        if (sel >= top + 8) top = sel - 7;
        draw_term("click: run  ^/v: pick  C: close");
        gfx_round_rect(60, 30, 200, 186, 12, C_CARD);
        for (int k = 0; k < 8 && top + k < n; k++)
        {
            int i = top + k, y = 38 + k * 22;
            if (i == sel) gfx_round_rect(66, y - 2, 188, 20, 6, C_ACCENT);
            gfx_text(76, y, cmds[i], F_SMALL, i == sel ? C_SEL_TEXT : C_TEXT, 0);
        }
        lcd_flush();
        input_event_t ev = get_input();
        if (ev == EV_UP) { sel = (sel + n - 1) % n; snd_move(); }
        if (ev == EV_DOWN) { sel = (sel + 1) % n; snd_move(); }
        if (ev == EV_STOP || ev == EV_START) return;
        if (ev == EV_SELECT)
        {
            snd_select();
            char c[64];
            strlcpy(c, cmds[sel], sizeof(c));
            scroll_up = 0;
            run(c);
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

void terminal_app(void)
{
    out = heap_caps_calloc(SCROLLBACK, 64, MALLOC_CAP_SPIRAM);
    if (!out) exit_to_bootmenu();
    if (!sd_ok()) strlcpy(cwd, "/", sizeof(cwd));
    OK("All-in-one Terminal - type help");
    tprintf(C_MUTED, "click / B = type a command, MENU = pick one");
    char cmd[96] = "";
    while (1)
    {
        draw_term(NULL);
        lcd_flush();
        input_event_t ev = get_input();
        if (ev == EV_STOP) { snd_back(); exit_to_bootmenu(); }
        if (ev == EV_UP && scroll_up < out_n - T_ROWS && scroll_up < SCROLLBACK - T_ROWS) scroll_up++;
        if (ev == EV_DOWN && scroll_up > 0) scroll_up--;
        if (ev == EV_START) { snd_select(); quick_list(); }
        if (ev == EV_SELECT)
        {
            snd_select();
            // the last command is already typed: edit it or delete it
            strlcpy(cmd, hist_n ? hist[hist_n - 1] : "", sizeof(cmd));
            if (keyboard_input("COMMAND", "MENU = run it, C = delete", cmd, sizeof(cmd) - 1, "help", false))
            {
                scroll_up = 0;
                run(cmd);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}
