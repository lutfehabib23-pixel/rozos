/* rozOS — Files-এর "Phone": USB-তে লাগানো ফোনের সাথে পেছনের থ্রেডে কথা (ধাপ ৪১ম; শুধু files.c নেয়)
 *
 * ফোন একবারে একটাই কাজ করে আর উত্তর দিতে সময় নেয় (লক থাকলে দেয়ই না), তাই librozmtp-র সব ডাক এই থ্রেডে;
 * জানালার থ্রেড শুধু ph_mx ধরে ফল দেখে, কখনো অপেক্ষা করে না। কাজ তিন রকম: ফোল্ডারের তালিকা (আসতে আসতে দেখা
 * যায়), দেখা-যাওয়া ছবির থাম্বনেইল, আর ফাইল খোলার জন্য এক কপি আনা। ফোনের পাতা খোলা থাকলে সংযোগ খোলা থাকে, নইলে
 * ১.৫ সেকেন্ডে বন্ধ; অন্য কেউ চাইলে (কপির জানালা, `phone` কমান্ড — MTP_WANT ফাইল) সাথে সাথে ছেড়ে দেয়।
 *
 * ফোনের দেওয়া নম্বর (handle) শুধু ওই সংযোগেই খাটে: তাই জানালা চেনে id দিয়ে (তালিকায় ক্রম), আর নতুন সংযোগে
 * (ph_sess বদলালে) handle আবার নাম ধরে জেনে নেওয়া হয়।
 *
 * পথ: "::phone" (সব storage), "::phone/1:/DCIM/Camera"। page 4-এ cwd নিজেই এই পথ। */
#ifndef FILES_PHONE_H
#define FILES_PHONE_H
#include <rozmtp.h>
#include <rozjpegdc.h>
#include <dirent.h>

#define PH_LISTS  8                      /* মনে রাখা ফোল্ডার (Back দিলে সাথে সাথে) */
#define PH_THUMBS 64
#define PH_HEAD   (128 * 1024)           /* EXIF আর তার ছোট ছবি এর মধ্যে থাকে (rozthumb-ও এতটাই পড়ে) */
#define PH_TDIR   "/tmp/.rozphone-thumbs"

enum { PL_NONE, PL_LOADING, PL_DONE, PL_ERROR };
struct phe { char *name; int isdir, th; uint32_t handle, id; uint64_t size; long mtime, thsize; };   /* th: 0 নেই, 1 চাওয়া, 2 আছে, 3 হবে না */
struct phl {
    char path[512], err[200];
    struct phe *v;
    int n, cap, state;
    uint32_t storage;
    unsigned used, sess;
};

static pthread_mutex_t ph_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ph_cv = PTHREAD_COND_INITIALIZER;
static struct phl ph_l[PH_LISTS];
static int ph_up, ph_quit, ph_want = -1, ph_loading = -1, ph_ended;
static unsigned ph_clock, ph_sess;
static volatile int ph_keep;                     /* ফোনের পাতা খোলা: সংযোগ রাখা */
static volatile unsigned ph_rev;                 /* কিছু বদলালেই বাড়ে */
static struct mtp_storage ph_st[MTP_MAX_STORAGE];
static int ph_nst, ph_st_state;                  /* PL_* */
static char ph_st_err[200], ph_note[200], ph_name[200] = "Phone";
static struct { uint32_t id; int list; } ph_tq[PH_THUMBS];
static int ph_ntq;
static struct { int state, cancel; uint64_t done; char src[900], part[900], path[900], err[200]; uint64_t size; } ph_o;   /* state: 0, 1 আসছে, 2 এসেছে, 3 ভুল */

static int is_phone(const char *p) { return !strncmp(p, "::phone", 7) && (!p[7] || p[7] == '/'); }
static const char *ph_sub(const char *p) { p += 7; while (*p == '/') p++; return p; }   /* librozmtp-র পথ: "1:/DCIM" */
static int ph_here(void) { return access("/dev/mtp0", F_OK) == 0; }

/* নিচের সব static ph__* : ph_mx ধরা অবস্থায় ডাকা, ফেরেও ধরা অবস্থায় */
static void ph__clear(struct phl *l)
{
    int i;
    for (i = 0; i < l->n; i++) free(l->v[i].name);
    free(l->v);
    memset(l, 0, sizeof(*l));
}

static void ph__wait(int ms)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += ms / 1000;
    ts.tv_nsec += (long)(ms % 1000) * 1000000;
    if (ts.tv_nsec >= 1000000000) { ts.tv_nsec -= 1000000000; ts.tv_sec++; }
    pthread_cond_timedwait(&ph_cv, &ph_mx, &ts);
}

static struct phe *ph__find(int list, uint32_t id)
{
    return id && id <= (uint32_t)ph_l[list].n ? &ph_l[list].v[id - 1] : NULL;
}

/* পুরোনো সংযোগের তালিকা: নামগুলোর নতুন handle জানা (না থাকলে 0) */
struct phfresh { int list, at; };
static int ph_fresh_cb(void *c, const struct mtp_obj *o)
{
    struct phfresh *f = (struct phfresh *)c;
    struct phl *l = &ph_l[f->list];
    int k, stop;
    pthread_mutex_lock(&ph_mx);
    stop = ph_quit || ph_o.state == 1 || (ph_want >= 0 && ph_want != f->list);
    for (k = 0; k < l->n; k++) {                 /* সাধারণত একই ক্রমে আসে */
        struct phe *e = &l->v[(f->at + k) % l->n];
        if (!strcmp(e->name, o->name)) { e->handle = o->handle; f->at = (f->at + k + 1) % l->n; break; }
    }
    pthread_mutex_unlock(&ph_mx);
    return stop;
}

static int ph__fresh(struct mtp *m, int list)    /* 0 = ঠিক আছে */
{
    struct phfresh f;
    struct mtp_obj *o;
    char path[512];
    int i, r = -1;
    if (ph_l[list].sess == ph_sess) return 0;
    if (!(o = (struct mtp_obj *)calloc(1, sizeof(*o)))) return -1;
    for (i = 0; i < ph_l[list].n; i++) ph_l[list].v[i].handle = 0;
    snprintf(path, sizeof(path), "%s", ph_l[list].path);
    f.list = list;
    f.at = 0;
    pthread_mutex_unlock(&ph_mx);
    if (mtp_find(m, ph_sub(path), o) == 0) r = mtp_list(m, o->storage, o->handle, ph_fresh_cb, &f);
    pthread_mutex_lock(&ph_mx);
    if (r == 0) { ph_l[list].sess = ph_sess; ph_l[list].storage = o->storage; }
    free(o);
    return r;
}

static int ph_open_prog(void *c, uint64_t done, uint64_t total) { (void)c; (void)total; ph_o.done = done; return ph_o.cancel || ph_quit; }

static void ph__open(struct mtp *m)
{
    static struct mtp_obj o;
    char part[900], path[900], src[900], err[200] = "", *sl;
    int fd, r = -1, i, k;
    memset(&o, 0, sizeof(o));
    snprintf(part, sizeof(part), "%s", ph_o.part);
    snprintf(path, sizeof(path), "%s", ph_o.path);
    snprintf(src, sizeof(src), "%s", ph_o.src);
    if ((sl = strrchr(src, '/')) != NULL)        /* এই সংযোগের তালিকায় থাকলে handle জানা; নইলে পথ ধরে খোঁজা */
        for (i = 0; i < PH_LISTS; i++)
            if (ph_l[i].state && ph_l[i].sess == ph_sess && strlen(ph_l[i].path) == (size_t)(sl - src) && !strncmp(ph_l[i].path, src, (size_t)(sl - src)))
                for (k = 0; k < ph_l[i].n; k++) if (!strcmp(ph_l[i].v[k].name, sl + 1)) { o.handle = ph_l[i].v[k].handle; o.size = ph_l[i].v[k].size; }
    pthread_mutex_unlock(&ph_mx);
    if (!o.handle && mtp_find(m, ph_sub(src), &o) < 0) {
        snprintf(err, sizeof(err), "%s", mtp_error(m));
        goto out;
    }
    fd = open(part, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) snprintf(err, sizeof(err), "%s", strerror(errno));
    else {
        mtp_set_progress(m, ph_open_prog, NULL);
        r = mtp_get(m, &o, fd);
        mtp_set_progress(m, NULL, NULL);
        if (r) snprintf(err, sizeof(err), "%s", mtp_error(m));
        if (close(fd) < 0 && !r) { r = -1; snprintf(err, sizeof(err), "%s", strerror(errno)); }
        if (!r && rename(part, path) < 0) { r = -1; snprintf(err, sizeof(err), "%s", strerror(errno)); }
        if (r) unlink(part);
    }
out:
    pthread_mutex_lock(&ph_mx);
    snprintf(ph_o.err, sizeof(ph_o.err), "%s", err);
    ph_o.state = r ? 3 : 2;
    ph_rev++;
}

static unsigned long long ph_hash(const char *dir, const char *name)   /* FNV-1a: ক্যাশ ফাইলের নাম */
{
    unsigned long long h = 1469598103934665603ull;
    for (; *dir; dir++) h = (h ^ (unsigned char)*dir) * 1099511628211ull;
    h = (h ^ '/') * 1099511628211ull;
    for (; *name; name++) h = (h ^ (unsigned char)*name) * 1099511628211ull;
    return h;
}

static void ph_thumb_path(char *o, size_t n, const char *dir, uint64_t size, long mtime, const char *name)
{
    const char *e = strrchr(name, '.');
    snprintf(o, n, PH_TDIR "/%llx-%llx-%lx%s", ph_hash(dir, name), (unsigned long long)size, mtime, e && strlen(e) < 8 && !strchr(e, '/') ? e : "");
}

static int ph_thumb_prog(void *c, uint64_t done, uint64_t total) { (void)c; (void)done; (void)total; return ph_quit || ph_o.state == 1; }

/* ছোট ছবির খোঁজ: ফাইলের শুরু (EXIF-এর ছোট ছবি, দিকসহ) → ফোনের নিজের বানানোটা → ছোট ফাইল হলে পুরোটা */
static long ph_fetch_thumb(struct mtp *m, const struct mtp_obj *o, const char *path)
{
    char part[200];
    const char *e = strrchr(o->name, '.');
    int jpeg = e && (!strcasecmp(e, ".jpg") || !strcasecmp(e, ".jpeg")), ok = 0, fd;
    struct stat st;
    if (stat(path, &st) == 0 && st.st_size > 0) return (long)st.st_size;
    mkdir(PH_TDIR, 0700);
    snprintf(part, sizeof(part), PH_TDIR "/%d.part", (int)getpid());
    fd = open(part, O_RDWR | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    if (jpeg && o->size > PH_HEAD && mtp_get_start(m, o, PH_HEAD, fd) == 0) {
        unsigned char *b = (unsigned char *)malloc(PH_HEAD);
        const unsigned char *th = NULL;
        long tl = 0;
        int orient;
        ssize_t r = b ? pread(fd, b, PH_HEAD, 0) : -1;
        ok = r > 4 && b[0] == 0xFF && b[1] == 0xD8 && rozjpeg_exif(b, (long)r, &orient, &th, &tl) && th;
        free(b);
    }
    if (!ok && mtp_ok(m) && (!jpeg || o->size > PH_HEAD)) { ftruncate(fd, 0); lseek(fd, 0, SEEK_SET); ok = mtp_get_thumb(m, o->handle, fd) == 0; }
    if (!ok && mtp_ok(m) && o->size <= 8 * 1024 * 1024) {
        ftruncate(fd, 0);
        lseek(fd, 0, SEEK_SET);
        mtp_set_progress(m, ph_thumb_prog, NULL);
        ok = mtp_get(m, o, fd) == 0;
        mtp_set_progress(m, NULL, NULL);
        if (!ok && ph_thumb_prog(NULL, 0, 0)) { close(fd); unlink(part); return 0; }   /* জরুরি কাজ এসেছে: পরে আবার */
    }
    if (fstat(fd, &st) != 0 || st.st_size == 0) ok = 0;
    close(fd);
    if (ok && rename(part, path) == 0) return (long)st.st_size;
    unlink(part);
    return -1;
}


static void ph__drop_thumbs(void)                /* চাওয়া ছবি বাদ (দরকার হলে আবার চাওয়া হবে) */
{
    int i;
    for (i = 0; i < ph_ntq; i++) { struct phe *e = ph__find(ph_tq[i].list, ph_tq[i].id); if (e && e->th == 1) e->th = 0; }
    ph_ntq = 0;
}

static void ph__thumb(struct mtp *m)
{
    int list = ph_tq[ph_ntq - 1].list;           /* শেষে চাওয়াটা আগে: এখন সেটাই পর্দায় */
    uint32_t id = ph_tq[--ph_ntq].id;
    struct phe *e = ph__find(list, id);
    struct mtp_obj *o;
    char path[200];
    long r;
    if (!e) return;
    if (ph__fresh(m, list) != 0 || (e = ph__find(list, id)) == NULL || !e->handle) { if (e) e->th = mtp_ok(m) && ph_l[list].sess == ph_sess ? 3 : 0; ph_rev++; return; }
    if (!(o = (struct mtp_obj *)calloc(1, sizeof(*o)))) return;
    o->handle = e->handle;
    o->size = e->size;
    snprintf(o->name, sizeof(o->name), "%s", e->name);
    ph_thumb_path(path, sizeof(path), ph_l[list].path, e->size, e->mtime, e->name);
    pthread_mutex_unlock(&ph_mx);
    r = ph_fetch_thumb(m, o, path);
    pthread_mutex_lock(&ph_mx);
    if ((e = ph__find(list, id)) != NULL) { e->th = r > 0 ? 2 : r < 0 ? 3 : 0; e->thsize = r; }
    free(o);
    ph_rev++;
}

static int ph_list_cb(void *ctx, const struct mtp_obj *o)
{
    struct mtp *m = (struct mtp *)ctx;
    int stop;
    pthread_mutex_lock(&ph_mx);
    stop = ph_quit || ph_want != ph_loading;     /* অন্য ফোল্ডার চাওয়া হয়েছে */
    if (!stop) {
        struct phl *l = &ph_l[ph_loading];
        if (l->n == l->cap) {
            int c = l->cap ? l->cap * 2 : 64;
            struct phe *v = (struct phe *)realloc(l->v, (size_t)c * sizeof(*v));
            if (v) { l->v = v; l->cap = c; }
        }
        if (l->n < l->cap) {
            struct phe *e = &l->v[l->n];
            memset(e, 0, sizeof(*e));
            e->name = strdup(o->name);
            e->isdir = o->is_dir;
            e->handle = o->handle;
            e->id = (uint32_t)l->n + 1;
            e->size = o->size;
            e->mtime = (long)o->mtime;
            if (e->name) l->n++;
        }
        ph_rev++;
        if (ph_o.state == 1) ph__open(m);        /* তালিকা লম্বা হলেও খোলা আর দেখা-যাওয়া ছবি অপেক্ষা করে না */
        else if (ph_ntq) ph__thumb(m);
    }
    pthread_mutex_unlock(&ph_mx);
    return stop;
}

/* ফেরত 0 = সংযোগ বন্ধ করে একটু পরে আবার (ফোন লক) */
static int ph__list(struct mtp *m)
{
    struct phl *l = &ph_l[ph_want];
    char path[512], par[512], *sl;
    struct mtp_obj *o = (struct mtp_obj *)calloc(1, sizeof(*o));
    int r = -1, i, k, have = 0, idx = ph_want;
    if (!o) { ph_want = -1; return 1; }
    ph_loading = ph_want;
    l->sess = ph_sess;
    snprintf(path, sizeof(path), "%s", l->path);
    snprintf(par, sizeof(par), "%s", path);
    if (!strcmp(ph_sub(path) + 1, ":") || (sl = strrchr(par, '/')) == NULL) {
        for (i = 0; i < ph_nst; i++) if (ph_sub(path)[0] == '1' + i) { o->storage = ph_st[i].id; o->handle = MTP_ROOT; o->is_dir = 1; have = 1; }
    } else {                                     /* ওপরের ফোল্ডারের তালিকা জানা থাকলে গোড়া থেকে হাঁটা লাগে না */
        *sl++ = '\0';
        for (i = 0; i < PH_LISTS && !have; i++)
            if (ph_l[i].state == PL_DONE && ph_l[i].sess == ph_sess && !strcmp(ph_l[i].path, par))
                for (k = 0; k < ph_l[i].n; k++)
                    if (ph_l[i].v[k].isdir && !strcmp(ph_l[i].v[k].name, sl)) { o->handle = ph_l[i].v[k].handle; o->storage = ph_l[i].storage; o->is_dir = 1; have = 1; break; }
    }
    pthread_mutex_unlock(&ph_mx);
    if (have || mtp_find(m, ph_sub(path), o) == 0) {
        if (o->is_dir) {
            pthread_mutex_lock(&ph_mx);
            l->storage = o->storage;
            pthread_mutex_unlock(&ph_mx);
            r = mtp_list(m, o->storage, o->handle, ph_list_cb, m);
        }
    }
    pthread_mutex_lock(&ph_mx);
    free(o);
    ph_loading = -1;
    if (r == 0) l->state = PL_DONE;
    else if (r > 0) ph__clear(l);                /* মাঝপথে ছাড়া: আবার চাইলে নতুন করে */
    else { l->state = PL_ERROR; snprintf(l->err, sizeof(l->err), "%s", mtp_error(m)[0] ? mtp_error(m) : "not a folder on the phone"); }
    if (ph_want == idx) ph_want = -1;
    ph_rev++;
    return 1;
}

static void ph__fail(const char *err)            /* ফোন পাওয়া গেল না: সব চাওয়া শেষ */
{
    if (ph_want >= 0) { ph_l[ph_want].state = PL_ERROR; snprintf(ph_l[ph_want].err, sizeof(ph_l[0].err), "%s", err); ph_want = -1; }
    if (ph_st_state == PL_LOADING) { ph_st_state = PL_ERROR; snprintf(ph_st_err, sizeof(ph_st_err), "%s", err); }
    if (ph_o.state == 1) { ph_o.state = 3; snprintf(ph_o.err, sizeof(ph_o.err), "%s", err); }
    ph__drop_thumbs();
    ph_note[0] = '\0';
    ph_rev++;
}

static void *ph_main(void *arg)
{
    struct mtp *m = NULL;
    long idle = 0;
    char err[200];
    (void)arg;
    pthread_mutex_lock(&ph_mx);
    while (!ph_quit) {
        if (ph_want < 0 && ph_o.state != 1 && !ph_ntq && ph_st_state != PL_LOADING) {
            if (!m) { pthread_cond_wait(&ph_cv, &ph_mx); continue; }
            if (!idle) idle = gfx_ticks_ms();
            if (access(MTP_WANT, F_OK) != 0 && (ph_keep || gfx_ticks_ms() - idle < 1500) && ph_here()) { ph__wait(300); continue; }
            pthread_mutex_unlock(&ph_mx);
            mtp_close(m);
            m = NULL;
            pthread_mutex_lock(&ph_mx);
            continue;
        }
        idle = 0;
        if (m && !mtp_ok(m)) {
            pthread_mutex_unlock(&ph_mx);
            mtp_close(m);
            m = NULL;
            pthread_mutex_lock(&ph_mx);
            continue;
        }
        if (!m) {
            pthread_mutex_unlock(&ph_mx);
            m = mtp_open(err, sizeof(err));
            pthread_mutex_lock(&ph_mx);
            if (!m) {
                if (strstr(err, "another program")) {
                    if (!ph_note[0]) ph_rev++;
                    snprintf(ph_note, sizeof(ph_note), "The phone is busy with a copy - this appears when it is finished");
                    ph__wait(500);
                } else ph__fail(err);
                continue;
            }
            snprintf(ph_name, sizeof(ph_name), "%s%s%s", mtp_maker(m), mtp_maker(m)[0] && mtp_model(m)[0] ? " " : "", mtp_model(m));
            if (!ph_name[0]) snprintf(ph_name, sizeof(ph_name), "Phone");
            ph_note[0] = '\0';
            ph_sess++;
            ph_rev++;
        }
        if (ph_st_state == PL_LOADING || (ph_want >= 0 && !ph_nst)) {
            struct mtp_storage st[MTP_MAX_STORAGE];
            int n;
            pthread_mutex_unlock(&ph_mx);
            n = mtp_storages(m, st, MTP_MAX_STORAGE);
            snprintf(err, sizeof(err), "%s", n < 0 ? mtp_error(m) : "");
            if (n <= 0) { mtp_close(m); m = NULL; }
            pthread_mutex_lock(&ph_mx);
            if (n < 0) { ph__fail(err); continue; }
            if (n == 0) {                        /* লক, বা Allow চাপা হয়নি: নিজে আবার দেখা */
                if (!ph_note[0]) ph_rev++;
                snprintf(ph_note, sizeof(ph_note), "Unlock the phone and tap \"Allow\" - the files appear by themselves");
                if (!ph_here()) ph__fail("the phone was unplugged");
                else ph__wait(1500);
                continue;
            }
            memcpy(ph_st, st, sizeof(st));
            ph_nst = n;
            ph_st_state = PL_DONE;
            ph_note[0] = '\0';
            ph_rev++;
            continue;
        }
        if (ph_o.state == 1) ph__open(m);
        else if (ph_want >= 0) ph__list(m);
        else if (ph_ntq) ph__thumb(m);
    }
    pthread_mutex_unlock(&ph_mx);
    mtp_close(m);
    ph_ended = 1;
    return NULL;
}

static void ph__start(void)
{
    pthread_t th;
    if (!ph_up && pthread_create(&th, NULL, ph_main, NULL) == 0) { pthread_detach(th); ph_up = 1; }
    pthread_cond_signal(&ph_cv);
}

/* ---------- জানালার থ্রেড থেকে ---------- */
static int ph__get(const char *path)             /* তালিকার ঘর; না থাকলে চাওয়া */
{
    int i, best = -1;
    for (i = 0; i < PH_LISTS; i++) if (ph_l[i].state && !strcmp(ph_l[i].path, path)) break;
    if (i == PH_LISTS) {
        for (i = 0; i < PH_LISTS; i++) if (i != ph_loading && (best < 0 || ph_l[i].used < ph_l[best].used)) best = i;
        i = best;
        ph__clear(&ph_l[i]);
        snprintf(ph_l[i].path, sizeof(ph_l[i].path), "%s", path);
        ph_l[i].state = PL_LOADING;
    }
    ph_l[i].used = ++ph_clock;
    if (ph_l[i].state == PL_LOADING && ph_want != i) { ph__drop_thumbs(); ph_want = i; ph__start(); }
    return i;
}

static void ph_want_storages(void)
{
    pthread_mutex_lock(&ph_mx);
    if (ph_st_state == PL_NONE) { ph_st_state = PL_LOADING; ph__start(); }
    pthread_mutex_unlock(&ph_mx);
}

static void ph_forget(const char *path)          /* Refresh, কপি শেষ, বা (NULL) ফোন খোলা: নতুন করে পড়া */
{
    int i;
    pthread_mutex_lock(&ph_mx);
    ph__drop_thumbs();
    for (i = 0; i < PH_LISTS; i++) {
        if (!ph_l[i].state || (path && strcmp(ph_l[i].path, path))) continue;
        if (i == ph_loading) { if (path) continue; if (ph_want == i) ph_want = -1; ph_l[i].path[0] = '\0'; }
        else { if (ph_want == i) ph_want = -1; ph__clear(&ph_l[i]); }
    }
    if (ph_st_state != PL_LOADING || !path) ph_st_state = PL_NONE;
    if (!path) { ph_nst = 0; ph_note[0] = '\0'; snprintf(ph_name, sizeof(ph_name), "Phone"); }
    ph_rev++;
    pthread_mutex_unlock(&ph_mx);
}

static int ph_busy(void) { return ph_want >= 0 || ph_ntq || ph_st_state == PL_LOADING || ph_o.state; }

/* ছবির থাম্বনেইলের ফাইল: 1 = আছে (out, sz), 2 = আসছে, 0 = নেই */
static int ph_thumb(const char *dir, uint32_t id, char *out, size_t n, long *sz)
{
    int i, r = 0;
    pthread_mutex_lock(&ph_mx);
    for (i = 0; i < PH_LISTS; i++) if (ph_l[i].state && !strcmp(ph_l[i].path, dir)) break;
    if (i < PH_LISTS) {
        struct phe *e = ph__find(i, id);
        if (e && e->th == 2) { ph_thumb_path(out, n, dir, e->size, e->mtime, e->name); *sz = e->thsize; r = 1; }
        else if (e && e->th == 1) r = 2;
        else if (e && e->th == 0) {
            if (ph_ntq == PH_THUMBS) {           /* সবচেয়ে পুরোনো চাওয়াটা বাদ */
                struct phe *old = ph__find(ph_tq[0].list, ph_tq[0].id);
                if (old) old->th = 0;
                memmove(&ph_tq[0], &ph_tq[1], sizeof(ph_tq[0]) * (PH_THUMBS - 1));
                ph_ntq--;
            }
            ph_tq[ph_ntq].id = id;
            ph_tq[ph_ntq++].list = i;
            e->th = 1;
            ph__start();
            r = 2;
        }
    }
    pthread_mutex_unlock(&ph_mx);
    return r;
}

static void ph_stop(void)                        /* Files বন্ধ: চলতি কাজটা ঠিকমতো থামিয়ে (সর্বোচ্চ ১.৫ s) */
{
    int i;
    if (!ph_up) return;
    pthread_mutex_lock(&ph_mx);
    ph_quit = 1;
    pthread_cond_signal(&ph_cv);
    pthread_mutex_unlock(&ph_mx);
    for (i = 0; i < 75 && !ph_ended; i++) usleep(20000);
}
#endif
