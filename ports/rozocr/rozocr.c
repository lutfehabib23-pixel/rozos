/* rozOS — rozocr: ছবি থেকে লেখা (OCR), ধাপ ৩৭ঙ
 *
 *   rozocr PICTURE              ছবির লেখা (লাইনে লাইনে) — png jpg bmp gif tga ppm
 *   rozocr FILE.pdf             PDF: লেখা থাকলে সেটা (rozpdf -t), স্ক্যান করা পাতা হলে পাতার ছবি পড়ে
 *   rozocr -p N FILE.pdf        PDF-এর প্রথম N পাতা (ডিফল্ট সব, সর্বোচ্চ ২০০)
 *   rozocr --copy FILE          লেখাটা clipboard-এ (Images আর Files এটা চালায়); ফেরত ৩ = লেখা পাওয়া যায়নি
 *   rozocr --boxes PICTURE      প্রতিটা লাইনের জায়গা আর নিশ্চয়তাও (x y w h score  text)
 *
 * মডেল: PP-OCRv5 mobile (PaddleOCR, Apache-2.0) — ncnn-এ রূপান্তর nihui-র (ncnn-android-ppocrv5)।
 *   ১) det (DB): ছবির কোথায় কোথায় লেখা — প্রতিটা পিক্সেলে "লেখা কিনা" সম্ভাবনা; > ০.৩ = লেখা,
 *      জোড়া লাগানো অংশগুলো (connected components) → ঘোরানো আয়তক্ষেত্র (min-area rect, convex hull +
 *      rotating calipers) → একটু বড় করা (unclip ১.৯৫)।
 *   ২) rec (SVTR + CTC): প্রতিটা লাইন ৪৮ পিক্সেল উঁচু করে কেটে (বাঁকা হলে সোজা করে) → প্রতি ধাপে
 *      ১৮৩৮৫টা অক্ষরের সম্ভাবনা → একই অক্ষর পরপর আর "ফাঁকা" বাদ (greedy CTC) → লেখা।
 * ইংরেজি পড়ার জন্য; একই মডেল চীনা/জাপানি লেখাও পড়ে। হাতের লেখা কম ভালো।
 * OpenCV ছাড়া — সব ছবির কাজ এখানে নিজে (resize, component, hull, warp)।
 *
 * হোস্টে পরীক্ষা: -DROZOCR_HOST (stb_image দিয়ে ছবি পড়া, clipboard নয়)। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <ncnn/c_api.h>

#ifdef ROZOCR_HOST
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#else
#include <ncnn/ncnn-rozos.h>
#include <rozgfx.h>
#include <rozui.h>
#endif

#ifndef MODEL_DIR
#define MODEL_DIR "/usr/share/rozocr"
#endif
#define DET_MAX     960          /* det-এর ছবির বড় দিক (বড় ছবি এই মাপে ছোট হয়) */
#define DET_THRESH  0.3f
#define BOX_THRESH  0.6f
#define UNCLIP      1.95f
#define REC_H       48
#define REC_WMAX    2400
#define MAX_BOXES   1000

struct img { int w, h; unsigned char *rgb; };          /* RGB, w*h*3 */

struct box {
    float cx, cy, len, thick;                           /* মাঝখান, লেখার দিকে দৈর্ঘ্য, পুরুত্ব */
    float ux, uy;                                       /* লেখার দিক (একক ভেক্টর) */
    float score;
    char *text;
    float tscore;
};

static ncnn_net_t det_net, rec_net;
static ncnn_option_t det_opt, rec_opt;
static char **dict;
static int ndict;
static int quiet;

/* ---------- মডেল ---------- */

static int load_dict(const char *path)
{
    FILE *f = fopen(path, "rb");
    char line[64];
    int cap = 20000;
    if (!f) return -1;
    dict = malloc(sizeof(char *) * (size_t)cap);
    while (dict && fgets(line, sizeof(line), f) && ndict < cap) {
        size_t n = strlen(line);
        if (n && line[n - 1] == '\n') line[--n] = '\0';
        if (n && line[n - 1] == '\r') line[--n] = '\0';
        dict[ndict] = strdup(line);
        if (!dict[ndict]) break;
        ndict++;
    }
    fclose(f);
    return ndict > 0 ? 0 : -1;
}

/* থ্রেড: আগে ডিফল্ট ১টা ছিল — ncnn-এর simpleomp একাধিক থ্রেডে ভুল ফল দিত (লাইন হারায়, অক্ষর বদলায়)।
 * ধাপ ৩৯ঘ: কারণ simpleomp-এর বাগ (ভেতরের ১-থ্রেড অঞ্চল বাইরের থ্রেডের নম্বর মুছত; claude/rozos-ncnn-mt-bug.md),
 * ncnn 20250503-2-এ ঠিক — তাই এখন ডিফল্ট সব কোর (সর্বোচ্চ ৮)। export ROZOCR_THREADS=N দিয়ে বদলানো যায়
 * (ROZOCR_THREADS=1 = আগের মতো এক থ্রেড)। */
static int ncpu(void)
{
    const char *e = getenv("ROZOCR_THREADS");
    long n = e && atoi(e) > 0 ? atoi(e) : sysconf(_SC_NPROCESSORS_ONLN);
    if (n < 1) n = 1;
    if (n > 8) n = 8;
    return (int)n;
}

static int load_models(void)
{
    static int done = -2;
    if (done != -2) return done;
    done = -1;
    if (load_dict(MODEL_DIR "/ppocrv5_dict.txt") < 0) { fprintf(stderr, "rozocr: no dictionary in " MODEL_DIR "\n"); return -1; }
    det_net = ncnn_net_create();
    det_opt = ncnn_option_create();
    ncnn_option_set_num_threads(det_opt, ncpu());
    ncnn_net_set_option(det_net, det_opt);
    rec_net = ncnn_net_create();
    rec_opt = ncnn_option_create();
    ncnn_option_set_num_threads(rec_opt, ncpu());
    ncnn_net_set_option(rec_net, rec_opt);
    if (ncnn_net_load_param(det_net, MODEL_DIR "/PP_OCRv5_mobile_det.ncnn.param") ||
        ncnn_net_load_model(det_net, MODEL_DIR "/PP_OCRv5_mobile_det.ncnn.bin") ||
        ncnn_net_load_param(rec_net, MODEL_DIR "/PP_OCRv5_mobile_rec.ncnn.param") ||
        ncnn_net_load_model(rec_net, MODEL_DIR "/PP_OCRv5_mobile_rec.ncnn.bin")) {
        fprintf(stderr, "rozocr: cannot load the models in " MODEL_DIR "\n");
        return -1;
    }
    done = 0;
    return 0;
}

/* ---------- ছবি পড়া ---------- */

static int load_image(const char *path, struct img *im)
{
#ifdef ROZOCR_HOST
    int n;
    im->rgb = stbi_load(path, &im->w, &im->h, &n, 3);
    return im->rgb ? 0 : -1;
#else
    gfx_surface *s = gfx_load_image(path);
    int x, y;
    if (!s) return -1;
    im->w = s->w;
    im->h = s->h;
    im->rgb = malloc((size_t)s->w * (size_t)s->h * 3);
    if (!im->rgb) { gfx_surface_free(s); return -1; }
    for (y = 0; y < s->h; y++)
        for (x = 0; x < s->w; x++) {
            uint32_t c = s->px[(size_t)y * (size_t)s->stride + (size_t)x], a = c >> 24;
            unsigned char *d = im->rgb + ((size_t)y * (size_t)s->w + (size_t)x) * 3;
            /* স্বচ্ছ অংশ সাদার ওপর (PNG-এর লোগো/স্ক্রিনশট) */
            d[0] = (unsigned char)((((c >> 16) & 255) * a + 255 * (255 - a)) / 255);
            d[1] = (unsigned char)((((c >> 8) & 255) * a + 255 * (255 - a)) / 255);
            d[2] = (unsigned char)(((c & 255) * a + 255 * (255 - a)) / 255);
        }
    gfx_surface_free(s);
    return 0;
#endif
}

/* ছোট করা: প্রতিটা নতুন পিক্সেলে পুরোনো পিক্সেলগুলোর গড় (area) — ছোট লেখা ঝাপসা হয় না, aliasing নেই।
 * বড় করা (scale > 1) হয় না। */
static void resize_area(const struct img *s, int nw, int nh, float *out /* 3 x nh x nw, BGR, কাঁচা ০–২৫৫ */)
{
    float sx = (float)s->w / nw, sy = (float)s->h / nh;
    int x, y;
    for (y = 0; y < nh; y++) {
        int y0 = (int)(y * sy), y1 = (int)((y + 1) * sy);
        if (y1 <= y0) y1 = y0 + 1;
        if (y1 > s->h) y1 = s->h;
        for (x = 0; x < nw; x++) {
            int x0 = (int)(x * sx), x1 = (int)((x + 1) * sx), xx, yy, n = 0;
            float r = 0, g = 0, b = 0;
            if (x1 <= x0) x1 = x0 + 1;
            if (x1 > s->w) x1 = s->w;
            for (yy = y0; yy < y1; yy++) {
                const unsigned char *p = s->rgb + ((size_t)yy * (size_t)s->w + (size_t)x0) * 3;
                for (xx = x0; xx < x1; xx++, p += 3) { r += p[0]; g += p[1]; b += p[2]; n++; }
            }
            if (!n) n = 1;
            out[(size_t)y * nw + x] = b / n;
            out[(size_t)nh * nw + (size_t)y * nw + x] = g / n;
            out[(size_t)2 * nh * nw + (size_t)y * nw + x] = r / n;
        }
    }
}

/* ---------- জ্যামিতি ---------- */

struct pt { float x, y; };

static float cross3(struct pt o, struct pt a, struct pt b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); }

static int pt_cmp(const void *a, const void *b)
{
    const struct pt *p = a, *q = b;
    if (p->x != q->x) return p->x < q->x ? -1 : 1;
    return p->y < q->y ? -1 : p->y > q->y;
}

/* Andrew-র monotone chain: hull-এ কয়টা বিন্দু (p-তেই, ঘড়ির উল্টো দিকে) */
static int convex_hull(struct pt *p, int n, struct pt *h)
{
    int i, k = 0, t;
    if (n < 3) { for (i = 0; i < n; i++) h[i] = p[i]; return n; }
    qsort(p, (size_t)n, sizeof(*p), pt_cmp);
    for (i = 0; i < n; i++) {
        while (k >= 2 && cross3(h[k - 2], h[k - 1], p[i]) <= 0) k--;
        h[k++] = p[i];
    }
    for (i = n - 2, t = k + 1; i >= 0; i--) {
        while (k >= t && cross3(h[k - 2], h[k - 1], p[i]) <= 0) k--;
        h[k++] = p[i];
    }
    return k - 1;
}

/* hull-এর প্রতিটা ধারের দিকে আয়তক্ষেত্র মেপে সবচেয়ে ছোটটা (rotating calipers-এর সরল রূপ; hull ছোট) */
static void min_area_rect(const struct pt *h, int n, struct box *b)
{
    float best = 1e30f;
    int i, j;
    for (i = 0; i < n; i++) {
        struct pt a = h[i], c = h[(i + 1) % n];
        float dx = c.x - a.x, dy = c.y - a.y, l = sqrtf(dx * dx + dy * dy), ux, uy, vx, vy;
        float mnu = 1e30f, mxu = -1e30f, mnv = 1e30f, mxv = -1e30f, area;
        if (l < 1e-6f) continue;
        ux = dx / l; uy = dy / l; vx = -uy; vy = ux;
        for (j = 0; j < n; j++) {
            float pu = h[j].x * ux + h[j].y * uy, pv = h[j].x * vx + h[j].y * vy;
            if (pu < mnu) mnu = pu;
            if (pu > mxu) mxu = pu;
            if (pv < mnv) mnv = pv;
            if (pv > mxv) mxv = pv;
        }
        area = (mxu - mnu) * (mxv - mnv);
        if (area < best) {
            float cu = (mnu + mxu) / 2, cv = (mnv + mxv) / 2, wu = mxu - mnu, wv = mxv - mnv;
            best = area;
            b->cx = cu * ux + cv * vx;
            b->cy = cu * uy + cv * vy;
            if (wu >= wv) { b->len = wu; b->thick = wv; b->ux = ux; b->uy = uy; }
            else { b->len = wv; b->thick = wu; b->ux = vx; b->uy = vy; }
        }
    }
    if (best >= 1e30f) {                                /* এক বিন্দু/রেখা */
        b->cx = h[0].x; b->cy = h[0].y; b->len = 1; b->thick = 1; b->ux = 1; b->uy = 0;
    }
    /* লেখার দিক: বাঁ থেকে ডানে; প্রায় খাড়া হলে ওপর থেকে নিচে */
    if (fabsf(b->ux) >= 0.5f) { if (b->ux < 0) { b->ux = -b->ux; b->uy = -b->uy; } }
    else if (b->uy < 0) { b->ux = -b->ux; b->uy = -b->uy; }
}

/* ---------- det ---------- */

static int detect(const struct img *im, struct box **out)
{
    float scale = 1.0f, *chw, *prob;
    int w = im->w, h = im->h, pw, ph, i, x, y, nb = 0;
    unsigned char *bin;
    int *label, *queue;
    struct pt *pts, *hull;
    struct box *bx;
    ncnn_mat_t in, res = NULL;
    ncnn_extractor_t ex;
    static const float mean[3] = { 0.485f * 255, 0.456f * 255, 0.406f * 255 };
    static const float norm[3] = { 1 / 0.229f / 255, 1 / 0.224f / 255, 1 / 0.225f / 255 };

    if ((w > h ? w : h) > DET_MAX) {
        scale = (float)DET_MAX / (float)(w > h ? w : h);
        w = (int)(w * scale + 0.5f);
        h = (int)(h * scale + 0.5f);
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        scale = (float)w / im->w;
    }
    pw = (w + 31) / 32 * 32;
    ph = (h + 31) / 32 * 32;
    chw = malloc(sizeof(float) * 3 * (size_t)pw * (size_t)ph);
    {
        float *tmp = malloc(sizeof(float) * 3 * (size_t)w * (size_t)h);
        if (!chw || !tmp) { free(chw); free(tmp); return -1; }
        resize_area(im, w, h, tmp);
        for (i = 0; i < 3; i++)                     /* ডানে/নিচে ১১৪ দিয়ে ভরাট, তারপর normalize */
            for (y = 0; y < ph; y++)
                for (x = 0; x < pw; x++) {
                    float v = (x < w && y < h) ? tmp[(size_t)i * w * h + (size_t)y * w + x] : 114.f;
                    chw[(size_t)i * pw * ph + (size_t)y * pw + x] = (v - mean[i]) * norm[i];
                }
        free(tmp);
    }
    in = ncnn_mat_create_external_3d(pw, ph, 3, chw, NULL);
    ex = ncnn_extractor_create(det_net);
    ncnn_extractor_input(ex, "in0", in);
    if (ncnn_extractor_extract(ex, "out0", &res) || !res) {
        ncnn_extractor_destroy(ex);
        ncnn_mat_destroy(in);
        free(chw);
        return -1;
    }
    ncnn_extractor_destroy(ex);
    ncnn_mat_destroy(in);
    free(chw);
    if (ncnn_mat_get_w(res) != pw || ncnn_mat_get_h(res) != ph) {          /* আশা: ইনপুটের মাপেই */
        pw = ncnn_mat_get_w(res);
        ph = ncnn_mat_get_h(res);
    }
    prob = (float *)ncnn_mat_get_channel_data(res, 0);

    bin = calloc((size_t)pw * (size_t)ph, 1);
    label = calloc((size_t)pw * (size_t)ph, sizeof(int));
    queue = malloc(sizeof(int) * (size_t)pw * (size_t)ph);
    pts = malloc(sizeof(struct pt) * (size_t)pw * (size_t)ph * 2 + 16);
    hull = malloc(sizeof(struct pt) * (size_t)pw * (size_t)ph * 2 + 16);
    bx = calloc(MAX_BOXES, sizeof(struct box));
    if (!bin || !label || !queue || !pts || !hull || !bx) {
        free(bin); free(label); free(queue); free(pts); free(hull); free(bx);
        ncnn_mat_destroy(res);
        return -1;
    }
    for (i = 0; i < pw * ph; i++) bin[i] = prob[i] > DET_THRESH;

    /* জোড়া লাগানো অংশ (৮-দিক), প্রতিটার কিনারার পিক্সেলের কোণগুলো → hull → আয়তক্ষেত্র */
    {
        int cur = 0;
        for (i = 0; i < pw * ph && nb < MAX_BOXES; i++) {
            int qh = 0, qt = 0, np = 0, count = 0, hn;
            float sum = 0;
            struct box b;
            if (!bin[i] || label[i]) continue;
            cur++;
            label[i] = cur;
            queue[qt++] = i;
            while (qh < qt) {
                int p = queue[qh++], px = p % pw, py = p / pw, dx, dy, edge = 0;
                sum += prob[p];
                count++;
                for (dy = -1; dy <= 1; dy++)
                    for (dx = -1; dx <= 1; dx++) {
                        int nx = px + dx, ny = py + dy, q;
                        if (!dx && !dy) continue;
                        if (nx < 0 || ny < 0 || nx >= pw || ny >= ph) { edge = 1; continue; }
                        q = ny * pw + nx;
                        if (!bin[q]) { edge = 1; continue; }
                        if (!label[q]) { label[q] = cur; queue[qt++] = q; }
                    }
                if (edge) {
                    pts[np].x = (float)px; pts[np].y = (float)py; np++;
                    pts[np].x = (float)px + 1; pts[np].y = (float)py; np++;
                    pts[np].x = (float)px; pts[np].y = (float)py + 1; np++;
                    pts[np].x = (float)px + 1; pts[np].y = (float)py + 1; np++;
                }
            }
            if (count < 3 || np < 3) continue;
            memset(&b, 0, sizeof(b));
            b.score = sum / count;
            if (b.score < BOX_THRESH) continue;
            hn = convex_hull(pts, np, hull);
            if (hn < 3) continue;
            min_area_rect(hull, hn, &b);
            if (b.len < 3) continue;
            {
                float d = b.thick * (UNCLIP - 1);                  /* বড় করা: DB-র unclip-এর সরল রূপ */
                b.len += d;
                b.thick += d;
            }
            b.cx /= scale; b.cy /= scale; b.len /= scale; b.thick /= scale;   /* আসল ছবির মাপে */
            if (b.thick < 4) continue;
            bx[nb++] = b;
        }
    }
    free(bin); free(label); free(queue); free(pts); free(hull);
    ncnn_mat_destroy(res);
    *out = bx;
    return nb;
}

/* ---------- rec ---------- */

/* বাঁকা আয়তক্ষেত্র → REC_H উঁচু সোজা ফালি (bilinear, কিনারায় শেষ পিক্সেলটাই) */
static float *crop_line(const struct img *im, const struct box *b, int *ow)
{
    int W = (int)(b->len * REC_H / b->thick + 0.5f), x, y, c;
    float vx = -b->uy, vy = b->ux, *out, sx, sy;
    float ox = b->cx - b->ux * b->len / 2 - vx * b->thick / 2, oy = b->cy - b->uy * b->len / 2 - vy * b->thick / 2;
    if (W < 16) W = 16;
    if (W > REC_WMAX) W = REC_WMAX;
    out = malloc(sizeof(float) * 3 * (size_t)W * REC_H);
    if (!out) return NULL;
    sx = b->len / W;
    sy = b->thick / REC_H;
    for (y = 0; y < REC_H; y++)
        for (x = 0; x < W; x++) {
            float fx = ox + b->ux * (x + 0.5f) * sx + vx * (y + 0.5f) * sy - 0.5f;
            float fy = oy + b->uy * (x + 0.5f) * sx + vy * (y + 0.5f) * sy - 0.5f;
            int x0 = (int)floorf(fx), y0 = (int)floorf(fy), x1, y1;
            float ax = fx - x0, ay = fy - y0;
            x1 = x0 + 1; y1 = y0 + 1;
            x0 = x0 < 0 ? 0 : x0 >= im->w ? im->w - 1 : x0;
            x1 = x1 < 0 ? 0 : x1 >= im->w ? im->w - 1 : x1;
            y0 = y0 < 0 ? 0 : y0 >= im->h ? im->h - 1 : y0;
            y1 = y1 < 0 ? 0 : y1 >= im->h ? im->h - 1 : y1;
            for (c = 0; c < 3; c++) {
                float p00 = im->rgb[((size_t)y0 * im->w + x0) * 3 + c], p01 = im->rgb[((size_t)y0 * im->w + x1) * 3 + c];
                float p10 = im->rgb[((size_t)y1 * im->w + x0) * 3 + c], p11 = im->rgb[((size_t)y1 * im->w + x1) * 3 + c];
                float v = (p00 * (1 - ax) + p01 * ax) * (1 - ay) + (p10 * (1 - ax) + p11 * ax) * ay;
                /* BGR ক্রমে, (v - 127.5) / 127.5 */
                out[(size_t)(2 - c) * W * REC_H + (size_t)y * W + x] = (v - 127.5f) / 127.5f;
            }
        }
    *ow = W;
    return out;
}

static void recognize(const struct img *im, struct box *b)
{
    int W, t, T, C, last = 0, n = 0;
    float *chw = crop_line(im, b, &W), sum = 0;
    ncnn_mat_t in, res = NULL;
    ncnn_extractor_t ex;
    char *txt;
    size_t tl = 0, cap;
    b->text = NULL;
    b->tscore = 0;
    if (!chw) return;
    in = ncnn_mat_create_external_3d(W, REC_H, 3, chw, NULL);
    ex = ncnn_extractor_create(rec_net);
    ncnn_extractor_input(ex, "in0", in);
    if (ncnn_extractor_extract(ex, "out0", &res) || !res) {
        ncnn_extractor_destroy(ex);
        ncnn_mat_destroy(in);
        free(chw);
        return;
    }
    ncnn_extractor_destroy(ex);
    ncnn_mat_destroy(in);
    free(chw);
    C = ncnn_mat_get_w(res);                       /* ১৮৩৮৫ = ফাঁকা + অভিধান + space */
    T = ncnn_mat_get_h(res);
    cap = (size_t)T * 5 + 8;
    txt = malloc(cap);
    if (!txt) { ncnn_mat_destroy(res); return; }
    for (t = 0; t < T; t++) {
        const float *p = (const float *)ncnn_mat_get_data(res) + (size_t)t * (size_t)C;
        int j, idx = 0;
        float best = -1e30f;
        for (j = 0; j < C; j++) if (p[j] > best) { best = p[j]; idx = j; }
        if (idx == last) continue;                 /* CTC: পরপর একই অক্ষর একটাই */
        last = idx;
        if (idx <= 0) continue;                    /* ০ = ফাঁকা */
        {
            const char *s = idx - 1 < ndict ? dict[idx - 1] : " ";
            size_t sl = strlen(s);
            if (tl + sl + 1 >= cap) break;
            memcpy(txt + tl, s, sl);
            tl += sl;
            sum += best;
            n++;
        }
    }
    txt[tl] = '\0';
    ncnn_mat_destroy(res);
    while (tl && txt[tl - 1] == ' ') txt[--tl] = '\0';
    {
        char *s = txt;
        while (*s == ' ') s++;
        if (s != txt) memmove(txt, s, strlen(s) + 1);
    }
    b->text = txt;
    b->tscore = n ? sum / n : 0;
}

/* পড়ার ক্রম: ওপর থেকে নিচে লাইন, লাইনের ভেতরে বাঁ থেকে ডানে */
static int box_cmp(const void *a, const void *b)
{
    const struct box *p = a, *q = b;
    float lim = (p->thick < q->thick ? p->thick : q->thick) / 2;
    if (fabsf(p->cy - q->cy) > lim) return p->cy < q->cy ? -1 : 1;
    return p->cx < q->cx ? -1 : p->cx > q->cx;
}

/* একটা ছবি → লেখা (malloc করা); ভুলে NULL; boxes = লাইনে জায়গাও */
static char *ocr_image(const struct img *im, int boxes)
{
    struct box *bx = NULL;
    int n, i;
    size_t len = 0, cap = 4096;
    char *out;
    if (im->w < 8 || im->h < 8) return strdup("");
    n = detect(im, &bx);
    if (n < 0) return NULL;
    qsort(bx, (size_t)n, sizeof(*bx), box_cmp);
    out = malloc(cap);
    if (!out) { free(bx); return NULL; }
    out[0] = '\0';
    for (i = 0; i < n; i++) {
        char line[160];
        size_t need;
        recognize(im, &bx[i]);
        if (!bx[i].text || !bx[i].text[0] || bx[i].tscore < 0.5f) { free(bx[i].text); continue; }
        line[0] = '\0';
        if (boxes)
            snprintf(line, sizeof(line), "%d %d %d %d %.2f  ", (int)(bx[i].cx - bx[i].len / 2), (int)(bx[i].cy - bx[i].thick / 2),
                     (int)bx[i].len, (int)bx[i].thick, bx[i].tscore);
        /* একই লাইনের পরের টুকরো: ফাঁকা দিয়ে জোড়া, নইলে নতুন লাইন */
        need = strlen(line) + strlen(bx[i].text) + 2;
        if (len + need + 1 > cap) {
            char *nb;
            while (len + need + 1 > cap) cap *= 2;
            nb = realloc(out, cap);
            if (!nb) { free(bx[i].text); break; }
            out = nb;
        }
        if (len) {
            int same = !boxes && i > 0 && box_cmp(&bx[i - 1], &bx[i]) < 0 &&
                       fabsf(bx[i - 1].cy - bx[i].cy) <= (bx[i - 1].thick < bx[i].thick ? bx[i - 1].thick : bx[i].thick) / 2;
            out[len++] = same ? ' ' : '\n';
        }
        len += (size_t)sprintf(out + len, "%s%s", line, bx[i].text);
        free(bx[i].text);
    }
    free(bx);
    return out;
}

/* ---------- PDF (rozpdf দিয়ে) ---------- */

static char *run_capture(char *const argv[], int *status)
{
    int pfd[2];
    pid_t pid;
    size_t len = 0, cap = 8192;
    char *buf = malloc(cap);
    if (!buf || pipe(pfd) < 0) { free(buf); return NULL; }
    pid = fork();
    if (pid < 0) { close(pfd[0]); close(pfd[1]); free(buf); return NULL; }
    if (pid == 0) {
        int fd;
        dup2(pfd[1], 1);
        fd = open("/dev/null", 1);
        if (fd >= 0) dup2(fd, 2);
        for (fd = 3; fd < 256; fd++) close(fd);
        execv(argv[0], argv);
        _exit(127);
    }
    close(pfd[1]);
    for (;;) {
        ssize_t r;
        if (len + 4096 > cap) {
            char *nb = realloc(buf, cap * 2);
            if (!nb) break;
            buf = nb;
            cap *= 2;
        }
        r = read(pfd[0], buf + len, cap - len - 1);
        if (r <= 0) break;
        len += (size_t)r;
        if (len > (16u << 20)) break;
    }
    close(pfd[0]);
    waitpid(pid, status, 0);
    buf[len] = '\0';
    return buf;
}

static int count_letters(const char *s)
{
    int n = 0;
    for (; *s; s++) if ((unsigned char)*s > ' ') n++;
    return n;
}

static int has_ext(const char *name, const char *ext)
{
    size_t n = strlen(name), e = strlen(ext);
    return n > e && !strcasecmp(name + n - e, ext);
}

/* PDF-এর প্রতিটা পাতা: নিজের লেখা থাকলে সেটা, না থাকলে (স্ক্যান) পাতার ছবি → OCR */
static char *ocr_pdf(const char *path, int maxpages)
{
    char pg[16], *info, *p, *out;
    int st, npages = 1, i;
    size_t len = 0, cap = 8192;
    char *argv[8];
    if (access("/usr/bin/rozpdf", X_OK) != 0) { fprintf(stderr, "rozocr: reading PDF files needs rozpdf - rozpkg install rozpdf\n"); return NULL; }
    argv[0] = "/usr/bin/rozpdf"; argv[1] = "-i"; argv[2] = (char *)path; argv[3] = NULL;
    info = run_capture(argv, &st);
    if (!info) return NULL;
    p = strstr(info, "\npages");
    if (p) npages = atoi(p + 7);
    free(info);
    if (npages < 1) npages = 1;
    if (maxpages > 0 && npages > maxpages) npages = maxpages;
    if (npages > 200) npages = 200;
    out = malloc(cap);
    if (!out) return NULL;
    out[0] = '\0';
    for (i = 1; i <= npages; i++) {
        char *t;
        snprintf(pg, sizeof(pg), "%d", i);
        argv[0] = "/usr/bin/rozpdf"; argv[1] = "-t"; argv[2] = (char *)path; argv[3] = pg; argv[4] = NULL;
        t = run_capture(argv, &st);
        if (t && count_letters(t) < 20) {                   /* লেখা নেই — স্ক্যান করা পাতা */
            char png[64];
            struct img im;
            free(t);
            t = NULL;
            snprintf(png, sizeof(png), "/tmp/rozocr-%d-%d.png", (int)getpid(), i);
            argv[0] = "/usr/bin/rozpdf"; argv[1] = "-r"; argv[2] = (char *)path; argv[3] = pg; argv[4] = png; argv[5] = "200"; argv[6] = NULL;
            free(run_capture(argv, &st));
            if (load_image(png, &im) == 0) {
                t = ocr_image(&im, 0);
                free(im.rgb);
            }
            unlink(png);
        }
        if (t) {
            size_t tl = strlen(t);
            while (len + tl + 4 > cap) {
                char *nb = realloc(out, cap * 2);
                if (!nb) { free(t); return out; }
                out = nb;
                cap *= 2;
            }
            if (len && tl) out[len++] = '\n';
            memcpy(out + len, t, tl);
            len += tl;
            out[len] = '\0';
            free(t);
        }
        if (!quiet && npages > 1 && isatty(2)) fprintf(stderr, "\r  page %d of %d", i, npages);
    }
    if (!quiet && npages > 1 && isatty(2)) fprintf(stderr, "\n");
    while (len && (out[len - 1] == '\n' || out[len - 1] == ' ' || out[len - 1] == '\f')) out[--len] = '\0';
    return out;
}

/* ---------- main ---------- */

static void usage(void)
{
    printf("rozocr - read the text in a picture or a scanned PDF (OCR, on this computer)\n"
           "  rozocr PICTURE            png jpg bmp gif tga ppm - prints the text\n"
           "  rozocr FILE.pdf           a PDF: its text, or the pictures of scanned pages\n"
           "  rozocr -p N FILE.pdf      only the first N pages\n"
           "  rozocr --copy FILE        put the text on the clipboard (exit 3 = no text)\n"
           "  rozocr --boxes PICTURE    also where each line is: x y w h score  text\n"
           "Reads English best (also Chinese and Japanese). Help: help rozocr\n");
}

int main(int argc, char **argv)
{
    int i, copy = 0, boxes = 0, maxpages = 0;
    const char *path = NULL;
    char *text;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--copy")) copy = 1;
        else if (!strcmp(argv[i], "--boxes")) boxes = 1;
        else if (!strcmp(argv[i], "-q")) quiet = 1;
        else if (!strcmp(argv[i], "-p") && i + 1 < argc) maxpages = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) { usage(); return 0; }
        else path = argv[i];
    }
    if (!path) { usage(); return 2; }
    if (access(path, R_OK) != 0) { fprintf(stderr, "rozocr: cannot read %s\n", path); return 1; }
    if (load_models() < 0) return 1;
    if (has_ext(path, ".pdf")) text = ocr_pdf(path, maxpages);
    else {
        struct img im;
        if (load_image(path, &im) < 0) { fprintf(stderr, "rozocr: %s is not a picture rozOS can read\n", path); return 1; }
        text = ocr_image(&im, boxes);
        free(im.rgb);
    }
    if (!text) { fprintf(stderr, "rozocr: could not read %s\n", path); return 1; }
    if (copy) {
        if (!text[0]) { free(text); return 3; }
#ifndef ROZOCR_HOST
        if (ui_clip_set(text, (int)strlen(text)) < 0) { fprintf(stderr, "rozocr: cannot write the clipboard\n"); free(text); return 1; }
#endif
        {
            int lines = 1;
            const char *s;
            for (s = text; *s; s++) if (*s == '\n') lines++;
            printf("%d\n", lines);
        }
    } else if (text[0]) printf("%s\n", text);
    free(text);
    return 0;
}
