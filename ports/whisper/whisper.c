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
 *
 * 1.9.6-2 (বাংলা): -l bn দিলে (১) একটা বাংলা নমুনা বাক্য (prompt) whisper-কে দেওয়া হয় — নইলে ছোট
 * মডেল প্রায়ই হিন্দি (দেবনাগরী) অক্ষরে লেখে; বদলাতে conf-এ prompt_bn=... বা --prompt-file FILE,
 * বন্ধ করতে --no-prompt। (২) তারপরও দেবনাগরী এলে লেখায় আর .txt/.srt/.vtt-এ বাংলা অক্ষরে বদলায়
 * (--keep-script দিলে নয়)। (৩) টার্মিনালে বাংলা দেখা যায় না — তাই FILE.txt নিজে থেকেই লেখা হয়।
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

static const char *const model_names[] = { "small", "base", "tiny", "turbo", NULL };   /* ডিফল্ট খোঁজার ক্রম */
/* 1.9.6-3: বাংলায় (-l bn) turbo (large-v3-turbo) থাকলে সেটাই আগে — small বাংলা হিন্দি অক্ষরে লেখে */
static const char *const model_names_bn[] = { "turbo", "small", "base", "tiny", NULL };

static char conf_model[256], conf_lang[32], conf_threads[16], conf_prompt_bn[1024];

/* ধাপ খ-এর আগে (1.9.6-2): বাংলার নমুনা বাক্য — whisper এই লিপিতেই লিখতে চায় */
static const char default_prompt_bn[] = "আমি বাংলায় কথা বলছি। এটি একটি বাংলা লেখা।";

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
        else if (!strcmp(line, "prompt_bn")) snprintf(conf_prompt_bn, sizeof(conf_prompt_bn), "%s", v);
    }
    fclose(f);
}

/* "small" → /usr/share/whisper/models/ggml-small-q5_1.bin (বা ggml-small.bin); পথ হলে নিজেই
 * 1.9.6-3: "turbo" → ggml-large-v3-turbo-q5_0.bin */
static int model_path(const char *name, char *out, size_t n)
{
    if (strchr(name, '/') || strstr(name, ".bin")) { snprintf(out, n, "%s", name); return exists(out); }
    if (!strcmp(name, "turbo")) name = "large-v3-turbo";
    snprintf(out, n, MODELDIR "/ggml-%s-q5_1.bin", name);
    if (exists(out)) return 1;
    snprintf(out, n, MODELDIR "/ggml-%s-q5_0.bin", name);
    if (exists(out)) return 1;
    snprintf(out, n, MODELDIR "/ggml-%s-q8_0.bin", name);
    if (exists(out)) return 1;
    snprintf(out, n, MODELDIR "/ggml-%s.bin", name);
    return exists(out);
}

static int default_model(char *out, size_t n, int bn)
{
    int i;
    const char *const *names = bn ? model_names_bn : model_names;
    if (conf_model[0] && model_path(conf_model, out, n)) return 1;
    for (i = 0; names[i]; i++) if (model_path(names[i], out, n)) return 1;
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
    if (!any) printf("no model installed - rozpkg install whisper-model-turbo (best for Bangla, ~550 MB)\n"
                     "                    or whisper-model-small (Bangla + English, smaller)\n"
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

/* ---------- 1.9.6-2: দেবনাগরী → বাংলা ----------
 * দুই লিপি Unicode-এ একই ক্রমে (U+0900.. → U+0980..): বেশিরভাগ অক্ষর +0x80। বাংলায় যা নেই
 * (व, ळ, ॅ ...) সেগুলো কাছের বাংলা অক্ষরে; দাঁড়ি (।॥) দুই লিপিতেই এক — বদলায় না। */
static unsigned deva_to_beng(unsigned c)
{
    switch (c) {
    case 0x0904: return 0x0985;                       /* ऄ → অ */
    case 0x090D: case 0x090E: return 0x098F;          /* ऍ ऎ → এ */
    case 0x0911: case 0x0912: return 0x0993;          /* ऑ ऒ → ও */
    case 0x0929: return 0x09A8;                       /* ऩ → ন */
    case 0x0931: return 0x09B0;                       /* ऱ → র */
    case 0x0933: case 0x0934: return 0x09B2;          /* ळ ऴ → ল */
    case 0x0935: return 0x09AC;                       /* व → ব */
    case 0x0945: case 0x0946: return 0x09C7;          /* ॅ ॆ → ে */
    case 0x0949: case 0x094A: return 0x09CB;          /* ॉ ॊ → ো */
    case 0x0958: return 0x0995;                       /* क़ → ক */
    case 0x0959: return 0x0996;                       /* ख़ → খ */
    case 0x095A: return 0x0997;                       /* ग़ → গ */
    case 0x095B: return 0x099C;                       /* ज़ → জ */
    case 0x095C: return 0x09DC;                       /* ड़ → ড় */
    case 0x095D: return 0x09DD;                       /* ढ़ → ঢ় */
    case 0x095E: return 0x09AB;                       /* फ़ → ফ */
    case 0x095F: return 0x09DF;                       /* य़ → য় */
    case 0x0964: case 0x0965: case 0x0950: return c;  /* । ॥ ॐ */
    }
    if (c >= 0x0900 && c <= 0x097F) {
        unsigned b = c + 0x80;
        /* বাংলায় ফাঁকা ঘর হলে যেমন আছে তেমন */
        if (b == 0x0984 || b == 0x098D || b == 0x098E || b == 0x0991 || b == 0x0992 || b == 0x09A9 ||
            b == 0x09B1 || (b >= 0x09B3 && b <= 0x09B5) || b == 0x09BA || b == 0x09BB || b == 0x09C5 ||
            b == 0x09C6 || b == 0x09C9 || b == 0x09CA || (b >= 0x09CF && b <= 0x09D6) || (b >= 0x09D8 && b <= 0x09DB) ||
            b == 0x09DE || b == 0x09E4 || b == 0x09E5 || b > 0x09FE)
            return c;
        return b;
    }
    return c;
}

/* buf-এ (n বাইট) যতটা সম্পূর্ণ UTF-8 আছে বদলে out-এ; অসম্পূর্ণ শেষাংশের বাইট সংখ্যা ফেরত (পরের বারে) */
static size_t convert_utf8(const unsigned char *buf, size_t n, char *out, size_t *outn, int *changed)
{
    size_t i = 0, o = 0;
    while (i < n) {
        unsigned char b = buf[i];
        if (b == 0xE0 && i + 2 < n && (buf[i + 1] == 0xA4 || buf[i + 1] == 0xA5)) {
            unsigned c = ((unsigned)(b & 0x0F) << 12) | ((unsigned)(buf[i + 1] & 0x3F) << 6) | (buf[i + 2] & 0x3F);
            unsigned d = deva_to_beng(c);
            if (d != c) *changed = 1;
            out[o++] = (char)(0xE0 | (d >> 12));
            out[o++] = (char)(0x80 | ((d >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (d & 0x3F));
            i += 3;
            continue;
        }
        if (b == 0xE0 && i + 2 >= n) break;           /* তিন বাইটের অক্ষর অর্ধেক এসেছে */
        out[o++] = (char)b;
        i++;
    }
    *outn = o;
    return n - i;
}

/* whisper-cli চালিয়ে তার লেখা (stdout) বাংলায় বদলে দেখানো */
static int run_bn(char **argv)
{
    int pfd[2], st;
    pid_t p;
    unsigned char buf[4096 + 4];
    char out[4096 + 4];
    size_t keep = 0;
    int changed = 0;
    if (pipe(pfd) < 0) return run(argv);
    p = fork();
    if (p < 0) { close(pfd[0]); close(pfd[1]); return -1; }
    if (p == 0) {
        dup2(pfd[1], 1);
        dup2(pfd[1], 2);                           /* 1.9.6-3: বার্তা আর লেখা একই ক্রমে (আগে মিশে যেত) */
        close(pfd[0]);
        close(pfd[1]);
        execv(argv[0], argv);
        _exit(127);
    }
    close(pfd[1]);
    for (;;) {
        ssize_t r = read(pfd[0], buf + keep, 4096 - keep);
        size_t on, left;
        if (r <= 0) break;
        left = convert_utf8(buf, keep + (size_t)r, out, &on, &changed);
        fwrite(out, 1, on, stdout);
        fflush(stdout);
        if (left) memmove(buf, buf + keep + (size_t)r - left, left);
        keep = left;
    }
    if (keep) { fwrite(buf, 1, keep, stdout); fflush(stdout); }
    close(pfd[0]);
    if (waitpid(p, &st, 0) < 0) return -1;
    if (changed) fprintf(stderr, "whisper: Hindi (Devanagari) letters were changed to Bangla letters\n");
    return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
}

/* whisper-cli-র লেখা ফাইল (.txt/.srt/.vtt) জায়গায় বাংলায় বদলানো */
static void convert_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    unsigned char *buf;
    char *out;
    long n;
    size_t on;
    int changed = 0;
    if (!f) return;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0 || n > 64L * 1024 * 1024) { fclose(f); return; }
    buf = malloc((size_t)n);
    out = malloc((size_t)n + 4);
    if (!buf || !out || fread(buf, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(buf); free(out); return; }
    fclose(f);
    convert_utf8(buf, (size_t)n, out, &on, &changed);   /* পুরো ফাইল — অসম্পূর্ণ শেষ বলে কিছু নেই */
    if (changed && (f = fopen(path, "wb"))) {
        fwrite(out, 1, on, f);
        fclose(f);
    }
    free(buf);
    free(out);
}

/* --prompt-file: প্রথম 1000 বাইট, নতুন লাইন ফাঁকা */
static int read_prompt_file(const char *path, char *out, size_t n)
{
    FILE *f = fopen(path, "rb");
    size_t r, i;
    if (!f) return -1;
    r = fread(out, 1, n - 1, f);
    fclose(f);
    out[r] = 0;
    for (i = 0; i < r; i++) if (out[i] == '\n' || out[i] == '\r') out[i] = ' ';
    return 0;
}

static void usage(void)
{
    printf("usage: whisper [-l LANG] [-m MODEL] [-t N] [--srt|--vtt|--txt] [--translate] [--plain] FILE...\n"
           "       whisper --models | --info      (help whisper)\n"
           "  -l LANG      bn, en, auto (default: auto - finds the language itself)\n"
           "  -m MODEL     tiny, base, small, turbo or a .bin file (default: small, base, tiny;\n"
           "               for -l bn turbo first)\n"
           "  -t N         threads (default: all CPU cores)\n"
           "  --srt --vtt --txt   also write FILE.srt / .vtt / .txt next to FILE\n"
           "  --translate  English text from any language\n"
           "  --plain      text only, no times\n"
           "  --progress   print 'progress = N%%' while it works\n"
           "  Bangla (-l bn): a Bangla sample sentence is given (prompt_bn= in ~/.config/whisper.conf,\n"
           "               --prompt-file FILE, --no-prompt), Hindi letters become Bangla (--keep-script),\n"
           "               and FILE.txt is always written (the terminal cannot show Bangla)\n"
           "  -- ARGS      pass ARGS to whisper-cli (whisper-cli --help)\n");
}

int main(int argc, char **argv)
{
    char model[512] = "", cli[300], tmp[64][128], thr[16], promptbuf[1024] = "";
    const char *lang = NULL, *mname = NULL, *threads = NULL;
    const char *files[64];
    char **extra = NULL;
    int nfiles = 0, nextra = 0, srt = 0, vtt = 0, txt = 0, tr = 0, plain = 0, prog = 0, i, rc = 0;
    int noprompt = 0, keepscript = 0, bn;
    const char *promptfile = NULL, *prompt = NULL;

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
        else if (!strcmp(a, "--prompt-file") && i + 1 < argc) promptfile = argv[++i];
        else if (!strcmp(a, "--no-prompt")) noprompt = 1;
        else if (!strcmp(a, "--keep-script")) keepscript = 1;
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

    if (mname ? !model_path(mname, model, sizeof(model))
              : !default_model(model, sizeof(model), !strcmp(lang ? lang : (conf_lang[0] ? conf_lang : "auto"), "bn"))) {
        if (mname) fprintf(stderr, "whisper: model '%s' not found\n", mname);
        list_models();
        return 1;
    }
    snprintf(cli, sizeof(cli), LIBEXEC "/whisper-cli-%s", cpu_avx2() ? "avx2" : "sse");
    if (!exists(cli)) snprintf(cli, sizeof(cli), LIBEXEC "/whisper-cli-sse");
    if (!lang) lang = conf_lang[0] ? conf_lang : "auto";
    if (!threads) threads = (conf_threads[0] && atoi(conf_threads) > 0) ? conf_threads : NULL;
    if (!threads) { snprintf(thr, sizeof(thr), "%d", ncpus()); threads = thr; }
    bn = !strcmp(lang, "bn");
    if (promptfile) {
        if (read_prompt_file(promptfile, promptbuf, sizeof(promptbuf)) < 0) {
            fprintf(stderr, "whisper: cannot read %s\n", promptfile);
            return 1;
        }
        prompt = promptbuf;
    } else if (bn && !noprompt) {
        prompt = conf_prompt_bn[0] ? conf_prompt_bn : default_prompt_bn;
    }
    if (bn && !tr) txt = 1;                        /* টার্মিনালে বাংলা দেখা যায় না — ফাইলে রাখা */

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
        if (prompt && prompt[0]) { av[k++] = "--prompt"; av[k++] = (char *)prompt; av[k++] = "--carry-initial-prompt"; }
        if (prog) av[k++] = "-pp";
        av[k++] = "-np";
        for (j = 0; j < nextra && k < 40 + 63; j++) av[k++] = extra[j];
        av[k] = NULL;
        if (nfiles > 1) printf("== %s ==\n", in);
        fflush(stdout);
        r = (bn && !keepscript) ? run_bn(av) : run(av);
        if (conv) unlink(tmp[i]);
        if (r == 0 && bn && !keepscript) {          /* লেখা ফাইলগুলোও বাংলা অক্ষরে */
            char fp[620];
            if (txt) { snprintf(fp, sizeof(fp), "%s.txt", base); convert_file(fp); }
            if (srt) { snprintf(fp, sizeof(fp), "%s.srt", base); convert_file(fp); }
            if (vtt) { snprintf(fp, sizeof(fp), "%s.vtt", base); convert_file(fp); }
        }
        if (r != 0) { fprintf(stderr, "whisper: %s failed (%d)\n", in, r); rc = 1; }
        else {
            if (srt) fprintf(stderr, "whisper: wrote %s.srt\n", base);
            if (vtt) fprintf(stderr, "whisper: wrote %s.vtt\n", base);
            if (txt) fprintf(stderr, "whisper: wrote %s.txt\n", base);
        }
    }
    return rc;
}
