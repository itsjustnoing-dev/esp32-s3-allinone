// Settings, country list and the WiFi screen (scan -> pick -> type the password -> connect -> saved in wifi.txt).
#include "station.h"
#include <stdio.h>
#include <string.h>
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
        draw_header("CHOOSE YOUR COUNTRY", C_ORANGE);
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
        if (ev == EV_UP) { sel = (sel + country_count - 1) % country_count; snd_move(); }
        else if (ev == EV_DOWN) { sel = (sel + 1) % country_count; snd_move(); }
        else if (ev == EV_LEFT) { sel = sel > ROWS ? sel - ROWS : 0; snd_move(); }
        else if (ev == EV_RIGHT) { sel = sel + ROWS < country_count ? sel + ROWS : country_count - 1; snd_move(); }
        else if (ev == EV_STOP || ev == EV_START) { snd_back(); return; }
        else if (ev == EV_SELECT)
        {
            snd_select();
            strlcpy(cfg.country, countries[sel].name, sizeof(cfg.country));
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
        const char *labels[8] = {"WiFi", "Country", "Temperature", "Clock", "Sound", "Cuckoo every hour",
                                 "Forget WiFi", "Back to Boot Manager"};
        char vals[8][48] = {""};
        strlcpy(vals[0], net_connected() ? net_ssid() : "Not connected", sizeof(vals[0]));
        strlcpy(vals[1], cfg.country, sizeof(vals[1]));
        strlcpy(vals[2], cfg.fahrenheit ? "°F" : "°C", sizeof(vals[2]));
        strlcpy(vals[3], cfg.clock12 ? "12-hour" : "24-hour", sizeof(vals[3]));
        strlcpy(vals[4], cfg.sound ? "On" : "Off", sizeof(vals[4]));
        strlcpy(vals[5], cfg.chime ? "On" : "Off", sizeof(vals[5]));
        if (confirm_forget) strlcpy(vals[6], "Click again to forget", sizeof(vals[6]));
        for (int i = 0; i < N; i++)
        {
            int y = 28 + i * 21;
            bool hl = i == sel;
            if (hl) gfx_round_rect(6, y, SCREEN_W - 12, 20, 7, C_ACCENT);
            uint16_t fg = hl ? C_SEL_TEXT : (i == 6 ? C_RED : C_TEXT);
            gfx_text(16, y + 2, labels[i], F_NORMAL, fg, 0);
            if (vals[i][0])
                gfx_text(SCREEN_W - 16 - gfx_text_width(vals[i], F_NORMAL), y + 2, vals[i], F_NORMAL,
                         hl ? C_SEL_TEXT : (i == 6 ? C_RED : C_MUTED), 0);
        }
        // info line: takes turns showing the connection, a joke about the signal and the weather age
        gfx_round_rect(6, 198, SCREEN_W - 12, 22, 8, C_CARD);
        char a[64];
        weather_t w;
        int which = (int)(now_ms() / 3000) % 3;
        if (!net_connected()) strcpy(a, which ? "Offline - only the DHT11 works" : "Settings are saved in config.txt");
        else if (which == 0) snprintf(a, sizeof(a), "IP %s   Signal %d dBm", net_ip(), net_rssi());
        else if (which == 1) strlcpy(a, fun_signal(net_rssi()), sizeof(a));
        else if (weather_get(&w)) snprintf(a, sizeof(a), "Weather updated %d min ago", (int)((now_ms() - w.fetched_ms) / 60000));
        else strcpy(a, "Still waiting for the clouds...");
        gfx_text_center(SCREEN_W / 2, 202, a, F_SMALL, which == 1 && net_connected() ? C_YELLOW : C_MUTED);
        draw_footer("Click: change   START or B: back");
        lcd_flush();

        input_event_t ev;
        int64_t idle = now_ms();
        while ((ev = get_input()) == EV_NONE && now_ms() - idle < 1000) vTaskDelay(pdMS_TO_TICKS(10));
        if (ev == EV_NONE) continue;   // redraw once a second (signal, minutes)
        if (ev != EV_SELECT) confirm_forget = false;
        if (ev == EV_UP) { sel = (sel + N - 1) % N; snd_move(); }
        else if (ev == EV_DOWN) { sel = (sel + 1) % N; snd_move(); }
        else if (ev == EV_STOP || ev == EV_START) { snd_back(); return; }
        else if (ev == EV_SELECT)
        {
            snd_select();
            if (sel == 0) { wifi_screen(); if (net_connected()) return; }
            else if (sel == 1) country_screen();
            else if (sel == 2) { cfg.fahrenheit = !cfg.fahrenheit; config_save(); }
            else if (sel == 3) { cfg.clock12 = !cfg.clock12; config_save(); }
            else if (sel == 4)
            {
                cfg.sound = !cfg.sound;
                sfx_set_enabled(cfg.sound);
                config_save();
                if (cfg.sound) tune_hello();
            }
            else if (sel == 5)
            {
                cfg.chime = !cfg.chime;
                config_save();
                if (cfg.chime) tune_cuckoo(1);
            }
            else if (sel == 6)
            {
                if (!confirm_forget) confirm_forget = true;
                else
                {
                    confirm_forget = false;
                    net_forget();
                    tune_offline();
                    show_message("WiFi forgotten", "wifi.txt was deleted", "Who are you again? I forgot.", C_ORANGE, 1800);
                }
            }
            else exit_to_bootmenu();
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
    char saved_ssid[33] = "", pass[65] = "";
    char saved_pass[65] = "";
    if (wifi_file_load(saved_ssid, sizeof(saved_ssid), saved_pass, sizeof(saved_pass)) && !strcmp(saved_ssid, ap->ssid))
        strlcpy(pass, saved_pass, sizeof(pass));   // we know this one: the password is filled in already
    while (1)
    {
        char sub[48];
        snprintf(sub, sizeof(sub), "for  %s", ap->ssid);
        if (ap->secure && !keyboard_input("WIFI PASSWORD", sub, pass, 63, "type the password (no peeking!)", true)) return false;
        conn_state_t r = connect_and_wait(ap->ssid, ap->secure ? pass : "");
        if (r == CONN_OK)
        {
            wifi_file_save(ap->ssid, ap->secure ? pass : "");
            show_message("Connected!", fun_connected((int)(now_ms() / 1000)), "Saved in wifi.txt - next time I connect by myself", C_GREEN, 2400);
            return true;
        }
        if (r == CONN_WRONG_PASSWORD && ap->secure)
        {
            tune_wrong();
            show_message("Wrong password", fun_wrong_password((int)(now_ms() / 1000)), "Check it and try again", C_RED, 1800);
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
    static ap_t aps[24];
    int n = 0, sel = 0, top = 0;
    bool rescan = true;
    const int ROWS = 7, RH = 26;
    char saved_ssid[33] = "", saved_pass[65];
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
            if (!wifi_file_load(saved_ssid, sizeof(saved_ssid), saved_pass, sizeof(saved_pass))) saved_ssid[0] = 0;
        }
        if (sel < top) top = sel;
        if (sel >= top + ROWS) top = sel - ROWS + 1;

        gfx_clear(C_BG);
        draw_header("WIFI NETWORKS", C_ACCENT);
        if (n == 0)
        {
            gfx_text_center(SCREEN_W / 2, 90, "No WiFi found", F_BOLD, C_WHITE);
            gfx_text_center(SCREEN_W / 2, 114, "Are we in a cave? Press SELECT to look again", F_SMALL, C_MUTED);
        }
        for (int r = 0; r < ROWS && top + r < n; r++)
        {
            int i = top + r, y = 28 + r * RH;
            bool hl = i == sel;
            bool is_cur = net_connected() && !strcmp(net_ssid(), aps[i].ssid);
            bool is_saved = !is_cur && saved_ssid[0] && !strcmp(saved_ssid, aps[i].ssid);
            if (hl) gfx_round_rect(4, y, SCREEN_W - 14, RH - 2, 8, C_ACCENT);
            uint16_t fg = hl ? C_SEL_TEXT : C_TEXT;
            wifi_bars(12, y + 4, aps[i].rssi, hl ? C_SEL_TEXT : C_ACCENT, hl ? HEX(0x2A8F86) : C_LINE);
            const char *tag = is_cur ? "Connected" : is_saved ? "Saved" : NULL;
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
        draw_footer("Click: connect   SELECT: scan again   B: back");
        lcd_flush();

        input_event_t ev;
        while ((ev = get_input()) == EV_NONE) vTaskDelay(pdMS_TO_TICKS(10));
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
    char ssid[33] = "", pass[65];
    bool saved = wifi_file_load(ssid, sizeof(ssid), pass, sizeof(pass));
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
            snprintf(t, sizeof(t), "Connecting to %s...", ssid);
            gfx_text_center(SCREEN_W / 2, 132, t, F_BOLD, C_WHITE);
            gfx_text_center(SCREEN_W / 2, 156, fun_connecting((int)(now_ms() / 3000)), F_SMALL, C_MUTED);
            draw_footer("Click: pick another WiFi   B: back");
        }
        else
        {
            gfx_text_center(SCREEN_W / 2, 56, saved ? "Can't reach the WiFi" : "No WiFi saved yet", F_BOLD, C_WHITE);
            gfx_text_center(SCREEN_W / 2, 80, saved ? ssid : "Pick your network once, it connects by itself after that.",
                            F_SMALL, C_MUTED);
            wifi_link(140);
            draw_footer("Click: WiFi list   B: back");
        }
        lcd_flush();
        input_event_t ev = get_input();
        if (ev == EV_STOP) return false;
        if (ev == EV_SELECT)
        {
            snd_select();
            wifi_screen();
            saved = wifi_file_load(ssid, sizeof(ssid), pass, sizeof(pass));
            start = now_ms();
        }
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    return true;
}
