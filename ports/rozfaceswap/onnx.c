/* rozOS — rozfaceswap: ছোট ONNX চালক (ধাপ ৩৭চ) — onnx.h দেখো
 *
 * ONNX ফাইল = protobuf (ModelProto → GraphProto → NodeProto/TensorProto)। protobuf-এর নিয়ম ছোট: প্রতিটা ঘর
 * (key = ঘরের নম্বর << ৩ | ধরন) — ধরন ০ varint, ১ ৮ বাইট, ২ দৈর্ঘ্য + বাইট, ৫ ৪ বাইট। পুরো ফাইল স্মৃতিতে
 * পড়া হয় (rozOS-এ mmap নেই); ওজন (raw_data) ৪-বাইটে সাজানো থাকলে সেখান থেকেই, নইলে কপি।
 * গ্রাফের নোডগুলো ফাইলে ক্রমেই (topological) থাকে — ক্রমে চালানো, শেষ ব্যবহারের পরে মধ্যবর্তী টেনসর মুক্ত। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <time.h>
#include "onnx.h"
#include "gemm.h"

enum {
    OP_UNKNOWN, OP_CONV, OP_RELU, OP_LEAKYRELU, OP_PRELU, OP_SIGMOID, OP_TANH, OP_SQRT, OP_IDENTITY,
    OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_POW, OP_BN, OP_MAXPOOL, OP_AVGPOOL, OP_REDUCEMEAN, OP_REDUCESUM,
    OP_GEMM, OP_MATMUL, OP_FLATTEN, OP_RESHAPE, OP_TRANSPOSE, OP_UNSQUEEZE, OP_SQUEEZE, OP_SLICE, OP_CONCAT,
    OP_SPLIT, OP_GATHER, OP_SHAPE, OP_CONSTANT, OP_CONSTOFSHAPE, OP_EXPAND, OP_TILE, OP_PAD, OP_RESIZE,
    OP_SOFTMAX, OP_CAST, OP_COUNT
};
static const char *const op_names[OP_COUNT] = {
    "", "Conv", "Relu", "LeakyRelu", "PRelu", "Sigmoid", "Tanh", "Sqrt", "Identity",
    "Add", "Sub", "Mul", "Div", "Pow", "BatchNormalization", "MaxPool", "AveragePool", "ReduceMean", "ReduceSum",
    "Gemm", "MatMul", "Flatten", "Reshape", "Transpose", "Unsqueeze", "Squeeze", "Slice", "Concat",
    "Split", "Gather", "Shape", "Constant", "ConstantOfShape", "Expand", "Tile", "Pad", "Resize",
    "Softmax", "Cast"
};

struct attr {
    char name[40];
    int type;                      /* ১ FLOAT ২ INT ৩ STRING ৪ TENSOR ৬ FLOATS ৭ INTS */
    float f;
    int64_t i;
    char s[40];
    int64_t *ints;
    int nints;
    float *floats;
    int nfloats;
    ox_tensor *t;
};

struct node {
    int op, nin, nout, na;
    int *in, *out;                 /* মানের নম্বর; -১ = খালি ইনপুট ("") */
    struct attr *a;
};

struct ox_model {
    unsigned char *buf;
    size_t len;
    int nval, capval;
    char **names;
    ox_tensor **val;
    unsigned char *fixed;          /* ১ = initializer/Constant — মুক্ত নয় */
    int *last;                     /* কোন নোডে শেষ ব্যবহার */
    struct node *nodes;
    int nnodes, capnodes;
    int gin[16], ngin, gout[16], ngout;
    int inits[4096], ninit;
    int *hash;
    int hcap;
};

/* ---------- ছোট সাহায্যকারী ---------- */

static char *g_err;
static size_t g_errsz;
static int fail(const char *fmt, const char *a)
{
    if (g_err && !g_err[0]) snprintf(g_err, g_errsz, fmt, a ? a : "");
    return -1;
}

ox_tensor *ox_new(int dt, int nd, const int64_t *d)
{
    ox_tensor *t = calloc(1, sizeof(*t));
    size_t n = 1;
    int k;
    if (!t) return NULL;
    t->dt = dt;
    t->nd = nd;
    for (k = 0; k < nd; k++) { t->d[k] = d[k] < 0 ? 0 : d[k]; n *= (size_t)t->d[k]; }
    t->n = n;
    t->owned = 1;
    if (dt == OX_F32) t->f = aligned_alloc(64, (n * sizeof(float) + 63) / 64 * 64 + 64);
    else t->i = malloc(n * sizeof(int64_t) + 8);
    if ((dt == OX_F32 && !t->f) || (dt != OX_F32 && !t->i)) { free(t); return NULL; }
    return t;
}

void ox_del(ox_tensor *t)
{
    if (!t) return;
    if (t->owned) { free(t->f); free(t->i); }
    free(t);
}

static unsigned hstr(const char *s)
{
    unsigned h = 2166136261u;
    while (*s) h = (h ^ (unsigned char)*s++) * 16777619u;
    return h;
}

static int find_val(ox_model *m, const char *name)
{
    unsigned h;
    if (!m->hash) return -1;
    h = hstr(name) & (unsigned)(m->hcap - 1);
    while (m->hash[h] >= 0) {
        if (!strcmp(m->names[m->hash[h]], name)) return m->hash[h];
        h = (h + 1) & (unsigned)(m->hcap - 1);
    }
    return -1;
}

static int add_val(ox_model *m, const char *name, size_t len)
{
    char tmp[512];
    int k;
    unsigned h;
    if (len >= sizeof(tmp)) len = sizeof(tmp) - 1;
    memcpy(tmp, name, len);
    tmp[len] = 0;
    k = find_val(m, tmp);
    if (k >= 0) return k;
    if (m->nval >= m->capval) {
        int nc = m->capval ? m->capval * 2 : 1024;
        char **nn = realloc(m->names, sizeof(char *) * (size_t)nc);
        ox_tensor **nv = realloc(m->val, sizeof(ox_tensor *) * (size_t)nc);
        unsigned char *nf = realloc(m->fixed, (size_t)nc);
        int *nl = realloc(m->last, sizeof(int) * (size_t)nc);
        if (nn) m->names = nn;
        if (nv) m->val = nv;
        if (nf) m->fixed = nf;
        if (nl) m->last = nl;
        if (!nn || !nv || !nf || !nl) return -1;
        m->capval = nc;
    }
    if (m->nval * 2 >= m->hcap) {                    /* hash বড় করা */
        int nc = m->hcap ? m->hcap * 2 : 4096, i;
        int *nh = malloc(sizeof(int) * (size_t)nc);
        if (!nh) return -1;
        for (i = 0; i < nc; i++) nh[i] = -1;
        free(m->hash);
        m->hash = nh;
        m->hcap = nc;
        for (i = 0; i < m->nval; i++) {
            unsigned hh = hstr(m->names[i]) & (unsigned)(nc - 1);
            while (nh[hh] >= 0) hh = (hh + 1) & (unsigned)(nc - 1);
            nh[hh] = i;
        }
    }
    k = m->nval++;
    m->names[k] = strdup(tmp);
    m->val[k] = NULL;
    m->fixed[k] = 0;
    m->last[k] = -1;
    h = hstr(tmp) & (unsigned)(m->hcap - 1);
    while (m->hash[h] >= 0) h = (h + 1) & (unsigned)(m->hcap - 1);
    m->hash[h] = k;
    return k;
}

/* ---------- protobuf ---------- */

struct pb { const unsigned char *p, *e; };

static int pb_varint(struct pb *b, uint64_t *v)
{
    uint64_t r = 0;
    int sh = 0;
    while (b->p < b->e && sh < 64) {
        unsigned char c = *b->p++;
        r |= (uint64_t)(c & 0x7f) << sh;
        if (!(c & 0x80)) { *v = r; return 0; }
        sh += 7;
    }
    return -1;
}

/* পরের ঘর: field, wire; wire ২ হলে sub-এ বাইটগুলো; ০ হলে v-তে মান; ১/৫ হলে v-তে কাঁচা বিট */
static int pb_next(struct pb *b, int *field, int *wire, uint64_t *v, struct pb *sub)
{
    uint64_t key, len;
    if (b->p >= b->e) return 0;
    if (pb_varint(b, &key) < 0) return -1;
    *field = (int)(key >> 3);
    *wire = (int)(key & 7);
    switch (*wire) {
    case 0: return pb_varint(b, v) < 0 ? -1 : 1;
    case 1: if (b->e - b->p < 8) return -1; memcpy(v, b->p, 8); b->p += 8; return 1;
    case 5: { uint32_t x; if (b->e - b->p < 4) return -1; memcpy(&x, b->p, 4); *v = x; b->p += 4; return 1; }
    case 2:
        if (pb_varint(b, &len) < 0 || len > (uint64_t)(b->e - b->p)) return -1;
        sub->p = b->p; sub->e = b->p + len; b->p += len;
        return 1;
    default: return -1;
    }
}

static float half_to_float(uint16_t h)
{
    uint32_t s = (uint32_t)(h & 0x8000) << 16, e = (h >> 10) & 0x1f, mnt = h & 0x3ff, f;
    float out;
    if (e == 0) {
        if (!mnt) f = s;
        else { e = 127 - 15 + 1; while (!(mnt & 0x400)) { mnt <<= 1; e--; } mnt &= 0x3ff; f = s | (e << 23) | (mnt << 13); }
    } else if (e == 31) f = s | 0x7f800000 | (mnt << 13);
    else f = s | ((e + 127 - 15) << 23) | (mnt << 13);
    memcpy(&out, &f, 4);
    return out;
}

/* TensorProto → ox_tensor (নাম name-এ) */
static ox_tensor *parse_tensor(struct pb b, char *name, size_t namesz)
{
    int64_t dims[8];
    int nd = 0, dtype = 1, f, w, k;
    uint64_t v;
    struct pb s, raw = { NULL, NULL }, fdata = { NULL, NULL }, idata = { NULL, NULL }, i32data = { NULL, NULL };
    int fd_packed = 0, id_packed = 0, i32_packed = 0, r;
    float *fd_list = NULL;
    int nfd = 0, capfd = 0;
    ox_tensor *t;
    size_t n, j;
    const unsigned char *msg_start = b.p;
    if (name) name[0] = 0;
    while ((r = pb_next(&b, &f, &w, &v, &s)) > 0) {
        if (f == 1) {
            if (w == 0) { if (nd < 8) dims[nd++] = (int64_t)v; }
            else if (w == 2) { uint64_t x; while (s.p < s.e && !pb_varint(&s, &x)) if (nd < 8) dims[nd++] = (int64_t)x; }
        } else if (f == 2 && w == 0) dtype = (int)v;
        else if (f == 4) {
            if (w == 2) { fdata = s; fd_packed = 1; }
            else if (w == 5) {                                  /* একটা একটা float */
                float x; uint32_t u = (uint32_t)v;
                memcpy(&x, &u, 4);
                if (nfd >= capfd) { capfd = capfd ? capfd * 2 : 16; fd_list = realloc(fd_list, sizeof(float) * (size_t)capfd); }
                if (fd_list) fd_list[nfd++] = x;
            }
        } else if (f == 5) { if (w == 2) { i32data = s; i32_packed = 1; } }
        else if (f == 7) { if (w == 2) { idata = s; id_packed = 1; } }
        else if (f == 8 && w == 2 && name) {
            size_t l = (size_t)(s.e - s.p);
            if (l >= namesz) l = namesz - 1;
            memcpy(name, s.p, l);
            name[l] = 0;
        } else if (f == 9 && w == 2) raw = s;
        else if (f == 14 && w == 0 && v == 1) { free(fd_list); fail("external tensor data is not supported (%s)", name); return NULL; }
    }
    if (r < 0) { free(fd_list); return NULL; }
    for (k = 0; k < nd; k++) if (dims[k] < 0) dims[k] = 0;
    if (dtype == 1 || dtype == 10 || dtype == 11) {
        t = calloc(1, sizeof(*t));
        if (!t) { free(fd_list); return NULL; }
        t->dt = OX_F32; t->nd = nd;
        n = 1;
        for (k = 0; k < nd; k++) { t->d[k] = dims[k]; n *= (size_t)dims[k]; }
        t->n = n;
        if (dtype == 1 && raw.p && (size_t)(raw.e - raw.p) >= n * 4 &&
            (!((uintptr_t)raw.p & 3) || raw.p - ((uintptr_t)raw.p & 3) >= msg_start)) {
            /* ফাইলের স্মৃতি থেকেই। ৪-বাইটে না বসলে ওজনগুলো ১–৩ বাইট বাঁয়ে সরানো — সেই বাইটগুলো এই
             * TensorProto-রই মাথা (নাম/dims, আগেই পড়া হয়ে গেছে), তাই কপি লাগে না (বড় মডেলে স্মৃতি দ্বিগুণ হয় না) */
            size_t sh = (uintptr_t)raw.p & 3;
            if (sh) memmove((unsigned char *)raw.p - sh, raw.p, n * 4);
            t->f = (float *)(raw.p - sh);
            t->owned = 0;
        } else {
            t->f = aligned_alloc(64, (n * 4 + 63) / 64 * 64 + 64);
            t->owned = 1;
            if (!t->f) { free(t); free(fd_list); return NULL; }
            if (raw.p) {
                if (dtype == 1 && (size_t)(raw.e - raw.p) >= n * 4) memcpy(t->f, raw.p, n * 4);
                else if (dtype == 10 && (size_t)(raw.e - raw.p) >= n * 2)
                    for (j = 0; j < n; j++) { uint16_t hh; memcpy(&hh, raw.p + j * 2, 2); t->f[j] = half_to_float(hh); }
                else if (dtype == 11 && (size_t)(raw.e - raw.p) >= n * 8)
                    for (j = 0; j < n; j++) { double dd; memcpy(&dd, raw.p + j * 8, 8); t->f[j] = (float)dd; }
                else memset(t->f, 0, n * 4);
            } else if (fd_packed && (size_t)(fdata.e - fdata.p) >= n * 4) memcpy(t->f, fdata.p, n * 4);
            else if (nfd >= (int)n) memcpy(t->f, fd_list, n * 4);
            else memset(t->f, 0, n * 4);
        }
        free(fd_list);
        return t;
    }
    free(fd_list);
    /* পূর্ণসংখ্যা (INT64, INT32, BOOL, UINT8, INT8 ...) → int64 */
    t = calloc(1, sizeof(*t));
    if (!t) return NULL;
    t->dt = OX_I64; t->nd = nd; t->owned = 1;
    n = 1;
    for (k = 0; k < nd; k++) { t->d[k] = dims[k]; n *= (size_t)dims[k]; }
    t->n = n;
    t->i = calloc(n + 1, sizeof(int64_t));
    if (!t->i) { free(t); return NULL; }
    if (raw.p) {
        size_t es = dtype == 7 ? 8 : (dtype == 6 || dtype == 12) ? 4 : (dtype == 5 || dtype == 4) ? 2 : 1;
        for (j = 0; j < n && (j + 1) * es <= (size_t)(raw.e - raw.p); j++) {
            const unsigned char *q = raw.p + j * es;
            if (es == 8) { int64_t x; memcpy(&x, q, 8); t->i[j] = x; }
            else if (es == 4) { int32_t x; memcpy(&x, q, 4); t->i[j] = dtype == 12 ? (int64_t)(uint32_t)x : x; }
            else if (es == 2) { int16_t x; memcpy(&x, q, 2); t->i[j] = dtype == 4 ? (int64_t)(uint16_t)x : x; }
            else t->i[j] = dtype == 3 ? (int64_t)(int8_t)q[0] : q[0];
        }
    } else if (id_packed) {
        uint64_t x;
        for (j = 0; j < n && idata.p < idata.e && !pb_varint(&idata, &x); j++) t->i[j] = (int64_t)x;
    } else if (i32_packed) {
        uint64_t x;
        for (j = 0; j < n && i32data.p < i32data.e && !pb_varint(&i32data, &x); j++) t->i[j] = (int32_t)(uint32_t)x;
    }
    return t;
}

static int parse_attr(struct pb b, struct attr *a)
{
    int f, w, r;
    uint64_t v;
    struct pb s;
    memset(a, 0, sizeof(*a));
    while ((r = pb_next(&b, &f, &w, &v, &s)) > 0) {
        if (f == 1 && w == 2) { size_t l = (size_t)(s.e - s.p); if (l >= sizeof(a->name)) l = sizeof(a->name) - 1; memcpy(a->name, s.p, l); a->name[l] = 0; }
        else if (f == 2 && w == 5) { uint32_t u = (uint32_t)v; memcpy(&a->f, &u, 4); }
        else if (f == 3 && w == 0) a->i = (int64_t)v;
        else if (f == 4 && w == 2) { size_t l = (size_t)(s.e - s.p); if (l >= sizeof(a->s)) l = sizeof(a->s) - 1; memcpy(a->s, s.p, l); a->s[l] = 0; }
        else if (f == 5 && w == 2) { a->t = parse_tensor(s, NULL, 0); if (!a->t) return -1; }
        else if (f == 7) {
            if (w == 2) {
                int n = (int)((s.e - s.p) / 4), k;
                a->floats = malloc(sizeof(float) * (size_t)(n + 1));
                if (!a->floats) return -1;
                for (k = 0; k < n; k++) memcpy(&a->floats[k], s.p + k * 4, 4);
                a->nfloats = n;
            } else if (w == 5) {
                float *nf = realloc(a->floats, sizeof(float) * (size_t)(a->nfloats + 1));
                uint32_t u = (uint32_t)v;
                if (!nf) return -1;
                a->floats = nf;
                memcpy(&a->floats[a->nfloats++], &u, 4);
            }
        } else if (f == 8) {
            if (w == 2) {
                uint64_t x;
                while (s.p < s.e && !pb_varint(&s, &x)) {
                    int64_t *ni = realloc(a->ints, sizeof(int64_t) * (size_t)(a->nints + 1));
                    if (!ni) return -1;
                    a->ints = ni;
                    a->ints[a->nints++] = (int64_t)x;
                }
            } else if (w == 0) {
                int64_t *ni = realloc(a->ints, sizeof(int64_t) * (size_t)(a->nints + 1));
                if (!ni) return -1;
                a->ints = ni;
                a->ints[a->nints++] = (int64_t)v;
            }
        } else if (f == 20 && w == 0) a->type = (int)v;
    }
    return r < 0 ? -1 : 0;
}

static int parse_node(ox_model *m, struct pb b)
{
    struct node nd;
    int f, w, r, k, cap_in = 0, cap_out = 0, cap_a = 0;
    uint64_t v;
    struct pb s;
    char op[64] = "";
    memset(&nd, 0, sizeof(nd));
    while ((r = pb_next(&b, &f, &w, &v, &s)) > 0) {
        if (w != 2) continue;
        if (f == 1 || f == 2) {
            int idx = s.e == s.p ? -1 : add_val(m, (const char *)s.p, (size_t)(s.e - s.p));
            if (s.e != s.p && idx < 0) return -1;
            if (f == 1) {
                if (nd.nin >= cap_in) { cap_in = cap_in ? cap_in * 2 : 4; nd.in = realloc(nd.in, sizeof(int) * (size_t)cap_in); if (!nd.in) return -1; }
                nd.in[nd.nin++] = idx;
            } else {
                if (nd.nout >= cap_out) { cap_out = cap_out ? cap_out * 2 : 4; nd.out = realloc(nd.out, sizeof(int) * (size_t)cap_out); if (!nd.out) return -1; }
                nd.out[nd.nout++] = idx;
            }
        } else if (f == 4) {
            size_t l = (size_t)(s.e - s.p);
            if (l >= sizeof(op)) l = sizeof(op) - 1;
            memcpy(op, s.p, l);
            op[l] = 0;
        } else if (f == 5) {
            if (nd.na >= cap_a) { cap_a = cap_a ? cap_a * 2 : 4; nd.a = realloc(nd.a, sizeof(struct attr) * (size_t)cap_a); if (!nd.a) return -1; }
            if (parse_attr(s, &nd.a[nd.na]) < 0) return -1;
            nd.na++;
        }
    }
    if (r < 0) return -1;
    for (k = 1; k < OP_COUNT; k++) if (!strcmp(op, op_names[k])) break;
    if (k >= OP_COUNT) return fail("this model uses the operation %s, which rozfaceswap does not know", op);
    nd.op = k;
    if (m->nnodes >= m->capnodes) {
        int nc = m->capnodes ? m->capnodes * 2 : 256;
        struct node *nn = realloc(m->nodes, sizeof(struct node) * (size_t)nc);
        if (!nn) return -1;
        m->nodes = nn;
        m->capnodes = nc;
    }
    m->nodes[m->nnodes++] = nd;
    return 0;
}

static int value_info_name(ox_model *m, struct pb b)
{
    int f, w;
    uint64_t v;
    struct pb s;
    while (pb_next(&b, &f, &w, &v, &s) > 0)
        if (f == 1 && w == 2) return add_val(m, (const char *)s.p, (size_t)(s.e - s.p));
    return -1;
}

static int parse_graph(ox_model *m, struct pb b)
{
    int f, w, r;
    uint64_t v;
    struct pb s;
    int gin_all[64], ngin_all = 0, k;
    while ((r = pb_next(&b, &f, &w, &v, &s)) > 0) {
        if (w != 2) continue;
        if (f == 1) { if (parse_node(m, s) < 0) return -1; }
        else if (f == 5) {
            char name[512];
            ox_tensor *t = parse_tensor(s, name, sizeof(name));
            int idx;
            if (!t) return fail("cannot read a weight tensor%s", "");
            idx = add_val(m, name, strlen(name));
            if (idx < 0) return -1;
            m->val[idx] = t;
            m->fixed[idx] = 1;
            if (m->ninit < (int)(sizeof(m->inits) / sizeof(m->inits[0]))) m->inits[m->ninit++] = idx;
        } else if (f == 11) { int idx = value_info_name(m, s); if (idx >= 0 && ngin_all < 64) gin_all[ngin_all++] = idx; }
        else if (f == 12) { int idx = value_info_name(m, s); if (idx >= 0 && m->ngout < 16) m->gout[m->ngout++] = idx; }
    }
    for (k = 0; k < ngin_all; k++)                        /* initializer-ও ইনপুটে থাকতে পারে — বাদ */
        if (!m->fixed[gin_all[k]] && m->ngin < 16) m->gin[m->ngin++] = gin_all[k];
    return r < 0 ? -1 : 0;
}

/* ---------- টেনসরের সাহায্যকারী ---------- */

static const struct attr *A(const struct node *n, const char *name)
{
    int k;
    for (k = 0; k < n->na; k++) if (!strcmp(n->a[k].name, name)) return &n->a[k];
    return NULL;
}
static int64_t Ai(const struct node *n, const char *name, int64_t def) { const struct attr *a = A(n, name); return a ? a->i : def; }
static float Af(const struct node *n, const char *name, float def) { const struct attr *a = A(n, name); return a ? a->f : def; }

static ox_tensor *IN(ox_model *m, const struct node *n, int k)
{
    return k < n->nin && n->in[k] >= 0 ? m->val[n->in[k]] : NULL;
}

static int set_out(ox_model *m, const struct node *n, int k, ox_tensor *t)
{
    if (!t) return fail("out of memory%s", "");
    if (k >= n->nout || n->out[k] < 0) { ox_del(t); return 0; }
    if (m->val[n->out[k]] && !m->fixed[n->out[k]]) ox_del(m->val[n->out[k]]);
    m->val[n->out[k]] = t;
    return 0;
}

static float getf(const ox_tensor *t, size_t i) { return t->dt == OX_F32 ? t->f[i] : (float)t->i[i]; }
static int64_t geti(const ox_tensor *t, size_t i) { return t->dt == OX_I64 ? t->i[i] : (int64_t)t->f[i]; }

/* Reshape/Flatten/Squeeze/Unsqueeze/Identity: নতুন আকারে কপি (একই স্মৃতি ভাগ করলে কে আগে মুক্ত হবে তার
 * হিসাব লাগত — কপিই নিরাপদ; খরচ সামান্য) */
static ox_tensor *copy_shape(const ox_tensor *x, int nd, const int64_t *d)
{
    ox_tensor *t = ox_new(x->dt, nd, d);
    if (!t) return NULL;
    if (t->n != x->n) { ox_del(t); fail("reshape: the sizes do not match%s", ""); return NULL; }
    if (x->dt == OX_F32) memcpy(t->f, x->f, x->n * 4);
    else memcpy(t->i, x->i, x->n * 8);
    return t;
}

/* ---------- broadcast করা দুই-ইনপুটের কাজ ---------- */

static int bshape(const ox_tensor *a, const ox_tensor *b, int64_t *od, int *ond)
{
    int nd = a->nd > b->nd ? a->nd : b->nd, k;
    for (k = 0; k < nd; k++) {
        int64_t da = k - (nd - a->nd) >= 0 ? a->d[k - (nd - a->nd)] : 1;
        int64_t db = k - (nd - b->nd) >= 0 ? b->d[k - (nd - b->nd)] : 1;
        if (da != db && da != 1 && db != 1) return fail("shapes do not broadcast%s", "");
        od[k] = da == 1 ? db : da;
    }
    *ond = nd;
    return 0;
}

static float fop(int op, float x, float y)
{
    switch (op) {
    case OP_ADD: return x + y;
    case OP_SUB: return x - y;
    case OP_MUL: return x * y;
    case OP_DIV: return x / y;
    case OP_POW: return y == 2.f ? x * x : y == 0.5f ? sqrtf(x) : y == 1.f ? x : powf(x, y);
    case OP_PRELU: return x >= 0 ? x : x * y;
    }
    return 0;
}

static int64_t iop(int op, int64_t x, int64_t y)
{
    switch (op) {
    case OP_ADD: return x + y;
    case OP_SUB: return x - y;
    case OP_MUL: return x * y;
    case OP_DIV: return y ? x / y : 0;
    case OP_POW: { int64_t r = 1; while (y-- > 0) r *= x; return r; }
    }
    return 0;
}

/* উপাদানের ক্রম ধরে স্ট্রাইড (broadcast হলে ০) */
static void bstrides(const ox_tensor *t, int nd, const int64_t *od, int64_t *st)
{
    int k, off = nd - t->nd;
    int64_t s = 1;
    for (k = nd - 1; k >= 0; k--) {
        int64_t dk = k - off >= 0 ? t->d[k - off] : 1;
        st[k] = (dk == 1 && od[k] != 1) ? 0 : s;
        s *= dk;
    }
}

static ox_tensor *binary(int op, const ox_tensor *a, const ox_tensor *b)
{
    int64_t od[8], sa[8], sb[8], idx[8];
    int nd, k, inner_k, isint = a->dt == OX_I64 && b->dt == OX_I64 && op != OP_PRELU;
    ox_tensor *o;
    size_t L, outer, q;
    if (bshape(a, b, od, &nd) < 0) return NULL;
    o = ox_new(isint ? OX_I64 : OX_F32, nd, od);
    if (!o) return NULL;
    if (!o->n) return o;
    bstrides(a, nd, od, sa);
    bstrides(b, nd, od, sb);
    /* ভেতরের সবচেয়ে বড় অংশ যেখানে a আর b প্রত্যেকে হয় পুরো (ঘন) নয়তো একটাই মান */
    inner_k = nd;
    L = 1;
    int a_full = 0, b_full = 0;
    {
        int fa = 1, fb = 1, sa1 = 1, sb1 = 1;      /* full / scalar এখনো সম্ভব কিনা */
        int64_t ea = 1, eb = 1;
        for (k = nd - 1; k >= 0; k--) {
            int nfa = fa && sa[k] == ea, nsa = sa1 && sa[k] == 0, nfb = fb && sb[k] == eb, nsb = sb1 && sb[k] == 0;
            if (od[k] == 1) { inner_k = k; continue; }
            if (!(nfa || nsa) || !(nfb || nsb)) break;
            fa = nfa; sa1 = nsa; fb = nfb; sb1 = nsb;
            ea *= od[k]; eb *= od[k];
            L *= (size_t)od[k];
            inner_k = k;
        }
        a_full = L > 1 && fa && !sa1;
        b_full = L > 1 && fb && !sb1;
    }
    outer = o->n / L;
    for (k = 0; k < nd; k++) idx[k] = 0;
    for (q = 0; q < outer; q++) {
        int64_t oa = 0, ob = 0;
        size_t j;
        for (k = 0; k < inner_k; k++) { oa += idx[k] * sa[k]; ob += idx[k] * sb[k]; }
        {
            /* ভেতরের অংশে a বা b হয় ঘন (ধাপ ১) নয়তো একটাই মান (ধাপ ০) */
            if (isint) {
                int64_t *out = o->i + q * L;
                for (j = 0; j < L; j++) out[j] = iop(op, a->i[oa + (a_full ? (int64_t)j : 0)], b->i[ob + (b_full ? (int64_t)j : 0)]);
            } else {
                float *out = o->f + q * L;
                if (a->dt == OX_F32 && b->dt == OX_F32) {
                    const float *pa = a->f + oa, *pb = b->f + ob;
                    if (a_full && b_full) {
                        switch (op) {
                        case OP_ADD: for (j = 0; j < L; j++) out[j] = pa[j] + pb[j]; break;
                        case OP_SUB: for (j = 0; j < L; j++) out[j] = pa[j] - pb[j]; break;
                        case OP_MUL: for (j = 0; j < L; j++) out[j] = pa[j] * pb[j]; break;
                        case OP_DIV: for (j = 0; j < L; j++) out[j] = pa[j] / pb[j]; break;
                        default: for (j = 0; j < L; j++) out[j] = fop(op, pa[j], pb[j]);
                        }
                    } else if (a_full) {
                        float y = pb[0];
                        switch (op) {
                        case OP_ADD: for (j = 0; j < L; j++) out[j] = pa[j] + y; break;
                        case OP_SUB: for (j = 0; j < L; j++) out[j] = pa[j] - y; break;
                        case OP_MUL: for (j = 0; j < L; j++) out[j] = pa[j] * y; break;
                        case OP_DIV: { float r = 1.f / y; for (j = 0; j < L; j++) out[j] = pa[j] * r; break; }
                        default: for (j = 0; j < L; j++) out[j] = fop(op, pa[j], y);
                        }
                    } else if (b_full) {
                        float x = pa[0];
                        for (j = 0; j < L; j++) out[j] = fop(op, x, pb[j]);
                    } else {
                        for (j = 0; j < L; j++) out[j] = fop(op, pa[0], pb[0]);
                    }
                } else {
                    for (j = 0; j < L; j++)
                        out[j] = fop(op, getf(a, (size_t)(oa + (a_full ? (int64_t)j : 0))), getf(b, (size_t)(ob + (b_full ? (int64_t)j : 0))));
                }
            }
        }
        for (k = inner_k - 1; k >= 0; k--) { if (++idx[k] < od[k]) break; idx[k] = 0; }
    }
    return o;
}

/* ---------- op-গুলো ---------- */

static int ints_from(const ox_tensor *t, int64_t *out, int max)
{
    int k, n = t ? (int)t->n : 0;
    if (n > max) n = max;
    for (k = 0; k < n; k++) out[k] = geti(t, (size_t)k);
    return n;
}

static int run_conv(ox_model *m, const struct node *n)
{
    ox_tensor *x = IN(m, n, 0), *w = IN(m, n, 1), *bias = IN(m, n, 2), *o;
    const struct attr *ks = A(n, "kernel_shape"), *pads = A(n, "pads"), *st = A(n, "strides"), *dl = A(n, "dilations");
    const struct attr *ap = A(n, "auto_pad");
    int64_t g = Ai(n, "group", 1), od[4];
    int N, C, H, W, OC, KH, KW, sh, sw, dh, dw, pt, pl, pb, pr, OH, OW, b, gi, cpg, opg;
    if (!x || !w || x->nd != 4 || w->nd != 4 || x->dt != OX_F32 || w->dt != OX_F32) return fail("Conv: only 2D float convolutions%s", "");
    N = (int)x->d[0]; C = (int)x->d[1]; H = (int)x->d[2]; W = (int)x->d[3];
    OC = (int)w->d[0]; KH = ks && ks->nints >= 2 ? (int)ks->ints[0] : (int)w->d[2]; KW = ks && ks->nints >= 2 ? (int)ks->ints[1] : (int)w->d[3];
    sh = st && st->nints >= 2 ? (int)st->ints[0] : 1; sw = st && st->nints >= 2 ? (int)st->ints[1] : 1;
    dh = dl && dl->nints >= 2 ? (int)dl->ints[0] : 1; dw = dl && dl->nints >= 2 ? (int)dl->ints[1] : 1;
    pt = pads && pads->nints >= 4 ? (int)pads->ints[0] : 0; pl = pads && pads->nints >= 4 ? (int)pads->ints[1] : 0;
    pb = pads && pads->nints >= 4 ? (int)pads->ints[2] : 0; pr = pads && pads->nints >= 4 ? (int)pads->ints[3] : 0;
    if (ap && (!strcmp(ap->s, "SAME_UPPER") || !strcmp(ap->s, "SAME_LOWER"))) {
        int oh = (H + sh - 1) / sh, ow = (W + sw - 1) / sw;
        int ph = (oh - 1) * sh + (KH - 1) * dh + 1 - H, pw = (ow - 1) * sw + (KW - 1) * dw + 1 - W;
        if (ph < 0) ph = 0;
        if (pw < 0) pw = 0;
        if (!strcmp(ap->s, "SAME_UPPER")) { pt = ph / 2; pb = ph - pt; pl = pw / 2; pr = pw - pl; }
        else { pb = ph / 2; pt = ph - pb; pr = pw / 2; pl = pw - pr; }
    }
    OH = (H + pt + pb - dh * (KH - 1) - 1) / sh + 1;
    OW = (W + pl + pr - dw * (KW - 1) - 1) / sw + 1;
    if (g < 1 || C % g || OC % g || OH <= 0 || OW <= 0) return fail("Conv: bad sizes%s", "");
    cpg = C / (int)g; opg = OC / (int)g;
    od[0] = N; od[1] = OC; od[2] = OH; od[3] = OW;
    o = ox_new(OX_F32, 4, od);
    if (!o) return fail("out of memory%s", "");
    for (b = 0; b < N; b++)
        for (gi = 0; gi < g; gi++) {
            struct gemm_conv cv;
            int K = cpg * KH * KW;
            cv.x = x->f + ((size_t)b * C + (size_t)gi * cpg) * H * W;
            cv.c = cpg; cv.h = H; cv.w = W; cv.kh = KH; cv.kw = KW; cv.sh = sh; cv.sw = sw;
            cv.ph = pt; cv.pw = pl; cv.dh = dh; cv.dw = dw; cv.oh = OH; cv.ow = OW;
            if (cpg == 1 && opg == 1 && g > 1) {               /* depthwise — সরাসরি (gemm-এ M=১ ধীর) */
                const float *wk = w->f + (size_t)gi * KH * KW;
                float *op = o->f + ((size_t)b * OC + gi) * OH * OW;
                int oy, ox, ky, kx;
                for (oy = 0; oy < OH; oy++)
                    for (ox = 0; ox < OW; ox++) {
                        float s = 0;
                        for (ky = 0; ky < KH; ky++) {
                            int y = oy * sh - pt + ky * dh;
                            if (y < 0 || y >= H) continue;
                            for (kx = 0; kx < KW; kx++) {
                                int xx = ox * sw - pl + kx * dw;
                                if (xx >= 0 && xx < W) s += cv.x[(size_t)y * W + xx] * wk[ky * KW + kx];
                            }
                        }
                        op[(size_t)oy * OW + ox] = s;
                    }
                continue;
            }
            if (KH == 1 && KW == 1 && sh == 1 && sw == 1 && pt == 0 && pl == 0 && OH == H && OW == W)
                sgemm(opg, OH * OW, K, 1.f, w->f + (size_t)gi * opg * K, K, 1, cv.x, (ptrdiff_t)H * W, 1, NULL,
                      o->f + ((size_t)b * OC + (size_t)gi * opg) * OH * OW, (ptrdiff_t)OH * OW, 0);
            else
                sgemm(opg, OH * OW, K, 1.f, w->f + (size_t)gi * opg * K, K, 1, NULL, 0, 0, &cv,
                      o->f + ((size_t)b * OC + (size_t)gi * opg) * OH * OW, (ptrdiff_t)OH * OW, 0);
        }
    if (bias && bias->dt == OX_F32 && (int)bias->n >= OC) {
        int c;
        size_t j, hw = (size_t)OH * OW;
        for (b = 0; b < N; b++)
            for (c = 0; c < OC; c++) {
                float *p = o->f + ((size_t)b * OC + c) * hw, bv = bias->f[c];
                for (j = 0; j < hw; j++) p[j] += bv;
            }
    }
    return set_out(m, n, 0, o);
}

static int run_gemm(ox_model *m, const struct node *n)
{
    ox_tensor *a = IN(m, n, 0), *b = IN(m, n, 1), *c = IN(m, n, 2), *o;
    int ta = (int)Ai(n, "transA", 0), tb = (int)Ai(n, "transB", 0), M, K, N, i, j;
    float alpha = Af(n, "alpha", 1.f), beta = Af(n, "beta", 1.f);
    int64_t od[2];
    if (!a || !b || a->nd != 2 || b->nd != 2 || a->dt != OX_F32 || b->dt != OX_F32) return fail("Gemm: needs 2D float inputs%s", "");
    M = (int)(ta ? a->d[1] : a->d[0]); K = (int)(ta ? a->d[0] : a->d[1]);
    N = (int)(tb ? b->d[0] : b->d[1]);
    if ((tb ? b->d[1] : b->d[0]) != K) return fail("Gemm: sizes do not match%s", "");
    od[0] = M; od[1] = N;
    o = ox_new(OX_F32, 2, od);
    if (!o) return fail("out of memory%s", "");
    sgemm(M, N, K, alpha, a->f, ta ? 1 : K, ta ? M : 1, b->f, tb ? 1 : N, tb ? K : 1, NULL, o->f, N, 0);
    if (c && beta != 0.f) {
        int64_t cs0 = 0, cs1 = 0;
        if (c->nd == 2) { cs0 = c->d[0] == 1 ? 0 : c->d[1]; cs1 = c->d[1] == 1 ? 0 : 1; }
        else if (c->nd == 1) { cs1 = c->d[0] == 1 ? 0 : 1; }
        for (i = 0; i < M; i++)
            for (j = 0; j < N; j++) o->f[(size_t)i * N + j] += beta * getf(c, (size_t)(i * cs0 + j * cs1));
    }
    return set_out(m, n, 0, o);
}

static int run_matmul(ox_model *m, const struct node *n)
{
    ox_tensor *a = IN(m, n, 0), *b = IN(m, n, 1), *o;
    int64_t od[8];
    int M, K, N, nd, k;
    size_t batch = 1, q, ba, bb;
    if (!a || !b || a->nd < 2 || b->nd < 2 || a->dt != OX_F32 || b->dt != OX_F32) return fail("MatMul: needs float matrices%s", "");
    M = (int)a->d[a->nd - 2]; K = (int)a->d[a->nd - 1]; N = (int)b->d[b->nd - 1];
    if (b->d[b->nd - 2] != K) return fail("MatMul: sizes do not match%s", "");
    nd = a->nd > b->nd ? a->nd : b->nd;
    for (k = 0; k < nd - 2; k++) {
        int64_t da = k - (nd - a->nd) >= 0 ? a->d[k - (nd - a->nd)] : 1, db = k - (nd - b->nd) >= 0 ? b->d[k - (nd - b->nd)] : 1;
        od[k] = da > db ? da : db;
        batch *= (size_t)od[k];
    }
    od[nd - 2] = M; od[nd - 1] = N;
    o = ox_new(OX_F32, nd, od);
    if (!o) return fail("out of memory%s", "");
    ba = a->n / ((size_t)M * K); bb = b->n / ((size_t)K * N);
    for (q = 0; q < batch; q++)
        sgemm(M, N, K, 1.f, a->f + (ba > 1 ? q : 0) * (size_t)M * K, K, 1, b->f + (bb > 1 ? q : 0) * (size_t)K * N, N, 1, NULL,
              o->f + q * (size_t)M * N, N, 0);
    return set_out(m, n, 0, o);
}

static int run_unary(ox_model *m, const struct node *n)
{
    ox_tensor *x = IN(m, n, 0), *o;
    size_t j;
    float al = Af(n, "alpha", 0.01f);
    if (!x) return fail("missing input%s", "");
    if (n->op == OP_IDENTITY) return set_out(m, n, 0, copy_shape(x, x->nd, x->d));
    if (x->dt != OX_F32) return fail("%s: needs float input", op_names[n->op]);
    o = ox_new(OX_F32, x->nd, x->d);
    if (!o) return fail("out of memory%s", "");
    switch (n->op) {
    case OP_RELU: for (j = 0; j < x->n; j++) o->f[j] = x->f[j] > 0 ? x->f[j] : 0; break;
    case OP_LEAKYRELU: for (j = 0; j < x->n; j++) o->f[j] = x->f[j] >= 0 ? x->f[j] : x->f[j] * al; break;
    case OP_SIGMOID: for (j = 0; j < x->n; j++) o->f[j] = 1.f / (1.f + expf(-x->f[j])); break;
    case OP_TANH: for (j = 0; j < x->n; j++) o->f[j] = tanhf(x->f[j]); break;
    case OP_SQRT: for (j = 0; j < x->n; j++) o->f[j] = sqrtf(x->f[j]); break;
    }
    return set_out(m, n, 0, o);
}

static int run_bn(ox_model *m, const struct node *n)
{
    ox_tensor *x = IN(m, n, 0), *sc = IN(m, n, 1), *bi = IN(m, n, 2), *mean = IN(m, n, 3), *var = IN(m, n, 4), *o;
    float eps = Af(n, "epsilon", 1e-5f);
    int64_t C, hw = 1, b, c;
    int k;
    if (!x || !sc || !bi || !mean || !var || x->nd < 2) return fail("BatchNormalization: missing inputs%s", "");
    C = x->d[1];
    for (k = 2; k < x->nd; k++) hw *= x->d[k];
    o = ox_new(OX_F32, x->nd, x->d);
    if (!o) return fail("out of memory%s", "");
    for (b = 0; b < x->d[0]; b++)
        for (c = 0; c < C; c++) {
            float s = sc->f[c] / sqrtf(var->f[c] + eps), t = bi->f[c] - mean->f[c] * s;
            const float *p = x->f + (b * C + c) * hw;
            float *q = o->f + (b * C + c) * hw;
            int64_t j;
            for (j = 0; j < hw; j++) q[j] = p[j] * s + t;
        }
    return set_out(m, n, 0, o);
}

static int run_pool(ox_model *m, const struct node *n)
{
    ox_tensor *x = IN(m, n, 0), *o;
    const struct attr *ks = A(n, "kernel_shape"), *pads = A(n, "pads"), *st = A(n, "strides");
    int avg = n->op == OP_AVGPOOL, cip = (int)Ai(n, "count_include_pad", 0), ceil_m = (int)Ai(n, "ceil_mode", 0);
    int KH, KW, sh, sw, pt, pl, pb, pr, H, W, OH, OW, c, y, xx, ky, kx;
    int64_t od[4], NC;
    if (!x || x->nd != 4 || !ks || ks->nints < 2) return fail("Pool: only 2D%s", "");
    KH = (int)ks->ints[0]; KW = (int)ks->ints[1];
    sh = st && st->nints >= 2 ? (int)st->ints[0] : 1; sw = st && st->nints >= 2 ? (int)st->ints[1] : 1;
    pt = pads && pads->nints >= 4 ? (int)pads->ints[0] : 0; pl = pads && pads->nints >= 4 ? (int)pads->ints[1] : 0;
    pb = pads && pads->nints >= 4 ? (int)pads->ints[2] : 0; pr = pads && pads->nints >= 4 ? (int)pads->ints[3] : 0;
    H = (int)x->d[2]; W = (int)x->d[3];
    OH = ceil_m ? (H + pt + pb - KH + sh - 1) / sh + 1 : (H + pt + pb - KH) / sh + 1;
    OW = ceil_m ? (W + pl + pr - KW + sw - 1) / sw + 1 : (W + pl + pr - KW) / sw + 1;
    od[0] = x->d[0]; od[1] = x->d[1]; od[2] = OH; od[3] = OW;
    o = ox_new(OX_F32, 4, od);
    if (!o) return fail("out of memory%s", "");
    NC = x->d[0] * x->d[1];
    for (c = 0; c < NC; c++) {
        const float *p = x->f + (size_t)c * H * W;
        float *q = o->f + (size_t)c * OH * OW;
        for (y = 0; y < OH; y++)
            for (xx = 0; xx < OW; xx++) {
                float acc = avg ? 0.f : -INFINITY;
                int cnt = 0;
                for (ky = 0; ky < KH; ky++) {
                    int iy = y * sh - pt + ky;
                    for (kx = 0; kx < KW; kx++) {
                        int ix = xx * sw - pl + kx;
                        if (iy < 0 || iy >= H || ix < 0 || ix >= W) { if (avg && cip) cnt++; continue; }
                        if (avg) acc += p[(size_t)iy * W + ix];
                        else if (p[(size_t)iy * W + ix] > acc) acc = p[(size_t)iy * W + ix];
                        cnt++;
                    }
                }
                q[(size_t)y * OW + xx] = avg ? (cnt ? acc / cnt : 0.f) : acc;
            }
    }
    return set_out(m, n, 0, o);
}

static int run_reduce(ox_model *m, const struct node *n)
{
    ox_tensor *x = IN(m, n, 0), *ax = IN(m, n, 1), *o;
    const struct attr *aa = A(n, "axes");
    int keep = (int)Ai(n, "keepdims", 1), red[8] = { 0 }, k, nd, nax = 0;
    int64_t axes[8], od[8], ind[8], st[8], ost[8];
    size_t q;
    if (!x || x->dt != OX_F32) return fail("Reduce: needs float%s", "");
    if (aa) { for (k = 0; k < aa->nints && k < 8; k++) axes[nax++] = aa->ints[k]; }
    else if (ax) nax = ints_from(ax, axes, 8);
    if (!nax) { if (Ai(n, "noop_with_empty_axes", 0)) return set_out(m, n, 0, copy_shape(x, x->nd, x->d)); for (k = 0; k < x->nd; k++) red[k] = 1; }
    for (k = 0; k < nax; k++) { int64_t a2 = axes[k] < 0 ? axes[k] + x->nd : axes[k]; if (a2 >= 0 && a2 < x->nd) red[a2] = 1; }
    nd = 0;
    {
        int64_t full[8];
        for (k = 0; k < x->nd; k++) full[k] = red[k] ? 1 : x->d[k];
        o = ox_new(OX_F32, x->nd, full);
        if (!o) return fail("out of memory%s", "");
        memset(o->f, 0, o->n * 4);
        {   /* প্রতিটা ইনপুট উপাদান তার আউটপুটের ঘরে যোগ */
            int64_t s = 1;
            for (k = x->nd - 1; k >= 0; k--) { ost[k] = red[k] ? 0 : s; s *= full[k]; }
            s = 1;
            for (k = x->nd - 1; k >= 0; k--) { st[k] = s; s *= x->d[k]; }
            (void)st;
        }
        {
            /* ভেতরের কোনো অক্ষ কমানো না হলে ভেতরের অংশ একসাথে */
            int inner = x->nd;
            size_t L = 1, outer;
            while (inner > 0 && !red[inner - 1]) { inner--; L *= (size_t)x->d[inner]; }
            outer = x->n / L;
            for (k = 0; k < x->nd; k++) ind[k] = 0;
            for (q = 0; q < outer; q++) {
                int64_t ob = 0;
                size_t j;
                const float *p = x->f + q * L;
                float *d;
                for (k = 0; k < inner; k++) ob += ind[k] * ost[k];
                d = o->f + ob;
                for (j = 0; j < L; j++) d[j] += p[j];
                for (k = inner - 1; k >= 0; k--) { if (++ind[k] < x->d[k]) break; ind[k] = 0; }
            }
        }
        if (n->op == OP_REDUCEMEAN) {
            size_t cnt = x->n / (o->n ? o->n : 1), j;
            float r = 1.f / (float)(cnt ? cnt : 1);
            for (j = 0; j < o->n; j++) o->f[j] *= r;
        }
        if (!keep) {
            for (k = 0; k < x->nd; k++) if (!red[k]) od[nd++] = x->d[k];
            o->nd = nd;
            for (k = 0; k < nd; k++) o->d[k] = od[k];
        }
    }
    return set_out(m, n, 0, o);
}

static int run_softmax(ox_model *m, const struct node *n)
{
    ox_tensor *x = IN(m, n, 0), *o;
    int64_t axis = Ai(n, "axis", -1);
    size_t L, outer, q, j;
    int k;
    if (!x || x->dt != OX_F32) return fail("Softmax: needs float%s", "");
    if (axis < 0) axis += x->nd;
    o = ox_new(OX_F32, x->nd, x->d);
    if (!o) return fail("out of memory%s", "");
    L = 1;
    for (k = (int)axis; k < x->nd; k++) L *= (size_t)x->d[k];
    if (axis != x->nd - 1) L = (size_t)x->d[x->nd - 1];   /* সাধারণ ক্ষেত্র: শেষ অক্ষ */
    outer = x->n / (L ? L : 1);
    for (q = 0; q < outer; q++) {
        const float *p = x->f + q * L;
        float *d = o->f + q * L, mx = -INFINITY, s = 0;
        for (j = 0; j < L; j++) if (p[j] > mx) mx = p[j];
        for (j = 0; j < L; j++) { d[j] = expf(p[j] - mx); s += d[j]; }
        for (j = 0; j < L; j++) d[j] /= s;
    }
    return set_out(m, n, 0, o);
}

static int run_reshape(ox_model *m, const struct node *n)
{
    ox_tensor *x = IN(m, n, 0), *s = IN(m, n, 1);
    int64_t d[8], known = 1;
    int nd, k, neg = -1;
    if (!x) return fail("Reshape: missing input%s", "");
    if (n->op == OP_FLATTEN) {
        int64_t axis = Ai(n, "axis", 1), a = 1, b = 1;
        if (axis < 0) axis += x->nd;
        for (k = 0; k < x->nd; k++) { if (k < axis) a *= x->d[k]; else b *= x->d[k]; }
        d[0] = a; d[1] = b;
        return set_out(m, n, 0, copy_shape(x, 2, d));
    }
    if (n->op == OP_SQUEEZE || n->op == OP_UNSQUEEZE) {
        int64_t axes[8];
        const struct attr *aa = A(n, "axes");
        int nax = 0, j, out_nd;
        unsigned char mark[16] = { 0 };
        if (aa) { for (k = 0; k < aa->nints && k < 8; k++) axes[nax++] = aa->ints[k]; }
        else if (s) nax = ints_from(s, axes, 8);
        if (n->op == OP_SQUEEZE) {
            nd = 0;
            for (k = 0; k < nax; k++) { int64_t a2 = axes[k] < 0 ? axes[k] + x->nd : axes[k]; if (a2 >= 0 && a2 < 16) mark[a2] = 1; }
            for (k = 0; k < x->nd; k++) if (!(nax ? mark[k] : x->d[k] == 1)) d[nd++] = x->d[k];
            return set_out(m, n, 0, copy_shape(x, nd, d));
        }
        out_nd = x->nd + nax;
        if (out_nd > 8) return fail("Unsqueeze: too many dimensions%s", "");
        for (k = 0; k < nax; k++) { int64_t a2 = axes[k] < 0 ? axes[k] + out_nd : axes[k]; if (a2 >= 0 && a2 < 16) mark[a2] = 1; }
        for (k = 0, j = 0; k < out_nd; k++) d[k] = mark[k] ? 1 : x->d[j++];
        return set_out(m, n, 0, copy_shape(x, out_nd, d));
    }
    nd = ints_from(s, d, 8);
    for (k = 0; k < nd; k++) {
        if (d[k] == 0 && !Ai(n, "allowzero", 0)) d[k] = k < x->nd ? x->d[k] : 1;
        if (d[k] == -1) neg = k; else known *= d[k];
    }
    if (neg >= 0) d[neg] = known ? (int64_t)x->n / known : 0;
    return set_out(m, n, 0, copy_shape(x, nd, d));
}

static int run_transpose(ox_model *m, const struct node *n)
{
    ox_tensor *x = IN(m, n, 0), *o;
    const struct attr *pa = A(n, "perm");
    int64_t perm[8], od[8] = { 0 }, xs[8], idx[8];
    int nd, k;
    size_t q;
    if (!x) return fail("Transpose: missing input%s", "");
    nd = x->nd;
    for (k = 0; k < nd; k++) perm[k] = pa && pa->nints == nd ? pa->ints[k] : nd - 1 - k;
    {
        int64_t s = 1;
        for (k = nd - 1; k >= 0; k--) { xs[k] = s; s *= x->d[k]; }
    }
    for (k = 0; k < nd; k++) od[k] = x->d[perm[k]];
    o = ox_new(x->dt, nd, od);
    if (!o) return fail("out of memory%s", "");
    for (k = 0; k < nd; k++) idx[k] = 0;
    for (q = 0; q < o->n; q++) {
        int64_t src = 0;
        for (k = 0; k < nd; k++) src += idx[k] * xs[perm[k]];
        if (x->dt == OX_F32) o->f[q] = x->f[src]; else o->i[q] = x->i[src];
        for (k = nd - 1; k >= 0; k--) { if (++idx[k] < od[k]) break; idx[k] = 0; }
    }
    return set_out(m, n, 0, o);
}

static int run_slice(ox_model *m, const struct node *n)
{
    ox_tensor *x = IN(m, n, 0), *o;
    int64_t st[8], en[8], ax[8], sp[8], start[8], step[8], od[8], xs[8], idx[8];
    int ns, ne, na, nsp, k, nd;
    size_t q;
    if (!x) return fail("Slice: missing input%s", "");
    nd = x->nd;
    ns = ints_from(IN(m, n, 1), st, 8);
    ne = ints_from(IN(m, n, 2), en, 8);
    na = ints_from(IN(m, n, 3), ax, 8);
    nsp = ints_from(IN(m, n, 4), sp, 8);
    if (!IN(m, n, 1)) {                                    /* পুরোনো opset: attribute */
        const struct attr *a1 = A(n, "starts"), *a2 = A(n, "ends"), *a3 = A(n, "axes");
        ns = a1 ? a1->nints : 0; ne = a2 ? a2->nints : 0; na = a3 ? a3->nints : 0;
        for (k = 0; k < ns && k < 8; k++) st[k] = a1->ints[k];
        for (k = 0; k < ne && k < 8; k++) en[k] = a2->ints[k];
        for (k = 0; k < na && k < 8; k++) ax[k] = a3->ints[k];
    }
    for (k = 0; k < nd; k++) { start[k] = 0; step[k] = 1; od[k] = x->d[k]; }
    for (k = 0; k < ns && k < ne; k++) {
        int64_t a = k < na ? ax[k] : k, dim, s, e, sv = k < nsp ? sp[k] : 1;
        if (a < 0) a += nd;
        if (a < 0 || a >= nd || sv == 0) continue;
        dim = x->d[a];
        s = st[k]; e = en[k];
        if (s < 0) s += dim;
        if (e < 0) e += dim;
        if (sv > 0) {
            if (s < 0) s = 0;
            if (s > dim) s = dim;
            if (e < 0) e = 0;
            if (e > dim) e = dim;
            od[a] = e > s ? (e - s + sv - 1) / sv : 0;
        } else {
            if (s < 0) s = -1;
            if (s > dim - 1) s = dim - 1;
            if (e < -1) e = -1;
            if (e > dim - 1) e = dim - 1;
            od[a] = s > e ? (s - e + (-sv) - 1) / (-sv) : 0;
        }
        start[a] = s; step[a] = sv;
    }
    {
        int64_t s = 1;
        for (k = nd - 1; k >= 0; k--) { xs[k] = s; s *= x->d[k]; }
    }
    o = ox_new(x->dt, nd, od);
    if (!o) return fail("out of memory%s", "");
    for (k = 0; k < nd; k++) idx[k] = 0;
    for (q = 0; q < o->n; q++) {
        int64_t src = 0;
        for (k = 0; k < nd; k++) src += (start[k] + idx[k] * step[k]) * xs[k];
        if (x->dt == OX_F32) o->f[q] = x->f[src]; else o->i[q] = x->i[src];
        for (k = nd - 1; k >= 0; k--) { if (++idx[k] < od[k]) break; idx[k] = 0; }
    }
    return set_out(m, n, 0, o);
}

static int run_concat(ox_model *m, const struct node *n)
{
    ox_tensor *first = NULL, *o;
    int64_t axis = Ai(n, "axis", 0), od[8], tot = 0, outer = 1, inner = 1;
    int k, j, nd, isf = 0;
    size_t pos = 0;
    for (j = 0; j < n->nin; j++) { ox_tensor *t = IN(m, n, j); if (t && t->n) { if (!first) first = t; if (t->dt == OX_F32) isf = 1; } }
    if (!first) first = IN(m, n, 0);
    if (!first) return fail("Concat: no inputs%s", "");
    nd = first->nd;
    if (axis < 0) axis += nd;
    for (j = 0; j < n->nin; j++) { ox_tensor *t = IN(m, n, j); if (t && t->nd == nd) tot += t->d[axis]; }
    for (k = 0; k < nd; k++) od[k] = k == axis ? tot : first->d[k];
    for (k = 0; k < axis; k++) outer *= od[k];
    for (k = (int)axis + 1; k < nd; k++) inner *= od[k];
    o = ox_new(isf ? OX_F32 : OX_I64, nd, od);
    if (!o) return fail("out of memory%s", "");
    {
        int64_t q;
        for (q = 0; q < outer; q++)
            for (j = 0; j < n->nin; j++) {
                ox_tensor *t = IN(m, n, j);
                int64_t cnt, e;
                if (!t || t->nd != nd) continue;
                cnt = t->d[axis] * inner;
                for (e = 0; e < cnt; e++) {
                    size_t si = (size_t)(q * cnt + e);
                    if (isf) o->f[pos + e] = getf(t, si); else o->i[pos + e] = geti(t, si);
                }
                pos += (size_t)cnt;
            }
    }
    return set_out(m, n, 0, o);
}

static int run_split(ox_model *m, const struct node *n)
{
    ox_tensor *x = IN(m, n, 0);
    int64_t axis = Ai(n, "axis", 0), sizes[16], outer = 1, inner = 1, off = 0;
    const struct attr *sa = A(n, "split");
    int k, j, nsz = 0, nout = n->nout;
    if (!x) return fail("Split: missing input%s", "");
    if (axis < 0) axis += x->nd;
    if (IN(m, n, 1)) nsz = ints_from(IN(m, n, 1), sizes, 16);
    else if (sa) for (k = 0; k < sa->nints && k < 16; k++) sizes[nsz++] = sa->ints[k];
    if (!nsz) { for (k = 0; k < nout && k < 16; k++) sizes[k] = (x->d[axis] + nout - 1) / nout; nsz = nout; sizes[nout - 1] = x->d[axis] - sizes[0] * (nout - 1); }
    for (k = 0; k < axis; k++) outer *= x->d[k];
    for (k = (int)axis + 1; k < x->nd; k++) inner *= x->d[k];
    for (j = 0; j < nout && j < nsz; j++) {
        int64_t od[8], q, e;
        ox_tensor *o;
        for (k = 0; k < x->nd; k++) od[k] = x->d[k];
        od[axis] = sizes[j];
        o = ox_new(x->dt, x->nd, od);
        if (!o) return fail("out of memory%s", "");
        for (q = 0; q < outer; q++)
            for (e = 0; e < sizes[j] * inner; e++) {
                size_t si = (size_t)(q * x->d[axis] * inner + off * inner + e), di = (size_t)(q * sizes[j] * inner + e);
                if (x->dt == OX_F32) o->f[di] = x->f[si]; else o->i[di] = x->i[si];
            }
        off += sizes[j];
        if (set_out(m, n, j, o) < 0) return -1;
    }
    return 0;
}

static int run_gather(ox_model *m, const struct node *n)
{
    ox_tensor *x = IN(m, n, 0), *ix = IN(m, n, 1), *o;
    int64_t axis = Ai(n, "axis", 0), od[8], outer = 1, inner = 1, q, e;
    int k, nd = 0;
    size_t j;
    if (!x || !ix) return fail("Gather: missing input%s", "");
    if (axis < 0) axis += x->nd;
    for (k = 0; k < axis; k++) { od[nd++] = x->d[k]; outer *= x->d[k]; }
    for (k = 0; k < ix->nd; k++) od[nd++] = ix->d[k];
    for (k = (int)axis + 1; k < x->nd; k++) { od[nd++] = x->d[k]; inner *= x->d[k]; }
    o = ox_new(x->dt, nd, od);
    if (!o) return fail("out of memory%s", "");
    for (q = 0; q < outer; q++)
        for (j = 0; j < ix->n; j++) {
            int64_t id = geti(ix, j);
            if (id < 0) id += x->d[axis];
            if (id < 0 || id >= x->d[axis]) id = 0;
            for (e = 0; e < inner; e++) {
                size_t si = (size_t)((q * x->d[axis] + id) * inner + e), di = (size_t)((q * (int64_t)ix->n + (int64_t)j) * inner + e);
                if (x->dt == OX_F32) o->f[di] = x->f[si]; else o->i[di] = x->i[si];
            }
        }
    return set_out(m, n, 0, o);
}

static int run_shape(ox_model *m, const struct node *n)
{
    ox_tensor *x = IN(m, n, 0), *o;
    int64_t st = Ai(n, "start", 0), en = A(n, "end") ? Ai(n, "end", 0) : 64, d1;
    int k;
    if (!x) return fail("Shape: missing input%s", "");
    if (st < 0) st += x->nd;
    if (en < 0) en += x->nd;
    if (st < 0) st = 0;
    if (en > x->nd) en = x->nd;
    d1 = en > st ? en - st : 0;
    o = ox_new(OX_I64, 1, &d1);
    if (!o) return fail("out of memory%s", "");
    for (k = 0; k < d1; k++) o->i[k] = x->d[st + k];
    return set_out(m, n, 0, o);
}

static ox_tensor *constant_of(const struct node *n)
{
    const struct attr *a;
    if ((a = A(n, "value")) && a->t) return copy_shape(a->t, a->t->nd, a->t->d);
    if ((a = A(n, "value_float"))) { ox_tensor *t = ox_new(OX_F32, 0, NULL); if (t) t->f[0] = a->f; return t; }
    if ((a = A(n, "value_int"))) { ox_tensor *t = ox_new(OX_I64, 0, NULL); if (t) t->i[0] = a->i; return t; }
    if ((a = A(n, "value_ints"))) {
        int64_t d = a->nints;
        ox_tensor *t = ox_new(OX_I64, 1, &d);
        if (t) memcpy(t->i, a->ints, sizeof(int64_t) * (size_t)a->nints);
        return t;
    }
    if ((a = A(n, "value_floats"))) {
        int64_t d = a->nfloats;
        ox_tensor *t = ox_new(OX_F32, 1, &d);
        if (t) memcpy(t->f, a->floats, sizeof(float) * (size_t)a->nfloats);
        return t;
    }
    fail("Constant: unsupported value%s", "");
    return NULL;
}

static int run_constofshape(ox_model *m, const struct node *n)
{
    int64_t d[8];
    int nd = ints_from(IN(m, n, 0), d, 8);
    const struct attr *a = A(n, "value");
    int isint = a && a->t && a->t->dt == OX_I64;
    ox_tensor *o = ox_new(isint ? OX_I64 : OX_F32, nd, d);
    size_t j;
    if (!o) return fail("out of memory%s", "");
    for (j = 0; j < o->n; j++) {
        if (isint) o->i[j] = a->t->i[0];
        else o->f[j] = a && a->t ? getf(a->t, 0) : 0.f;
    }
    return set_out(m, n, 0, o);
}

static int run_expand_tile(ox_model *m, const struct node *n)
{
    ox_tensor *x = IN(m, n, 0), *o;
    int64_t sh[8], od[8] = { 0 }, xs[8], idx[8];
    int ns, nd, k, off;
    size_t q;
    if (!x) return fail("Expand: missing input%s", "");
    ns = ints_from(IN(m, n, 1), sh, 8);
    if (n->op == OP_TILE) {
        nd = x->nd;
        for (k = 0; k < nd; k++) od[k] = x->d[k] * (k < ns ? sh[k] : 1);
    } else {
        nd = ns > x->nd ? ns : x->nd;
        for (k = 0; k < nd; k++) {
            int64_t a = k - (nd - x->nd) >= 0 ? x->d[k - (nd - x->nd)] : 1, b = k - (nd - ns) >= 0 ? sh[k - (nd - ns)] : 1;
            od[k] = a == 1 ? b : a;
        }
    }
    off = nd - x->nd;
    {
        int64_t s = 1;
        for (k = x->nd - 1; k >= 0; k--) { xs[k] = s; s *= x->d[k]; }
    }
    o = ox_new(x->dt, nd, od);
    if (!o) return fail("out of memory%s", "");
    for (k = 0; k < nd; k++) idx[k] = 0;
    for (q = 0; q < o->n; q++) {
        int64_t src = 0;
        for (k = off; k < nd; k++) {
            int64_t dk = x->d[k - off];
            src += (dk == 1 ? 0 : idx[k] % dk) * xs[k - off];
        }
        if (x->dt == OX_F32) o->f[q] = x->f[src]; else o->i[q] = x->i[src];
        for (k = nd - 1; k >= 0; k--) { if (++idx[k] < od[k]) break; idx[k] = 0; }
    }
    return set_out(m, n, 0, o);
}

static int run_pad(ox_model *m, const struct node *n)
{
    ox_tensor *x = IN(m, n, 0), *o;
    int64_t pads[16], od[8] = { 0 }, idx[8], xs[8];
    const struct attr *pa = A(n, "pads"), *mo = A(n, "mode");
    int np, nd, k, mode = 0;                       /* ০ constant ১ reflect ২ edge */
    float cv = 0;
    size_t q;
    if (!x) return fail("Pad: missing input%s", "");
    nd = x->nd;
    if (IN(m, n, 1)) np = ints_from(IN(m, n, 1), pads, 16);
    else { np = pa ? pa->nints : 0; for (k = 0; k < np && k < 16; k++) pads[k] = pa->ints[k]; }
    if (IN(m, n, 2) && IN(m, n, 2)->n) cv = getf(IN(m, n, 2), 0);
    else if (A(n, "value")) cv = Af(n, "value", 0);
    if (mo && !strcmp(mo->s, "reflect")) mode = 1;
    else if (mo && !strcmp(mo->s, "edge")) mode = 2;
    if (np < 2 * nd) for (k = np; k < 2 * nd; k++) pads[k] = 0;
    for (k = 0; k < nd; k++) od[k] = x->d[k] + pads[k] + pads[k + nd];
    {
        int64_t s = 1;
        for (k = nd - 1; k >= 0; k--) { xs[k] = s; s *= x->d[k]; }
    }
    o = ox_new(x->dt, nd, od);
    if (!o) return fail("out of memory%s", "");
    for (k = 0; k < nd; k++) idx[k] = 0;
    for (q = 0; q < o->n; q++) {
        int64_t src = 0;
        int inside = 1;
        for (k = 0; k < nd; k++) {
            int64_t c = idx[k] - pads[k], dk = x->d[k];
            if (c < 0 || c >= dk) {
                if (mode == 0) { inside = 0; break; }
                if (mode == 1) {
                    if (dk == 1) c = 0;
                    else { int64_t per = 2 * (dk - 1); c = c % per; if (c < 0) c += per; if (c >= dk) c = per - c; }
                } else c = c < 0 ? 0 : dk - 1;
            }
            src += c * xs[k];
        }
        if (x->dt == OX_F32) o->f[q] = inside ? x->f[src] : cv;
        else o->i[q] = inside ? x->i[src] : (int64_t)cv;
        for (k = nd - 1; k >= 0; k--) { if (++idx[k] < od[k]) break; idx[k] = 0; }
    }
    return set_out(m, n, 0, o);
}

static int run_resize(ox_model *m, const struct node *n)
{
    ox_tensor *x = IN(m, n, 0), *sc = NULL, *sz = NULL, *o;
    const struct attr *mo = A(n, "mode"), *ct = A(n, "coordinate_transformation_mode"), *nm = A(n, "nearest_mode");
    int64_t od[4];
    float fy, fx;
    int H, W, OH, OW, c, y, xx, linear = mo && !strcmp(mo->s, "linear"), ctm = 0, nmode = 0;
    int64_t NC;
    if (n->op != OP_RESIZE || !x || x->nd != 4 || x->dt != OX_F32) return fail("Resize: only 4D float%s", "");
    if (n->nin >= 3 && IN(m, n, 2) && IN(m, n, 2)->n == 4) sc = IN(m, n, 2);
    if (n->nin >= 4 && IN(m, n, 3) && IN(m, n, 3)->n == 4) sz = IN(m, n, 3);
    if (!sc && n->nin == 2 && IN(m, n, 1) && IN(m, n, 1)->n == 4) sc = IN(m, n, 1);   /* পুরোনো: scales দ্বিতীয় */
    H = (int)x->d[2]; W = (int)x->d[3];
    if (sz) { OH = (int)geti(sz, 2); OW = (int)geti(sz, 3); fy = (float)OH / H; fx = (float)OW / W; }
    else if (sc) { fy = getf(sc, 2); fx = getf(sc, 3); OH = (int)floorf(H * fy); OW = (int)floorf(W * fx); }
    else return fail("Resize: no scales or sizes%s", "");
    if (ct) {
        if (!strcmp(ct->s, "half_pixel")) ctm = 1;
        else if (!strcmp(ct->s, "pytorch_half_pixel")) ctm = 2;
        else if (!strcmp(ct->s, "align_corners")) ctm = 3;
        else if (!strcmp(ct->s, "asymmetric")) ctm = 0;
        else ctm = 1;
    } else ctm = 1;
    if (nm) {
        if (!strcmp(nm->s, "floor")) nmode = 1;
        else if (!strcmp(nm->s, "ceil")) nmode = 2;
        else if (!strcmp(nm->s, "round_prefer_ceil")) nmode = 3;
    }
    od[0] = x->d[0]; od[1] = x->d[1]; od[2] = OH; od[3] = OW;
    o = ox_new(OX_F32, 4, od);
    if (!o) return fail("out of memory%s", "");
    NC = x->d[0] * x->d[1];
#define SRC(o_, scale_, in_, out_) (ctm == 3 ? ((out_) > 1 ? (float)(o_) * ((in_) - 1) / (float)((out_) - 1) : 0.f) : \
                               ctm == 0 ? (float)(o_) / (scale_) : \
                               (ctm == 2 && (out_) == 1) ? 0.f : ((float)(o_) + 0.5f) / (scale_) - 0.5f)
    for (c = 0; c < NC; c++) {
        const float *p = x->f + (size_t)c * H * W;
        float *q = o->f + (size_t)c * OH * OW;
        for (y = 0; y < OH; y++) {
            float sy = SRC(y, fy, H, OH);
            for (xx = 0; xx < OW; xx++) {
                float sx = SRC(xx, fx, W, OW);
                if (linear) {
                    float cy = sy < 0 ? 0 : sy, cx = sx < 0 ? 0 : sx;
                    int y0 = (int)cy, x0 = (int)cx, y1, x1;
                    float ay, axx;
                    if (y0 > H - 1) y0 = H - 1;
                    if (x0 > W - 1) x0 = W - 1;
                    y1 = y0 + 1 < H ? y0 + 1 : H - 1;
                    x1 = x0 + 1 < W ? x0 + 1 : W - 1;
                    ay = cy - y0; axx = cx - x0;
                    if (ay > 1) ay = 1;
                    if (axx > 1) axx = 1;
                    q[(size_t)y * OW + xx] = (p[(size_t)y0 * W + x0] * (1 - axx) + p[(size_t)y0 * W + x1] * axx) * (1 - ay) +
                                             (p[(size_t)y1 * W + x0] * (1 - axx) + p[(size_t)y1 * W + x1] * axx) * ay;
                } else {
                    int iy, ix;
                    if (nmode == 1) { iy = (int)floorf(sy); ix = (int)floorf(sx); }
                    else if (nmode == 2) { iy = (int)ceilf(sy); ix = (int)ceilf(sx); }
                    else if (nmode == 3) { iy = (int)floorf(sy + 0.5f); ix = (int)floorf(sx + 0.5f); }
                    else { iy = (int)ceilf(sy - 0.5f); ix = (int)ceilf(sx - 0.5f); }   /* round_prefer_floor */
                    if (iy < 0) iy = 0;
                    if (iy > H - 1) iy = H - 1;
                    if (ix < 0) ix = 0;
                    if (ix > W - 1) ix = W - 1;
                    q[(size_t)y * OW + xx] = p[(size_t)iy * W + ix];
                }
            }
        }
    }
#undef SRC
    return set_out(m, n, 0, o);
}

static int run_cast(ox_model *m, const struct node *n)
{
    ox_tensor *x = IN(m, n, 0), *o;
    int64_t to = Ai(n, "to", 1);
    int dt = (to == 1 || to == 10 || to == 11) ? OX_F32 : OX_I64;
    size_t j;
    if (!x) return fail("Cast: missing input%s", "");
    o = ox_new(dt, x->nd, x->d);
    if (!o) return fail("out of memory%s", "");
    for (j = 0; j < x->n; j++) { if (dt == OX_F32) o->f[j] = getf(x, j); else o->i[j] = geti(x, j); }
    return set_out(m, n, 0, o);
}

static int run_node(ox_model *m, const struct node *n)
{
    switch (n->op) {
    case OP_CONV: return run_conv(m, n);
    case OP_GEMM: return run_gemm(m, n);
    case OP_MATMUL: return run_matmul(m, n);
    case OP_RELU: case OP_LEAKYRELU: case OP_SIGMOID: case OP_TANH: case OP_SQRT: case OP_IDENTITY: return run_unary(m, n);
    case OP_ADD: case OP_SUB: case OP_MUL: case OP_DIV: case OP_POW: case OP_PRELU: {
        ox_tensor *a = IN(m, n, 0), *b = IN(m, n, 1);
        if (!a || !b) return fail("%s: missing input", op_names[n->op]);
        return set_out(m, n, 0, binary(n->op, a, b));
    }
    case OP_BN: return run_bn(m, n);
    case OP_MAXPOOL: case OP_AVGPOOL: return run_pool(m, n);
    case OP_REDUCEMEAN: case OP_REDUCESUM: return run_reduce(m, n);
    case OP_FLATTEN: case OP_RESHAPE: case OP_SQUEEZE: case OP_UNSQUEEZE: return run_reshape(m, n);
    case OP_TRANSPOSE: return run_transpose(m, n);
    case OP_SLICE: return run_slice(m, n);
    case OP_CONCAT: return run_concat(m, n);
    case OP_SPLIT: return run_split(m, n);
    case OP_GATHER: return run_gather(m, n);
    case OP_SHAPE: return run_shape(m, n);
    case OP_CONSTANT: return set_out(m, n, 0, constant_of(n));
    case OP_CONSTOFSHAPE: return run_constofshape(m, n);
    case OP_EXPAND: case OP_TILE: return run_expand_tile(m, n);
    case OP_PAD: return run_pad(m, n);
    case OP_RESIZE: return run_resize(m, n);
    case OP_SOFTMAX: return run_softmax(m, n);
    case OP_CAST: return run_cast(m, n);
    }
    return fail("unknown operation%s", "");
}

/* ---------- লোড / চালানো ---------- */

ox_model *ox_load(const char *path, char *err, size_t errsz)
{
    ox_model *m;
    int fd, f, w, r, k, j;
    struct stat st;
    uint64_t v;
    struct pb b, s;
    size_t got = 0;
    g_err = err; g_errsz = errsz;
    if (err && errsz) err[0] = 0;
    fd = open(path, O_RDONLY);
    if (fd < 0 || fstat(fd, &st) < 0) { if (fd >= 0) close(fd); fail("cannot open %s", path); return NULL; }
    m = calloc(1, sizeof(*m));
    if (!m) { close(fd); return NULL; }
    m->len = (size_t)st.st_size;
    m->buf = aligned_alloc(64, (m->len + 63) / 64 * 64 + 64);
    if (!m->buf) { close(fd); free(m); fail("not enough memory to read %s", path); return NULL; }
    while (got < m->len) {
        ssize_t n = read(fd, m->buf + got, m->len - got > (1u << 24) ? (1u << 24) : m->len - got);
        if (n <= 0) break;
        got += (size_t)n;
    }
    close(fd);
    if (got != m->len) { fail("cannot read %s", path); ox_free(m); return NULL; }
    b.p = m->buf; b.e = m->buf + m->len;
    while ((r = pb_next(&b, &f, &w, &v, &s)) > 0)
        if (f == 7 && w == 2 && parse_graph(m, s) < 0) { if (err && !err[0]) fail("cannot read the model graph in %s", path); ox_free(m); return NULL; }
    if (r < 0 || !m->nnodes) { fail("%s is not an ONNX model", path); ox_free(m); return NULL; }
    /* Constant নোড একবারই — স্থির মান হিসেবে */
    for (k = 0; k < m->nnodes; k++) {
        struct node *n = &m->nodes[k];
        if (n->op == OP_CONSTANT && n->nout >= 1 && n->out[0] >= 0) {
            if (run_node(m, n) < 0) { ox_free(m); return NULL; }
            m->fixed[n->out[0]] = 1;
        }
    }
    /* প্রতিটা মানের শেষ ব্যবহার */
    for (k = 0; k < m->nnodes; k++)
        for (j = 0; j < m->nodes[k].nin; j++) if (m->nodes[k].in[j] >= 0) m->last[m->nodes[k].in[j]] = k;
    for (k = 0; k < m->ngout; k++) m->last[m->gout[k]] = m->nnodes + 1;
    return m;
}

void ox_free(ox_model *m)
{
    int k, j;
    if (!m) return;
    for (k = 0; k < m->nval; k++) { ox_del(m->val[k]); free(m->names[k]); }
    for (k = 0; k < m->nnodes; k++) {
        for (j = 0; j < m->nodes[k].na; j++) {
            free(m->nodes[k].a[j].ints);
            free(m->nodes[k].a[j].floats);
            ox_del(m->nodes[k].a[j].t);
        }
        free(m->nodes[k].a); free(m->nodes[k].in); free(m->nodes[k].out);
    }
    free(m->nodes); free(m->names); free(m->val); free(m->fixed); free(m->last); free(m->hash); free(m->buf);
    free(m);
}

/* ROZFACESWAP_PROFILE=1: কোন op-এ কত সময় (stderr-এ, প্রতিটা ox_run-এর শেষে) */
static double op_time[OP_COUNT];

int ox_run(ox_model *m, const char *const *in_names, const ox_tensor *const *ins, int nin, char *err, size_t errsz)
{
    int k, j, prof = getenv("ROZFACESWAP_PROFILE") != NULL;
    if (prof) memset(op_time, 0, sizeof(op_time));
    g_err = err; g_errsz = errsz;
    if (err && errsz) err[0] = 0;
    for (k = 0; k < m->nval; k++) if (!m->fixed[k] && m->val[k]) { ox_del(m->val[k]); m->val[k] = NULL; }
    for (k = 0; k < nin; k++) {
        int idx = find_val(m, in_names[k]);
        if (idx < 0) return fail("the model has no input %s", in_names[k]);
        m->val[idx] = copy_shape(ins[k], ins[k]->nd, ins[k]->d);
        if (!m->val[idx]) return fail("out of memory%s", "");
    }
    for (k = 0; k < m->nnodes; k++) {
        const struct node *n = &m->nodes[k];
        if (n->op == OP_CONSTANT) continue;
        for (j = 0; j < n->nin; j++)
            if (n->in[j] >= 0 && !m->val[n->in[j]]) return fail("a value is missing before %s", op_names[n->op]);
        {
            struct timespec t0, t1;
            if (prof) clock_gettime(CLOCK_MONOTONIC, &t0);
            if (run_node(m, n) < 0) {
                if (err && !err[0]) fail("%s failed", op_names[n->op]);
                return -1;
            }
            if (prof) { clock_gettime(CLOCK_MONOTONIC, &t1); op_time[n->op] += (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9; }
        }
        for (j = 0; j < n->nin; j++) {                     /* আর লাগবে না এমন মান মুক্ত */
            int id = n->in[j];
            if (id >= 0 && !m->fixed[id] && m->last[id] == k && m->val[id]) { ox_del(m->val[id]); m->val[id] = NULL; }
        }
    }
    if (prof) {
        for (k = 1; k < OP_COUNT; k++) if (op_time[k] > 0.005) fprintf(stderr, "  %-20s %.3f s\n", op_names[k], op_time[k]);
    }
    return 0;
}

const ox_tensor *ox_output(ox_model *m, const char *name)
{
    int idx = find_val(m, name);
    return idx >= 0 ? m->val[idx] : NULL;
}

const ox_tensor *ox_output_at(ox_model *m, int k) { return k >= 0 && k < m->ngout ? m->val[m->gout[k]] : NULL; }
int ox_noutputs(ox_model *m) { return m->ngout; }

const ox_tensor *ox_initializer(ox_model *m, int k)
{
    if (k < 0) k += m->ninit;
    return k >= 0 && k < m->ninit ? m->val[m->inits[k]] : NULL;
}
