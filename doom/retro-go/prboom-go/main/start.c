// Our own DOOM start screen (instead of the retro-go launcher): same design as the Boot Manager.
// It lists the games (WAD files) in /sd/roms/doom on the camera board's SD card.
//   joystick up/down = choose, A / click / GPIO3 = play, B = back to the Boot Manager
//   touch: tap a game to play it, tap the arrow at the top left to go back
#include <rg_system.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include "start.h"

#pragma GCC diagnostic ignored "-Wformat-truncation"  // long names are cut on purpose

#ifdef RG_ALLINONE
#include "syscfg.h"
#endif

#define W 320
#define H 240
#ifdef RG_P4    // (our own bridge, p4/doom: the picture is in the byte order of the screen)
#define HEX0(c) ((((c) >> 8) & 0xF800) | (((c) >> 5) & 0x07E0) | (((c) & 0xFF) >> 3))
#define HEX(c) ((uint16_t)((HEX0(c) >> 8) | (HEX0(c) << 8)))
#else
#define HEX(c) ((((c) >> 8) & 0xF800) | (((c) >> 5) & 0x07E0) | (((c) & 0xFF) >> 3))
#endif
#define C_BG     HEX(0x0B0F17)
#define C_BAR    HEX(0x141B27)
#define C_CARD   HEX(0x1B2433)
#define C_CARD2  HEX(0x24304A)
#define C_TEXT   HEX(0xC9D3E0)
#define C_BRIGHT HEX(0xFFFFFF)
#define C_DIM    HEX(0x6C7A8E)
#define C_GOOD   HEX(0x40D060)
#define C_BAD    HEX(0xFF5C5C)

#define MAX_GAMES 64
#define LIST_Y 92
#define CARD_H 38
#define VISIBLE 3

typedef struct
{
    char path[RG_PATH_MAX];
    char title[40];
    char info[48];
    char badge[4];
    unsigned color;
    bool iwad;
    bool other;     // Heretic / Hexen / Strife: made with the DOOM engine, but this DOOM can't play them
    bool fits;      // (while picking the game for a mod) this game fits the mod
} game_t;

static game_t *games;
static int count;
static uint16_t *fb;
static rg_surface_t *surf;
static uint16_t accent;

// ------------------------------------------------------------------ drawing into our picture

static void rect(int x, int y, int w, int h, uint16_t c)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x;
    if (y + h > H) h = H - y;
    for (int j = 0; j < h; j++)
    {
        uint16_t *p = fb + (y + j) * W + x;
        for (int i = 0; i < w; i++) p[i] = c;
    }
}

static void round_rect(int x, int y, int w, int h, int r, uint16_t c)
{
    for (int j = 0; j < h; j++)
    {
        int inset = 0;
        int dy = j < r ? r - j : (j >= h - r ? j - (h - r - 1) : 0);
        if (dy) { while (inset < r && (r - inset) * (r - inset) + dy * dy > r * r) inset++; }
        rect(x + inset, y + j, w - inset * 2, 1, c);
    }
}

static void circle(int cx, int cy, int r, uint16_t c)
{
    for (int dy = -r; dy <= r; dy++)
    {
        int dx = 0;
        while ((dx + 1) * (dx + 1) + dy * dy <= r * r) dx++;
        rect(cx - dx, cy + dy, dx * 2 + 1, 1, c);
    }
}

static uint16_t mix(unsigned a, unsigned b, int t, int n)   // a..b, t of n
{
    int r = (((a >> 16) & 255) * (n - t) + ((b >> 16) & 255) * t) / n;
    int g = (((a >> 8) & 255) * (n - t) + ((b >> 8) & 255) * t) / n;
    int bl = ((a & 255) * (n - t) + (b & 255) * t) / n;
    return HEX((r << 16) | (g << 8) | bl);
}

static void text(int x, int y, int w, const char *s, uint16_t c, uint32_t flags)
{
    rg_gui_draw_text(x, y, w, s, c, C_TRANSPARENT, flags | RG_TEXT_NO_PADDING);
}

static void skull(int cx, int cy, uint16_t bone)
{
    uint16_t K = HEX(0x101010);
    circle(cx, cy - 2, 12, bone);
    rect(cx - 7, cy + 6, 14, 7, bone);
    circle(cx - 5, cy - 3, 4, K);
    circle(cx + 5, cy - 3, 4, K);
    rect(cx - 1, cy + 2, 3, 3, K);
    for (int k = -1; k <= 1; k++) rect(cx + k * 4 - 1, cy + 8, 2, 4, K);
}

static void push(void)
{
    rg_display_write_rect(0, 0, W, H, W * 2, fb, 0);
}

// ------------------------------------------------------------------ the burning banner
// A small grid of "heat" cells (4x4 pixels each): the bottom row burns, each cell above takes the heat
// of a cell below it (a bit to the side), minus a little. That makes flames that move up and flicker.
#define BX 10
#define BY 28
#define BW 300
#define BH 58
#define FW (BW / 4)
#define FH 15
#define FMAX 36
static uint8_t fire[FH][FW];
static uint16_t fire_pal[FMAX + 1];
static uint32_t seed = 0x1234567;

static int rnd(void)
{
    seed = seed * 1103515245u + 12345u;
    return (seed >> 16) & 0x7FFF;
}

static void fire_init(void)
{
    // black-red -> red -> orange -> yellow -> almost white
    static const unsigned stops[] = {0x3A0A0A, 0x9A1C1C, 0xE0401A, 0xFF8A2A, 0xFFD050, 0xFFF4D0};
    for (int v = 0; v <= FMAX; v++)
    {
        int seg = v * 5 / (FMAX + 1), t = v * 5 - seg * (FMAX + 1);
        fire_pal[v] = mix(stops[seg], stops[seg + 1], t, FMAX + 1);
    }
    memset(fire, 0, sizeof(fire));
}

static void fire_step(void)
{
    for (int x = 0; x < FW; x++)
        fire[FH - 1][x] = (rnd() % 7 == 0) ? FMAX - rnd() % 14 : FMAX;   // the burning floor
    for (int y = 0; y < FH - 1; y++)
        for (int x = 0; x < FW; x++)
        {
            int r = rnd();
            int sx = x + (r & 3) - 1;   // heat comes from below, a bit to the side (wind)
            if (sx < 0) sx = 0;
            if (sx >= FW) sx = FW - 1;
            int v = fire[y + 1][sx] - ((r >> 2) % 6);
            fire[y][x] = v > 0 ? v : 0;
        }
}

static void shadow_text(int x, int y, int w, const char *s, uint16_t c, uint32_t flags)
{
    text(x + 1, y + 1, w, s, HEX(0x140404), flags);
    text(x, y, w, s, c, flags);
}

static void banner(const char *heading, const char *sub)
{
    for (int j = 0; j < BH; j++)
    {
        int r = 10, inset = 0;
        int dy = j < r ? r - j : (j >= BH - r ? j - (BH - r - 1) : 0);
        if (dy) { while (inset < r && (r - inset) * (r - inset) + dy * dy > r * r) inset++; }
        uint16_t base = mix(0x7A1616, 0x2A0808, j, BH);
        const uint8_t *row = fire[(j + FH * 4 - BH) / 4];
        uint16_t *p = fb + (BY + j) * W + BX;
        for (int i = inset; i < BW - inset; i++)
        {
            int v = row[i >> 2];
            p[i] = v < 7 ? base : fire_pal[v];
        }
    }
    shadow_text(24, 34, 0, heading, C_BRIGHT, RG_TEXT_BIGGER);
    shadow_text(26, 62, 230, sub, HEX(0xFFE6D8), 0);
    skull(276, 50, HEX(0xE8D8C8));
}

static void push_banner(void)
{
    rg_display_write_rect(BX, BY, BW, BH, W * 2, fb + BY * W + BX, 0);
}

// ------------------------------------------------------------------ the games on the SD card

static void describe(game_t *g, const char *name, long size)
{
    static const struct { const char *file, *title, *badge; unsigned color; } known[] = {
        {"doom1.wad", "DOOM (shareware)", "D", 0xB02020},
        {"doom.wad", "The Ultimate DOOM", "D", 0xB02020},
        {"doomu.wad", "The Ultimate DOOM", "D", 0xB02020},
        {"doom2.wad", "DOOM II", "D2", 0x8A4A1A},
        {"plutonia.wad", "Final DOOM: Plutonia", "P", 0x6A3A8A},
        {"tnt.wad", "Final DOOM: TNT", "T", 0x1A6A8A},
        {"freedoom1.wad", "Freedoom: Phase 1", "F1", 0x2A8A3A},
        {"freedoom2.wad", "Freedoom: Phase 2", "F2", 0x2A8A6A},
        {"freedm.wad", "FreeDM", "FD", 0x2A6A8A},
        {"chex.wad", "Chex Quest", "C", 0x3A9A3A},
    };
    snprintf(g->title, sizeof(g->title), "%s", name);
    char *dot = strrchr(g->title, '.');
    if (dot) *dot = 0;
    snprintf(g->badge, sizeof(g->badge), "%c", (g->title[0] >= 'a' && g->title[0] <= 'z') ? g->title[0] - 32 : g->title[0]);
    g->color = g->iwad ? 0x8A1A1A : 0x3A5A9A;
    for (size_t i = 0; i < RG_COUNT(known); i++)
        if (strcasecmp(name, known[i].file) == 0)
        {
            snprintf(g->title, sizeof(g->title), "%s", known[i].title);
            snprintf(g->badge, sizeof(g->badge), "%s", known[i].badge);
            g->color = known[i].color;
        }
    if (size >= 1024 * 1024)
        snprintf(g->info, sizeof(g->info), "%s  -  %ld.%ld MB", g->iwad ? "Game" : "Mod / extra levels",
                 size / (1024 * 1024), (size % (1024 * 1024)) * 10 / (1024 * 1024));
    else
        snprintf(g->info, sizeof(g->info), "%s  -  %ld KB", g->iwad ? "Game" : "Mod / extra levels", size / 1024);
}

static int cmp_games(const void *a, const void *b)
{
    const game_t *x = a, *y = b;
    if (x->other != y->other) return x->other ? 1 : -1; // the ones it can't play at the very end
    if (x->iwad != y->iwad) return x->iwad ? -1 : 1;   // the real games first, then the mods
    return strcasecmp(x->title, y->title);
}

// Which kind of levels a WAD has: 2 = DOOM II style (MAP01...), 1 = DOOM 1 style (E1M1...), 0 = none / unknown.
// Reads the WAD's list of lumps (12-byte header, then 16 bytes per lump: offset, size, 8-char name).
static int wad_kind(const char *path)
{
    if (rg_extension_match(path, "zip")) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    int32_t hdr[3];
    int kind = 0;
    if (fread(hdr, 12, 1, f) == 1 && hdr[1] > 0 && hdr[1] < 65536 && fseek(f, hdr[2], SEEK_SET) == 0)
    {
        static uint8_t dir[64 * 16];
        for (int left = hdr[1]; left > 0 && !kind;)
        {
            int n = left > 64 ? 64 : left;
            if (fread(dir, 16, n, f) != (size_t)n) break;
            for (int i = 0; i < n && !kind; i++)
            {
                const char *nm = (const char *)dir + i * 16 + 8;
                if (nm[0] == 'M' && nm[1] == 'A' && nm[2] == 'P' && nm[3] >= '0' && nm[3] <= '9' && nm[4] >= '0' && nm[4] <= '9')
                    kind = 2;
                else if (nm[0] == 'E' && nm[1] >= '1' && nm[1] <= '9' && nm[2] == 'M' && nm[3] >= '1' && nm[3] <= '9' && (nm[4] == 0 || nm[4] == ' '))
                    kind = 1;
            }
            left -= n;
        }
    }
    fclose(f);
    return kind;
}

// for a mod: which game to pick first (lower = better)
static int game_rank(const char *path, int need)
{
    static const char *doom2[] = {"doom2.wad", "plutonia.wad", "tnt.wad", "freedoom2.wad", "freedm.wad"};
    static const char *doom1[] = {"doomu.wad", "doom.wad", "freedoom1.wad", "doom1.wad", "chex.wad"};
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    const char **list = need == 1 ? doom1 : doom2;
    for (int i = 0; i < 5; i++)
        if (strcasecmp(name, list[i]) == 0) return i;
    return 10;
}

// one folder (and its subfolders, "depth" levels deep)
static void scan_dir(const char *folder, int depth, bool (*is_iwad)(const char *))
{
    DIR *d = opendir(folder);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && count < MAX_GAMES)
    {
        if (e->d_name[0] == '.') continue;
        if (e->d_type == DT_DIR)
        {
            if (depth > 0)
            {
                char sub[RG_PATH_MAX];
                snprintf(sub, sizeof(sub), "%s/%s", folder, e->d_name);
                RG_LOGI("start screen: looking in %s", sub);
                scan_dir(sub, depth - 1, is_iwad);
            }
            continue;
        }
        if (!rg_extension_match(e->d_name, "wad zip"))
        {
            if (depth > 0) RG_LOGI("start screen: skipped '%s/%s' (not .wad / .zip)", folder, e->d_name);
            continue;
        }
        // other games made with the DOOM engine that this DOOM can't play (they crash with I_Error):
        // shown at the end of the list in gray, so you can see every file
        static const char *other_games[] = {"strife", "voices", "hexen", "hexdd", "heretic"};
        static const char *other_names[] = {"Strife", "Strife (voices)", "Hexen", "Hexen add-on", "Heretic"};
        int other = -1;
        for (size_t i = 0; i < RG_COUNT(other_games); i++)
            if (strncasecmp(e->d_name, other_games[i], strlen(other_games[i])) == 0) other = i;
        game_t *g = &games[count];
        if (other >= 0)
        {
            memset(g, 0, sizeof(*g));
            snprintf(g->path, sizeof(g->path), "%s/%s", folder, e->d_name);
            snprintf(g->title, sizeof(g->title), "%s  (%s)", other_names[other], e->d_name);
            snprintf(g->info, sizeof(g->info), "Another game - this DOOM can't play it");
            snprintf(g->badge, sizeof(g->badge), "X");
            g->color = 0x3A4250;
            g->other = true;
            count++;
            continue;
        }
        snprintf(g->path, sizeof(g->path), "%s/%s", folder, e->d_name);
        struct stat st;
        long size = stat(g->path, &st) == 0 ? (long)st.st_size : 0;
        g->iwad = is_iwad(g->path);
        describe(g, e->d_name, size);
        count++;
    }
    closedir(d);
}

static void scan(const char *folder, bool (*is_iwad)(const char *))
{
    count = 0;
    scan_dir(folder, 2, is_iwad);   // roms/doom and its subfolders
    // other places people often put WAD files
    static const char *more[] = {"/sd/doom", "/sd/wads", "/sd/roms/wads", "/sd/roms/prboom", "/sd/roms/doom2"};
    for (size_t i = 0; i < RG_COUNT(more); i++)
        scan_dir(more[i], 1, is_iwad);
    scan_dir("/sd", 0, is_iwad);    // the top of the SD card (no subfolders)
    qsort(games, count, sizeof(game_t), cmp_games);
    for (int i = 0; i < count; i++)
        RG_LOGI("start screen: game %d = %s (%s)", i, games[i].title, games[i].path);
}

// ------------------------------------------------------------------ the screen

static void draw(const char *heading, const char *sub, int sel, int top, int only_iwads, const char *empty_msg)
{
    // background: dark, a little red at the top
    for (int y = 0; y < H; y++)
        rect(0, y, W, 1, y < 120 ? mix(0x2A0B0B, 0x0B0F17, y, 120) : C_BG);

    // status bar
    rect(0, 0, W, 22, C_BAR);
    rect(8, 10, 9, 2, C_TEXT);                           // back arrow "<"
    for (int k = 0; k < 5; k++) { rect(8 + k, 10 - k, 2, 1, C_TEXT); rect(8 + k, 11 + k, 2, 1, C_TEXT); }
    text(26, 5, 0, "DOOM", C_BRIGHT, 0);
    bool sd = rg_storage_ready();
    text(W - 92, 5, 80, sd ? "SD card" : "no SD card", sd ? C_TEXT : C_BAD, RG_TEXT_ALIGN_RIGHT);
    circle(W - 8, 11, 3, sd ? C_GOOD : C_BAD);

    // the big burning banner
    banner(heading, sub);

    // the games
    if (count == 0)
    {
        round_rect(10, LIST_Y, 300, 112, 10, C_CARD);
        text(20, LIST_Y + 8, 280, empty_msg, C_TEXT, RG_TEXT_MULTILINE);
    }
    int shown = 0;
    for (int i = top; i < count && shown < VISIBLE; i++)
    {
        if (only_iwads && !(games[i].iwad && games[i].fits)) continue;
        int y = LIST_Y + shown * CARD_H;
        bool hl = i == sel;
        if (hl) round_rect(8, y - 2, 304, CARD_H, 10, accent);
        round_rect(10, y, 300, CARD_H - 4, 8, hl ? C_CARD2 : C_CARD);
        round_rect(16, y + 3, 28, 28, 7, HEX(games[i].color));
        text(16, y + 10, 28, games[i].badge, C_BRIGHT, RG_TEXT_ALIGN_CENTER);
        text(52, y + 4, 240, games[i].title, games[i].other ? C_DIM : hl ? C_BRIGHT : C_TEXT, 0);
        text(52, y + 18, 240, games[i].info, C_DIM, 0);
        if (hl) // a "play" triangle
            for (int k = 0; k < 15; k++) rect(290, y + 9 + k, 1 + (k < 8 ? k : 14 - k), 1, accent);
        shown++;
    }
    // scroll hints
    if (top > 0) for (int k = 0; k < 4; k++) rect(W / 2 - k, LIST_Y - 6 + k, k * 2 + 1, 1, C_DIM);
    if (shown == VISIBLE && top + VISIBLE < count)
        for (int k = 0; k < 4; k++) rect(W / 2 - k, LIST_Y + VISIBLE * CARD_H + 3 - k, k * 2 + 1, 1, C_DIM);

    // help line
    rect(0, H - 22, W, 22, C_BAR);
    text(0, H - 17, W, rg_input_touch_ready() ? "Tap a game to play   -   A play   B back"
                                              : "Up / Down choose   -   A play   B back", C_TEXT, RG_TEXT_ALIGN_CENTER);
    push();
}

// A list of the games, pick one. only_iwads: hide the mods. Returns the number or -1 (back).
static int choose(const char *heading, const char *sub, int sel, bool only_iwads, const char *empty_msg)
{
    // the list on screen = games[] in order, skipping mods when only_iwads
    int idx[MAX_GAMES], n = 0;
    for (int i = 0; i < count; i++)
        if (!only_iwads || (games[i].iwad && games[i].fits)) idx[n++] = i;
    int pos = 0;
    for (int k = 0; k < n; k++) if (idx[k] == sel) pos = k;
    int top = 0;
    uint32_t old = rg_input_read_gamepad();
    bool redraw = true;
    rg_input_touch_zones(false);
    int tx, ty;
    rg_input_touch_tap(&tx, &ty);   // forget an old tap
    int64_t next_flame = 0;
    while (1)
    {
        if (pos < top) top = pos;
        if (pos >= top + VISIBLE) top = pos - VISIBLE + 1;
        if (redraw)
        {
            draw(heading, sub, n ? idx[pos] : -1, n ? idx[top] : 0, only_iwads, empty_msg);
            redraw = false;
        }
        else if (rg_system_timer() >= next_flame)
        {
            // the flames move: only the banner is sent to the screen (fast)
            next_flame = rg_system_timer() + 45000;
            fire_step();
            banner(heading, sub);
            push_banner();
        }
        rg_system_tick(0);   // "I'm still alive" for retro-go's freeze watchdog
        uint32_t k = rg_input_read_gamepad();
        uint32_t pressed = k & ~old;
        old = k;
        if (pressed)
            RG_LOGI("start screen: keys %04X (up=%d down=%d) pos %d/%d top %d", (unsigned)pressed,
                    !!(pressed & RG_KEY_UP), !!(pressed & RG_KEY_DOWN), pos, n, top);
        if (pressed & RG_KEY_OPTION && n) { pos = 0; redraw = true; }   // test mode 'o': back to the top
        if (pressed & RG_KEY_UP && n) { pos = (pos + n - 1) % n; redraw = true; }
        if (pressed & RG_KEY_DOWN && n) { pos = (pos + 1) % n; redraw = true; }
        if (pressed & (RG_KEY_A | RG_KEY_X | RG_KEY_Y | RG_KEY_START) && n) break;
        if (pressed & (RG_KEY_B | RG_KEY_MENU)) { rg_input_touch_zones(true); return -1; }
        if (rg_input_touch_tap(&tx, &ty))
        {
            if (ty < 24 && tx < 70) { rg_input_touch_zones(true); return -1; }
            if (ty >= LIST_Y && ty < LIST_Y + VISIBLE * CARD_H)
            {
                int p = top + (ty - LIST_Y) / CARD_H;
                if (p < n) { pos = p; draw(heading, sub, idx[pos], idx[top], only_iwads, empty_msg); rg_task_delay(120); break; }
            }
            if (ty >= LIST_Y + VISIBLE * CARD_H && ty < H - 22 && top + VISIBLE < n) { pos = RG_MIN(top + VISIBLE, n - 1); redraw = true; }
            if (ty >= 24 && ty < LIST_Y && top > 0) { pos = top - 1; redraw = true; }
        }
        rg_task_delay(15);
    }
    rg_input_wait_for_key(RG_KEY_ALL, false, 1000);
    rg_input_touch_zones(true);
    return idx[pos];
}

bool doom_start_screen(const char *folder, bool (*is_iwad)(const char *), const char **iwad, const char **pwad)
{
    // in the big PSRAM, and freed before DOOM starts (DOOM needs all the fast internal memory)
    games = rg_alloc(sizeof(game_t) * MAX_GAMES, MEM_SLOW);
    surf = rg_surface_create(W, H, RG_PIXEL_565_LE, MEM_SLOW);
    if (!surf || !games) return false;
    fb = surf->data;
    rg_gui_set_surface(surf);
#ifdef RG_ALLINONE
    unsigned a = sys_theme_rgb(sys_get(SYS_THEME));
#else
    unsigned a = 0xFF5C3A;
#endif
    accent = HEX(a);
    fire_init();
    for (int i = 0; i < FH * 2; i++) fire_step();   // light the fire before the first picture

    draw("DOOM", "Looking for games...", -1, 0, false, "");
    scan(folder, is_iwad);

    // the game played last time is selected
    char *last = rg_settings_get_string(NS_APP, "LastWad", "");
    int sel = 0;
    for (int i = 0; i < count; i++)
        if (last && strcmp(last, games[i].path) == 0) sel = i;
    free(last);

    const char *empty = rg_storage_ready()
#ifdef RG_P4
        ? "No DOOM games found.\n\nPut a WAD file in the folder roms/doom on the SD card, for example doom1.wad (free) or freedoom1.wad."
        : "No SD card.\n\nDOOM needs an SD card in the slot of the board, with a game in the folder roms/doom (for example doom1.wad).";
#else
        ? "No DOOM games found.\n\nPut a WAD file in the folder roms/doom on the SD card of the camera board, "
          "for example doom1.wad (free shareware) or freedoom1.wad."
        : "The SD card isn't there.\n\nIs the camera board connected (the 4 link wires + GND) "
          "and switched on in Boot Manager > Settings?";
#endif
    bool ok = false;
    while (1)
    {
        int g = choose("DOOM", count ? "Pick a game" : "No games yet", sel, false, empty);
        if (g < 0) break;
        sel = g;
        if (games[g].other)
        {
            rg_gui_set_surface(NULL);   // the message box goes straight to the screen
            rg_gui_alert("Can't play this one", "It's a different game made with the DOOM engine. This DOOM only plays DOOM, DOOM II, Final DOOM, Freedoom, Chex Quest and their mods.");
            rg_gui_set_surface(surf);
            continue;
        }
        if (games[g].iwad)
        {
            *iwad = strdup(games[g].path);
            *pwad = NULL;
        }
        else
        {
            // a mod needs a game to go with it: the right kind (DOOM II levels "MAP01" or DOOM 1 "E1M1"),
            // or it crashes (wrong textures). Look inside the mod, offer only the games that fit.
            int need = wad_kind(games[g].path);
            int n = 0, best = -1, best_rank = 99;
            for (int i = 0; i < count; i++)
            {
                games[i].fits = false;
                if (!games[i].iwad) continue;
                int kind = wad_kind(games[i].path);
                games[i].fits = need == 0 || kind == need;
                if (!games[i].fits) continue;
                n++;
                int rank = game_rank(games[i].path, need);
                if (rank < best_rank) { best_rank = rank; best = i; }
            }
            RG_LOGI("start screen: mod %s needs %s, %d games fit", games[g].path,
                    need == 2 ? "DOOM II" : need == 1 ? "DOOM 1" : "any game", n);
            if (n == 0)
            {
                rg_gui_set_surface(NULL);   // the message box goes straight to the screen
                rg_gui_alert("This is a mod", need == 2 ? "It needs DOOM II (doom2.wad), or Plutonia / TNT / Freedoom 2. Put one in roms/doom."
                                            : need == 1 ? "It needs The Ultimate DOOM (doom.wad), or Freedoom 1. Put one in roms/doom."
                                                        : "It needs a DOOM game to go with it (like doom2.wad). Put one in roms/doom.");
                rg_gui_set_surface(surf);
                continue;
            }
            int base = n == 1 ? best : choose("Mod", "Play it with which game?", best, true, "");
            if (base < 0) continue;
            *iwad = strdup(games[base].path);
            *pwad = strdup(games[g].path);
        }
        rg_settings_set_string(NS_APP, "LastWad", games[g].path);
        rg_settings_commit();
        ok = true;

        // loading screen (DOOM itself takes a few seconds to read the game from the SD card)
        char msg[64];
        snprintf(msg, sizeof(msg), "Loading %s...", games[g].title);
        for (int y = 0; y < H; y++)
            rect(0, y, W, 1, y < 120 ? mix(0x2A0B0B, 0x0B0F17, y, 120) : C_BG);
        banner("DOOM", "Get ready!");
        round_rect(10, 110, 300, 60, 10, C_CARD);
        round_rect(16, 116, 28, 28, 7, HEX(games[g].color));
        text(16, 123, 28, games[g].badge, C_BRIGHT, RG_TEXT_ALIGN_CENTER);
        text(52, 118, 250, msg, C_BRIGHT, 0);
        text(52, 132, 250, pwad && *pwad ? "with the extra levels" : games[g].info, C_DIM, 0);
        round_rect(16, 152, 288, 8, 4, C_CARD2);
        round_rect(16, 152, 96, 8, 4, accent);
        if (rg_input_touch_ready())
            text(0, H - 30, W, "Tip: touch the screen to fire, use and run", C_DIM, RG_TEXT_ALIGN_CENTER);
        push();
        break;
    }
    rg_gui_set_surface(NULL);
    rg_surface_free(surf);
    surf = NULL;
    fb = NULL;
    free(games);
    games = NULL;
    count = 0;
    if (!ok)
        rg_display_clear(C_BLACK);
    return ok;
}
