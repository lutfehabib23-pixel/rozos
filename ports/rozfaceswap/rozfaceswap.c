/* rozOS — rozfaceswap: মুখ বদল (ধাপ ৩৭চ)
 *
 *   rozfaceswap                            জানালা (Start > Graphics > Face Swap)
 *   rozfaceswap pull                       মডেল নামানো (একবার; লাইসেন্স মেনে নিতে হয়) — ~১.১ GB
 *   rozfaceswap status                     কোন মডেল আছে
 *   rozfaceswap FACE.jpg PICTURE.jpg [-o OUT.png] [--all | --face N] [--enhance N | --no-enhance]
 *   rozfaceswap FACE.jpg FOLDER [-o OUTFOLDER] ...   ফোল্ডারের সব ছবি (sprite-এর ফ্রেম)
 *   rozfaceswap --faces PICTURE            ছবিতে কয়টা মুখ, কোথায়
 *   rozfaceswap A.jpg,B.jpg PICTURE [--map 1=A,3=B]   ৩৭ছ: কয়েকটা মুখ — কোন উৎস কোন মুখে (ডিফল্ট A→১, B→২ …)
 *
 * FACE.jpg-এর সবচেয়ে বড় মুখটা উৎস; PICTURE-এ ডিফল্ট সবচেয়ে বড় মুখটা বদলায় (--all = সব, --face N = N-তম)।
 * GFPGAN নামানো থাকলে বদলানো মুখ স্পষ্ট করা হয় (ডিফল্ট ৮০% মেশানো; --no-enhance = নয়)।
 * নিজের মুখ বা যার সম্মতি আছে তার মুখ — অন্যকে ঠকানো বা হেয় করার কাজে নয় (help faceswap)। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <time.h>
#include <sys/stat.h>
#include "faceswap.h"
#include "gemm.h"

#ifdef ROZFS_HOST
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#else
#include <rozgfx.h>
#include <rozhttp.h>
#endif

int fs_gui_main(const char *target);          /* fsgui.c */

#define MODEL_URL "https://github.com/facefusion/facefusion-assets/releases/download/models-3.0.0/"
static const struct { const char *file, *sha, *what; long mb; } models[4] = {
    { FS_DET, "2c07342347cef21a619c49dd5664fb8c09570ae9eda5bff3e385c11eafc45ada", "SCRFD 2.5G - finds faces (InsightFace)", 3 },
    { FS_REC, "f1f79dc3b0b79a69f94799af1fffebff09fbd78fd96a275fd8f0cbbea23270d1", "ArcFace w600k r50 - who the face is (InsightFace)", 166 },
    { FS_SWAP, "a290273ed497312095dac48cdef20feec9d5208298223dd01288ab202b54bea7", "inswapper 128 - the face swap (InsightFace)", 530 },
    { FS_ENH, "accc4757b26bdb89b32b4d3500d4f79c9dff97c1dd7c7104bf9dcb95e3311385", "GFPGAN 1.4 - makes the new face sharp (TencentARC)", 325 },
};

/* ---------- ছবি পড়া/লেখা ---------- */

int fs_load_image(const char *path, struct fs_img *im)
{
#ifdef ROZFS_HOST
    int n;
    im->rgb = stbi_load(path, &im->w, &im->h, &n, 3);
    return im->rgb ? 0 : -1;
#else
    gfx_surface *s = gfx_load_image(path);
    int x, y;
    if (!s) return -1;
    im->w = s->w; im->h = s->h;
    im->rgb = malloc((size_t)s->w * s->h * 3);
    if (!im->rgb) { gfx_surface_free(s); return -1; }
    for (y = 0; y < s->h; y++)
        for (x = 0; x < s->w; x++) {
            uint32_t c = s->px[(size_t)y * s->stride + x];
            unsigned char *d = im->rgb + ((size_t)y * s->w + x) * 3;
            d[0] = (unsigned char)(c >> 16); d[1] = (unsigned char)(c >> 8); d[2] = (unsigned char)c;
        }
    gfx_surface_free(s);
    return 0;
#endif
}

int fs_save_image(const char *path, const struct fs_img *im)
{
#ifdef ROZFS_HOST
    FILE *f = fopen(path, "wb");             /* হোস্টে পরীক্ষা: PPM */
    if (!f) return -1;
    fprintf(f, "P6\n%d %d\n255\n", im->w, im->h);
    fwrite(im->rgb, 1, (size_t)im->w * im->h * 3, f);
    return fclose(f);
#else
    gfx_surface *s = gfx_surface_new(im->w, im->h);
    int x, y, r;
    if (!s) return -1;
    for (y = 0; y < im->h; y++)
        for (x = 0; x < im->w; x++) {
            const unsigned char *p = im->rgb + ((size_t)y * im->w + x) * 3;
            s->px[(size_t)y * s->stride + x] = GFX_RGB(p[0], p[1], p[2]);
        }
    {
        size_t l = strlen(path);
        if (l > 4 && (!strcasecmp(path + l - 4, ".jpg") || (l > 5 && !strcasecmp(path + l - 5, ".jpeg"))))
            r = gfx_save_jpg(s, path, 92);
        else if (l > 4 && !strcasecmp(path + l - 4, ".bmp")) r = gfx_save_bmp(s, path);
        else r = gfx_save_png(s, path);
    }
    gfx_surface_free(s);
    return r;
#endif
}

static int is_picture(const char *n)
{
    static const char *const ext[] = { ".jpg", ".jpeg", ".png", ".bmp", ".gif", ".tga", ".ppm" };
    const char *dot = strrchr(n, '.');
    size_t i;
    if (!dot) return 0;
    for (i = 0; i < sizeof(ext) / sizeof(ext[0]); i++) if (!strcasecmp(dot, ext[i])) return 1;
    return 0;
}

/* ---------- pull ---------- */

#ifndef ROZFS_HOST
static int sha_file(const char *path, char out[65])
{
    struct rozhttp_sha256 s;
    unsigned char buf[65536];
    int fd = open(path, O_RDONLY);
    ssize_t n;
    if (fd < 0) return -1;
    rozhttp_sha256_init(&s);
    while ((n = read(fd, buf, sizeof(buf))) > 0) rozhttp_sha256_update(&s, buf, (size_t)n);
    close(fd);
    rozhttp_sha256_hex(&s, out);
    return 0;
}
#endif

static int cmd_pull(int accept, int no_enhancer)
{
#ifdef ROZFS_HOST
    (void)accept; (void)no_enhancer;
    fprintf(stderr, "rozfaceswap: pull is only in rozOS\n");
    return 1;
#else
    int k, nmod = no_enhancer ? 3 : 4;
    long total = 0;
    for (k = 0; k < nmod; k++) if (!fs_have(models[k].file)) total += models[k].mb;
    if (!total) { printf("all models are already downloaded (%s)\n", fs_dir()); return 0; }
    printf("Face Swap needs these models (from the FaceFusion project's GitHub releases):\n");
    for (k = 0; k < nmod; k++)
        printf("  %-24s %4ld MB  %s%s\n", models[k].file, models[k].mb, models[k].what, fs_have(models[k].file) ? "  [have it]" : "");
    printf("\nLicense: the InsightFace models (the first three) are for NON-COMMERCIAL use only;\n"
           "GFPGAN is Apache-2.0. Use only your own face or faces of people who agreed - never\n"
           "to deceive, harass or harm anyone. (help faceswap)\n");
    if (!accept) {
        char ans[16];
        printf("\nDownload about %ld MB and accept these terms? [y/N] ", total);
        fflush(stdout);
        if (!fgets(ans, sizeof(ans), stdin) || (ans[0] != 'y' && ans[0] != 'Y')) { printf("nothing downloaded\n"); return 1; }
    }
    mkdir("/var/lib", 0755);
    mkdir("/var/lib/rozfaceswap", 0755);
    mkdir(fs_dir(), 0755);
    for (k = 0; k < nmod; k++) {
        char url[400], path[700], part[720], hex[65];
        struct rozhttp_opts o;
        struct rozhttp_result r;
        int fd;
        if (fs_have(models[k].file)) continue;
        snprintf(url, sizeof(url), MODEL_URL "%s", models[k].file);
        snprintf(path, sizeof(path), "%s/%s", fs_dir(), models[k].file);
        snprintf(part, sizeof(part), "%s.part", path);
        fd = open(part, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) { fprintf(stderr, "rozfaceswap: cannot write %s: %s\n", part, strerror(errno)); return 1; }
        printf("\ndownloading %s (%ld MB)\n", models[k].file, models[k].mb);
        memset(&o, 0, sizeof(o));
        o.header_fd = -1;
        o.progress = 1;
        o.max_redirects = 10;
        if (rozhttp_get(url, fd, &o, &r) < 0 || r.status / 100 != 2) {
            close(fd);
            unlink(part);
            fprintf(stderr, "\nrozfaceswap: download failed: %s (HTTP %d)\n", r.error[0] ? r.error : "error", r.status);
            return 1;
        }
        close(fd);
        printf("\nchecking ...");
        fflush(stdout);
        if (sha_file(part, hex) < 0 || strcmp(hex, models[k].sha)) {
            unlink(part);
            fprintf(stderr, "\nrozfaceswap: %s is not the expected file (sha256 differs) - deleted, try again\n", models[k].file);
            return 1;
        }
        if (rename(part, path) < 0) { fprintf(stderr, "rozfaceswap: cannot rename %s\n", part); return 1; }
        printf(" ok\n");
    }
    printf("\ndone - try: rozfaceswap my-face.jpg picture.jpg   (or open Face Swap in Start > Graphics)\n");
    return 0;
#endif
}

static int cmd_status(void)
{
    int k, all = 1;
    printf("models in %s:\n", fs_dir());
    for (k = 0; k < 4; k++) {
        printf("  %-24s %s  %s\n", models[k].file, fs_have(models[k].file) ? "[downloaded]" : "[missing]   ", models[k].what);
        if (k < 3 && !fs_have(models[k].file)) all = 0;
    }
    printf("%s\nmath: %s\n", all ? "ready" : "not ready - run: rozfaceswap pull", gemm_kind());
    return all ? 0 : 1;
}

/* ---------- বদল ---------- */

#define MAXS 8
static float embs[MAXS][512];                  /* ৩৭ছ: উৎস মুখগুলোর পরিচয় */
static int nsrc, use_map, map_[32];           /* use_map: map_[লক্ষ্যের মুখ] = কোন উৎস (−১ = নয়) ধরে চলা */

static int swap_one(const char *in, const char *out, const float *emb, int all, int which, int enhance, int quiet)
{
    struct fs_img im;
    struct fs_face faces[32];
    int n, k, done = 0;
    if (fs_load_image(in, &im) < 0) { fprintf(stderr, "rozfaceswap: cannot read the picture %s\n", in); return 1; }
    n = fs_detect(&im, faces, 32);
    if (n < 0) { fprintf(stderr, "rozfaceswap: %s\n", fs_error()); free(im.rgb); return 1; }
    if (n == 0) { if (!quiet) fprintf(stderr, "rozfaceswap: no face found in %s\n", in); free(im.rgb); return 3; }
    for (k = 0; k < n; k++) {
        const float *e = emb;
        if (use_map) {                                        /* ৩৭ছ: এই মুখে কোন উৎস */
            if (map_[k] < 0 || map_[k] >= nsrc) continue;
            e = embs[map_[k]];
        } else if (!all && k != which) continue;
        if (fs_swap(&im, &faces[k], e, enhance) < 0) { fprintf(stderr, "rozfaceswap: %s\n", fs_error()); free(im.rgb); return 1; }
        done++;
    }
    if (!done) { fprintf(stderr, "rozfaceswap: %s has only %d face(s)\n", in, n); free(im.rgb); return 1; }
    if (fs_save_image(out, &im) < 0) { fprintf(stderr, "rozfaceswap: cannot write %s\n", out); free(im.rgb); return 1; }
    if (!quiet) printf("%s: %d face%s swapped -> %s\n", in, done, done == 1 ? "" : "s", out);
    free(im.rgb);
    return 0;
}

static void default_out(const char *in, char *out, size_t size)
{
    const char *dot = strrchr(in, '.'), *sl = strrchr(in, '/');
    if (dot && (!sl || dot > sl)) snprintf(out, size, "%.*s-swapped.png", (int)(dot - in), in);
    else snprintf(out, size, "%s-swapped.png", in);
}

static void usage(void)
{
    printf("rozfaceswap - put a face onto another picture (local AI, nothing leaves the computer)\n"
           "  rozfaceswap                          the window (Start > Graphics > Face Swap)\n"
           "  rozfaceswap pull                     download the models once (~1 GB, license)\n"
           "  rozfaceswap status                   which models are here\n"
           "  rozfaceswap FACE.jpg PICTURE.jpg [-o OUT.png] [--all | --face N] [--no-enhance | --enhance N]\n"
           "  rozfaceswap FACE.jpg FOLDER [-o OUTFOLDER]   every picture in a folder\n"
           "  rozfaceswap --faces PICTURE          the faces found in a picture\n"
           "  rozfaceswap A.jpg,B.jpg PICTURE [--map 1=A,2=B]   several faces: which goes where\n"
           "Only your own face or faces of people who agreed. Help: help faceswap\n");
}

int main(int argc, char **argv)
{
    const char *src = NULL, *dst = NULL, *out = NULL, *map = NULL;
    int i, all = 0, which = 0, enhance = -1, accept = 0, no_enh = 0, quiet = 0;
    float emb[512];
    struct stat st;
    if (getenv("ROZFACESWAP_MODELS")) fs_set_dir(getenv("ROZFACESWAP_MODELS"));
    if (argc > 1 && !strcmp(argv[1], "--threads") && argc > 2) { gemm_set_threads(atoi(argv[2])); argv += 2; argc -= 2; }
    if (argc < 2) {
#ifdef ROZFS_HOST
        usage();
        return 2;
#else
        return fs_gui_main(NULL);
#endif
    }
    if (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help")) { usage(); return 0; }
#ifndef ROZFS_HOST
    if (!strcmp(argv[1], "--window")) return fs_gui_main(argc > 2 ? argv[2] : NULL);
#endif
    if (!strcmp(argv[1], "pull")) {
        for (i = 2; i < argc; i++) {
            if (!strcmp(argv[i], "--accept") || !strcmp(argv[i], "-y")) accept = 1;
            else if (!strcmp(argv[i], "--no-enhancer")) no_enh = 1;
        }
        return cmd_pull(accept, no_enh);
    }
    if (!strcmp(argv[1], "status")) return cmd_status();
    if (!strcmp(argv[1], "--faces") && argc > 2) {
        struct fs_img im;
        struct fs_face f[64];
        int n, k;
        if (fs_load_image(argv[2], &im) < 0) { fprintf(stderr, "rozfaceswap: cannot read %s\n", argv[2]); return 1; }
        n = fs_detect(&im, f, 64);
        if (n < 0) { fprintf(stderr, "rozfaceswap: %s\n", fs_error()); return 1; }
        printf("%d face%s in %s (%dx%d), biggest first:\n", n, n == 1 ? "" : "s", argv[2], im.w, im.h);
        for (k = 0; k < n; k++)
            printf("  %d: x %d y %d  %d x %d  (%.0f%%)\n", k + 1, (int)f[k].box[0], (int)f[k].box[1],
                   (int)(f[k].box[2] - f[k].box[0]), (int)(f[k].box[3] - f[k].box[1]), f[k].score * 100);
        free(im.rgb);
        return 0;
    }
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-o") && i + 1 < argc) out = argv[++i];
        else if (!strcmp(argv[i], "--all")) all = 1;
        else if (!strcmp(argv[i], "--face") && i + 1 < argc) which = atoi(argv[++i]) - 1;
        else if (!strcmp(argv[i], "--no-enhance")) enhance = 0;
        else if (!strcmp(argv[i], "--enhance") && i + 1 < argc) enhance = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-q")) quiet = 1;
        else if (!strcmp(argv[i], "--map") && i + 1 < argc) map = argv[++i];
        else if (!src) src = argv[i];
        else if (!dst) dst = argv[i];
    }
    if (!src || !dst) { usage(); return 2; }
    if (which < 0) which = 0;
    if (enhance < 0) enhance = fs_have(FS_ENH) ? 80 : 0;
    if (enhance > 100) enhance = 100;
    {   /* উৎস মুখ — ৩৭ছ: কমা দিয়ে কয়েকটা (A.jpg,B.jpg); পুরো নামটাই একটা ফাইল হলে সেটাই */
        char list[2048], *p, *save = NULL;
        snprintf(list, sizeof(list), "%s", src);
        nsrc = 0;
        for (p = access(src, R_OK) == 0 ? list : strtok_r(list, ",", &save); p && nsrc < MAXS;
             p = access(src, R_OK) == 0 ? NULL : strtok_r(NULL, ",", &save)) {
            struct fs_img im;
            struct fs_face f[8];
            int n;
            if (fs_load_image(p, &im) < 0) { fprintf(stderr, "rozfaceswap: cannot read the face picture %s\n", p); return 1; }
            n = fs_detect(&im, f, 8);
            if (n < 0) { fprintf(stderr, "rozfaceswap: %s\n", fs_error()); return 1; }
            if (n == 0) { fprintf(stderr, "rozfaceswap: no face found in %s\n", p); return 1; }
            if (fs_embed(&im, &f[0], embs[nsrc]) < 0) { fprintf(stderr, "rozfaceswap: %s\n", fs_error()); return 1; }
            free(im.rgb);
            nsrc++;
        }
        if (!nsrc) { usage(); return 2; }
        memcpy(emb, embs[0], sizeof(emb));
        for (i = 0; i < 32; i++) map_[i] = nsrc > 1 && i < nsrc ? i : -1;   /* ডিফল্ট: A → ১, B → ২ … */
        use_map = nsrc > 1;
        if (map) {                                                /* --map 1=A,3=B (বা 1=1,3=2) */
            char mb[512], *q, *sv = NULL;
            use_map = 1;
            for (i = 0; i < 32; i++) map_[i] = -1;
            snprintf(mb, sizeof(mb), "%s", map);
            for (q = strtok_r(mb, ",", &sv); q; q = strtok_r(NULL, ",", &sv)) {
                char *eq = strchr(q, '=');
                int tface, si;
                if (!eq) continue;
                tface = atoi(q) - 1;
                si = (eq[1] >= 'A' && eq[1] <= 'H') ? eq[1] - 'A' : (eq[1] >= 'a' && eq[1] <= 'h') ? eq[1] - 'a' : atoi(eq + 1) - 1;
                if (tface < 0 || tface >= 32 || si < 0 || si >= nsrc) { fprintf(stderr, "rozfaceswap: bad --map part %s\n", q); return 2; }
                map_[tface] = si;
            }
        }
    }
    if (stat(dst, &st) == 0 && S_ISDIR(st.st_mode)) {           /* ফোল্ডার */
        char od[600];
        DIR *d;
        struct dirent *e;
        int ok = 0, none = 0, bad = 0;
        snprintf(od, sizeof(od), "%s", out ? out : dst);
        if (!out) { size_t l = strlen(od); while (l > 1 && od[l - 1] == '/') od[--l] = 0; strncat(od, "-swapped", sizeof(od) - strlen(od) - 1); }
        mkdir(od, 0755);
        d = opendir(dst);
        if (!d) { fprintf(stderr, "rozfaceswap: cannot open %s\n", dst); return 1; }
        while ((e = readdir(d))) {
            char ip[900], opth[900];
            const char *dot;
            int r;
            if (e->d_name[0] == '.' || !is_picture(e->d_name)) continue;
            snprintf(ip, sizeof(ip), "%s/%s", dst, e->d_name);
            dot = strrchr(e->d_name, '.');
            snprintf(opth, sizeof(opth), "%s/%.*s.png", od, (int)(dot - e->d_name), e->d_name);
            r = swap_one(ip, opth, emb, all, which, enhance, quiet);
            if (r == 0) ok++; else if (r == 3) none++; else bad++;
        }
        closedir(d);
        printf("done: %d pictures swapped, %d without a face, %d failed -> %s\n", ok, none, bad, od);
        return bad ? 1 : 0;
    }
    {
        char o2[700];
        if (!out) { default_out(dst, o2, sizeof(o2)); out = o2; }
        return swap_one(dst, out, emb, all, which, enhance, quiet);
    }
}
