// Math Music: songs made from ONE line of math ("bytebeat", like in the videos).
//
// A counter t goes up 8000 times a second. The formula turns t into a number; the last 8 bits of that number
// (0..255) are sent to the speaker. Patterns in the bits = rhythms and melodies. Example: t*(t>>5|t>>8)
//
// Songs: a few are built in, and every .txt file in /sd/mathmusic adds more, one per line:
//     My song = t*(t>>5|t>>8)
//     Faster one = t*(t>>9|t>>13) @11025          (@ = how many t's per second, 8000 when you leave it out)
//     Smooth = sin(t/10)/2 @8000 float            ("float": the answer is -1..1 instead of 0..255)
// The formula works like JavaScript, so formulas from bytebeat websites work: + - * / % & | ^ ~ << >> >>> ! < > <= >=
// == != && || ?: ( ) and sin cos tan abs sqrt floor round pow min max random, PI. x and y = the joystick (0..255)!
#include "games.h"
#include "theme.h"
#include "touch.h"
#include "ui.h"
#include "synth.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <strings.h>
#include <math.h>
#include <dirent.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_random.h"

#define DIR_MM "/sd/mathmusic"

// ------------------------------------------------------------------ the formula as a little tree

enum {
    N_NUM, N_T, N_X, N_Y, N_NEG, N_NOT, N_BNOT,
    N_ADD, N_SUB, N_MUL, N_DIV, N_MOD, N_SHL, N_SHR, N_USHR, N_AND, N_OR, N_XOR,
    N_LT, N_GT, N_LE, N_GE, N_EQ, N_NE, N_LAND, N_LOR, N_COND,
    N_SIN, N_COS, N_TAN, N_ABS, N_SQRT, N_FLOOR, N_ROUND, N_POW, N_MIN, N_MAX, N_RAND,
};
typedef struct { uint8_t op; int16_t a, b, c; double v; } node_t;
#define MAXN 220
typedef struct { node_t n[MAXN]; int count, root; bool uses_xy; } prog_t;

static const char *src, *src0;
static prog_t *P;
static char err[64];
static int depth;

static int fail(const char *why)
{
    if (!err[0]) snprintf(err, sizeof(err), "%s (at letter %d)", why, (int)(src - src0) + 1);
    return -1;
}

static int mk(int op, int a, int b, int c, double v)
{
    if (err[0] || a < -1 || b < -1 || c < -1) return -1;
    if (P->count >= MAXN) return fail("Too long");
    node_t *n = &P->n[P->count];
    n->op = op; n->a = a; n->b = b; n->c = c; n->v = v;
    return P->count++;
}

static void skip(void) { while (*src == ' ' || *src == '\t') src++; }
static bool at(const char *s) { skip(); return !strncmp(src, s, strlen(s)); }
static bool eat(const char *s) { if (!at(s)) return false; src += strlen(s); return true; }

static int expr(void);

static int primary(void)
{
    skip();
    if (err[0]) return -1;
    if (*src == '(')
    {
        src++;
        int e = expr();
        if (!eat(")")) return fail("A ) is missing");
        return e;
    }
    if (isdigit((unsigned char)*src) || (*src == '.' && isdigit((unsigned char)src[1])))
    {
        char *end;
        double v = strtod(src, &end);
        if (end == src) return fail("Strange number");
        src = end;
        return mk(N_NUM, -1, -1, -1, v);
    }
    if (isalpha((unsigned char)*src) || *src == '_')
    {
        char w[16];
        int n = 0;
        while ((isalnum((unsigned char)*src) || *src == '_' || *src == '.') && n < 15) w[n++] = *src++;
        w[n] = 0;
        const char *name = !strncmp(w, "Math.", 5) ? w + 5 : w;
        if (!strcmp(name, "t")) return mk(N_T, -1, -1, -1, 0);
        if (!strcmp(name, "x")) { P->uses_xy = true; return mk(N_X, -1, -1, -1, 0); }
        if (!strcmp(name, "y")) { P->uses_xy = true; return mk(N_Y, -1, -1, -1, 0); }
        if (!strcmp(name, "PI")) return mk(N_NUM, -1, -1, -1, M_PI);
        static const struct { const char *n; int op, args; } F[] = {
            {"sin", N_SIN, 1}, {"cos", N_COS, 1}, {"tan", N_TAN, 1}, {"abs", N_ABS, 1}, {"sqrt", N_SQRT, 1},
            {"floor", N_FLOOR, 1}, {"int", N_FLOOR, 1}, {"round", N_ROUND, 1}, {"pow", N_POW, 2}, {"min", N_MIN, 2},
            {"max", N_MAX, 2}, {"random", N_RAND, 0},
        };
        for (unsigned i = 0; i < sizeof(F) / sizeof(F[0]); i++)
            if (!strcmp(name, F[i].n))
            {
                if (!eat("(")) return fail("A ( is missing");
                int a = -1, b = -1;
                if (F[i].args >= 1) a = expr();
                if (F[i].args == 2) { if (!eat(",")) return fail("A , is missing"); b = expr(); }
                if (!eat(")")) return fail("A ) is missing");
                return mk(F[i].op, a, b, -1, 0);
            }
        snprintf(err, sizeof(err), "I don't know '%s'", w);
        return -1;
    }
    if (!*src) return fail("It stops too early");
    char c[24];
    snprintf(c, sizeof(c), "What is '%c'?", *src);
    return fail(c);
}

static int unary(void)
{
    skip();
    if (++depth > 60) return fail("Too many ( )");
    int r;
    if (*src == '-' && src[1] != '-') { src++; r = mk(N_NEG, unary(), -1, -1, 0); }
    else if (*src == '+' && src[1] != '+') { src++; r = unary(); }
    else if (*src == '!' && src[1] != '=') { src++; r = mk(N_NOT, unary(), -1, -1, 0); }
    else if (*src == '~') { src++; r = mk(N_BNOT, unary(), -1, -1, 0); }
    else
    {
        r = primary();
        if (eat("**")) r = mk(N_POW, r, unary(), -1, 0);
    }
    depth--;
    return r;
}

static int mul(void)
{
    int a = unary();
    while (!err[0])
    {
        skip();
        if (*src == '*' && src[1] != '*') { src++; a = mk(N_MUL, a, unary(), -1, 0); }
        else if (*src == '/') { src++; a = mk(N_DIV, a, unary(), -1, 0); }
        else if (*src == '%') { src++; a = mk(N_MOD, a, unary(), -1, 0); }
        else break;
    }
    return a;
}
static int add(void)
{
    int a = mul();
    while (!err[0])
    {
        skip();
        if (*src == '+') { src++; a = mk(N_ADD, a, mul(), -1, 0); }
        else if (*src == '-') { src++; a = mk(N_SUB, a, mul(), -1, 0); }
        else break;
    }
    return a;
}
static int shift(void)
{
    int a = add();
    while (!err[0])
    {
        if (eat(">>>")) a = mk(N_USHR, a, add(), -1, 0);
        else if (eat(">>")) a = mk(N_SHR, a, add(), -1, 0);
        else if (eat("<<")) a = mk(N_SHL, a, add(), -1, 0);
        else break;
    }
    return a;
}
static int rel(void)
{
    int a = shift();
    while (!err[0])
    {
        if (eat("<=")) a = mk(N_LE, a, shift(), -1, 0);
        else if (eat(">=")) a = mk(N_GE, a, shift(), -1, 0);
        else if (at("<") && !at("<<")) { src++; a = mk(N_LT, a, shift(), -1, 0); }
        else if (at(">") && !at(">>")) { src++; a = mk(N_GT, a, shift(), -1, 0); }
        else break;
    }
    return a;
}
static int eq(void)
{
    int a = rel();
    while (!err[0])
    {
        if (eat("==")) { eat("="); a = mk(N_EQ, a, rel(), -1, 0); }
        else if (eat("!=")) { eat("="); a = mk(N_NE, a, rel(), -1, 0); }
        else break;
    }
    return a;
}
static int band(void)
{
    int a = eq();
    while (!err[0] && at("&") && !at("&&")) { src++; a = mk(N_AND, a, eq(), -1, 0); }
    return a;
}
static int bxor(void)
{
    int a = band();
    while (!err[0] && eat("^")) a = mk(N_XOR, a, band(), -1, 0);
    return a;
}
static int bor(void)
{
    int a = bxor();
    while (!err[0] && at("|") && !at("||")) { src++; a = mk(N_OR, a, bxor(), -1, 0); }
    return a;
}
static int land(void)
{
    int a = bor();
    while (!err[0] && eat("&&")) a = mk(N_LAND, a, bor(), -1, 0);
    return a;
}
static int lor(void)
{
    int a = land();
    while (!err[0] && eat("||")) a = mk(N_LOR, a, land(), -1, 0);
    return a;
}
static int expr(void)
{
    if (++depth > 60) return fail("Too many ( )");
    int c = lor();
    if (!err[0] && eat("?"))
    {
        int a = expr();
        if (!eat(":")) { depth--; return fail("A : is missing"); }
        int b = expr();
        c = mk(N_COND, c, a, b, 0);
    }
    depth--;
    return c;
}

// true = it works. Errors in err[]
static bool compile(prog_t *p, const char *text)
{
    P = p;
    p->count = 0;
    p->uses_xy = false;
    err[0] = 0;
    depth = 0;
    src = src0 = text;
    p->root = expr();
    skip();
    if (!err[0] && *src) fail("Something is left over");
    return !err[0] && p->root >= 0;
}

// ------------------------------------------------------------------ working it out (like JavaScript does)

static volatile double xv = 128, yv = 128;

static inline int32_t to_i32(double d)
{
    if (d > -2147483648.0 && d < 2147483648.0) return (int32_t)d;
    if (!isfinite(d)) return 0;
    double m = fmod(trunc(d), 4294967296.0);
    if (m < 0) m += 4294967296.0;
    return (int32_t)(uint32_t)m;
}
static inline bool truthy(double d) { return d != 0 && !isnan(d); }

static double ev(const node_t *n, int i, double t)
{
    const node_t *k = &n[i];
    switch (k->op)
    {
    case N_NUM: return k->v;
    case N_T: return t;
    case N_X: return xv;
    case N_Y: return yv;
    case N_NEG: return -ev(n, k->a, t);
    case N_NOT: return !truthy(ev(n, k->a, t));
    case N_BNOT: return ~to_i32(ev(n, k->a, t));
    case N_ADD: return ev(n, k->a, t) + ev(n, k->b, t);
    case N_SUB: return ev(n, k->a, t) - ev(n, k->b, t);
    case N_MUL: return ev(n, k->a, t) * ev(n, k->b, t);
    case N_DIV: return ev(n, k->a, t) / ev(n, k->b, t);
    case N_MOD: return fmod(ev(n, k->a, t), ev(n, k->b, t));
    case N_SHL: return (int32_t)((uint32_t)to_i32(ev(n, k->a, t)) << (to_i32(ev(n, k->b, t)) & 31));
    case N_SHR: return to_i32(ev(n, k->a, t)) >> (to_i32(ev(n, k->b, t)) & 31);
    case N_USHR: return (double)((uint32_t)to_i32(ev(n, k->a, t)) >> (to_i32(ev(n, k->b, t)) & 31));
    case N_AND: return to_i32(ev(n, k->a, t)) & to_i32(ev(n, k->b, t));
    case N_OR: return to_i32(ev(n, k->a, t)) | to_i32(ev(n, k->b, t));
    case N_XOR: return to_i32(ev(n, k->a, t)) ^ to_i32(ev(n, k->b, t));
    case N_LT: return ev(n, k->a, t) < ev(n, k->b, t);
    case N_GT: return ev(n, k->a, t) > ev(n, k->b, t);
    case N_LE: return ev(n, k->a, t) <= ev(n, k->b, t);
    case N_GE: return ev(n, k->a, t) >= ev(n, k->b, t);
    case N_EQ: return ev(n, k->a, t) == ev(n, k->b, t);
    case N_NE: return ev(n, k->a, t) != ev(n, k->b, t);
    case N_LAND: { double a = ev(n, k->a, t); return truthy(a) ? ev(n, k->b, t) : a; }
    case N_LOR: { double a = ev(n, k->a, t); return truthy(a) ? a : ev(n, k->b, t); }
    case N_COND: return truthy(ev(n, k->a, t)) ? ev(n, k->b, t) : ev(n, k->c, t);
    case N_SIN: return sin(ev(n, k->a, t));
    case N_COS: return cos(ev(n, k->a, t));
    case N_TAN: return tan(ev(n, k->a, t));
    case N_ABS: return fabs(ev(n, k->a, t));
    case N_SQRT: return sqrt(ev(n, k->a, t));
    case N_FLOOR: return floor(ev(n, k->a, t));
    case N_ROUND: return floor(ev(n, k->a, t) + 0.5);
    case N_POW: return pow(ev(n, k->a, t), ev(n, k->b, t));
    case N_MIN: { double a = ev(n, k->a, t), b = ev(n, k->b, t); return a < b ? a : b; }
    case N_MAX: { double a = ev(n, k->a, t), b = ev(n, k->b, t); return a > b ? a : b; }
    case N_RAND: return esp_random() / 4294967296.0;
    }
    return 0;
}

enum { M_BYTE = 0, M_SIGNED, M_FLOAT };

// one sample: 0..255 (128 = the middle)
static inline int sample_byte(const prog_t *p, double t, int mode)
{
    double v = ev(p->n, p->root, t);
    if (mode == M_FLOAT)
    {
        if (isnan(v)) v = 0;
        if (v > 1) v = 1;
        if (v < -1) v = -1;
        return (int)(v * 127.5 + 128);
    }
    int b = to_i32(v) & 255;
    return mode == M_SIGNED ? (int)(int8_t)b + 128 : b;
}

// ------------------------------------------------------------------ the sound

static prog_t *progs;                  // 2 of them: one plays while the other gets a new formula
static prog_t *volatile active;
static volatile bool playing;
static volatile int mode_now;
static volatile double rate = 8000;
static volatile int vol = 70;
static volatile bool restart_t;
static double tpos;
#define RING 4096
static EXT_RAM_BSS_ATTR uint8_t ring[RING];             // the last sound bytes (for the pictures)
static volatile uint32_t ring_w;

static void render(int16_t *buf, int frames)
{
    static uint32_t last_t = 0xFFFFFFFF;
    static const prog_t *last_p;
    static int16_t last_s;
    const prog_t *p = active;
    if (restart_t) { restart_t = false; tpos = 0; last_t = 0xFFFFFFFF; }
    double step = rate / SFX_RATE;
    for (int i = 0; i < frames; i++)
    {
        int16_t s = 0;
        if (p && playing)
        {
            uint32_t t = (uint32_t)tpos;
            if (t != last_t || p != last_p)
            {
                int b = sample_byte(p, t, mode_now);
                ring[ring_w++ % RING] = b;
                last_s = (int16_t)((b - 128) * 200 * vol / 100);
                last_t = t;
                last_p = p;
            }
            tpos += step;
            s = last_s;
        }
        buf[i * 2] = buf[i * 2 + 1] = s;
    }
}

// ------------------------------------------------------------------ the songs

typedef struct { char name[28]; char f[192]; int rate; uint8_t mode; } song_t;
#define MAX_SONGS 160
static song_t *songs;
static int song_n;

static const struct { const char *name, *f; int rate; } BUILTIN[] = {
    {"Hello bytebeat", "t*(t>>5|t>>8)", 8000},
    {"Forty-two", "t*(42&t>>10)", 8000},
    {"Triangles", "t&t>>8", 8000},
    {"Space walk", "t*((t>>12|t>>8)&63&t>>4)", 8000},
    {"Two voices", "(t*5&t>>7)|(t*3&t>>10)", 8000},
    {"Robot march", "t*(t>>11&t>>8&123&t>>3)", 8000},
    {"Falling", "(t*(t>>5|t>>8))>>(t>>16)", 8000},
    {"Three voices", "t*9&t>>4|t*5&t>>7|t*3&t/1024", 8000},
    {"Busy city", "(t>>7|t|t>>6)*10+4*(t&t>>13|t>>6)", 8000},
    {"Major chord", "((t*4&128)+(t*5&128)+(t*6&128))>>1", 8000},
    {"Pure tone", "128+127*sin(t/5.8)", 8000},
    {"Siren", "t*(1+(t>>12&3))&128", 8000},
    {"Bass and beep", "(t>>4&t>>8)*(t>>12&3)|t*(t>>9&3)&64", 11025},
    {"Bubbles", "t*(t>>((t>>11)&7)&15)&255", 8000},
    {"Calm waves", "sin(t/9)*sin(t/40000)/1.5", 8000},
    {"Joystick synth", "t*(x>>4)&t>>(y>>5)", 8000},
    {"Talking robot", "(t*(t>>(y>>5)|t>>8))&x", 8000},
};
#define BUILTIN_N (int)(sizeof(BUILTIN) / sizeof(BUILTIN[0]))

static void trim(char *s)
{
    size_t l = strlen(s);
    while (l && (s[l - 1] == '\r' || s[l - 1] == '\n' || s[l - 1] == ' ' || s[l - 1] == '\t')) s[--l] = 0;
    char *p = s;
    while (*p == ' ' || *p == '\t') p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
}

// "name = formula @rate float"
static bool parse_line(char *line, song_t *out, int number)
{
    trim(line);
    if (!line[0] || line[0] == '#' || (line[0] == '/' && line[1] == '/')) return false;
    out->rate = 8000;
    out->mode = M_BYTE;
    char *at = strrchr(line, '@');
    if (at && isdigit((unsigned char)at[1]))
    {
        out->rate = atoi(at + 1);
        if (strstr(at, "float")) out->mode = M_FLOAT;
        else if (strstr(at, "signed")) out->mode = M_SIGNED;
        *at = 0;
    }
    if (out->rate < 1000) out->rate = 1000;
    if (out->rate > 44100) out->rate = 44100;
    // the name ends at the first "=" that is not part of == != <= >=
    char *eqs = NULL;
    for (char *p = line; *p; p++)
        if (*p == '=' && p[1] != '=' && (p == line || !strchr("=!<>", p[-1]))) { eqs = p; break; }
    if (eqs)
    {
        *eqs = 0;
        snprintf(out->f, sizeof(out->f), "%s", eqs + 1);
        snprintf(out->name, sizeof(out->name), "%s", line);
        trim(out->name);
    }
    else
    {
        snprintf(out->f, sizeof(out->f), "%s", line);
        snprintf(out->name, sizeof(out->name), "Song %d", number);
    }
    trim(out->f);
    if (!out->name[0]) snprintf(out->name, sizeof(out->name), "Song %d", number);
    return out->f[0] != 0;
}

static void make_example_file(void)
{
    mkdir(DIR_MM, 0775);
    struct stat st;
    if (stat(DIR_MM "/my songs.txt", &st) == 0) return;
    FILE *f = fopen(DIR_MM "/my songs.txt", "w");
    if (!f) return;
    fputs("# Math Music: one song per line.   name = formula\n"
          "# t counts up 8000 times a second. The formula turns t into a sound.\n"
          "# Add @11025 (or another number) at the end to make t count faster.\n"
          "# Add @8000 float at the end when your formula gives -1..1 (like sin).\n"
          "# x and y are the joystick (0..255): move it while the song plays!\n"
          "# Copy formulas from bytebeat videos and websites: they work here too.\n"
          "\n"
          "Sawtooth = t\n"
          "Octaves = t*2&t>>6|t*3&t>>9\n"
          "My first song = t*(t>>6|t>>9)&t>>3\n", f);
    fclose(f);
}

static void load_songs(void)
{
    song_n = 0;
    for (int i = 0; i < BUILTIN_N; i++)
    {
        song_t *s = &songs[song_n++];
        snprintf(s->name, sizeof(s->name), "%s", BUILTIN[i].name);
        snprintf(s->f, sizeof(s->f), "%s", BUILTIN[i].f);
        s->rate = BUILTIN[i].rate;
        s->mode = strstr(s->f, "sin(") && !strstr(s->f, "128") ? M_FLOAT : M_BYTE;
    }
    if (!sd_mount()) return;
    make_example_file();
    DIR *d = opendir(DIR_MM);
    if (!d) return;
    struct dirent *e;
    char path[300], line[256];
    while ((e = readdir(d)) && song_n < MAX_SONGS)
    {
        const char *dot = strrchr(e->d_name, '.');
        if (!dot || strcasecmp(dot, ".txt") || e->d_name[0] == '.') continue;
        snprintf(path, sizeof(path), DIR_MM "/%s", e->d_name);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        while (fgets(line, sizeof(line), f) && song_n < MAX_SONGS)
            if (parse_line(line, &songs[song_n], song_n + 1)) song_n++;
        fclose(f);
    }
    closedir(d);
}

// ------------------------------------------------------------------ the screen

static int cur;                 // which song
static char ftext[192];         // the formula that plays (it can be edited / mixed)
static bool ok_formula;
static int view;                // 0 wave, 1 picture
static uint16_t *pic;           // the picture view (320 x 100)
static uint32_t pic_r;
#define VIS_Y 98
#define VIS_H 98

static void set_formula(const char *f, int r, int m)
{
    snprintf(ftext, sizeof(ftext), "%s", f);
    prog_t *spare = active == &progs[0] ? &progs[1] : &progs[0];
    ok_formula = compile(spare, ftext);
    rate = r;
    mode_now = m;
    if (ok_formula)
    {
        active = spare;
        restart_t = true;
    }
    else active = NULL;
    vTaskDelay(pdMS_TO_TICKS(20));   // the sound task lets go of the old one
}

static void open_song(int i)
{
    cur = (i + song_n) % song_n;
    set_formula(songs[cur].f, songs[cur].rate, songs[cur].mode);
    if (pic) memset(pic, 0, 320 * VIS_H * 2);
    pic_r = ring_w;
}

static uint16_t palette(int v)   // 0..255 -> a nice color
{
    int r = v < 128 ? v * 2 : 255, g = v < 128 ? v : 128 + (v - 128), b = v < 128 ? 255 - v : 255 - v;
    if (view == 1) { r = (r * 3 + 40) / 4; }
    return RGB(r > 255 ? 255 : r, g > 255 ? 255 : g, b < 0 ? 0 : b);
}

static void draw_visual(void)
{
    uint16_t *fb = lcd_framebuffer();
    gfx_rect(0, VIS_Y, SCREEN_W, VIS_H, HEX(0x05070C));
    if (view == 0)
    {
        // the wave: the last 320 sound bytes, starting where it goes up through the middle (it stands still better)
        uint32_t w = ring_w;
        uint32_t s = w - 640;
        for (int k = 0; k < 300; k++)
        {
            uint8_t a = ring[(s + k) % RING], b = ring[(s + k + 1) % RING];
            if (a < 128 && b >= 128) { s += k; break; }
        }
        int prev = -1;
        for (int x = 0; x < SCREEN_W; x++)
        {
            int v = ring[(s + x) % RING];
            int y = VIS_Y + VIS_H - 2 - v * (VIS_H - 4) / 255;
            int y0 = prev < 0 ? y : prev, y1 = y;
            if (y0 > y1) { int q = y0; y0 = y1; y1 = q; }
            gfx_rect(x, y0, 1, y1 - y0 + 1, palette(v));
            prev = y;
        }
        gfx_rect(0, VIS_Y + VIS_H / 2, SCREEN_W, 1, HEX(0x1A2230));
        return;
    }
    // the picture: every column is the next VIS_H sound bytes as colors, it scrolls to the left
    if (!pic) return;
    uint32_t w = ring_w;
    if (w - pic_r > RING - VIS_H) pic_r = w - (RING - VIS_H);
    int cols = 0;
    while (w - pic_r >= VIS_H && cols < 6)
    {
        for (int y = 0; y < VIS_H; y++) memmove(pic + y * 320, pic + y * 320 + 1, 319 * 2);
        for (int y = 0; y < VIS_H; y++) pic[y * 320 + 319] = palette(ring[(pic_r + y) % RING]);
        pic_r += VIS_H;
        cols++;
    }
    for (int y = 0; y < VIS_H; y++) memcpy(fb + (VIS_Y + y) * SCREEN_W, pic + y * 320, 320 * 2);
}

enum { B_PREV, B_PLAY, B_NEXT, B_EDIT, B_MIX, B_SAVE, B_REC, B_COUNT };
static const char *const B_NAME[B_COUNT] = {"<<", "Play", ">>", "Edit", "Mix", "Save", "Rec"};

static void draw(ui_t *u, const char *msg, uint16_t msg_col)
{
    gfx_clear(th.bg);
    // header
    gfx_rect(0, 0, SCREEN_W, 22, th.bar);
    gfx_text(8, 3, "MATH MUSIC", F_BOLD_S, HEX(0xC08CFF), 0);
    char s[48];
    snprintf(s, sizeof(s), "%d / %d", cur + 1, song_n);
    gfx_text(102, 4, s, F_SMALL, th.dim, 0);
    snprintf(s, sizeof(s), "t = %d/s%s", (int)rate, mode_now == M_FLOAT ? " float" : mode_now == M_SIGNED ? " signed" : "");
    gfx_text(SCREEN_W - 8 - gfx_text_width(s, F_SMALL), 4, s, F_SMALL, th.muted, 0);
    // name + formula
    gfx_text(10, 26, songs[cur].name, F_BOLD, th.bright, 220);
    if (active && active->uses_xy)
    {
        snprintf(s, sizeof(s), "x %d  y %d", (int)xv, (int)yv);
        gfx_round_rect(SCREEN_W - 98, 26, 90, 18, 9, HEX(0x3A2A60));
        gfx_text_center(SCREEN_W - 53, 28, s, F_SMALL, HEX(0xE0D0FF));
    }
    gfx_round_rect(6, 46, SCREEN_W - 12, 48, 8, th.light ? HEX(0xFFFFFF) : HEX(0x0E1A2A));
    // the formula on up to 3 lines
    const char *p = ftext;
    char line[64];
    for (int row = 0; row < 3 && *p; row++)
    {
        int n = 0;
        while (p[n] && n < 63)
        {
            memcpy(line, p, n + 1);
            line[n + 1] = 0;
            if (gfx_text_width(line, F_NORMAL) > SCREEN_W - 28) break;
            n++;
        }
        if (!n) break;
        memcpy(line, p, n);
        line[n] = 0;
        if (row == 2 && p[n]) { if (n > 3) strcpy(line + n - 3, "..."); }
        gfx_text(14, 48 + row * 15, line, F_NORMAL, ok_formula ? (th.light ? HEX(0x30206A) : HEX(0xFFE066)) : C_RED, 0);
        p += n;
    }
    draw_visual();
    if (msg) { gfx_round_rect(20, VIS_Y + 30, SCREEN_W - 40, 34, 10, th.card); gfx_text_center(SCREEN_W / 2, VIS_Y + 38, msg, F_BOLD_S, msg_col); }
    else if (!ok_formula) { gfx_text_center(SCREEN_W / 2, VIS_Y + 36, "Oops! The formula has a mistake:", F_BOLD_S, C_RED); gfx_text_center(SCREEN_W / 2, VIS_Y + 54, err, F_SMALL, th.bright); }
    // the buttons
    for (int i = 0; i < u->n; i++)
    {
        ui_btn_t *b = &u->b[i];
        bool on = b->id == B_PLAY && playing;
        uint16_t bg = b->id == B_PLAY ? (playing ? HEX(0xFF5C8A) : HEX(0x7A3AD0)) : b->id == B_REC ? HEX(0x8A2A2A) : th.card2;
        gfx_round_rect(b->x, b->y, b->w, b->h, 8, bg);
        gfx_text_center(b->x + b->w / 2, b->y + 7, b->id == B_PLAY ? (on ? "Stop" : "Play") : B_NAME[b->id], F_BOLD_S,
                        b->id == B_PLAY || b->id == B_REC ? HEX(0xFFFFFF) : th.bright);
    }
    ui_focus_frame(u, th.accent);
    lcd_flush();
}

// change one number or one sign in the formula: a new song
static bool mutate(void)
{
    char tryf[192];
    for (int attempt = 0; attempt < 20; attempt++)
    {
        snprintf(tryf, sizeof(tryf), "%s", ftext);
        int nums[40], nn = 0, ops[40], no = 0;
        for (int i = 0; tryf[i]; i++)
        {
            if (isdigit((unsigned char)tryf[i]) && (i == 0 || !isalnum((unsigned char)tryf[i - 1])) && nn < 40) nums[nn++] = i;
            char c = tryf[i], l = i ? tryf[i - 1] : 0, r = tryf[i + 1];
            if (strchr("&|^+", c) && c && l != c && r != c && l != '<' && l != '>' && no < 40) ops[no++] = i;
        }
        if (nn && (rnd(3) || !no))
        {
            int at = nums[rnd(nn)];
            char *end;
            long v = strtol(tryf + at, &end, 0);
            int choice = rnd(5);
            long nv = choice == 0 ? v * 2 : choice == 1 ? v / 2 : choice == 2 ? v + 1 : choice == 3 ? (v > 1 ? v - 1 : v + 2) : 1 + rnd(16);
            if (nv == v) nv = v + 1;
            char rest[192];
            snprintf(rest, sizeof(rest), "%s", end);
            snprintf(tryf + at, sizeof(tryf) - at, "%ld%s", nv, rest);
        }
        else if (no)
        {
            static const char opset[4] = {'&', '|', '^', '+'};
            int at = ops[rnd(no)];
            char c;
            do c = opset[rnd(4)]; while (c == tryf[at]);
            tryf[at] = c;
        }
        static EXT_RAM_BSS_ATTR prog_t test;
        bool good = compile(&test, tryf);
        if (good) { set_formula(tryf, (int)rate, mode_now); return true; }
    }
    return false;
}

static void save_song(void)
{
    if (!ok_formula) { SFX_HIT(); return; }
    char name[28];
    snprintf(name, sizeof(name), "%s", songs[cur].name);
    bool was = ui_type_math;
    ui_type_math = false;
    bool go = ui_type("Name for your song", name, sizeof(name));
    ui_type_math = was;
    if (!go || !name[0]) return;
    if (!sd_mount()) { ui_message("No SD card", "The song can't be saved", C_RED); vTaskDelay(pdMS_TO_TICKS(1500)); return; }
    mkdir(DIR_MM, 0775);
    FILE *f = fopen(DIR_MM "/my songs.txt", "a");
    if (!f) { ui_message("Oops", "Couldn't write the file", C_RED); vTaskDelay(pdMS_TO_TICKS(1500)); return; }
    fprintf(f, "%s = %s @%d%s\n", name, ftext, (int)rate, mode_now == M_FLOAT ? " float" : mode_now == M_SIGNED ? " signed" : "");
    fclose(f);
    if (song_n < MAX_SONGS)
    {
        song_t *s = &songs[song_n];
        snprintf(s->name, sizeof(s->name), "%s", name);
        snprintf(s->f, sizeof(s->f), "%s", ftext);
        s->rate = (int)rate;
        s->mode = mode_now;
        cur = song_n++;
    }
    SFX_SELECT();
    ui_message("Saved!", "in /mathmusic/my songs.txt", C_GREEN);
    vTaskDelay(pdMS_TO_TICKS(1200));
}

// 30 seconds into a WAV file for the Media Player
static void record(void)
{
    if (!ok_formula || !active) { SFX_HIT(); return; }
    if (!sd_mount()) { ui_message("No SD card", NULL, C_RED); vTaskDelay(pdMS_TO_TICKS(1200)); return; }
    mkdir("/sd/songs", 0775);
    char path[48];
    struct stat st;
    int n = 1;
    do snprintf(path, sizeof(path), "/sd/songs/math%02d.wav", n++); while (stat(path, &st) == 0 && n < 100);
    FILE *f = fopen(path, "wb");
    if (!f) { ui_message("Oops", "Couldn't make the file", C_RED); vTaskDelay(pdMS_TO_TICKS(1200)); return; }
    bool was = playing;
    playing = false;
    wav_begin(f);
    const prog_t *p = active;
    const int seconds = 30, total = SFX_RATE * seconds;
    static EXT_RAM_BSS_ATTR int16_t buf[1024 * 2];
    double tp = 0, step = rate / SFX_RATE;
    uint32_t last_t = 0xFFFFFFFF;
    int16_t s = 0;
    for (int done = 0; done < total;)
    {
        int k = total - done < 1024 ? total - done : 1024;
        for (int i = 0; i < k; i++)
        {
            uint32_t t = (uint32_t)tp;
            if (t != last_t) { s = (int16_t)((sample_byte(p, t, mode_now) - 128) * 200); last_t = t; }
            tp += step;
            buf[i * 2] = buf[i * 2 + 1] = s;
        }
        fwrite(buf, 4, k, f);
        done += k;
        if ((done / 1024) % 16 == 0)
        {
            char m[32];
            snprintf(m, sizeof(m), "Recording... %d%%", done * 100 / total);
            ui_message(m, path + 4, th.bright);
            vTaskDelay(1);
        }
    }
    wav_end(f, total);
    fclose(f);
    playing = was;
    SFX_SELECT();
    ui_message("Saved for the Media Player!", path + 4, C_GREEN);
    vTaskDelay(pdMS_TO_TICKS(1600));
}

static void edit(void)
{
    char buf[160];
    snprintf(buf, sizeof(buf), "%s", ftext);
    ui_type_math = true;
    bool go = ui_type("Your formula (f(t) = math keys)", buf, sizeof(buf));
    ui_type_math = false;
    if (go && buf[0]) set_formula(buf, (int)rate, mode_now);
}

// MENU: more choices
static input_event_t mm_input(void)
{
    input_event_t ev = input_poll();
    if (ev == EV_EXIT) { playing = false; sfx_set_render(NULL); exit_to_bootmenu(); }
    return ev;
}

static void more_menu(void)
{
    static const char *const items[] = {"Speed of t", "Start again (t = 0)", "Picture / wave", "Kind: 0..255 / signed / float", "Close"};
    int n = 5, sel = 0;
    while (1)
    {
        gfx_round_rect(40, 30, 240, 30 + n * 30, 12, th.accent);
        gfx_round_rect(42, 32, 236, 26 + n * 30, 11, th.bar);
        gfx_text_center(SCREEN_W / 2, 38, "More", F_BOLD, th.accent);
        for (int i = 0; i < n; i++)
        {
            int y = 60 + i * 30;
            char t[48];
            if (i == 0) snprintf(t, sizeof(t), "Speed of t: %d", (int)rate);
            else snprintf(t, sizeof(t), "%s", items[i]);
            gfx_round_rect(52, y, 216, 26, 8, i == sel ? th.accent : th.card);
            gfx_text_center(SCREEN_W / 2, y + 5, t, F_SMALL, i == sel ? th.on_accent : th.bright);
        }
        lcd_flush();
        input_event_t ev = mm_input();
        int tx, ty, act = -1;
        if (touch_tap(&tx, &ty) && tx >= 52 && tx < 268 && ty >= 60 && ty < 60 + n * 30) { sel = (ty - 60) / 30; act = sel; }
        if (ev == EV_UP) sel = (sel + n - 1) % n;
        if (ev == EV_DOWN) sel = (sel + 1) % n;
        if (ev == EV_SELECT) act = sel;
        if (ev == EV_STOP || ev == EV_SELECT_LONG) return;
        if (sel == 0 && (ev == EV_LEFT || ev == EV_RIGHT || act == 0))
        {
            static const int R[] = {4000, 6000, 8000, 11025, 16000, 22050, 32000, 44100};
            int k = 0;
            for (int i = 0; i < 8; i++) if (R[i] <= (int)rate) k = i;
            k = (k + (ev == EV_LEFT ? 7 : 1)) % 8;
            rate = R[k];
            continue;
        }
        if (act == 1) { restart_t = true; return; }
        if (act == 2) { view ^= 1; return; }
        if (act == 3) { mode_now = (mode_now + 1) % 3; return; }
        if (act == 4) return;
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

void app_mathmusic(void)
{
    if (!progs) progs = heap_caps_calloc(2, sizeof(prog_t), MALLOC_CAP_SPIRAM);
    if (!songs) songs = heap_caps_calloc(MAX_SONGS, sizeof(song_t), MALLOC_CAP_SPIRAM);
    if (!pic) pic = heap_caps_calloc(320 * VIS_H, 2, MALLOC_CAP_SPIRAM);
    if (!progs || !songs) return;
    ui_message("Loading the songs...", NULL, th.bright);
    load_songs();
    active = NULL;
    playing = false;
    sfx_set_render(render);
    open_song(score_load("mm_song", 0));
    playing = true;

    static EXT_RAM_BSS_ATTR ui_t u;
    ui_clear(&u);
    for (int i = 0; i < B_COUNT; i++) ui_add(&u, 4 + i * 45, 204, 42, 30, i);
    ui_focus(&u, B_PLAY);
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    const char *msg = NULL;
    int64_t msg_until = 0;
    while (1)
    {
        // the joystick plays x and y in formulas that use them
        bool xy = active && active->uses_xy;
        if (xy)
        {
            xv = (input_joy_x() + 100) * 255 / 200;
            yv = (input_stick_y() + 100) * 255 / 200;
        }
        draw(&u, millis() < msg_until ? msg : NULL, C_GREEN);
        input_event_t ev = mm_input();
        int act = -1;
        if (xy && ev >= EV_UP && ev <= EV_RIGHT) ev = EV_NONE;   // the stick is busy playing
        if (ev == EV_LEFT || ev == EV_RIGHT) { if (ui_nav(&u, ev)) SFX_MOVE(); }
        else if (ev == EV_UP) act = B_EDIT;
        else if (ev == EV_DOWN) act = B_MIX;
        else if (ev == EV_SELECT) act = ui_focus_id(&u);
        else if (ev == EV_SELECT_LONG) more_menu();
        else if (ev == EV_OPTION) view ^= 1;   // (MODE: also switches the game sounds; here = the view)
        else if (ev == EV_STOP) break;
        if (touch_tap(&tx, &ty))
        {
            act = ui_hit(&u, tx, ty);
            if (act >= 0) ui_focus(&u, act);
            else if (ty >= 46 && ty < 94) act = B_EDIT;            // tap the formula = edit it
            else if (ty >= VIS_Y && ty < VIS_Y + VIS_H) view ^= 1;  // tap the picture = the other view
            else if (ty < 22) more_menu();
        }
        switch (act)
        {
        case B_PREV: open_song(cur - 1); score_save("mm_song", cur); playing = true; break;
        case B_NEXT: open_song(cur + 1); score_save("mm_song", cur); playing = true; break;
        case B_PLAY: playing = !playing; break;
        case B_EDIT: edit(); break;
        case B_MIX: if (mutate()) { msg = "Mixed: a new song!"; msg_until = millis() + 900; } break;
        case B_SAVE: save_song(); break;
        case B_REC: record(); break;
        }
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    playing = false;
    sfx_set_render(NULL);
    active = NULL;
    vTaskDelay(pdMS_TO_TICKS(30));
}
