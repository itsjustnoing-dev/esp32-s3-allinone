// Code Lab > Python: type real code (a small Python) and run it on the device.
//   print("Hi"), x = 5, x += 1, if / elif / else, while, for i in range(10):, break, continue
//   input("Name?"), int(), str(), abs(), sqrt(), len(), randint(1, 6)
//   turtle: forward(50) back(20) left(90) right(90) penup() pendown() color("red") goto(0, 0) circle(30)
//           dot(x, y) clear()   sound: beep(440, 200)   wait(500) = milliseconds
// Programs: the examples, your own ones (saved in /sd/code), and any .py file you copy to /sd/code.
// Editor: up / down = line, click = change the line, MENU = menu (run, new line, indent, save...), C = back.
#include "games.h"
#include "ui.h"
#include "touch.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <math.h>
#include <dirent.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"

#define MAXL 80
#define LW 60
#define CODE_DIR "/sd/code"
static char (*src)[LW];     // the program, one line per row
static int nlines, cur, top;
static char fname[40] = "my program.py";

// ---------------------------------------------------------------- examples

static const char *const EX_NAMES[] = {"Hello", "Count", "Guess the number", "Star", "Flower", "Spiral", "Times tables", "Music"};
static const char *const EX[] = {
    "name = input(\"What's your name?\")\nprint(\"Hi \" + name + \"!\")\nprint(\"Welcome to Python\")",
    "for i in range(1, 11):\n    print(i)\nprint(\"Done!\")",
    "secret = randint(1, 20)\ntries = 0\nwhile True:\n    g = int(input(\"Guess 1 to 20\"))\n    tries += 1\n    if g < secret:\n        print(g, \"is too low\")\n    elif g > secret:\n        print(g, \"is too high\")\n    else:\n        print(\"Yes! In\", tries, \"tries\")\n        break",
    "color(\"yellow\")\nfor i in range(5):\n    forward(100)\n    right(144)",
    "for i in range(12):\n    color(i)\n    circle(30)\n    right(30)",
    "n = 2\nwhile n < 160:\n    color(n)\n    forward(n)\n    right(91)\n    n += 2",
    "t = int(input(\"Which table?\"))\nfor i in range(1, 11):\n    print(i, \"x\", t, \"=\", i * t)",
    "notes = 262\nfor i in range(8):\n    beep(notes, 150)\n    notes = notes * 1.12\nbeep(523, 400)",
};
#define NEX (int)(sizeof(EX) / sizeof(EX[0]))

static void load_text(const char *t)
{
    nlines = 0;
    while (*t && nlines < MAXL)
    {
        const char *e = strchr(t, '\n');
        int l = e ? (int)(e - t) : (int)strlen(t);
        if (l > LW - 1) l = LW - 1;
        memcpy(src[nlines], t, l);
        src[nlines][l] = 0;
        // tabs -> 4 spaces, no '\r'
        for (char *c = src[nlines]; *c; c++) if (*c == '\t' || *c == '\r') *c = ' ';
        nlines++;
        if (!e) break;
        t = e + 1;
    }
    if (!nlines) { src[0][0] = 0; nlines = 1; }
    cur = top = 0;
}

// ================================================================ the interpreter

typedef struct { bool is_str; double n; char s[64]; } val_t;
#define NVARS 40
static EXT_RAM_BSS_ATTR struct { char name[16]; val_t v; } vars[NVARS];
static int nvars;
static char err[80];
static int err_line;
static bool brk, cnt, stop_run;
static int steps;

// output: the last lines of text + the turtle canvas
#define OUT_N 8
static char out[OUT_N][44];
static int out_n;
static uint16_t *canvas;
#define CW 320
#define CH 240
static float tx_, ty_, tang;
static bool pen = true;
static uint16_t tcol;
static bool drew;

static void fail(const char *m) { if (!err[0]) snprintf(err, sizeof(err), "%s", m); }

static val_t num(double n) { val_t v = {false, n, ""}; return v; }
static val_t str(const char *s) { val_t v = {true, 0, ""}; snprintf(v.s, sizeof(v.s), "%s", s); return v; }
static void to_text(const val_t *v, char *o, int len)
{
    if (v->is_str) snprintf(o, len, "%s", v->s);
    else if (v->n == (long long)v->n && fabs(v->n) < 1e15) snprintf(o, len, "%lld", (long long)v->n);
    else snprintf(o, len, "%g", v->n);
}
static bool truthy(const val_t *v) { return v->is_str ? v->s[0] != 0 : v->n != 0; }

static val_t *var_get(const char *name, bool create)
{
    for (int i = 0; i < nvars; i++) if (!strcmp(vars[i].name, name)) return &vars[i].v;
    if (!create) return NULL;
    if (nvars >= NVARS) { fail("Too many variables"); return NULL; }
    snprintf(vars[nvars].name, sizeof(vars[nvars].name), "%s", name);
    vars[nvars].v = num(0);
    return &vars[nvars++].v;
}

static void print_line(const char *t)
{
    if (out_n == OUT_N) { memmove(out[0], out[1], (OUT_N - 1) * sizeof(out[0])); out_n--; }
    snprintf(out[out_n++], sizeof(out[0]), "%s", t);
}

// ---- the screen while it runs

static void show(bool waiting)
{
    uint16_t *fb = lcd_framebuffer();
    if (drew && canvas) memcpy(fb, canvas, CW * CH * 2);
    else gfx_clear(HEX(0x0B1220));
    // the turtle
    if (drew) gfx_triangle((int)(tx_ + 7 * cosf(tang)), (int)(ty_ + 7 * sinf(tang)), (int)(tx_ + 5 * cosf(tang + 2.5f)), (int)(ty_ + 5 * sinf(tang + 2.5f)),
                           (int)(tx_ + 5 * cosf(tang - 2.5f)), (int)(ty_ + 5 * sinf(tang - 2.5f)), HEX(0x3AC060));
    // the printed lines (over the drawing: at the bottom)
    int h = out_n * 15 + (out_n ? 6 : 0);
    if (out_n)
    {
        int y0 = drew ? CH - h - 2 : 8;
        if (drew) gfx_round_rect(4, y0 - 2, CW - 8, h, 8, HEX(0x0A1424));
        for (int i = 0; i < out_n; i++) gfx_text(10, y0 + i * 15, out[i], F_NORMAL, C_WHITE, CW - 20);
    }
    if (waiting) { gfx_round_rect(CW / 2 - 120, 4, 240, 18, 9, HEX(0x39D6C2)); gfx_text_center(CW / 2, 5, "Done!   click = back to the code", F_SMALL, HEX(0x06231F)); }
    lcd_flush();
}

static void plot(int x, int y)
{
    if (!canvas) return;
    for (int dy = 0; dy < 2; dy++)
        for (int dx = 0; dx < 2; dx++)
            if (x + dx >= 0 && y + dy >= 0 && x + dx < CW && y + dy < CH) canvas[(y + dy) * CW + x + dx] = tcol;
}

static void line_to(float nx, float ny)
{
    if (pen)
    {
        drew = true;
        int n = (int)(fabsf(nx - tx_) + fabsf(ny - ty_)) + 1;
        for (int i = 0; i <= n; i++) plot((int)(tx_ + (nx - tx_) * i / n), (int)(ty_ + (ny - ty_) * i / n));
    }
    tx_ = nx; ty_ = ny;
}

// ---- expressions (recursive descent over the text)

static const char *ep;
static void skip(void) { while (*ep == ' ') ep++; }
static bool accept(const char *t)
{
    skip();
    int l = strlen(t);
    if (strncmp(ep, t, l)) return false;
    if (isalpha((unsigned char)t[0]) && (isalnum((unsigned char)ep[l]) || ep[l] == '_')) return false;   // a whole word
    ep += l;
    return true;
}
static val_t expr(void);

static int read_name(char *o, int len)
{
    skip();
    int n = 0;
    if (!isalpha((unsigned char)*ep) && *ep != '_') return 0;
    while ((isalnum((unsigned char)*ep) || *ep == '_') && n < len - 1) o[n++] = *ep++;
    o[n] = 0;
    return n;
}

static int args(val_t *a, int max)
{
    int n = 0;
    skip();
    if (accept(")")) return 0;
    while (n < max)
    {
        a[n++] = expr();
        if (accept(",")) continue;
        if (!accept(")")) fail("Missing )");
        break;
    }
    return n;
}

static uint16_t color_of(const val_t *v)
{
    static const struct { const char *n; unsigned c; } C[] = {
        {"red", 0xFF4A4A}, {"orange", 0xFFA030}, {"yellow", 0xFFE040}, {"green", 0x3AC060}, {"blue", 0x4A8AFF}, {"purple", 0xA86AF0},
        {"pink", 0xFF7EB6}, {"white", 0xFFFFFF}, {"black", 0x101010}, {"brown", 0x8A5A2A}, {"gray", 0x8A8A9A}, {"cyan", 0x5AE0FF}};
    if (v->is_str)
    {
        for (unsigned i = 0; i < sizeof(C) / sizeof(C[0]); i++) if (!strcasecmp(v->s, C[i].n)) return HEX(C[i].c);
        return HEX(0xFFFFFF);
    }
    static const unsigned R[8] = {0xFF4A4A, 0xFFA030, 0xFFE040, 0x3AC060, 0x5AE0FF, 0x4A8AFF, 0xA86AF0, 0xFF7EB6};
    return HEX(R[((int)v->n % 8 + 8) % 8]);
}

// a function call: name( already read
static val_t call(const char *f)
{
    val_t a[4];
    int n = args(a, 4);
    double x = n ? a[0].n : 0;
    if (!strcmp(f, "print"))
    {
        char line[160] = "", t[70];
        for (int i = 0; i < n; i++) { to_text(&a[i], t, sizeof(t)); if (i) strlcat(line, " ", sizeof(line)); strlcat(line, t, sizeof(line)); }
        print_line(line);
        show(false);
        return num(0);
    }
    if (!strcmp(f, "input"))
    {
        char q[64] = "?", t[48] = "";
        if (n) to_text(&a[0], q, sizeof(q));
        show(false);
        if (!ui_type(q, t, 40)) { stop_run = true; return str(""); }
        char line[120];
        snprintf(line, sizeof(line), "%s %s", q, t);
        print_line(line);
        return str(t);
    }
    if (!strcmp(f, "int"))
    {
        if (n && a[0].is_str) { char *end; double d = strtod(a[0].s, &end); if (end == a[0].s) fail("int(): that's not a number"); return num((long long)d); }
        return num((long long)x);
    }
    if (!strcmp(f, "str")) { char t[64] = ""; if (n) to_text(&a[0], t, sizeof(t)); return str(t); }
    if (!strcmp(f, "abs")) return num(fabs(x));
    if (!strcmp(f, "sqrt")) return num(sqrt(x));
    if (!strcmp(f, "round")) return num(floor(x + 0.5));
    if (!strcmp(f, "len")) return num(n && a[0].is_str ? strlen(a[0].s) : 0);
    if (!strcmp(f, "randint")) { int lo = (int)x, hi = n > 1 ? (int)a[1].n : lo; return num(lo + rnd(hi - lo + 1)); }
    if (!strcmp(f, "min")) return num(n > 1 && a[1].n < x ? a[1].n : x);
    if (!strcmp(f, "max")) return num(n > 1 && a[1].n > x ? a[1].n : x);
    // the turtle
    if (!strcmp(f, "forward") || !strcmp(f, "fd")) { line_to(tx_ + x * cosf(tang), ty_ + x * sinf(tang)); show(false); return num(0); }
    if (!strcmp(f, "back")) { line_to(tx_ - x * cosf(tang), ty_ - x * sinf(tang)); show(false); return num(0); }
    if (!strcmp(f, "left") || !strcmp(f, "lt")) { tang -= x * 3.14159265f / 180; return num(0); }
    if (!strcmp(f, "right") || !strcmp(f, "rt")) { tang += x * 3.14159265f / 180; return num(0); }
    if (!strcmp(f, "penup")) { pen = false; return num(0); }
    if (!strcmp(f, "pendown")) { pen = true; return num(0); }
    if (!strcmp(f, "color")) { if (n) tcol = color_of(&a[0]); return num(0); }
    if (!strcmp(f, "goto")) { line_to(CW / 2 + x, CH / 2 - (n > 1 ? a[1].n : 0)); show(false); return num(0); }
    if (!strcmp(f, "dot")) { drew = true; float ox = tx_, oy = ty_; tx_ = CW / 2 + x; ty_ = CH / 2 - (n > 1 ? a[1].n : 0); plot((int)tx_, (int)ty_); tx_ = ox; ty_ = oy; return num(0); }
    if (!strcmp(f, "circle"))
    {
        float r = x, step = 2 * 3.14159265f * fabsf(r) / 36;
        for (int i = 0; i < 36; i++) { line_to(tx_ + step * cosf(tang), ty_ + step * sinf(tang)); tang += 3.14159265f * 2 / 36 * (r < 0 ? -1 : 1); }
        show(false);
        return num(0);
    }
    if (!strcmp(f, "clear")) { if (canvas) for (int i = 0; i < CW * CH; i++) canvas[i] = HEX(0x0B1220); out_n = 0; show(false); return num(0); }
    if (!strcmp(f, "beep")) { int ms = n > 1 ? (int)a[1].n : 200; sfx_tone((int)x, ms); vTaskDelay(pdMS_TO_TICKS(ms)); return num(0); }
    if (!strcmp(f, "wait") || !strcmp(f, "sleep")) { int ms = !strcmp(f, "sleep") ? (int)(x * 1000) : (int)x; vTaskDelay(pdMS_TO_TICKS(ms > 0 ? ms : 1)); return num(0); }
    char m[60];
    snprintf(m, sizeof(m), "I don't know %s()", f);
    fail(m);
    return num(0);
}

static val_t atom(void)
{
    skip();
    if (accept("("))
    {
        val_t v = expr();
        if (!accept(")")) fail("Missing )");
        return v;
    }
    if (*ep == '"' || *ep == '\'')
    {
        char q = *ep++, b[64];
        int n = 0;
        while (*ep && *ep != q) { if (n < 63) b[n++] = *ep; ep++; }
        b[n] = 0;
        if (*ep == q) ep++; else fail("A text needs \" at the end");
        return str(b);
    }
    if (isdigit((unsigned char)*ep) || *ep == '.')
    {
        char *end;
        double d = strtod(ep, &end);
        ep = end;
        return num(d);
    }
    if (accept("-")) { val_t v = atom(); v.n = -v.n; return v; }
    char name[16];
    if (read_name(name, sizeof(name)))
    {
        if (!strcmp(name, "True")) return num(1);
        if (!strcmp(name, "False")) return num(0);
        if (!strcmp(name, "not")) { val_t v = atom(); return num(!truthy(&v)); }
        skip();
        if (*ep == '(') { ep++; return call(name); }
        val_t *v = var_get(name, false);
        if (!v) { char m[60]; snprintf(m, sizeof(m), "%s has no value yet", name); fail(m); return num(0); }
        return *v;
    }
    fail("I don't understand this line");
    if (*ep) ep++;
    return num(0);
}

static val_t power(void)
{
    val_t a = atom();
    if (accept("**")) { val_t b = power(); return num(pow(a.n, b.n)); }
    return a;
}

static val_t term(void)
{
    val_t a = power();
    while (1)
    {
        if (accept("*"))
        {
            val_t b = power();
            if (a.is_str) { char r[64] = ""; for (int i = 0; i < (int)b.n && strlen(r) + strlen(a.s) < 63; i++) strcat(r, a.s); a = str(r); }
            else a = num(a.n * b.n);
        }
        else if (accept("//")) { val_t b = power(); if (b.n == 0) { fail("Dividing by 0!"); return num(0); } a = num(floor(a.n / b.n)); }
        else if (accept("/")) { val_t b = power(); if (b.n == 0) { fail("Dividing by 0!"); return num(0); } a = num(a.n / b.n); }
        else if (accept("%")) { val_t b = power(); if (b.n == 0) { fail("Dividing by 0!"); return num(0); } a = num(fmod(fmod(a.n, b.n) + b.n, b.n)); }
        else return a;
    }
}

static val_t sum(void)
{
    val_t a = term();
    while (1)
    {
        if (accept("+"))
        {
            val_t b = term();
            if (a.is_str || b.is_str)
            {
                if (!a.is_str || !b.is_str) { fail("Text + number: use str(number)"); return a; }
                char r[128];
                snprintf(r, sizeof(r), "%s%s", a.s, b.s);
                a = str(r);
            }
            else a = num(a.n + b.n);
        }
        else if (accept("-")) { val_t b = term(); a = num(a.n - b.n); }
        else return a;
    }
}

static val_t compare(void)
{
    val_t a = sum();
    static const char *const OPS[] = {"==", "!=", "<=", ">=", "<", ">"};
    for (int i = 0; i < 6; i++)
        if (accept(OPS[i]))
        {
            val_t b = sum();
            double c = a.is_str && b.is_str ? strcmp(a.s, b.s) : a.is_str != b.is_str ? 1 : (a.n > b.n) - (a.n < b.n);
            bool r = i == 0 ? c == 0 : i == 1 ? c != 0 : i == 2 ? c <= 0 : i == 3 ? c >= 0 : i == 4 ? c < 0 : c > 0;
            return num(r);
        }
    return a;
}

static val_t logic_not(void)
{
    if (accept("not")) { val_t v = logic_not(); return num(!truthy(&v)); }
    return compare();
}

static val_t logic_and(void)
{
    val_t a = logic_not();
    while (accept("and")) { val_t b = logic_not(); a = num(truthy(&a) && truthy(&b)); }
    return a;
}

static val_t expr(void)
{
    val_t a = logic_and();
    while (accept("or")) { val_t b = logic_and(); a = num(truthy(&a) || truthy(&b)); }
    return a;
}

static val_t eval_text(const char *t)
{
    ep = t;
    val_t v = expr();
    skip();
    if (*ep && *ep != ':' && *ep != '#') fail("Something extra at the end of the line");
    return v;
}

// ---- statements

static int indent_of(int i) { int n = 0; while (src[i][n] == ' ') n++; return src[i][n] && src[i][n] != '#' ? n : -1; }
static const char *body_of(int i) { const char *s = src[i]; while (*s == ' ') s++; return s; }

// the end of the block that belongs to the header on line i
static int block_end(int i)
{
    int ind = indent_of(i), j = i + 1;
    while (j < nlines && (indent_of(j) < 0 || indent_of(j) > ind)) j++;
    return j;
}

static void run_block(int from, int to);

static bool check_stop(void)
{
    if (++steps % 64 == 0)
    {
        vTaskDelay(1);
        input_event_t ev = game_input();
        if (ev == EV_STOP || ev == EV_SELECT_LONG) { stop_run = true; fail("Stopped"); }
    }
    return stop_run || err[0];
}

// run line i; returns the next line
static int run_line(int i)
{
    const char *s = body_of(i);
    if (!*s || *s == '#') return i + 1;
    err_line = i;
    if (check_stop()) return nlines;
    char w[16];
    const char *save = s;
    ep = s;
    read_name(w, sizeof(w));
    if (!strcmp(w, "if"))
    {
        int j = i;
        bool done = false;
        while (1)
        {
            const char *line = body_of(j);
            int end = block_end(j);
            bool is_else = !strncmp(line, "else", 4);
            bool take = false;
            if (!done)
            {
                if (is_else) take = true;
                else { const char *c = line + (line[0] == 'e' ? 4 : 2); val_t v = eval_text(c); take = truthy(&v); }
            }
            if (take) { done = true; run_block(j + 1, end); }
            if (err[0] || stop_run || brk || cnt) return end;   // (run_block stops on these)
            // more elif / else at the same indent?
            if (end < nlines && indent_of(end) == indent_of(j) && (!strncmp(body_of(end), "elif", 4) || !strncmp(body_of(end), "else", 4)) && !is_else) { j = end; continue; }
            return end;
        }
    }
    if (!strcmp(w, "elif") || !strcmp(w, "else")) return block_end(i);   // (skipped: an if before it ran)
    if (!strcmp(w, "while"))
    {
        int end = block_end(i);
        const char *c = ep;
        while (1)
        {
            val_t v = eval_text(c);
            if (err[0] || !truthy(&v)) break;
            run_block(i + 1, end);
            if (cnt) cnt = false;
            if (brk) { brk = false; break; }
            if (err[0] || stop_run || check_stop()) break;
        }
        return end;
    }
    if (!strcmp(w, "for"))
    {
        int end = block_end(i);
        char v[16];
        if (!read_name(v, sizeof(v)) || !accept("in") || !accept("range") || !accept("(")) { fail("Use: for i in range(10):"); return nlines; }
        val_t a[3];
        int n = args(a, 3);
        double lo = n > 1 ? a[0].n : 0, hi = n > 1 ? a[1].n : n ? a[0].n : 0, st = n > 2 ? a[2].n : 1;
        if (st == 0) { fail("range() step can't be 0"); return nlines; }
        for (double k = lo; st > 0 ? k < hi : k > hi; k += st)
        {
            val_t *var = var_get(v, true);
            if (!var) break;
            *var = num(k);
            run_block(i + 1, end);
            if (cnt) cnt = false;
            if (brk) { brk = false; break; }
            if (err[0] || stop_run || check_stop()) break;
        }
        return end;
    }
    if (!strcmp(w, "break")) { brk = true; return i + 1; }
    if (!strcmp(w, "continue")) { cnt = true; return i + 1; }
    if (!strcmp(w, "pass")) return i + 1;
    // x = ..., x += ...
    if (w[0])
    {
        skip();
        static const char *const AOP[] = {"+=", "-=", "*=", "/=", "="};
        for (int k = 0; k < 5; k++)
            if (!strncmp(ep, AOP[k], strlen(AOP[k])) && !(k == 4 && ep[1] == '='))
            {
                ep += strlen(AOP[k]);
                val_t v = eval_text(ep);
                if (err[0]) return nlines;
                val_t *var = var_get(w, true);
                if (!var) return nlines;
                if (k == 4) *var = v;
                else if (k == 0 && (var->is_str || v.is_str)) { char r[128], t[64]; to_text(&v, t, sizeof(t)); snprintf(r, sizeof(r), "%s%s", var->s, t); *var = str(r); }
                else if (k == 0) var->n += v.n;
                else if (k == 1) var->n -= v.n;
                else if (k == 2) var->n *= v.n;
                else { if (v.n == 0) { fail("Dividing by 0!"); return nlines; } var->n /= v.n; }
                return i + 1;
            }
    }
    // a call on its own, like print(...) or forward(50)
    eval_text(save);
    return i + 1;
}

static void run_block(int from, int to)
{
    int i = from;
    while (i < to && !err[0] && !stop_run && !brk && !cnt) i = run_line(i);
}

static void run_program(void)
{
    if (!canvas) canvas = heap_caps_malloc(CW * CH * 2, MALLOC_CAP_SPIRAM);
    if (canvas) for (int i = 0; i < CW * CH; i++) canvas[i] = HEX(0x0B1220);
    nvars = 0; out_n = 0; err[0] = 0; err_line = -1; brk = cnt = stop_run = false; steps = 0;
    tx_ = CW / 2; ty_ = CH / 2; tang = -3.14159265f / 2; pen = true; tcol = HEX(0xFFFFFF); drew = false;
    // indentation check: a line that ends with ':' needs a deeper line after it
    for (int i = 0; i < nlines; i++)
    {
        int ind = indent_of(i);
        if (ind < 0) continue;
        const char *b = src[i] + strlen(src[i]);
        while (b > src[i] && b[-1] == ' ') b--;
        if (b > src[i] && b[-1] == ':')
        {
            int j = i + 1;
            while (j < nlines && indent_of(j) < 0) j++;
            if (j >= nlines || indent_of(j) <= ind) { err_line = i; snprintf(err, sizeof(err), "After ':' the next line needs spaces in front"); break; }
        }
    }
    if (!err[0]) run_block(0, nlines);
    if (err[0] && strcmp(err, "Stopped"))
    {
        char m[100];
        snprintf(m, sizeof(m), "Line %d: %s", err_line + 1, err);
        print_line(m);
        sfx_play(SFX_LOSE);
    }
    else if (!stop_run) SFX_SELECT();
    show(true);
    for (int i = 0; i < 20; i++) { game_input(); vTaskDelay(pdMS_TO_TICKS(10)); }
    while (1)
    {
        input_event_t ev = game_input();
        int x, y;
        if (ev == EV_SELECT || ev == EV_STOP || ev == EV_SELECT_LONG || touch_tap(&x, &y)) break;
        vTaskDelay(pdMS_TO_TICKS(15));
    }
    if (err[0] && err_line >= 0 && err_line < nlines) cur = err_line;   // jump to the line with the problem
}

// ================================================================ the editor

static bool is_kw(const char *w)
{
    static const char *const K[] = {"if", "elif", "else", "while", "for", "in", "range", "break", "continue", "and", "or", "not", "True", "False", "pass"};   // (purple)
    for (unsigned i = 0; i < sizeof(K) / sizeof(K[0]); i++) if (!strcmp(w, K[i])) return true;
    return false;
}

// one line with colors: keywords purple, numbers orange, texts green, comments gray
static void draw_code(int x, int y, const char *s, int maxw)
{
    int x0 = x;
    while (*s && x < x0 + maxw)
    {
        char tok[LW];
        int n = 0;
        uint16_t c = HEX(0xE8EEF6);
        if (*s == '"' || *s == '\'')
        {
            char q = *s;
            tok[n++] = *s++;
            while (*s && *s != q && n < LW - 2) tok[n++] = *s++;
            if (*s) tok[n++] = *s++;
            c = HEX(0x7BE08A);
        }
        else if (*s == '#') { while (*s && n < LW - 1) tok[n++] = *s++; c = HEX(0x6A7A8E); }
        else if (isdigit((unsigned char)*s)) { while ((isdigit((unsigned char)*s) || *s == '.') && n < LW - 1) tok[n++] = *s++; c = HEX(0xFFB454); }
        else if (isalpha((unsigned char)*s) || *s == '_')
        {
            while ((isalnum((unsigned char)*s) || *s == '_') && n < LW - 1) tok[n++] = *s++;
            tok[n] = 0;
            c = is_kw(tok) ? HEX(0xC792EA) : (*s == '(' ? HEX(0x6AB8FF) : HEX(0xE8EEF6));
        }
        else tok[n++] = *s++;
        tok[n] = 0;
        x = gfx_text(x, y, tok, F_SMALL, c, 0);
    }
}

#define ROWS 12
static void draw_editor(const char *msg)
{
    gfx_clear(HEX(0x0B1220));
    gfx_rect(0, 0, SCREEN_W, 20, C_HEADER);
    gfx_text(6, 3, "PYTHON", F_BOLD_S, HEX(0xFFD23A), 0);
    gfx_text(64, 4, fname, F_SMALL, C_MUTED, 150);
    gfx_text(SCREEN_W - 6 - gfx_text_width("#: run...", F_SMALL), 4, "#: run...", F_SMALL, C_DIM, 0);
    if (cur < top) top = cur;
    if (cur >= top + ROWS) top = cur - ROWS + 1;
    for (int r = 0; r < ROWS && top + r < nlines; r++)
    {
        int i = top + r, y = 22 + r * 16;
        if (i == cur) gfx_rect(0, y, SCREEN_W, 16, HEX(0x1C2A40));
        char ln[6];
        snprintf(ln, sizeof(ln), "%d", i + 1);
        gfx_text(22 - gfx_text_width(ln, F_SMALL), y + 1, ln, F_SMALL, i == cur ? C_ACCENT : C_DIM, 0);
        // indent guides
        int sp = 0;
        while (src[i][sp] == ' ') sp++;
        for (int k = 4; k <= sp; k += 4) gfx_rect(30 + (k / 4 - 1) * 18, y, 1, 16, HEX(0x26364B));
        draw_code(28 + sp / 4 * 18 + (sp % 4) * 4, y + 1, src[i] + sp, SCREEN_W - 34);
    }
    gfx_rect(0, 216, SCREEN_W, 24, C_HEADER);
    gfx_text_center(SCREEN_W / 2, 221, msg ? msg : "click = change line   # = run, new line, indent, save", F_SMALL, msg ? C_YELLOW : C_MUTED);
    lcd_flush();
}

static bool save_file(void)
{
    if (!sd_mount()) return false;
    mkdir(CODE_DIR, 0775);
    char path[80];
    snprintf(path, sizeof(path), CODE_DIR "/%s", fname);
    FILE *f = fopen(path, "w");
    if (!f) return false;
    for (int i = 0; i < nlines; i++) fprintf(f, "%s\n", src[i]);
    return fclose(f) == 0;
}

static bool open_file(const char *name)
{
    char path[80];
    snprintf(path, sizeof(path), CODE_DIR "/%s", name);
    FILE *f = fopen(path, "r");
    if (!f) return false;
    static EXT_RAM_BSS_ATTR char text[MAXL * LW];
    int n = fread(text, 1, sizeof(text) - 1, f);
    fclose(f);
    text[n > 0 ? n : 0] = 0;
    load_text(text);
    snprintf(fname, sizeof(fname), "%s", name);
    return true;
}

// pick a program: the examples, then the .py files in /sd/code
static bool open_menu(void)
{
    static EXT_RAM_BSS_ATTR char files[24][40];
    static const char *names[NEX + 25];
    int nf = 0;
    if (sd_mount())
    {
        DIR *d = opendir(CODE_DIR);
        struct dirent *e;
        while (d && (e = readdir(d)) && nf < 24)
        {
            const char *dot = strrchr(e->d_name, '.');
            if (dot && !strcasecmp(dot, ".py") && strlen(e->d_name) < 40) snprintf(files[nf++], 40, "%s", e->d_name);
        }
        if (d) closedir(d);
    }
    static char exl[NEX][40];
    int n = 0;
    names[n++] = "New empty program";
    for (int i = 0; i < NEX; i++) { snprintf(exl[i], 40, "Example: %s", EX_NAMES[i]); names[n++] = exl[i]; }
    for (int i = 0; i < nf; i++) names[n++] = files[i];
    int c = choose_level("PYTHON PROGRAMS", HEX(0xFFD23A), names, n, 1);
    if (c < 0) return false;
    if (c == 0) { load_text(""); snprintf(fname, sizeof(fname), "my program %d.py", 1 + rnd(99)); }
    else if (c <= NEX) { load_text(EX[c - 1]); snprintf(fname, sizeof(fname), "%s.py", EX_NAMES[c - 1]); }
    else open_file(files[c - 1 - NEX]);
    return true;
}

void app_pylab(void)
{
    if (!src) src = heap_caps_calloc(MAXL, LW, MALLOC_CAP_SPIRAM);
    if (!src) return;
    if (!open_menu()) return;
    const char *msg = "Tip: # = run your program";
    int64_t msg_until = millis() + 2500;
    while (1)
    {
        input_event_t ev = game_input();
        if (ev == EV_UP && cur > 0) cur--;
        if (ev == EV_DOWN && cur < nlines - 1) cur++;
        if (ev == EV_SELECT)
        {
            char t[LW];
            snprintf(t, sizeof(t), "%s", src[cur]);
            ui_type_math = true;   // the keyboard page with ( ) : = < > + - * / " #
            char title[24];
            snprintf(title, sizeof(title), "Line %d", cur + 1);
            if (ui_type(title, t, LW - 1)) snprintf(src[cur], LW, "%s", t);
            ui_type_math = false;
        }
        if (ev == EV_SELECT_LONG || ev == EV_OPTION)
        {
            static const char *const M[] = {"Run it!", "New line below", "Indent (spaces in front) >", "< Less indent", "Delete this line",
                                            "Save", "Open / examples", "Back to Code Lab"};
            int m = choose_level("PYTHON", HEX(0xFFD23A), M, 8, 0);
            if (m == 0) run_program();
            if (m == 1 && nlines < MAXL)
            {
                memmove(src[cur + 2], src[cur + 1], (nlines - cur - 1) * LW);
                // the new line starts with the same spaces (more after a ':')
                int sp = 0;
                while (src[cur][sp] == ' ') sp++;
                int l = strlen(src[cur]);
                while (l && src[cur][l - 1] == ' ') l--;
                if (l && src[cur][l - 1] == ':') sp += 4;
                memset(src[cur + 1], 0, LW);
                memset(src[cur + 1], ' ', sp < LW - 1 ? sp : LW - 1);
                nlines++;
                cur++;
            }
            if (m == 2 && strlen(src[cur]) < LW - 5) { memmove(src[cur] + 4, src[cur], strlen(src[cur]) + 1); memcpy(src[cur], "    ", 4); }
            if (m == 3) { int sp = 0; while (src[cur][sp] == ' ' && sp < 4) sp++; memmove(src[cur], src[cur] + sp, strlen(src[cur]) - sp + 1); }
            if (m == 4)
            {
                if (nlines > 1) { memmove(src[cur], src[cur + 1], (nlines - cur - 1) * LW); nlines--; if (cur >= nlines) cur = nlines - 1; }
                else src[0][0] = 0;
            }
            if (m == 5) { msg = save_file() ? "Saved in /code on the SD card" : "Couldn't save (SD card?)"; msg_until = millis() + 2000; }
            if (m == 6) open_menu();
            if (m == 7) return;
        }
        if (ev == EV_STOP) return;
        int x, y;
        if (touch_tap(&x, &y) && y >= 22 && y < 22 + ROWS * 16) { int i = top + (y - 22) / 16; if (i < nlines) cur = i; }
        if (msg && millis() > msg_until) msg = NULL;
        draw_editor(msg);
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}
