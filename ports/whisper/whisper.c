/* rozOS — `whisper`: কথা থেকে লেখা (whisper.cpp 1.9.6-এর whisper-cli-কে সহজে চালানো)
 *
 *   whisper FILE...                     সময় সহ লেখা (বাংলা/ইংরেজি নিজে চিনে নেয়)
 *   whisper -l bn voice.wav             ভাষা বলে দেওয়া (bn, en, auto ...)
 *   whisper --srt movie.mp4             movie.srt (ভিডিওর পাশে) — --vtt, --txt একইভাবে
 *   whisper --translate talk.mp3        ইংরেজিতে অনুবাদ (whisper শুধু ইংরেজিতে অনুবাদ পারে)
 *   whisper -m small FILE               মডেল: tiny, base, small বা ফাইলের পথ
 *   whisper --models                    বসানো মডেলগুলো
 *   whisper --info                      কোন CPU-সংস্করণ চলবে, কয়টা thread
 *   whisper ... -- -bs 5 -mc 0          "--"-এর পরের সব whisper-cli নিজে পায়
 *
 * wav/mp3/flac/ogg সরাসরি পড়ে; অন্য কিছু (mp4, mkv, m4a, webm ...) ffmpeg দিয়ে
 * /tmp-এ 16 kHz mono wav বানিয়ে নেয় (ffmpeg প্যাকেজ লাগে)।
 * CPU-তে AVX2+FMA+F16C থাকলে whisper-cli-avx2, নইলে whisper-cli-sse (QEMU, পুরোনো পিসি)।
 * পছন্দ ~/.config/whisper.conf:  model=small   lang=auto   threads=0 (0 = সব core)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>

#define LIBEXEC  "/usr/libexec/whisper"
#define MODELDIR "/usr/share/whisper/models"

static const char *const model_names[] = { "small", "base", "tiny", NULL };   /* ডিফল্ট খোঁজার ক্রম */

static char conf_model[256], conf_lang[32], conf_threads[16];

static int exists(const char *p) { struct stat st; return stat(p, &st) == 0 && S_ISREG(st.st_mode); }

static void load_conf(void)
{
    char path[512], line[300];
    const char *home = getenv("HOME");
    FILE *f;
    snprintf(path, sizeof(path), "%s/.config/whisper.conf", home && home[0] ? home : "/home");
    if (!(f = fopen(path, "r"))) return;
    while (fgets(line, sizeof(line), f)) {
        char *v;
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] == '#' || !(v = strchr(line, '='))) continue;
        *v++ = 0;
        while (*v == ' ') v++;
        if (!strcmp(line, "model")) snprintf(conf_model, sizeof(conf_model), "%s", v);
        else if (!strcmp(line, "lang")) snprintf(conf_lang, sizeof(conf_lang), "%s", v);
        else if (!strcmp(line, "threads")) snprintf(conf_threads, sizeof(conf_threads), "%s", v);
    }
    fclose(f);
}

/* "small" → /usr/share/whisper/models/ggml-small-q5_1.bin (বা ggml-small.bin); পথ হলে নিজেই */
static int model_path(const char *name, char *out, size_t n)
{
    if (strchr(name, '/') || strstr(name, ".bin")) { snprintf(out, n, "%s", name); return exists(out); }
    snprintf(out, n, MODELDIR "/ggml-%s-q5_1.bin", name);
    if (exists(out)) return 1;
    snprintf(out, n, MODELDIR "/ggml-%s-q8_0.bin", name);
    if (exists(out)) return 1;
    snprintf(out, n, MODELDIR "/ggml-%s.bin", name);
    return exists(out);
}

static int default_model(char *out, size_t n)
{
    int i;
    if (conf_model[0] && model_path(conf_model, out, n)) return 1;
    for (i = 0; model_names[i]; i++) if (model_path(model_names[i], out, n)) return 1;
    return 0;
}

static void list_models(void)
{
    int i, any = 0;
    char p[512];
    for (i = 0; model_names[i]; i++) {
        if (!model_path(model_names[i], p, sizeof(p))) continue;
        { struct stat st; stat(p, &st); printf("  %-6s %4lld MiB  %s\n", model_names[i], (long long)st.st_size >> 20, p); }
        any = 1;
    }
    if (!any) printf("no model installed - rozpkg install whisper-model-small (Bangla + English)\n"
                     "                    or whisper-model-base / whisper-model-tiny (faster, English)\n");
}

/* AVX2 + FMA + F16C আর OS-এর YMM সংরক্ষণ (XCR0 bit 1,2) */
static int cpu_avx2(void)
{
    unsigned a, b, c, d, xlo, xhi;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0), "c"(0));
    if (a < 7) return 0;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
    if (!(c & (1u << 27)) || !(c & (1u << 28)) || !(c & (1u << 12)) || !(c & (1u << 29))) return 0;  /* OSXSAVE AVX FMA F16C */
    __asm__ volatile("xgetbv" : "=a"(xlo), "=d"(xhi) : "c"(0));
    if ((xlo & 6) != 6) return 0;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(7), "c"(0));
    return (b & (1u << 5)) != 0;                                                    /* AVX2 */
}

static int ncpus(void)
{
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? (int)n : 1;
}

static int direct_audio(const char *f)
{
    const char *e = strrchr(f, '.');
    return e && (!strcasecmp(e, ".wav") || !strcasecmp(e, ".mp3") || !strcasecmp(e, ".flac") || !strcasecmp(e, ".ogg"));
}

static int run(char **argv)
{
    int st;
    pid_t p = fork();
    if (p < 0) return -1;
    if (p == 0) { execv(argv[0], argv); _exit(127); }
    if (waitpid(p, &st, 0) < 0) return -1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
}

/* ffmpeg -i FILE → /tmp/whisper-PID-N.wav (16 kHz mono) */
static int convert(const char *in, char *out, size_t n, int idx)
{
    char *av[16];
    int k = 0, r;
    const char *ff = exists("/usr/bin/ffmpeg") ? "/usr/bin/ffmpeg" : "/bin/ffmpeg";
    if (!exists(ff)) {
        fprintf(stderr, "whisper: %s needs ffmpeg to read it - rozpkg install ffmpeg (or give a .wav/.mp3)\n", in);
        return -1;
    }
    snprintf(out, n, "/tmp/whisper-%d-%d.wav", (int)getpid(), idx);
    av[k++] = (char *)ff; av[k++] = "-nostdin"; av[k++] = "-loglevel"; av[k++] = "error"; av[k++] = "-y";
    av[k++] = "-i"; av[k++] = (char *)in; av[k++] = "-vn"; av[k++] = "-ar"; av[k++] = "16000";
    av[k++] = "-ac"; av[k++] = "1"; av[k++] = "-c:a"; av[k++] = "pcm_s16le"; av[k++] = out; av[k] = NULL;
    fprintf(stderr, "whisper: reading the sound of %s (ffmpeg) ...\n", in);
    r = run(av);
    if (r != 0 || !exists(out)) { fprintf(stderr, "whisper: ffmpeg could not read %s\n", in); unlink(out); return -1; }
    return 0;
}

static void usage(void)
{
    printf("usage: whisper [-l LANG] [-m MODEL] [-t N] [--srt|--vtt|--txt] [--translate] [--plain] FILE...\n"
           "       whisper --models | --info      (help whisper)\n"
           "  -l LANG      bn, en, auto (default: auto - finds the language itself)\n"
           "  -m MODEL     tiny, base, small or a .bin file (default: the biggest installed)\n"
           "  -t N         threads (default: all CPU cores)\n"
           "  --srt --vtt --txt   also write FILE.srt / .vtt / .txt next to FILE\n"
           "  --translate  English text from any language\n"
           "  --plain      text only, no times\n"
           "  --progress   print 'progress = N%%' while it works\n"
           "  -- ARGS      pass ARGS to whisper-cli (whisper-cli --help)\n");
}

int main(int argc, char **argv)
{
    char model[512] = "", cli[300], tmp[64][128], thr[16];
    const char *lang = NULL, *mname = NULL, *threads = NULL;
    const char *files[64];
    char **extra = NULL;
    int nfiles = 0, nextra = 0, srt = 0, vtt = 0, txt = 0, tr = 0, plain = 0, prog = 0, i, rc = 0;

    load_conf();
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--")) { extra = argv + i + 1; nextra = argc - i - 1; break; }
        else if ((!strcmp(a, "-l") || !strcmp(a, "--lang") || !strcmp(a, "--language")) && i + 1 < argc) lang = argv[++i];
        else if ((!strcmp(a, "-m") || !strcmp(a, "--model")) && i + 1 < argc) mname = argv[++i];
        else if ((!strcmp(a, "-t") || !strcmp(a, "--threads")) && i + 1 < argc) threads = argv[++i];
        else if (!strcmp(a, "--srt")) srt = 1;
        else if (!strcmp(a, "--vtt")) vtt = 1;
        else if (!strcmp(a, "--txt")) txt = 1;
        else if (!strcmp(a, "--translate") || !strcmp(a, "-tr")) tr = 1;
        else if (!strcmp(a, "--plain") || !strcmp(a, "-nt")) plain = 1;
        else if (!strcmp(a, "--progress")) prog = 1;
        else if (!strcmp(a, "--models")) { list_models(); return 0; }
        else if (!strcmp(a, "--info")) {
            printf("whisper.cpp 1.9.6 (rozOS)  CPU version: %s  threads: %d\n", cpu_avx2() ? "AVX2" : "SSE (no AVX2)", ncpus());
            list_models();
            return 0;
        }
        else if (!strcmp(a, "-h") || !strcmp(a, "--help")) { usage(); return 0; }
        else if (a[0] == '-' && a[1]) { fprintf(stderr, "whisper: unknown option %s (whisper --help)\n", a); return 2; }
        else if (nfiles < 64) files[nfiles++] = a;
    }
    if (!nfiles) { usage(); return 2; }

    if (mname ? !model_path(mname, model, sizeof(model)) : !default_model(model, sizeof(model))) {
        if (mname) fprintf(stderr, "whisper: model '%s' not found\n", mname);
        list_models();
        return 1;
    }
    snprintf(cli, sizeof(cli), LIBEXEC "/whisper-cli-%s", cpu_avx2() ? "avx2" : "sse");
    if (!exists(cli)) snprintf(cli, sizeof(cli), LIBEXEC "/whisper-cli-sse");
    if (!lang) lang = conf_lang[0] ? conf_lang : "auto";
    if (!threads) threads = (conf_threads[0] && atoi(conf_threads) > 0) ? conf_threads : NULL;
    if (!threads) { snprintf(thr, sizeof(thr), "%d", ncpus()); threads = thr; }

    for (i = 0; i < nfiles; i++) {
        char *av[40 + 64];
        char base[600];
        const char *in = files[i], *dot;
        int k = 0, j, r, conv = 0;
        if (!exists(in)) { fprintf(stderr, "whisper: %s: no such file\n", in); rc = 1; continue; }
        if (!direct_audio(in)) {
            if (convert(in, tmp[i], sizeof(tmp[i]), i) < 0) { rc = 1; continue; }
            conv = 1;
        }
        snprintf(base, sizeof(base), "%s", in);                    /* movie.mp4 → movie (.srt তার পাশে) */
        dot = strrchr(base, '.');
        if (dot && !strchr(dot, '/')) base[dot - base] = 0;
        av[k++] = cli;
        av[k++] = "-m"; av[k++] = model;
        av[k++] = "-l"; av[k++] = (char *)lang;
        av[k++] = "-t"; av[k++] = (char *)threads;
        av[k++] = "-f"; av[k++] = conv ? tmp[i] : (char *)in;
        if (srt || vtt || txt) { av[k++] = "-of"; av[k++] = base; }
        if (srt) av[k++] = "-osrt";
        if (vtt) av[k++] = "-ovtt";
        if (txt) av[k++] = "-otxt";
        if (tr) av[k++] = "-tr";
        if (plain) av[k++] = "-nt";
        if (prog) av[k++] = "-pp";
        av[k++] = "-np";
        for (j = 0; j < nextra && k < 40 + 63; j++) av[k++] = extra[j];
        av[k] = NULL;
        if (nfiles > 1) printf("== %s ==\n", in);
        fflush(stdout);
        r = run(av);
        if (conv) unlink(tmp[i]);
        if (r != 0) { fprintf(stderr, "whisper: %s failed (%d)\n", in, r); rc = 1; }
        else {
            if (srt) fprintf(stderr, "whisper: wrote %s.srt\n", base);
            if (vtt) fprintf(stderr, "whisper: wrote %s.vtt\n", base);
            if (txt) fprintf(stderr, "whisper: wrote %s.txt\n", base);
        }
    }
    return rc;
}
