// MP4 files: the file reader (own code), and the H.264 picture decoder (Espressif's esp_h264 = tinyH264).
//
// An MP4 is a tree of "boxes": [length][4 letters][contents]. The box "moov" has the lists: how big every
// picture is, where it is in the file, when it is shown. The pictures and sound themselves are in "mdat".
#include "mp4.h"
#ifdef HAVE_MP4
#include <string.h>
#include <stdlib.h>
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_h264_dec_sw.h"

static const char *TAG = "mp4";

#define MAX_SAMPLES 400000          // 3 hours at 30 pictures a second
#define MAX_SAMPLE_BYTES (2 * 1024 * 1024)

static uint32_t r32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint32_t r16(const uint8_t *p) { return p[0] << 8 | p[1]; }
#define FOURCC(a) ((uint32_t)(a)[0] << 24 | (uint32_t)(a)[1] << 16 | (uint32_t)(a)[2] << 8 | (uint32_t)(a)[3])

static void *big_alloc(size_t n) { return heap_caps_malloc(n ? n : 1, MALLOC_CAP_SPIRAM); }

// walk through the boxes in d[0..len): gives the contents of the next one, false = no more
typedef struct { const uint8_t *p; uint32_t left; } walk_t;
static bool next_box(walk_t *w, uint32_t *type, const uint8_t **body, uint32_t *len)
{
    if (w->left < 8) return false;
    uint32_t size = r32(w->p), head = 8;
    *type = r32(w->p + 4);
    if (size == 1)
    {
        if (w->left < 16 || r32(w->p + 8)) return false;
        size = r32(w->p + 12);
        head = 16;
    }
    else if (size == 0) size = w->left;
    if (size < head || size > w->left) return false;
    *body = w->p + head;
    *len = size - head;
    w->p += size;
    w->left -= size;
    return true;
}

static bool find_box(const uint8_t *d, uint32_t n, const char *name, const uint8_t **body, uint32_t *len)
{
    walk_t w = {d, n};
    uint32_t t;
    while (next_box(&w, &t, body, len)) if (t == FOURCC(name)) return true;
    return false;
}

// ------------------------------------------------------------------ the lists of one track

static void track_free(mp4_track_t *t)
{
    free(t->off); free(t->size); free(t->time); free(t->key); free(t->sps_pps);
    memset(t, 0, sizeof(*t));
}

// does the picture information (PPS) say "CABAC"? (that kind of H.264 is too new for the decoder)
static bool pps_cabac(const uint8_t *p, int n)
{
    // skip the two "ue" numbers (the ids) after the first byte, then comes the bit we want
    int bit = 8, end = n * 8;
    for (int k = 0; k < 2; k++)
    {
        int zeros = 0;
        while (bit < end && !(p[bit >> 3] >> (7 - (bit & 7)) & 1)) { zeros++; bit++; }
        bit += 1 + zeros;
    }
    return bit < end && (p[bit >> 3] >> (7 - (bit & 7)) & 1);
}

static bool parse_avcc(mp4_track_t *t, const uint8_t *d, uint32_t n)
{
    if (n < 7) return false;
    t->profile = d[1];
    t->nal_len = (d[4] & 3) + 1;
    free(t->sps_pps);
    t->sps_pps = malloc(n * 3 + 16);
    if (!t->sps_pps) return false;
    uint32_t i = 5;
    int o = 0;
    for (int kind = 0; kind < 2; kind++)   // first the SPS list, then the PPS list
    {
        if (i >= n) return false;
        int count = kind == 0 ? d[i] & 31 : d[i];
        i++;
        while (count--)
        {
            if (i + 2 > n) return false;
            uint32_t l = r16(d + i);
            i += 2;
            if (!l || i + l > n) return false;
            static const uint8_t start[4] = {0, 0, 0, 1};
            memcpy(t->sps_pps + o, start, 4);
            memcpy(t->sps_pps + o + 4, d + i, l);
            o += 4 + l;
            if (kind == 1 && pps_cabac(d + i, l)) t->cabac = true;
            i += l;
        }
    }
    t->sps_pps_len = o;
    return true;
}

// the sound's "esds" box: look for the DecoderSpecificInfo (tag 5), it has the AAC kind + speed + channels
static void parse_esds(mp4_track_t *t, const uint8_t *d, uint32_t n)
{
    if (n < 4) return;
    uint32_t i = 4;
    while (i + 2 <= n)
    {
        int tag = d[i++];
        uint32_t len = 0;
        for (int k = 0; k < 4 && i < n; k++) { uint8_t b = d[i++]; len = len << 7 | (b & 127); if (!(b & 128)) break; }
        if (tag == 3)
        {
            if (i + 3 > n) return;
            int flags = d[i + 2];
            i += 3;
            if (flags & 0x80) i += 2;
            if (flags & 0x40) { if (i >= n) return; i += 1 + d[i]; }
            if (flags & 0x20) i += 2;
        }
        else if (tag == 4) i += 13;
        else if (tag == 5)
        {
            if (i + 2 > n || len < 2) return;
            static const int RATES[] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
            uint32_t v = r16(d + i);
            t->aot = v >> 11;
            int sr = (v >> 7) & 15, ch = (v >> 3) & 15;
            if (sr < 13) { t->rate = RATES[sr]; if (ch >= 1 && ch <= 7) t->channels = ch == 7 ? 8 : ch; }
            return;
        }
        else i += len;
    }
}

static bool parse_track(const uint8_t *d, uint32_t n, mp4_t *m, bool want_video, bool want_audio)
{
    const uint8_t *mdia, *hdlr, *mdhd, *minf, *stbl, *b;
    uint32_t mdia_n, hdlr_n, mdhd_n, minf_n, stbl_n, l;
    if (!find_box(d, n, "mdia", &mdia, &mdia_n) || !find_box(mdia, mdia_n, "hdlr", &hdlr, &hdlr_n) || hdlr_n < 12 ||
        !find_box(mdia, mdia_n, "mdhd", &mdhd, &mdhd_n) || mdhd_n < 24 || !find_box(mdia, mdia_n, "minf", &minf, &minf_n) ||
        !find_box(minf, minf_n, "stbl", &stbl, &stbl_n)) return false;
    bool vid = r32(hdlr + 8) == FOURCC("vide"), snd = r32(hdlr + 8) == FOURCC("soun");
    mp4_track_t *t = vid ? &m->video : &m->audio;
    if ((!vid && !snd) || (vid && !want_video) || (snd && !want_audio) || t->n || t->profile || t->rate) return false;   // (only the first of each)

    t->timescale = mdhd[0] == 1 ? r32(mdhd + 20) : r32(mdhd + 12);
    if (!t->timescale) return false;

    // what kind is it?
    if (!find_box(stbl, stbl_n, "stsd", &b, &l) || l < 8) return false;
    walk_t w = {b + 8, l - 8};
    uint32_t type;
    if (!next_box(&w, &type, &b, &l)) return false;
    const uint8_t *x;
    uint32_t xn;
    if (vid)
    {
        if (l < 78) return false;
        t->w = r16(b + 24);
        t->h = r16(b + 26);
        if (type != FOURCC("avc1") && type != FOURCC("avc3")) { t->profile = -1; return true; }   // H.265, AV1...
        if (!find_box(b + 78, l - 78, "avcC", &x, &xn) || !parse_avcc(t, x, xn)) { t->profile = -1; return true; }
    }
    else
    {
        if (type != FOURCC("mp4a") || l < 28) return false;
        t->channels = r16(b + 16);
        t->rate = r32(b + 24) >> 16;
        t->aot = 2;
        uint32_t skip = r16(b + 8) == 1 ? 44 : 28;   // (QuickTime has 16 bytes more)
        if (l > skip && find_box(b + skip, l - skip, "esds", &x, &xn)) parse_esds(t, x, xn);
    }

    // how big is every sample
    if (!find_box(stbl, stbl_n, "stsz", &b, &l) || l < 12) return false;
    uint32_t fixed = r32(b + 4), cnt = r32(b + 8);
    if (!cnt || cnt > MAX_SAMPLES * (snd ? 2 : 1) || (!fixed && (l - 12) / 4 < cnt)) return false;
    t->size = big_alloc(cnt * 4);
    t->off = big_alloc(cnt * 4);
    t->time = big_alloc((cnt + 1) * 4);
    if (!t->size || !t->off || !t->time) { ESP_LOGE(TAG, "no memory"); return false; }
    for (uint32_t i = 0; i < cnt; i++) t->size[i] = fixed ? fixed : r32(b + 12 + i * 4);

    // when
    if (!find_box(stbl, stbl_n, "stts", &b, &l) || l < 8) return false;
    uint32_t rows = r32(b + 4), k = 0;
    uint64_t at = 0;
    if (rows > (l - 8) / 8) rows = (l - 8) / 8;
    uint32_t last = t->timescale / 24;
    for (uint32_t r = 0; r < rows; r++)
        for (uint32_t c = r32(b + 8 + r * 8); c && k < cnt; c--) { t->time[k++] = (uint32_t)at; last = r32(b + 12 + r * 8); at += last; }
    while (k < cnt) { t->time[k++] = (uint32_t)at; at += last; }
    t->time[cnt] = (uint32_t)at;

    // where: the samples are in chunks; a list says how many are in each chunk
    const uint8_t *co, *sc;
    uint32_t co_n, sc_n;
    bool far = false;
    if (!find_box(stbl, stbl_n, "stco", &co, &co_n)) { far = true; if (!find_box(stbl, stbl_n, "co64", &co, &co_n)) return false; }
    if (!find_box(stbl, stbl_n, "stsc", &sc, &sc_n) || co_n < 8 || sc_n < 8) return false;
    uint32_t chunks = r32(co + 4), scs = r32(sc + 4), si = 0;
    if (chunks > (co_n - 8) / (far ? 8 : 4)) chunks = (co_n - 8) / (far ? 8 : 4);
    if (scs > (sc_n - 8) / 12) scs = (sc_n - 8) / 12;
    if (!scs) return false;
    k = 0;
    for (uint32_t c = 0; c < chunks && k < cnt; c++)
    {
        while (si + 1 < scs && r32(sc + 8 + (si + 1) * 12) <= c + 1) si++;
        uint32_t per = r32(sc + 8 + si * 12 + 4);
        if (far && r32(co + 8 + c * 8)) break;   // past 4 GB: the SD card's file system can't have that
        uint32_t o = far ? r32(co + 12 + c * 8) : r32(co + 8 + c * 4);
        for (; per && k < cnt; per--) { t->off[k] = o; o += t->size[k]; k++; }
    }
    if (!k) return false;

    if (vid && find_box(stbl, stbl_n, "stss", &b, &l) && l >= 8)
    {
        t->key = heap_caps_calloc(cnt, 1, MALLOC_CAP_SPIRAM);
        uint32_t ks = r32(b + 4);
        if (ks > (l - 8) / 4) ks = (l - 8) / 4;
        for (uint32_t i = 0; t->key && i < ks; i++) { uint32_t s = r32(b + 8 + i * 4); if (s >= 1 && s <= cnt) t->key[s - 1] = 1; }
    }
    t->n = k;   // (less than cnt = the file is cut off)
    return true;
}

// the song's name and artist (like the tags of an MP3): moov / udta / meta / ilst
static void parse_tags(const uint8_t *moov, uint32_t n, mp4_t *m)
{
    const uint8_t *b, *d;
    uint32_t l, dl;
    if (!find_box(moov, n, "udta", &b, &l) || !find_box(b, l, "meta", &b, &l) || l < 4 || !find_box(b + 4, l - 4, "ilst", &b, &l)) return;
    for (int k = 0; k < 2; k++)
    {
        const uint8_t *it;
        uint32_t il;
        char *out = k ? m->artist : m->title;
        if (!find_box(b, l, k ? "\xA9""ART" : "\xA9""nam", &it, &il) || !find_box(it, il, "data", &d, &dl) || dl <= 8) continue;
        uint32_t c = dl - 8 < 63 ? dl - 8 : 63;
        while (c && c < dl - 8 && (d[8 + c] & 0xC0) == 0x80) c--;   // don't cut a special letter in half
        memcpy(out, d + 8, c);
        out[c] = 0;
    }
}

mp4_t *mp4_open(const char *path, bool want_video, bool want_audio, char *err, int err_len)
{
    mp4_t *m = calloc(1, sizeof(*m));
    uint8_t *moov = NULL;
    uint32_t moov_n = 0;
    const char *why = "Can't open the file";
    if (!m) return NULL;
    m->f = fopen(path, "rb");
    if (!m->f) goto bad;
    setvbuf(m->f, NULL, _IOFBF, 32 * 1024);

    // the boxes on the outside: skip to "moov" (at the start or at the very end of the file)
    why = "Not a good MP4 file";
    fseek(m->f, 0, SEEK_END);
    uint32_t end = (uint32_t)ftell(m->f);
    uint64_t pos = 0;
    while (pos + 8 <= end)
    {
        uint8_t h[16];
        fseek(m->f, (long)pos, SEEK_SET);
        if (fread(h, 1, 8, m->f) != 8) break;
        uint64_t size = r32(h);
        uint32_t head = 8;
        if (size == 1) { if (fread(h + 8, 1, 8, m->f) != 8) break; size = (uint64_t)r32(h + 8) << 32 | r32(h + 12); head = 16; }
        else if (size == 0) size = end - pos;
        if (size < head) break;
        if (r32(h + 4) == FOURCC("moof")) { why = "This MP4 is in pieces: convert it first"; goto bad; }
        if (r32(h + 4) == FOURCC("moov"))
        {
            if (size > 16 * 1024 * 1024 || pos + size > end) break;
            moov_n = (uint32_t)size - head;
            moov = big_alloc(moov_n);
            if (!moov) { why = "Out of memory"; goto bad; }
            if (fread(moov, 1, moov_n, m->f) != moov_n) goto bad;
            break;
        }
        pos += size;
    }
    if (!moov) goto bad;
    walk_t w = {moov, moov_n};
    uint32_t type, l;
    const uint8_t *b;
    while (next_box(&w, &type, &b, &l))
        if (type == FOURCC("trak") && !parse_track(b, l, m, want_video, want_audio))
        {
            // a list that was only half read is of no use
            if (!m->video.n && m->video.off) track_free(&m->video);
            if (!m->audio.n && m->audio.off) track_free(&m->audio);
        }
    parse_tags(moov, moov_n, m);
    free(moov);
    moov = NULL;
    if (!m->video.n && !m->audio.n && !m->video.profile)
    {
        why = want_video ? "No video in this file" : "No AAC sound in this file";
        goto bad;
    }
    return m;
bad:
    if (err) snprintf(err, err_len, "%s", why);
    free(moov);
    mp4_close(m);
    return NULL;
}

void mp4_close(mp4_t *m)
{
    if (!m) return;
    if (m->f) fclose(m->f);
    track_free(&m->video);
    track_free(&m->audio);
    free(m);
}

const char *mp4_video_problem(const mp4_track_t *v)
{
    if (v->profile == -1) return "Not H.264 video: convert it on the PC";
    if (!v->n) return "No video in this file";
    if (v->cabac || v->profile >= 100) return "H.264 'High' won't play: convert it on the PC";
    if (v->w < 16 || v->h < 16 || v->w * v->h > 1280 * 720) return "Too big (max 1280x720): convert it first";
    return NULL;
}

int mp4_at(const mp4_track_t *t, double s)
{
    if (!t->n || s <= 0) return 0;
    double want = s * t->timescale + 0.5;
    if (want >= t->time[t->n]) return t->n;   // past the end
    int lo = 0, hi = t->n - 1;
    while (lo < hi) { int mid = (lo + hi + 1) / 2; if (t->time[mid] <= want) lo = mid; else hi = mid - 1; }
    return lo;
}

double mp4_time(const mp4_track_t *t, int i)
{
    if (!t->n || i < 0) return 0;
    return (double)t->time[(uint32_t)i > t->n ? t->n : (uint32_t)i] / t->timescale;
}

int mp4_key_before(const mp4_track_t *t, int i)
{
    if (i >= (int)t->n) i = t->n - 1;
    if (!t->key) return i < 0 ? 0 : i;
    while (i > 0 && !t->key[i]) i--;
    return i < 0 ? 0 : i;
}

int mp4_key_after(const mp4_track_t *t, int i)
{
    if (i < 0) i = 0;
    for (; i < (int)t->n; i++) if (!t->key || t->key[i]) return i;
    return -1;
}

uint8_t *mp4_read_picture(mp4_t *m, int i, int *len)
{
    const mp4_track_t *t = &m->video;
    if (i < 0 || i >= (int)t->n) return NULL;
    uint32_t size = t->size[i];
    if (!size || size > MAX_SAMPLE_BYTES) return NULL;
    bool key = !t->key || t->key[i];
    int lead = key ? t->sps_pps_len : 0;
    // with 4-byte lengths the start codes fit exactly in their place; shorter ones need a bit more room
    uint32_t extra = t->nal_len == 4 ? 0 : size * 3;
    uint8_t *out = big_alloc(lead + extra + size);
    if (!out) return NULL;
    uint8_t *in = out + lead + extra;
    if (fseek(m->f, t->off[i], SEEK_SET) || fread(in, 1, size, m->f) != size) { free(out); return NULL; }
    if (lead) memcpy(out, t->sps_pps, lead);
    uint32_t p = 0, o = lead;
    while (p + t->nal_len <= size)
    {
        uint32_t l = 0;
        for (int k = 0; k < t->nal_len; k++) l = l << 8 | in[p++];
        if (l > size - p) break;   // damaged: use what is good
        out[o] = out[o + 1] = out[o + 2] = 0;
        out[o + 3] = 1;
        memmove(out + o + 4, in + p, l);
        o += 4 + l;
        p += l;
    }
    *len = o;
    if (o == (uint32_t)lead) { free(out); return NULL; }
    return out;
}

// ------------------------------------------------------------------ H.264

struct h264_player {
    esp_h264_dec_handle_t dec;
    esp_h264_dec_param_sw_handle_t par;
    // the fitting: for every column / row of the screen picture, where it is in the video
    int for_w, for_h, for_ow, for_oh;
    int dx, dy, dw, dh;
    uint16_t *xp;
    uint8_t *xf;
    uint8_t *line;   // one row of brightness, already the right width
    int bad;
};

static int16_t y_tab[256], rv[256], gu[256], gv[256], bu[256];
static uint8_t clip_tab[1024];
static uint16_t r_tab[256], g_tab[256], b_tab[256];   // brightness -> the bits for the screen (bytes swapped)

static void make_tables(void)
{
    if (y_tab[255]) return;
    for (int i = 0; i < 256; i++)
    {
        y_tab[i] = (298 * (i - 16) + 128) >> 8;
        rv[i] = (409 * (i - 128)) >> 8;
        gu[i] = (-100 * (i - 128)) >> 8;
        gv[i] = (-208 * (i - 128)) >> 8;
        bu[i] = (516 * (i - 128)) >> 8;
        uint16_t r = (i >> 3) << 11, g = (i >> 2) << 5, b = i >> 3;
        r_tab[i] = (uint16_t)(r >> 8 | r << 8);
        g_tab[i] = (uint16_t)(g >> 8 | g << 8);
        b_tab[i] = (uint16_t)(b >> 8 | b << 8);
    }
    for (int i = 0; i < 1024; i++) { int v = i - 384; clip_tab[i] = v < 0 ? 0 : v > 255 ? 255 : v; }
}

h264_player_t *h264_open(void)
{
    make_tables();
    h264_player_t *p = calloc(1, sizeof(*p));
    if (!p) return NULL;
    esp_h264_dec_cfg_sw_t c = {.pic_type = ESP_H264_RAW_FMT_I420};
    if (esp_h264_dec_sw_new(&c, &p->dec) != ESP_H264_ERR_OK) { free(p); return NULL; }
    esp_h264_dec_open(p->dec);
    esp_h264_dec_sw_get_param_hd(p->dec, &p->par);
    return p;
}

void h264_close(h264_player_t *p)
{
    if (!p) return;
    esp_h264_dec_close(p->dec);
    esp_h264_dec_del(p->dec);
    free(p->xp); free(p->xf); free(p->line);
    free(p);
}

static bool fit(h264_player_t *p, int w, int h, int ow, int oh)
{
    if (p->xp && p->for_w == w && p->for_h == h && p->for_ow == ow && p->for_oh == oh) return true;
    free(p->xp); free(p->xf); free(p->line);
    p->dw = ow;
    p->dh = (h * ow + w / 2) / w;
    if (p->dh > oh) { p->dh = oh; p->dw = (w * oh + h / 2) / h; }
    if (p->dw < 2) p->dw = 2;
    if (p->dh < 2) p->dh = 2;
    if (p->dw > ow) p->dw = ow;
    p->dx = (ow - p->dw) / 2;
    p->dy = (oh - p->dh) / 2;
    p->xp = heap_caps_malloc(p->dw * 2, MALLOC_CAP_INTERNAL);
    p->xf = heap_caps_malloc(p->dw, MALLOC_CAP_INTERNAL);
    p->line = heap_caps_malloc(p->dw, MALLOC_CAP_INTERNAL);
    if (!p->xp || !p->xf || !p->line) { free(p->xp); free(p->xf); free(p->line); p->xp = NULL; p->xf = p->line = NULL; return false; }
    for (int x = 0; x < p->dw; x++)
    {
        int s = (int)(((2LL * x + 1) * w * 256 / p->dw - 256) / 2);   // the middle of this screen dot, in 1/256 video dots
        if (s < 0) s = 0;
        if (s > (w - 1) * 256) s = (w - 1) * 256;
        if (s >> 8 >= w - 1) { p->xp[x] = w > 1 ? w - 2 : 0; p->xf[x] = 255; }
        else { p->xp[x] = s >> 8; p->xf[x] = s & 255; }
    }
    p->for_w = w; p->for_h = h; p->for_ow = ow; p->for_oh = oh;
    return true;
}

// the decoder's picture (brightness + 2 colour planes) -> the screen's colours, fitted
static void draw(h264_player_t *p, const uint8_t *pic, int cw, int ch, uint16_t *out, int ow, int oh)
{
    const uint8_t *Y = pic, *U = pic + cw * ch, *V = U + (cw / 2) * (ch / 2);
    int w = p->for_w, h = p->for_h;
    if (p->dy) { memset(out, 0, ow * p->dy * 2); }
    if (p->dy + p->dh < oh) memset(out + ow * (p->dy + p->dh), 0, ow * (oh - p->dy - p->dh) * 2);
    bool same = p->dw == w && p->dh == h;
    const uint8_t *clip = clip_tab + 384;
    for (int y = 0; y < p->dh; y++)
    {
        uint16_t *o = out + ow * (p->dy + y);
        for (int x = 0; x < p->dx; x++) o[x] = 0;
        for (int x = p->dx + p->dw; x < ow; x++) o[x] = 0;
        o += p->dx;
        const uint8_t *yl;
        int sy;
        if (same) { sy = y; yl = Y + y * cw; }
        else
        {
            int s = (int)(((2LL * y + 1) * h * 256 / p->dh - 256) / 2);
            if (s < 0) s = 0;
            sy = s >> 8;
            int f = s & 255;
            if (sy >= h - 1) { sy = h - 1; f = 0; }
            const uint8_t *a = Y + sy * cw, *b = f ? a + cw : a;
            for (int x = 0; x < p->dw; x++)
            {
                int i = p->xp[x], fx = p->xf[x];
                int t0 = a[i] * (256 - fx) + a[i + 1] * fx, t1 = b[i] * (256 - fx) + b[i + 1] * fx;
                p->line[x] = (uint8_t)((t0 * (256 - f) + t1 * f) >> 16);
            }
            yl = p->line;
        }
        const uint8_t *ul = U + (sy / 2) * (cw / 2), *vl = V + (sy / 2) * (cw / 2);
        for (int x = 0; x < p->dw; x++)
        {
            int c = same ? x >> 1 : p->xp[x] >> 1;
            int l = y_tab[yl[x]], u = ul[c], v = vl[c];
            o[x] = r_tab[clip[l + rv[v]]] | g_tab[clip[l + gu[u] + gv[v]]] | b_tab[clip[l + bu[u]]];
        }
    }
}

bool h264_picture(h264_player_t *p, uint8_t *data, int len, const mp4_track_t *t, uint16_t *out, int ow, int oh)
{
    bool got = false;
    int still = 0;   // (after new start information the decoder wants the same bytes once more)
    while (len > 0)
    {
        esp_h264_dec_in_frame_t in = {.raw_data = {.buffer = data, .len = len}};
        esp_h264_dec_out_frame_t pic = {0};
        esp_h264_err_t e = esp_h264_dec_process(p->dec, &in, &pic);
        if (pic.outbuf && pic.out_size)
        {
            got = true;
            esp_h264_resolution_t r = {0};
            esp_h264_dec_get_resolution(p->par, &r);
            // (the decoder works in blocks of 16: 180 rows come out as 192, the extra ones aren't shown)
            int w = t->w < r.width ? t->w : r.width, h = t->h < r.height ? t->h : r.height;
            if (out && w >= 2 && h >= 2 && pic.out_size >= (uint32_t)r.width * r.height * 3 / 2 && fit(p, w, h, ow, oh))
                draw(p, pic.outbuf, r.width, r.height, out, ow, oh);
        }
        if (e != ESP_H264_ERR_OK)
        {
            if (p->bad++ < 5) ESP_LOGW(TAG, "a damaged picture (error %d)", e);
            break;
        }
        if (!in.consume && ++still > 4) break;
        data += in.consume;
        len -= in.consume;
    }
    return got;
}
#endif
