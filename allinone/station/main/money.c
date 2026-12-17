// Money: type an amount in one currency, see it in the others. The rates of today come from open.er-api.com (free).
// Digits = type, * = the dot, C = delete, up / down = the row you type in, D = another currency in this row, B = back.
#include "station.h"
#include "sfx.h"
#include "flags.h"
#include "pad.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "cJSON.h"
#include "nvs.h"

#define GREEN HEX(0x55DB9A)
#define ROWS 6
static char cur[ROWS][4] = {"EUR", "USD", "GBP", "TRY", "JPY", "CHF"};
static struct { char code[4]; double rate; } *rates;
static int rate_n;
static char day[20];

static double rate_of(const char *c) { for (int i = 0; i < rate_n; i++) if (!strcmp(rates[i].code, c)) return rates[i].rate; return 0; }

static const char *cur_name(const char *c)
{
    static const char *const N[][2] = {
        {"EUR", "Euro"}, {"USD", "US dollar"}, {"GBP", "British pound"}, {"TRY", "Turkish lira"}, {"JPY", "Japanese yen"}, {"CHF", "Swiss franc"},
        {"CAD", "Canadian dollar"}, {"AUD", "Australian dollar"}, {"CNY", "Chinese yuan"}, {"INR", "Indian rupee"}, {"PLN", "Polish zloty"},
        {"SEK", "Swedish krona"}, {"NOK", "Norwegian krone"}, {"DKK", "Danish krone"}, {"CZK", "Czech koruna"}, {"HUF", "Hungarian forint"},
        {"RON", "Romanian leu"}, {"MAD", "Moroccan dirham"}, {"BRL", "Brazilian real"}, {"MXN", "Mexican peso"}, {"KRW", "South Korean won"},
        {"ZAR", "South African rand"}, {"RUB", "Russian ruble"}, {"UAH", "Ukrainian hryvnia"}, {"AED", "UAE dirham"}, {"SAR", "Saudi riyal"},
        {"THB", "Thai baht"}, {"IDR", "Indonesian rupiah"}, {"EGP", "Egyptian pound"}, {"NZD", "New Zealand dollar"}, {"SGD", "Singapore dollar"},
        {"HKD", "Hong Kong dollar"}, {"ARS", "Argentine peso"}, {"ISK", "Icelandic krona"}, {"ILS", "Israeli shekel"}, {"PHP", "Philippine peso"},
        {"VND", "Vietnamese dong"}, {"NGN", "Nigerian naira"}, {"KES", "Kenyan shilling"}, {"CDF", "Congolese franc"}, {"DZD", "Algerian dinar"},
        {"TND", "Tunisian dinar"}, {"PKR", "Pakistani rupee"}, {"COP", "Colombian peso"}, {"CLP", "Chilean peso"}, {"GEL", "Georgian lari"}};
    for (int i = 0; i < (int)(sizeof(N) / sizeof(N[0])); i++) if (!strcmp(N[i][0], c)) return N[i][1];
    return "";
}

static bool load_rates(void)
{
    char *b = net_fetch("https://open.er-api.com/v6/latest/EUR", 16 * 1024);
    cJSON *root = b ? cJSON_Parse(b) : NULL, *it, *t = cJSON_GetObjectItem(root, "time_last_update_utc");
    free(b);
    if (!rates) rates = calloc(200, sizeof(rates[0]));
    rate_n = 0;
    cJSON_ArrayForEach(it, cJSON_GetObjectItem(root, "rates"))
        if (rate_n < 200 && cJSON_IsNumber(it) && it->string && strlen(it->string) == 3 && it->valuedouble > 0)
        {
            strlcpy(rates[rate_n].code, it->string, 4);
            rates[rate_n++].rate = it->valuedouble;
        }
    if (cJSON_IsString(t) && strlen(t->valuestring) > 16) snprintf(day, sizeof(day), "%.11s", t->valuestring + 5);   // "Thu, 17 Dec 2026 00:..."
    cJSON_Delete(root);
    return rate_n > 0;
}

static void store(void)
{
    nvs_handle_t h;
    if (nvs_open("money", NVS_READWRITE, &h) == ESP_OK) { nvs_set_blob(h, "cur", cur, sizeof(cur)); nvs_commit(h); nvs_close(h); }
}

static bool pick(char *code)
{
    int sel = 0, top = 0;
    for (int i = 0; i < rate_n; i++) if (!strcmp(rates[i].code, code)) sel = i;
    const int R = 8, RH = 23;
    while (1)
    {
        if (sel < top) top = sel;
        if (sel >= top + R) top = sel - R + 1;
        gfx_clear(C_BG);
        draw_header("WHICH MONEY?", GREEN);
        for (int r = 0; r < R && top + r < rate_n; r++)
        {
            int i = top + r, y = 28 + r * RH;
            bool hl = i == sel;
            if (hl) gfx_round_rect(6, y, SCREEN_W - 18, RH - 2, 8, C_ACCENT);
            char cc[3] = {rates[i].code[0], rates[i].code[1], 0};
            flag_draw(cc, 14, y + 3);
            gfx_text(42, y + 2, rates[i].code, F_BOLD, hl ? C_SEL_TEXT : C_WHITE, 0);
            gfx_text(92, y + 4, cur_name(rates[i].code), F_SMALL, hl ? C_SEL_TEXT : C_MUTED, 200);
        }
        int bh = 184 * R / rate_n;
        gfx_round_rect(SCREEN_W - 7, 28, 4, 184, 2, C_LINE);
        gfx_round_rect(SCREEN_W - 7, 28 + (184 - bh) * sel / (rate_n - 1), 4, bh, 2, GREEN);
        draw_footer("A or tap: this one   < >: page   B: back");
        lcd_flush();
        input_event_t ev;
        while ((ev = get_input()) == EV_NONE) vTaskDelay(pdMS_TO_TICKS(10));
        if (ev == EV_TAP && tap_in(0, 28, SCREEN_W, R * RH) && top + (tap_y - 28) / RH < rate_n) { sel = top + (tap_y - 28) / RH; ev = EV_SELECT; }
        if (ev == EV_UP) { sel = (sel + rate_n - 1) % rate_n; snd_move(); }
        if (ev == EV_DOWN) { sel = (sel + 1) % rate_n; snd_move(); }
        if (ev == EV_LEFT) sel = sel > R ? sel - R : 0;
        if (ev == EV_RIGHT) sel = sel + R < rate_n ? sel + R : rate_n - 1;
        if (ev == EV_STOP) { snd_back(); return false; }
        if (ev == EV_SELECT) { snd_select(); strlcpy(code, rates[sel].code, 4); return true; }
    }
}

static void nice(char *o, int len, double v)        // 1234567.891 -> 1 234 567.89
{
    char t[40];
    snprintf(t, sizeof(t), v != 0 && v < 0.1 ? "%.4f" : "%.2f", v);
    int dot = strcspn(t, "."), k = 0;
    for (int i = 0; t[i] && k < len - 2; i++)
    {
        if (i && i < dot && (dot - i) % 3 == 0) o[k++] = ' ';
        o[k++] = t[i];
    }
    o[k] = 0;
}

void money_app(void)
{
    if (!wait_for_wifi("MONEY")) exit_to_bootmenu();
    nvs_handle_t h;
    size_t n = sizeof(cur);
    if (nvs_open("money", NVS_READONLY, &h) == ESP_OK) { nvs_get_blob(h, "cur", cur, &n); nvs_close(h); }
    gfx_clear(C_BG);
    draw_header("MONEY", GREEN);
    draw_spinner(SCREEN_W / 2, 100, 14, GREEN);
    gfx_text_center(SCREEN_W / 2, 130, "Asking for today's rates...", F_NORMAL, C_MUTED);
    lcd_flush();
    if (!load_rates() && !load_rates()) { show_message("No answer", "The rates didn't come", "Try again later", C_ORANGE, 2500); exit_to_bootmenu(); }
    char amount[14] = "10";
    int row = 0;
    bool fresh = true, dirty = true;                 // fresh: the next digit starts a new number
    int64_t last = 0;
    key_c_own = true;
    while (1)
    {
        if (dirty || now_ms() - last > 500)
        {
            dirty = false;
            last = now_ms();
            gfx_clear(C_BG);
            draw_header("MONEY", GREEN);
            double base = rate_of(cur[row]), eur = base > 0 ? atof(amount) / base : 0;
            for (int i = 0; i < ROWS; i++)
            {
                int y = 28 + i * 32;
                bool hl = i == row;
                gfx_round_rect(6, y, SCREEN_W - 12, 29, 9, hl ? C_ACCENT : C_CARD);
                char cc[3] = {cur[i][0], cur[i][1], 0}, t[40];
                flag_draw(cc, 14, y + 7);
                gfx_text(42, y + 6, cur[i], F_BOLD, hl ? C_SEL_TEXT : C_WHITE, 0);
                gfx_text(90, y + 8, cur_name(cur[i]), F_SMALL, hl ? C_SEL_TEXT : C_MUTED, 110);
                if (hl) snprintf(t, sizeof(t), "%s%s", amount, (now_ms() / 500) % 2 ? "_" : " ");
                else nice(t, sizeof(t), eur * rate_of(cur[i]));
                gfx_text(SCREEN_W - 16 - gfx_text_width(t, F_BOLD), y + 6, t, F_BOLD, hl ? C_SEL_TEXT : GREEN, 0);
            }
            draw_footer("0-9 type   * dot   C delete   D other money   B home");
            lcd_flush();
        }
        pad_typing();
        input_event_t ev = get_input();
        int k = pad_char();
        if (ev != EV_NONE || k) dirty = true;
        int l = strlen(amount);
        if ((k >= '0' && k <= '9') || k == '*')
        {
            if (fresh) l = 0;
            fresh = false;
            if (k == '*') { if (!l) amount[l++] = '0'; amount[l] = 0; if (!strchr(amount, '.') && l < 11) { amount[l++] = '.'; amount[l] = 0; } }
            else if (l < 11) { if (l == 1 && amount[0] == '0') l = 0; amount[l++] = k; amount[l] = 0; }
            snd_key();
        }
        if (ev == EV_C) { if (l > 1) amount[l - 1] = 0; else strcpy(amount, "0"); fresh = false; snd_delete(); }
        int to = row;
        if (ev == EV_TAP && tap_in(0, 28, SCREEN_W, ROWS * 32)) { int i = (tap_y - 28) / 32; if (tap_x < 88) { to = i; ev = EV_OPTION; } else to = i; }
        if (ev == EV_UP) to = (row + ROWS - 1) % ROWS;
        if (ev == EV_DOWN) to = (row + 1) % ROWS;
        if (to != row)                               // the same amount of money, typed in another row
        {
            double v = rate_of(cur[row]) > 0 ? atof(amount) / rate_of(cur[row]) * rate_of(cur[to]) : 0;
            snprintf(amount, sizeof(amount), "%.2f", v > 99999999 ? 99999999 : v);
            row = to;
            fresh = true;
            snd_move();
        }
        if (ev == EV_OPTION || ev == EV_SELECT) { if (pick(cur[row])) store(); dirty = true; }
        if (ev == EV_STOP) { snd_back(); exit_to_bootmenu(); }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
