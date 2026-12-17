// Settings, country list and the WiFi screen (scan -> pick -> type the password -> connect -> saved in wifi.txt).
#include "station.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sfx.h"

// ---------------------------------------------------------------- country list

static void country_screen(void)
{
    int sel = 0, top = 0;
    for (int i = 0; i < country_count; i++)
        if (&countries[i] == country_current()) sel = i;
    const int ROWS = 8, RH = 23;
    while (1)
    {
        if (sel < top) top = sel;
        if (sel >= top + ROWS) top = sel - ROWS + 1;
        gfx_clear(C_BG);
        draw_header("COUNTRY", C_ORANGE);
        for (int r = 0; r < ROWS && top + r < country_count; r++)
        {
            int i = top + r, y = 28 + r * RH;
            bool hl = i == sel, cur = &countries[i] == country_current();
            if (hl) gfx_round_rect(6, y, SCREEN_W - 18, RH - 2, 8, C_ACCENT);
            gfx_text(16, y + 2, countries[i].name, F_NORMAL, hl ? C_SEL_TEXT : C_TEXT, 170);
            gfx_text(SCREEN_W - 18 - 8 - gfx_text_width(countries[i].city, F_SMALL), y + 4, countries[i].city, F_SMALL,
                     hl ? C_SEL_TEXT : C_MUTED, 0);
            if (cur) gfx_circle(10, y + RH / 2 - 1, 3, hl ? C_SEL_TEXT : C_ORANGE);
        }
        // scroll bar
        int bh = 184 * ROWS / country_count;
        gfx_round_rect(SCREEN_W - 7, 28, 4, 184, 2, C_LINE);
        gfx_round_rect(SCREEN_W - 7, 28 + (184 - bh) * sel / (country_count - 1), 4, bh, 2, C_ORANGE);
        draw_footer("Click: choose   B: back   (weather at the capital)");
        lcd_flush();

        input_event_t ev;
        while ((ev = get_input()) == EV_NONE) vTaskDelay(pdMS_TO_TICKS(10));
        if (ev == EV_TAP && tap_in(0, 28, SCREEN_W, ROWS * RH) && top + (tap_y - 28) / RH < country_count) { sel = top + (tap_y - 28) / RH; ev = EV_SELECT; }
        if (ev == EV_UP) { sel = (sel + country_count - 1) % country_count; snd_move(); }
        else if (ev == EV_DOWN) { sel = (sel + 1) % country_count; snd_move(); }
        else if (ev == EV_LEFT) { sel = sel > ROWS ? sel - ROWS : 0; snd_move(); }
        else if (ev == EV_RIGHT) { sel = sel + ROWS < country_count ? sel + ROWS : country_count - 1; snd_move(); }
        else if (ev == EV_STOP || ev == EV_START) { snd_back(); return; }
        else if (ev == EV_SELECT)
        {
            snd_select();
            strlcpy(cfg.country, countries[sel].name, sizeof(cfg.country));
            cfg.town[0] = 0;
            cfg.lat = countries[sel].lat;
            cfg.lon = countries[sel].lon;
            config_save();
            apply_timezone();
            weather_refresh();
            char m[60];
            snprintf(m, sizeof(m), "Packing my bags for %s...", countries[sel].city);
            show_message("Saved!", countries[sel].name, m, C_GREEN, 1400);
            return;
        }
    }
}

// ---------------------------------------------------------------- your own town

static void town_screen(void)
{
    if (!net_connected()) { show_message("WiFi needed", "Looking up a town needs the internet", NULL, C_ORANGE, 1800); return; }
    char text[40] = "";
    if (!keyboard_input("YOUR TOWN", "The weather of...", text, 38, "type a town or village", false) || strlen(text) < 2) return;
    gfx_clear(C_BG);
    draw_header("YOUR TOWN", C_ORANGE);
    draw_spinner(SCREEN_W / 2, 100, 16, C_ORANGE);
    gfx_text_center(SCREEN_W / 2, 134, "Looking on the map...", F_NORMAL, C_MUTED);
    lcd_flush();
    static EXT_RAM_BSS_ATTR place_t pl[7];
    int n = place_search(text, pl, 7), sel = 0;
    if (n <= 0)
    {
        show_message(n ? "No answer" : "Not found", n ? "The map didn't answer, try again" : "Is it spelled right?", NULL, C_ORANGE, 2000);
        return;
    }
    while (1)
    {
        gfx_clear(C_BG);
        draw_header("WHICH ONE?", C_ORANGE);
        for (int i = 0; i < n; i++)
        {
            int y = 28 + i * 27;
            bool hl = i == sel;
            gfx_round_rect(6, y, SCREEN_W - 12, 25, 8, hl ? C_ACCENT : C_CARD);
            int x = gfx_text(16, y + 4, pl[i].name, F_NORMAL, hl ? C_SEL_TEXT : C_WHITE, 150);
            gfx_text(x + 10, y + 6, pl[i].where, F_SMALL, hl ? C_SEL_TEXT : C_MUTED, SCREEN_W - 20 - x - 10);
        }
        draw_footer("Click or tap: this one   B: back");
        lcd_flush();
        input_event_t ev;
        while ((ev = get_input()) == EV_NONE) vTaskDelay(pdMS_TO_TICKS(10));
        if (ev == EV_TAP && tap_in(0, 28, SCREEN_W, n * 27)) { sel = (tap_y - 28) / 27; ev = EV_SELECT; }
        if (ev == EV_UP) { sel = (sel + n - 1) % n; snd_move(); }
        else if (ev == EV_DOWN) { sel = (sel + 1) % n; snd_move(); }
        else if (ev == EV_STOP || ev == EV_START) { snd_back(); return; }
        else if (ev == EV_SELECT)
        {
            snd_select();
            strlcpy(cfg.town, pl[sel].name, sizeof(cfg.town));
            cfg.lat = pl[sel].lat;
            cfg.lon = pl[sel].lon;
            for (int i = 0; i < country_count; i++)                       // in another country: its clock too
            {
                const char *w = pl[sel].where, *c = countries[i].name;
                size_t lw = strlen(w), lc = strlen(c);
                if (lw >= lc && !strcasecmp(w + lw - lc, c)) strlcpy(cfg.country, c, sizeof(cfg.country));
            }
            config_save();
            apply_timezone();
            weather_refresh();
            show_message("Saved!", cfg.town, "Asking the clouds above it...", C_GREEN, 1200);
            return;
        }
    }
}

// ---------------------------------------------------------------- settings

void settings_screen(void)
{
    int sel = 0;
    const int N = 8;
    bool confirm_forget = false;
    while (1)
    {
        gfx_clear(C_BG);
        draw_header("SETTINGS", C_ACCENT);
        const char *labels[8] = {"WiFi", "Country", "Town", "Temperature", "Clock", "Sound", "Cuckoo every hour",
                                 "Forget WiFi"};
        char vals[8][48] = {""};
        strlcpy(vals[0], net_connected() ? net_ssid() : "Not connected", sizeof(vals[0]));
        strlcpy(vals[1], cfg.country, sizeof(vals[1]));
        snprintf(vals[2], sizeof(vals[2]), "%s", cfg.town[0] ? cfg.town : country_current()->city);
        strlcpy(vals[3], cfg.fahrenheit ? "°F" : "°C", sizeof(vals[3]));
        strlcpy(vals[4], cfg.clock12 ? "12-hour" : "24-hour", sizeof(vals[4]));
        strlcpy(vals[5], cfg.sound ? "On" : "Off", sizeof(vals[5]));
        strlcpy(vals[6], cfg.chime ? "On" : "Off", sizeof(vals[6]));
        if (confirm_forget) strlcpy(vals[7], "Click again to forget", sizeof(vals[7]));
        for (int i = 0; i < N; i++)
        {
            int y = 28 + i * 21;
            bool hl = i == sel;
            if (hl) gfx_round_rect(6, y, SCREEN_W - 12, 20, 7, C_ACCENT);
            uint16_t fg = hl ? C_SEL_TEXT : (i == 7 ? C_RED : C_TEXT);
            gfx_text(16, y + 2, labels[i], F_NORMAL, fg, 0);
            if (vals[i][0])
                gfx_text(SCREEN_W - 16 - gfx_text_width(vals[i], F_NORMAL), y + 2, vals[i], F_NORMAL,
                         hl ? C_SEL_TEXT : (i == 7 ? C_RED : C_MUTED), 0);
        }
        // info line: takes turns showing the connection, a joke about the signal and the weather age
        gfx_round_rect(6, 198, SCREEN_W - 12, 22, 8, C_CARD);
        char a[64];
        weather_t w;
        int which = (int)(now_ms() / 3000) % 3;
        if (!net_connected()) strcpy(a, which ? "Offline - no new weather now" : "Settings are saved in config.txt");
        else if (which == 0) snprintf(a, sizeof(a), "IP %s   Signal %d dBm", net_ip(), net_rssi());
        else if (which == 1) strlcpy(a, fun_signal(net_rssi()), sizeof(a));
        else if (weather_get(&w)) snprintf(a, sizeof(a), "Weather updated %d min ago", (int)((now_ms() - w.fetched_ms) / 60000));
        else strcpy(a, "Still waiting for the clouds...");
        gfx_text_center(SCREEN_W / 2, 202, a, F_SMALL, which == 1 && net_connected() ? C_YELLOW : C_MUTED);
        draw_footer("Click: change   # or B: back");
        lcd_flush();

        input_event_t ev;
        int64_t idle = now_ms();
        while ((ev = get_input()) == EV_NONE && now_ms() - idle < 1000) vTaskDelay(pdMS_TO_TICKS(10));
        if (ev == EV_NONE) continue;   // redraw once a second (signal, minutes)
        if (ev == EV_TAP && tap_in(0, 28, SCREEN_W, N * 21)) { if ((tap_y - 28) / 21 != sel) confirm_forget = false; sel = (tap_y - 28) / 21; ev = EV_SELECT; }
        if (ev != EV_SELECT) confirm_forget = false;
        if (ev == EV_UP) { sel = (sel + N - 1) % N; snd_move(); }
        else if (ev == EV_DOWN) { sel = (sel + 1) % N; snd_move(); }
        else if (ev == EV_STOP || ev == EV_START) { snd_back(); return; }
        else if (ev == EV_SELECT)
        {
            snd_select();
            if (sel == 0) { wifi_screen(); if (net_connected()) return; }
            else if (sel == 1) country_screen();
            else if (sel == 2) town_screen();
            else if (sel == 3) { cfg.fahrenheit = !cfg.fahrenheit; config_save(); apply_timezone(); }
            else if (sel == 4) { cfg.clock12 = !cfg.clock12; config_save(); }
            else if (sel == 5)
            {
                cfg.sound = !cfg.sound;
                sfx_set_enabled(cfg.sound);
                config_save();
                if (cfg.sound) tune_hello();
            }
            else if (sel == 6)
            {
                cfg.chime = !cfg.chime;
                config_save();
                if (cfg.chime) tune_cuckoo(1);
            }
            else if (!confirm_forget) confirm_forget = true;
            else
            {
                confirm_forget = false;
                wifi_file_delete();
                net_forget();
                tune_offline();
                show_message("WiFi forgotten", "The password is gone from this device", "Who are you again? I forgot.", C_ORANGE, 1800);
            }
        }
    }
}

// ---------------------------------------------------------------- WiFi

static conn_state_t connect_and_wait(const char *ssid, const char *pass)
{
    net_connect(ssid, pass);
    int64_t start = now_ms();
    while (1)
    {
        conn_state_t s = net_conn_state();
        if (s != CONN_BUSY) return s;
        gfx_clear(C_BG);
        draw_header("WIFI", C_ACCENT);
        draw_spinner(SCREEN_W / 2, 92, 16, C_ACCENT);
        gfx_text_center(SCREEN_W / 2, 122, "Connecting to", F_NORMAL, C_MUTED);
        gfx_text_center(SCREEN_W / 2, 142, ssid, F_BOLD, C_WHITE);
        gfx_text_center(SCREEN_W / 2, 168, fun_connecting((int)((now_ms() - start) / 2500)), F_SMALL, C_YELLOW);
        char t[32];
        snprintf(t, sizeof(t), "%d s", (int)((now_ms() - start) / 1000));
        gfx_text_center(SCREEN_W / 2, 190, t, F_SMALL, C_DIM);
        draw_footer("B: cancel");
        lcd_flush();
        static int64_t last_blip;
        if (now_ms() - last_blip > 700) { sfx_tone(1500, 6); last_blip = now_ms(); }   // little "searching" blip
        for (int i = 0; i < 8; i++)
        {
            if (get_input() == EV_STOP) { snd_back(); return CONN_FAILED; }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
}

// Returns true when connected.
static bool join(const ap_t *ap)
{
    char pass[65] = "";
    bool ask = !wifi_known(ap->ssid, pass, sizeof(pass)) && ap->secure;   // a network we know: no typing, connect right away
    while (1)
    {
        char sub[48];
        snprintf(sub, sizeof(sub), "for  %s", ap->ssid);
        if (ask && !keyboard_input("WIFI PASSWORD", sub, pass, 63, "type the password (no peeking!)", true)) return false;
        conn_state_t r = connect_and_wait(ap->ssid, ap->secure ? pass : "");
        if (r == CONN_OK)
        {
            wifi_file_save(ap->ssid, ap->secure ? pass : "");
            tune_connected();
            show_message("Connected!", fun_connected((int)(now_ms() / 1000)), "Next time I connect by myself", C_GREEN, 1500);
            return true;
        }
        if (r == CONN_WRONG_PASSWORD && ap->secure)
        {
            tune_wrong();
            show_message("Wrong password", fun_wrong_password((int)(now_ms() / 1000)), "Check it and try again", C_RED, 1800);
            ask = true;
            continue;   // back to the keyboard, the text is still there
        }
        tune_wrong();
        show_message("Couldn't connect", r == CONN_NOT_FOUND ? "The network is out of reach." : "The network didn't answer.",
                     "Move closer or try again", C_ORANGE, 1800);
        return false;
    }
}

void wifi_screen(void)
{
    static EXT_RAM_BSS_ATTR ap_t aps[24];
    int n = 0, sel = 0, top = 0;
    bool rescan = true;
    const int ROWS = 7, RH = 26;
    while (1)
    {
        if (rescan)
        {
            gfx_clear(C_BG);
            draw_header("WIFI NETWORKS", C_ACCENT);
            draw_spinner(SCREEN_W / 2, 100, 16, C_ACCENT);
            gfx_text_center(SCREEN_W / 2, 134, "Looking for WiFi networks...", F_NORMAL, C_MUTED);
            gfx_text_center(SCREEN_W / 2, 158, fun_scanning((int)(now_ms() / 1000)), F_SMALL, C_YELLOW);
            lcd_flush();
            sfx_tone(900, 20);
            sfx_tone(1200, 20);
            n = net_scan(aps, 24);
            sfx_tone(n ? 1500 : 400, 40);
            sel = top = 0;
            rescan = false;
        }
        if (sel < top) top = sel;
        if (sel >= top + ROWS) top = sel - ROWS + 1;

        gfx_clear(C_BG);
        draw_header("WIFI NETWORKS", C_ACCENT);
        if (n == 0)
        {
            gfx_text_center(SCREEN_W / 2, 90, "No WiFi found", F_BOLD, C_WHITE);
            gfx_text_center(SCREEN_W / 2, 114, "Are we in a cave? Press D to look again", F_SMALL, C_MUTED);
        }
        for (int r = 0; r < ROWS && top + r < n; r++)
        {
            int i = top + r, y = 28 + r * RH;
            bool hl = i == sel;
            bool is_cur = net_connected() && !strcmp(net_ssid(), aps[i].ssid);
            bool is_saved = !is_cur && wifi_known(aps[i].ssid, NULL, 0);
            if (hl) gfx_round_rect(4, y, SCREEN_W - 14, RH - 2, 8, C_ACCENT);
            uint16_t fg = hl ? C_SEL_TEXT : C_TEXT;
            wifi_bars(12, y + 4, aps[i].rssi, hl ? C_SEL_TEXT : C_WHITE, hl ? th.accent_soft : C_LINE);
            const char *tag = is_cur ? "Connected" : is_saved ? "Known" : NULL;
            int tag_w = tag ? gfx_text_width(tag, F_SMALL) + 12 : 0;
            gfx_text(38, y + 4, aps[i].ssid, F_NORMAL, fg, 230 - tag_w);
            if (tag)
            {
                int tx = SCREEN_W - 36 - tag_w;
                gfx_round_rect(tx, y + 5, tag_w, 15, 7, hl ? C_SEL_TEXT : (is_cur ? C_GREEN : C_CARD2));
                gfx_text(tx + 6, y + 6, tag, F_SMALL, hl ? C_ACCENT : (is_cur ? C_SEL_TEXT : C_MUTED), 0);
            }
            if (aps[i].secure) draw_lock(SCREEN_W - 30, y + 5, hl ? C_SEL_TEXT : C_MUTED);
        }
        if (n > ROWS)
        {
            int bh = 182 * ROWS / n;
            gfx_round_rect(SCREEN_W - 7, 28, 4, 182, 2, C_LINE);
            gfx_round_rect(SCREEN_W - 7, 28 + (182 - bh) * sel / (n - 1), 4, bh, 2, C_ACCENT);
        }
        draw_footer("Click: connect   D: scan again   B: back");
        lcd_flush();

        input_event_t ev;
        bool was_on = net_connected();
        while ((ev = get_input()) == EV_NONE && net_connected() == was_on) vTaskDelay(pdMS_TO_TICKS(10));
        if (ev == EV_TAP && tap_in(0, 28, SCREEN_W, ROWS * RH) && top + (tap_y - 28) / RH < n) { sel = top + (tap_y - 28) / RH; ev = EV_SELECT; }
        else if (ev == EV_TAP && tap_y > SCREEN_H - 24) ev = EV_OPTION;                 // the line at the bottom: scan again
        if (ev == EV_UP && n) { sel = (sel + n - 1) % n; snd_move(); }
        else if (ev == EV_DOWN && n) { sel = (sel + 1) % n; snd_move(); }
        else if (ev == EV_OPTION) { snd_select(); rescan = true; }
        else if (ev == EV_STOP || ev == EV_START) { snd_back(); return; }
        else if (ev == EV_SELECT && n)
        {
            snd_select();
            if (net_connected() && !strcmp(net_ssid(), aps[sel].ssid))
                show_message("Already connected", aps[sel].ssid, "We're already best friends.", C_GREEN, 1200);
            else if (join(&aps[sel]))
                return;
        }
    }
}

// Wait for the internet without asking: with a saved network (wifi.txt) it just shows
// "Connecting to <name>..." until it's online. Only when nothing is saved, or it didn't work after
// 20 seconds, it offers the WiFi list. true = online, false = the user went back (B).
bool wait_for_wifi(const char *title)
{
    bool saved = wifi_known_count() > 0;
    int64_t start = now_ms();
    while (!net_connected())
    {
        bool waiting = saved && now_ms() - start < 20000;
        gfx_clear(C_BG);
        draw_header(title, C_ACCENT);
        if (waiting)
        {
            draw_spinner(SCREEN_W / 2, 96, 18, C_ACCENT);
            char t[64];
            snprintf(t, sizeof(t), "Connecting to %s...", wifi_known_name(0));
            gfx_text_center(SCREEN_W / 2, 132, t, F_BOLD, C_WHITE);
            gfx_text_center(SCREEN_W / 2, 156, fun_connecting((int)(now_ms() / 3000)), F_SMALL, C_MUTED);
            draw_footer("Click: pick another WiFi   B: back");
        }
        else
        {
            gfx_text_center(SCREEN_W / 2, 56, saved ? "Can't reach the WiFi" : "No WiFi saved yet", F_BOLD, C_WHITE);
            gfx_text_center(SCREEN_W / 2, 80, saved ? "None of the networks I know is here" : "Pick your network once, it connects by itself after that.",
                            F_SMALL, C_MUTED);
            wifi_link(140);
            draw_footer("Click: WiFi list   B: back");
        }
        lcd_flush();
        input_event_t ev = get_input();
        if (ev == EV_STOP) return false;
        if (ev == EV_SELECT || (ev == EV_TAP && tap_y > 24))
        {
            snd_select();
            wifi_screen();
            saved = wifi_known_count() > 0;
            start = now_ms();
        }
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    return true;
}
