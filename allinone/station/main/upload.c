// PC Transfer: send files over WiFi. The web page itself is in common/webui.c (the same page also shows the live
// screen); this is the screen with the address, the QR code and what comes in. B = stop (back to the home screen).
#include "station.h"
#include "sfx.h"
#include "webui.h"
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_wifi.h"
#include "qrcode.h"

// the QR code: made once (esp_qrcode_generate), kept as a little picture of modules
static EXT_RAM_BSS_ATTR uint8_t qr_mod[45][45];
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
    for (int i = 0; i < 40 && !webui_running(); i++) vTaskDelay(pdMS_TO_TICKS(100));
    if (!webui_running()) { show_message("The web page is off", "Switch it on: Settings > Phone & WiFi", NULL, C_ORANGE, 2500); exit_to_bootmenu(); }
    char url[48], full[64];
    snprintf(url, sizeof(url), "http://%s", net_ip());
    snprintf(full, sizeof(full), "%s/?p=%s#files", url, webui_code());   // (the QR code has the code in it)
    sfx_play((const int[]){660, 70, 880, 70, 1320, 120, 0});
    esp_qrcode_config_t qc = ESP_QRCODE_CONFIG_DEFAULT();
    qc.display_func = qr_keep;
    qc.max_qrcode_version = 4;
    qc.qrcode_ecc_level = ESP_QRCODE_ECC_LOW;
    esp_qrcode_generate(&qc, full);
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
        gfx_text(x, 100, "Code:", F_NORMAL, C_MUTED, 0);
        gfx_text(x + 44, 98, webui_code(), F_BOLD, C_YELLOW, 0);
        gfx_text(x, 122, "Drop songs, videos and", F_SMALL, C_TEXT, 0);
        gfx_text(x, 136, "pictures under \"Files\": they", F_SMALL, C_TEXT, 0);
        gfx_text(x, 150, "go into the right folder.", F_SMALL, C_TEXT, 0);
        webui_up_t up;
        webui_upload(&up);
        bool busy = up.busy;
        int files_done = up.done, files_failed = up.failed;

        // what's happening
        gfx_round_rect(8, 180, 304, 40, 10, C_CARD);
        char t[96], a[24], b[24];
        if (busy)
        {
            int64_t g = up.got, w = up.want, ms = now_ms() - up.start_ms;
            int pct = w > 0 ? (int)(g * 100 / w) : 0;
            fmt_size(a, sizeof(a), g);
            fmt_size(b, sizeof(b), ms > 200 ? g * 1000 / ms : 0);
            snprintf(t, sizeof(t), "Receiving %s", up.now);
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
            snprintf(t, sizeof(t), files_failed ? "Last: %s   (%d failed)" : "Last: %s", up.last, files_failed);
            gfx_text(16, 201, t, F_SMALL, C_MUTED, 288);
        }
        else
        {
            draw_spinner(28, 200, 8, C_ACCENT);
            gfx_text(46, 192, "Waiting for files...", F_BOLD_S, C_MUTED, 0);
        }
        if (files_done != last_done) { last_done = files_done; sfx_play((const int[]){1046, 50, 1568, 80, 0}); }
        draw_footer("Keep this screen open while sending    B: stop");
        lcd_flush();
        input_event_t e = get_input();
        if (e == EV_STOP)
        {
            if (busy) { show_message("Still receiving...", "Wait until the file is done.", NULL, C_ORANGE, 1200); continue; }
            snd_back();
            exit_to_bootmenu();
        }
        vTaskDelay(pdMS_TO_TICKS(busy ? 120 : 60));
    }
}
