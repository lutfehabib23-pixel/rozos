/* rozOS — rozfaceswap: মুখ বদলের ধারা (ধাপ ৩৭চ) — faceswap.h দেখো
 * InsightFace-এর python কোডের (scrfd.py, face_align.py, inswapper.py) একই হিসাব, C-তে, OpenCV ছাড়া:
 * বাক্স খোঁজা (anchor + distance), NMS, ৫ বিন্দু থেকে similarity transform (least squares), bilinear warp,
 * বসানোর নরম মুখোশ (aligned ঘরে ক্ষয় + Gaussian blur)। GFPGAN-এর বসানো FaceFusion-এর মতো (ffhq_512
 * ছাঁচ, box মুখোশ, ৮০% মেশানো ডিফল্ট)। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <unistd.h>
#include "faceswap.h"
#include "onnx.h"
#include "rozhome.h"

static char dir[512];                                         /* fs_set_dir-এর; "" = নিজের, তারপর সবার (ধাপ ৪২al) */
static char errbuf[300];
static ox_model *m_det, *m_rec, *m_swap, *m_enh;
static float *emap;                                           /* inswapper-এর শেষ initializer [512][512] */

void fs_set_dir(const char *d) { snprintf(dir, sizeof(dir), "%s", d); }
const char *fs_dir(void)                                      /* যেখানে নামানো হবে */
{
    return dir[0] ? dir : roz_models_dir("rozfaceswap", geteuid() == 0);
}
const char *fs_make_dir(void)
{
    if (!dir[0]) return roz_models_put("rozfaceswap");
    mkdir(dir, 0755);
    return dir;
}
static void fs_path(const char *file, char *p, size_t n)
{
    if (dir[0]) snprintf(p, n, "%s/%s", dir, file);
    else roz_models_find("rozfaceswap", file, p, n);
}
const char *fs_error(void) { return errbuf; }

int fs_have(const char *file)
{
    char p[700];
    fs_path(file, p, sizeof(p));
    return access(p, R_OK) == 0;
}

static ox_model *need(ox_model **mm, const char *file)
{
    char p[700];
    if (*mm) return *mm;
    fs_path(file, p, sizeof(p));
    if (access(p, R_OK) != 0) {
        snprintf(errbuf, sizeof(errbuf), "the model %s is not downloaded - run: rozfaceswap pull", file);
        return NULL;
    }
    *mm = ox_load(p, errbuf, sizeof(errbuf));
    return *mm;
}

void fs_unload(void)
{
    ox_free(m_det); ox_free(m_rec); ox_free(m_swap); ox_free(m_enh);
    m_det = m_rec = m_swap = m_enh = NULL;
    emap = NULL;
}

/* ---------- ছবির ছোট কাজ ---------- */

/* bilinear: (x,y) জায়গার রঙ (c চ্যানেল); বাইরে হলে border (০ = কালো, ১ = শেষ পিক্সেল) */
static float sample(const struct fs_img *im, float x, float y, int c, int replicate)
{
    int x0 = (int)floorf(x), y0 = (int)floorf(y), x1 = x0 + 1, y1 = y0 + 1;
    float ax = x - x0, ay = y - y0, p00, p01, p10, p11;
#define PX(xx, yy) (((xx) < 0 || (yy) < 0 || (xx) >= im->w || (yy) >= im->h) ? \
        (replicate ? (float)im->rgb[((size_t)((yy) < 0 ? 0 : (yy) >= im->h ? im->h - 1 : (yy)) * im->w + \
                                     ((xx) < 0 ? 0 : (xx) >= im->w ? im->w - 1 : (xx))) * 3 + c] : 0.f) : \
        (float)im->rgb[((size_t)(yy) * im->w + (xx)) * 3 + c])
    p00 = PX(x0, y0); p01 = PX(x1, y0); p10 = PX(x0, y1); p11 = PX(x1, y1);
#undef PX
    return (p00 * (1 - ax) + p01 * ax) * (1 - ay) + (p10 * (1 - ax) + p11 * ax) * ay;
}

/* M (২×৩): ছবি → aligned ঘর। out-এ size×size, CHW, (v·scale + bias), RGB ক্রমে */
static void warp_crop(const struct fs_img *im, const float M[6], int size, float scale, float bias, int replicate, float *out)
{
    /* উল্টো: aligned (u,v) → ছবি (x,y) */
    float det = M[0] * M[4] - M[1] * M[3], ia, ib, ic, id, tx, ty;
    int u, v, c;
    if (fabsf(det) < 1e-12f) det = 1e-12f;
    ia = M[4] / det; ib = -M[1] / det; ic = -M[3] / det; id = M[0] / det;
    tx = -(ia * M[2] + ib * M[5]); ty = -(ic * M[2] + id * M[5]);
    for (v = 0; v < size; v++)
        for (u = 0; u < size; u++) {
            float x = ia * u + ib * v + tx, y = ic * u + id * v + ty;
            for (c = 0; c < 3; c++) out[(size_t)c * size * size + (size_t)v * size + u] = sample(im, x, y, c, replicate) * scale + bias;
        }
}

/* ৫ বিন্দু src → dst-এর similarity transform (ঘোরানো + মাপ + সরানো, উল্টানো নয়) — least squares */
static void similarity(const float *src, const float *dst, float M[6])
{
    float sx = 0, sy = 0, dx = 0, dy = 0, num_re = 0, num_im = 0, den = 0, ar, ai;
    int k;
    for (k = 0; k < 5; k++) { sx += src[2 * k]; sy += src[2 * k + 1]; dx += dst[2 * k]; dy += dst[2 * k + 1]; }
    sx /= 5; sy /= 5; dx /= 5; dy /= 5;
    for (k = 0; k < 5; k++) {
        float px = src[2 * k] - sx, py = src[2 * k + 1] - sy, qx = dst[2 * k] - dx, qy = dst[2 * k + 1] - dy;
        num_re += qx * px + qy * py;          /* (q)(p̄) */
        num_im += qy * px - qx * py;
        den += px * px + py * py;
    }
    if (den < 1e-12f) den = 1e-12f;
    ar = num_re / den; ai = num_im / den;     /* a = ar + i·ai */
    M[0] = ar; M[1] = -ai; M[2] = dx - (ar * sx - ai * sy);
    M[3] = ai; M[4] = ar;  M[5] = dy - (ai * sx + ar * sy);
}

static const float arcface_dst[10] = { 38.2946f, 51.6963f, 73.5318f, 51.5014f, 56.0252f, 71.7366f, 41.5493f, 92.3655f, 70.7299f, 92.2041f };
static const float ffhq_512[10] = { 0.37691676f, 0.46864664f, 0.62285697f, 0.46912813f, 0.50123859f, 0.61331904f,
                                    0.39308822f, 0.72541100f, 0.61150205f, 0.72490465f };

static void norm_crop_M(const float *kps, int size, float M[6])
{
    float dst[10], ratio, diff;
    int k;
    if (size % 112 == 0) { ratio = size / 112.f; diff = 0; }
    else { ratio = size / 128.f; diff = 8.f * ratio; }
    for (k = 0; k < 5; k++) { dst[2 * k] = arcface_dst[2 * k] * ratio + diff; dst[2 * k + 1] = arcface_dst[2 * k + 1] * ratio; }
    similarity(kps, dst, M);
}

/* ---------- ১. মুখ খোঁজা ---------- */

static float iou(const float *a, const float *b)
{
    float xx1 = a[0] > b[0] ? a[0] : b[0], yy1 = a[1] > b[1] ? a[1] : b[1];
    float xx2 = a[2] < b[2] ? a[2] : b[2], yy2 = a[3] < b[3] ? a[3] : b[3];
    float w = xx2 - xx1 + 1, h = yy2 - yy1 + 1, inter, ua;
    if (w < 0) w = 0;
    if (h < 0) h = 0;
    inter = w * h;
    ua = (a[2] - a[0] + 1) * (a[3] - a[1] + 1) + (b[2] - b[0] + 1) * (b[3] - b[1] + 1) - inter;
    return ua > 0 ? inter / ua : 0;
}

static int cmp_score(const void *a, const void *b)
{
    const struct fs_face *p = a, *q = b;
    return p->score < q->score ? 1 : p->score > q->score ? -1 : 0;
}

static int cmp_area(const void *a, const void *b)
{
    const struct fs_face *p = a, *q = b;
    float ap = (p->box[2] - p->box[0]) * (p->box[3] - p->box[1]), aq = (q->box[2] - q->box[0]) * (q->box[3] - q->box[1]);
    return ap < aq ? 1 : ap > aq ? -1 : 0;
}

int fs_detect(const struct fs_img *im, struct fs_face *faces, int max)
{
    const int S = 640;
    static const int strides[3] = { 8, 16, 32 };
    ox_model *m = need(&m_det, FS_DET);
    ox_tensor *in;
    int64_t d[4] = { 1, 3, S, S };
    int nw, nh, x, y, c, k, nc = 0, cap = 256, n = 0;
    float det_scale;
    struct fs_face *cand;
    const char *names[1] = { "input" };
    if (!m) return -1;
    if (im->h * 1.f / im->w > 1.f) { nh = S; nw = (int)(nh / (im->h * 1.f / im->w)); }
    else { nw = S; nh = (int)(nw * (im->h * 1.f / im->w)); }
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;
    det_scale = (float)nh / im->h;
    in = ox_new(OX_F32, 4, d);
    if (!in) { snprintf(errbuf, sizeof(errbuf), "out of memory"); return -1; }
    /* বাঁ-ওপরে বসানো, বাকিটা কালো (০ → (০-১২৭.৫)/১২৮) — cv2.resize-এর মতো bilinear (half-pixel) */
    for (c = 0; c < 3; c++)
        for (y = 0; y < S; y++)
            for (x = 0; x < S; x++) {
                float v = 0;
                if (x < nw && y < nh) {
                    float sx = (x + 0.5f) * im->w / nw - 0.5f, sy = (y + 0.5f) * im->h / nh - 0.5f;
                    if (sx < 0) sx = 0;
                    if (sy < 0) sy = 0;
                    v = sample(im, sx, sy, c, 1);
                }
                in->f[(size_t)c * S * S + (size_t)y * S + x] = (v - 127.5f) / 128.f;
            }
    {
        const ox_tensor *ins[1] = { in };
        if (ox_run(m, names, ins, 1, errbuf, sizeof(errbuf)) < 0) { ox_del(in); return -1; }
    }
    ox_del(in);
    if (ox_noutputs(m) < 9) { snprintf(errbuf, sizeof(errbuf), "the face finder model is not the expected one"); return -1; }
    cand = malloc(sizeof(*cand) * (size_t)cap);
    if (!cand) return -1;
    for (k = 0; k < 3; k++) {
        const ox_tensor *sc = ox_output_at(m, k), *bb = ox_output_at(m, k + 3), *kp = ox_output_at(m, k + 6);
        int st = strides[k], H = S / st, W = S / st, i;
        if (!sc || !bb || !kp) continue;
        for (i = 0; i < H * W * 2 && (size_t)i < sc->n; i++) {
            float score = sc->f[i], cx, cy;
            int a, j;
            if (score < 0.5f) continue;
            a = i / 2;
            cx = (float)((a % W) * st); cy = (float)((a / W) * st);
            if (nc >= cap) {
                struct fs_face *nn = realloc(cand, sizeof(*cand) * (size_t)cap * 2);
                if (!nn) break;
                cand = nn;
                cap *= 2;
            }
            cand[nc].score = score;
            cand[nc].box[0] = (cx - bb->f[i * 4 + 0] * st) / det_scale;
            cand[nc].box[1] = (cy - bb->f[i * 4 + 1] * st) / det_scale;
            cand[nc].box[2] = (cx + bb->f[i * 4 + 2] * st) / det_scale;
            cand[nc].box[3] = (cy + bb->f[i * 4 + 3] * st) / det_scale;
            for (j = 0; j < 5; j++) {
                cand[nc].kps[2 * j] = (cx + kp->f[i * 10 + 2 * j] * st) / det_scale;
                cand[nc].kps[2 * j + 1] = (cy + kp->f[i * 10 + 2 * j + 1] * st) / det_scale;
            }
            nc++;
        }
    }
    qsort(cand, (size_t)nc, sizeof(*cand), cmp_score);
    for (k = 0; k < nc && n < max; k++) {                       /* NMS ০.৪ */
        int j, keep = 1;
        for (j = 0; j < n; j++) if (iou(cand[k].box, faces[j].box) > 0.4f) { keep = 0; break; }
        if (keep) faces[n++] = cand[k];
    }
    free(cand);
    qsort(faces, (size_t)n, sizeof(*faces), cmp_area);
    return n;
}

/* ---------- ২. পরিচয় ---------- */

int fs_embed(const struct fs_img *im, const struct fs_face *f, float emb[512])
{
    ox_model *m = need(&m_rec, FS_REC);
    float M[6], s = 0;
    int64_t d[4] = { 1, 3, 112, 112 };
    ox_tensor *in;
    const ox_tensor *o;
    const char *names[1] = { "input" };
    int k;
    if (!m) return -1;
    in = ox_new(OX_F32, 4, d);
    if (!in) return -1;
    norm_crop_M(f->kps, 112, M);
    warp_crop(im, M, 112, 1.f / 127.5f, -1.f, 0, in->f);
    {
        const ox_tensor *ins[1] = { in };
        if (ox_run(m, names, ins, 1, errbuf, sizeof(errbuf)) < 0) { ox_del(in); return -1; }
    }
    ox_del(in);
    o = ox_output_at(m, 0);
    if (!o || o->n < 512) { snprintf(errbuf, sizeof(errbuf), "the face model gave no result"); return -1; }
    for (k = 0; k < 512; k++) s += o->f[k] * o->f[k];
    s = s > 0 ? 1.f / sqrtf(s) : 1.f;
    for (k = 0; k < 512; k++) emb[k] = o->f[k] * s;
    return 0;
}

/* ---------- ৩/৪. বদলানো আর বসানো ---------- */

/* size×size মুখোশ: ভেতরে ১, কিনারা থেকে edge পর্যন্ত ০, তারপর sigma দিয়ে ঝাপসা (Gaussian, আলাদা দুই দিকে) */
static float *soft_mask(int size, float edge, float sigma)
{
    float *m = malloc(sizeof(float) * (size_t)size * size), *t = malloc(sizeof(float) * (size_t)size * size), k[256];
    int r = (int)ceilf(sigma * 3), x, y, i;
    float sum = 0;
    if (!m || !t) { free(m); free(t); return NULL; }
    if (r > 127) r = 127;
    for (i = -r; i <= r; i++) { k[i + r] = expf(-(float)(i * i) / (2 * sigma * sigma)); sum += k[i + r]; }
    for (i = 0; i <= 2 * r; i++) k[i] /= sum;
    for (y = 0; y < size; y++)
        for (x = 0; x < size; x++)
            m[(size_t)y * size + x] = (x >= edge && x < size - edge && y >= edge && y < size - edge) ? 1.f : 0.f;
    if (sigma > 0) {
        for (y = 0; y < size; y++)
            for (x = 0; x < size; x++) {
                float a = 0;
                for (i = -r; i <= r; i++) { int xx = x + i; if (xx >= 0 && xx < size) a += m[(size_t)y * size + xx] * k[i + r]; }
                t[(size_t)y * size + x] = a;
            }
        for (y = 0; y < size; y++)
            for (x = 0; x < size; x++) {
                float a = 0;
                for (i = -r; i <= r; i++) { int yy = y + i; if (yy >= 0 && yy < size) a += t[(size_t)yy * size + x] * k[i + r]; }
                m[(size_t)y * size + x] = a;
            }
    }
    free(t);
    return m;
}

/* aligned ঘরের face (size, CHW, ০–২৫৫) আর mask ছবিতে ফেরত বসানো; blend = কতটা নতুন (০–১) */
static void paste_back(struct fs_img *im, const float M[6], int size, const float *face, const float *mask, float blend)
{
    float det = M[0] * M[4] - M[1] * M[3], ia, ib, ic, id, tx, ty, x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    int corner, x, y, c;
    if (fabsf(det) < 1e-12f) return;
    ia = M[4] / det; ib = -M[1] / det; ic = -M[3] / det; id = M[0] / det;
    tx = -(ia * M[2] + ib * M[5]); ty = -(ic * M[2] + id * M[5]);
    for (corner = 0; corner < 4; corner++) {                    /* aligned বর্গের কোণগুলো ছবিতে */
        float u = (corner & 1) ? (float)size : 0.f, v = (corner & 2) ? (float)size : 0.f;
        float px = ia * u + ib * v + tx, py = ic * u + id * v + ty;
        x0 = px < x0 ? px : x0;
        x1 = px > x1 ? px : x1;
        y0 = py < y0 ? py : y0;
        y1 = py > y1 ? py : y1;
    }
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > im->w - 1) x1 = (float)(im->w - 1);
    if (y1 > im->h - 1) y1 = (float)(im->h - 1);
    for (y = (int)y0; y <= (int)y1; y++)
        for (x = (int)x0; x <= (int)x1; x++) {
            float u = M[0] * x + M[1] * y + M[2], v = M[3] * x + M[4] * y + M[5], a, au, av;
            int iu, iv, iu1, iv1;
            if (u < 0 || v < 0 || u > size - 1 || v > size - 1) continue;
            iu = (int)u; iv = (int)v; au = u - iu; av = v - iv;
            iu1 = iu + 1 < size ? iu + 1 : iu; iv1 = iv + 1 < size ? iv + 1 : iv;
#define BL(arr) (((arr)[(size_t)iv * size + iu] * (1 - au) + (arr)[(size_t)iv * size + iu1] * au) * (1 - av) + \
                 ((arr)[(size_t)iv1 * size + iu] * (1 - au) + (arr)[(size_t)iv1 * size + iu1] * au) * av)
            a = BL(mask) * blend;
            if (a <= 0.001f) continue;
            for (c = 0; c < 3; c++) {
                const float *fc = face + (size_t)c * size * size;
                unsigned char *p = &im->rgb[((size_t)y * im->w + x) * 3 + c];
                float nv = BL(fc), ov = *p, r = nv * a + ov * (1 - a);
                *p = (unsigned char)(r < 0 ? 0 : r > 255 ? 255 : r + 0.5f);
            }
#undef BL
        }
}

static int enhance_face(struct fs_img *im, const struct fs_face *f, float blend)
{
    ox_model *m = need(&m_enh, FS_ENH);
    float M[6], dst[10], *face, *mask;
    int64_t d[4] = { 1, 3, 512, 512 };
    ox_tensor *in;
    const ox_tensor *o;
    const char *names[1] = { "input" };
    size_t j;
    int k;
    if (!m) return -1;
    for (k = 0; k < 10; k++) dst[k] = ffhq_512[k] * 512.f;
    similarity(f->kps, dst, M);
    in = ox_new(OX_F32, 4, d);
    if (!in) return -1;
    warp_crop(im, M, 512, 1.f / 127.5f, -1.f, 1, in->f);          /* (v/২৫৫ − ০.৫)/০.৫ */
    {
        const ox_tensor *ins[1] = { in };
        if (ox_run(m, names, ins, 1, errbuf, sizeof(errbuf)) < 0) { ox_del(in); return -1; }
    }
    ox_del(in);
    o = ox_output_at(m, 0);
    if (!o || o->n < 3 * 512 * 512) { snprintf(errbuf, sizeof(errbuf), "the face enhancer gave no result"); return -1; }
    face = malloc(sizeof(float) * 3 * 512 * 512);
    if (!face) return -1;
    for (j = 0; j < 3 * 512 * 512; j++) {
        float v = o->f[j];
        if (v < -1) v = -1;
        if (v > 1) v = 1;
        face[j] = (v + 1) * 127.5f;
    }
    /* FaceFusion-এর box মুখোশ: blur ০.৩ → কিনারা ৩৮, sigma ১৯ */
    mask = soft_mask(512, 38.f, 19.f);
    if (mask) paste_back(im, M, 512, face, mask, blend);
    free(mask);
    free(face);
    return 0;
}

int fs_swap(struct fs_img *im, const struct fs_face *f, const float emb[512], int enhance)
{
    ox_model *m = need(&m_swap, FS_SWAP);
    float M[6], latent[512], s = 0, *face, *mask;
    int64_t dt[4] = { 1, 3, 128, 128 }, ds[2] = { 1, 512 };
    ox_tensor *tin, *sin;
    const ox_tensor *o;
    const char *names[2] = { "target", "source" };
    int i, j;
    size_t q;
    if (!m) return -1;
    if (!emap) {
        const ox_tensor *e = ox_initializer(m, -1);
        if (!e || e->dt != OX_F32 || e->n != 512 * 512) { snprintf(errbuf, sizeof(errbuf), "the face swap model has no emap"); return -1; }
        emap = e->f;
    }
    for (j = 0; j < 512; j++) {                                  /* latent = emb · emap, তারপর একক দৈর্ঘ্য */
        float a = 0;
        for (i = 0; i < 512; i++) a += emb[i] * emap[(size_t)i * 512 + j];
        latent[j] = a;
        s += a * a;
    }
    s = s > 0 ? 1.f / sqrtf(s) : 1.f;
    tin = ox_new(OX_F32, 4, dt);
    sin = ox_new(OX_F32, 2, ds);
    if (!tin || !sin) { ox_del(tin); ox_del(sin); return -1; }
    for (j = 0; j < 512; j++) sin->f[j] = latent[j] * s;
    norm_crop_M(f->kps, 128, M);
    warp_crop(im, M, 128, 1.f / 255.f, 0.f, 0, tin->f);
    {
        const ox_tensor *ins[2] = { tin, sin };
        if (ox_run(m, names, ins, 2, errbuf, sizeof(errbuf)) < 0) { ox_del(tin); ox_del(sin); return -1; }
    }
    ox_del(tin);
    ox_del(sin);
    o = ox_output_at(m, 0);
    if (!o || o->n < 3 * 128 * 128) { snprintf(errbuf, sizeof(errbuf), "the face swap model gave no result"); return -1; }
    face = malloc(sizeof(float) * 3 * 128 * 128);
    if (!face) return -1;
    for (q = 0; q < 3 * 128 * 128; q++) {
        float v = o->f[q];
        face[q] = (v < 0 ? 0 : v > 1 ? 1 : v) * 255.f;
    }
    /* InsightFace-এর মুখোশ: মুখের মাপের ১/১০ ক্ষয়, ১/২০ ঝাপসা — aligned ১২৮ ঘরে ≈ ১২.৮ আর sigma ≈ ২.৪ */
    mask = soft_mask(128, 12.8f, 2.4f);
    if (mask) paste_back(im, M, 128, face, mask, 1.f);
    free(mask);
    free(face);
    if (enhance > 0) return enhance_face(im, f, enhance > 100 ? 1.f : enhance / 100.f);
    return 0;
}
