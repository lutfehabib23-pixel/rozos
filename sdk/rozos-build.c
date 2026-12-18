/*
  rozos-build — এক কমান্ডে Windows-এর .exe আর rozOS-এর প্রোগ্রাম (rozOS SDK, ধাপ ৩৭ঞ)। zlib লাইসেন্স।

    rozos-build game.c                    game.exe (Windows) + game (rozOS)
    rozos-build -o mygame a.c b.c -O2     নাম বলে দেওয়া, বাড়তি ফ্ল্যাগ দুই দিকেই যায়
    rozos-build game.c --run              বানিয়ে game.exe চালায়
    rozos-build game.c --rozos-only       শুধু rozOS-এর জন্য (--win-only: শুধু Windows)
    rozos-build game.c --gui              Windows-এ কালো console জানালা ছাড়া (-mwindows)
    rozos-build --all                     এই ফোল্ডারের সব .c/.cpp (নাম = ফোল্ডারের নাম) — VS Code-এর কাজে

  সোর্স পড়ে নিজেই লাইব্রেরি বেছে নেয়: SDL3 (SDL3/SDL.h), OpenGL (SDL_opengl.h, GL/gl.h, gl…),
  win32 (windows.h → rozOS-এ -lrozwin32), librozgfx/librozui (শুধু rozOS)। OpenGL-এর এমন ফাংশন
  পেলে সতর্ক করে যা rozOS-এর TinyGL-এ নেই (Windows-এ চলবে, rozOS-এ নয়)।
  Windows-এর অংশ কিটের windows\w64devkit (MinGW-w64 GCC) আর windows\SDL3 দিয়ে।
  Linux/WSL-এর কিটে শুধু rozOS-এর অংশ (সেখানে Windows-এর কম্পাইলার নেই)।
*/
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <windows.h>
#include <process.h>
#include <direct.h>
#define EXE ".exe"
#define SEP '\\'
#else
#include <dirent.h>
#include <sys/wait.h>
#include <unistd.h>
#define EXE ""
#define SEP '/'
#endif

#include "rozos_gl_names.h"   /* static const char *const rozos_gl_names[] — TinyGL-এর সব gl/glu নাম (বিল্ডে তৈরি) */

#define MAXA 512
static char kit[2048];

/* ---------- ছোট সাহায্যকারী ---------- */
static int exists(const char *p) { struct stat sb; return stat(p, &sb) == 0; }

static char *join(const char *a, const char *b)
{
    size_t n = strlen(a) + strlen(b) + 2;
    char *r = (char *)malloc(n);
    snprintf(r, n, "%s%c%s", a, SEP, b);
    return r;
}

static void find_kit(const char *argv0)
{
    char *p;
#ifdef _WIN32
    GetModuleFileNameA(NULL, kit, sizeof kit);
    (void)argv0;
#else
    ssize_t n = readlink("/proc/self/exe", kit, sizeof kit - 1);
    if (n > 0) kit[n] = 0;
    else snprintf(kit, sizeof kit, "%s", argv0);
#endif
    for (p = kit; *p; p++) if (*p == '/' || *p == '\\') *p = SEP;
    /* kit\bin\rozos-build.exe → kit */
    p = strrchr(kit, SEP); if (p) *p = 0; else snprintf(kit, sizeof kit, ".");
    p = strrchr(kit, SEP); if (p) *p = 0;
}

/* একটা প্রোগ্রাম চালানো; ফেরত তার exit কোড */
static int run(char **argv)
{
    int i;
    printf(">");
    for (i = 0; argv[i]; i++) printf(" %s", argv[i]);
    printf("\n");
    fflush(stdout);
#ifdef _WIN32
    {
        /* cmd.exe ছাড়া সরাসরি — প্রতিটা অংশ উদ্ধৃতিতে (ফাঁকা জায়গাওয়ালা পথ) */
        static char line[32768];
        STARTUPINFOA si;
        PROCESS_INFORMATION pi;
        DWORD code = 1;
        size_t k = 0;
        for (i = 0; argv[i]; i++) {
            const char *s = argv[i];
            int q = strchr(s, ' ') != NULL || strchr(s, '\t') != NULL || !*s;
            if (k + strlen(s) * 2 + 4 >= sizeof line) break;
            if (i) line[k++] = ' ';
            if (q) line[k++] = '"';
            for (; *s; s++) { if (*s == '"') line[k++] = '\\'; line[k++] = *s; }
            if (q) line[k++] = '"';
        }
        line[k] = 0;
        memset(&si, 0, sizeof si);
        si.cb = sizeof si;
        if (!CreateProcessA(NULL, line, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
            fprintf(stderr, "rozos-build: could not start %s (error %lu)\n", argv[0], (unsigned long)GetLastError());
            return 127;
        }
        WaitForSingleObject(pi.hProcess, INFINITE);
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        return (int)code;
    }
#else
    {
        pid_t pid = fork();
        int st;
        if (pid == 0) { execv(argv[0], argv); execvp(argv[0], argv); perror(argv[0]); _exit(127); }
        if (pid < 0 || waitpid(pid, &st, 0) < 0) return 127;
        return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
    }
#endif
}

static int copy_file(const char *from, const char *to)
{
    FILE *a = fopen(from, "rb"), *b;
    char buf[65536];
    size_t n;
    if (!a) return -1;
    b = fopen(to, "wb");
    if (!b) { fclose(a); return -1; }
    while ((n = fread(buf, 1, sizeof buf, a)) > 0) fwrite(buf, 1, n, b);
    fclose(a);
    return fclose(b);
}

/* ---------- সোর্স পড়ে কী লাগবে ---------- */
static int use_sdl3, use_sdl2, use_gl, use_glu, use_win32, use_rozgfx, use_rozui, use_cpp;
static char *unknown_gl[64];
static int n_unknown;

static int gl_known(const char *name)
{
    int i;
    for (i = 0; rozos_gl_names[i]; i++) if (!strcmp(rozos_gl_names[i], name)) return 1;
    return 0;
}

static void scan(const char *path)
{
    FILE *f = fopen(path, "rb");
    char *src;
    long n, i;
    if (!f) return;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    src = (char *)malloc((size_t)n + 1);
    if (!src) { fclose(f); return; }
    n = (long)fread(src, 1, (size_t)n, f);
    src[n] = 0;
    fclose(f);
    if (strstr(src, "SDL3/SDL")) use_sdl3 = 1;
    if (strstr(src, "<SDL.h>") || strstr(src, "\"SDL.h\"") || strstr(src, "SDL2/SDL")) use_sdl2 = 1;
    if (strstr(src, "SDL_opengl.h") || strstr(src, "GL/gl.h")) use_gl = 1;
    if (strstr(src, "GL/glu.h")) use_glu = 1;
    if (strstr(src, "windows.h") || strstr(src, "Windows.h")) use_win32 = 1;
    if (strstr(src, "rozgfx.h")) use_rozgfx = 1;
    if (strstr(src, "rozui.h")) use_rozgfx = use_rozui = 1;
    /* gl…/glu… নাম (শব্দের শুরুতে, তারপর বড় হাতের অক্ষর) */
    for (i = 0; i + 3 < n; i++) {
        char name[64];
        int k = 0;
        if (src[i] != 'g' || src[i + 1] != 'l' || (i > 0 && (isalnum((unsigned char)src[i - 1]) || src[i - 1] == '_'))) continue;
        if (!(isupper((unsigned char)src[i + 2]) || (src[i + 2] == 'u' && isupper((unsigned char)src[i + 3])))) continue;
        while (i + k < n && k < 63 && (isalnum((unsigned char)src[i + k]) || src[i + k] == '_')) { name[k] = src[i + k]; k++; }
        name[k] = 0;
        use_gl = 1;
        if (!strncmp(name, "glu", 3) && isupper((unsigned char)name[3])) use_glu = 1;
        if (!gl_known(name) && n_unknown < 64) {
            int j, dup = 0;
            for (j = 0; j < n_unknown; j++) if (!strcmp(unknown_gl[j], name)) dup = 1;
            if (!dup) unknown_gl[n_unknown++] = strdup(name);
        }
        i += k;
    }
    free(src);
}

static int is_source(const char *a)
{
    const char *e = strrchr(a, '.');
    if (!e || a[0] == '-') return 0;
    if (!strcmp(e, ".cpp") || !strcmp(e, ".cc") || !strcmp(e, ".cxx") || !strcmp(e, ".C")) { use_cpp = 1; return 1; }
    return !strcmp(e, ".c");
}

/* --all: এই ফোল্ডারের সোর্স ফাইল (নামের ক্রমে) */
static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static int add_folder_sources(char **srcs, int ns, int max)
{
    int start = ns;
#ifdef _WIN32
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA("*", &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && ns < max && is_source(fd.cFileName))
                srcs[ns++] = strdup(fd.cFileName);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
#else
    DIR *d = opendir(".");
    struct dirent *de;
    if (d) {
        while ((de = readdir(d)) != NULL) {
            struct stat sb;
            if (ns < max && stat(de->d_name, &sb) == 0 && S_ISREG(sb.st_mode) && is_source(de->d_name))
                srcs[ns++] = strdup(de->d_name);
        }
        closedir(d);
    }
#endif
    qsort(srcs + start, (size_t)(ns - start), sizeof *srcs, cmp_str);
    return ns;
}

static void folder_name(char *out, size_t n)
{
    char cwd[2048], *b, *s;
#ifdef _WIN32
    if (!_getcwd(cwd, sizeof cwd)) snprintf(cwd, sizeof cwd, "program");
#else
    if (!getcwd(cwd, sizeof cwd)) snprintf(cwd, sizeof cwd, "program");
#endif
    for (b = s = cwd; *s; s++) if ((*s == '/' || *s == '\\') && s[1]) b = s + 1;
    snprintf(out, n, "%s", b);
    s = out + strlen(out);
    while (s > out && (s[-1] == '/' || s[-1] == '\\')) *--s = 0;
    if (!out[0]) snprintf(out, n, "program");
}

static void usage(void)
{
    puts("usage: rozos-build [options] file.c [more.c ...] [compiler flags]\n"
         "  -o NAME        output name (default: the first file's name)\n"
         "  --rozos-only   only the rozOS program\n"
         "  --win-only     only the Windows .exe\n"
         "  --gui          Windows: no console window (-mwindows)\n"
         "  --run          run the .exe after building (Windows)\n"
         "  --all          every .c/.cpp in this folder (name: the folder's name)\n"
         "Libraries are picked from the #includes: SDL3, OpenGL, windows.h (rozwin32), rozgfx/rozui.\n"
         "Other flags (-O2, -I, -D, -l...) go to both compilers.");
}

int main(int argc, char **argv)
{
    char *srcs[MAXA], *flags[MAXA], *cmd[MAXA * 2 + 64];
    int ns = 0, nf = 0, i, want_win = 1, want_roz = 1, gui = 0, runit = 0, all = 0, rc_win = -1, rc_roz = -1;
    char out[1024] = "", outexe[1100];
    char *wingcc, *rozgcc, *sdl;

    find_kit(argv[0]);
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-h") || !strcmp(a, "--help")) { usage(); return 0; }
        else if (!strcmp(a, "-o") && i + 1 < argc) snprintf(out, sizeof out, "%s", argv[++i]);
        else if (!strcmp(a, "--rozos-only")) want_win = 0;
        else if (!strcmp(a, "--win-only")) want_roz = 0;
        else if (!strcmp(a, "--gui")) gui = 1;
        else if (!strcmp(a, "--run")) runit = 1;
        else if (!strcmp(a, "--all")) all = 1;
        else if (is_source(a) && ns < MAXA) srcs[ns++] = argv[i];
        else if (nf < MAXA) flags[nf++] = argv[i];
    }
    if (all) ns = add_folder_sources(srcs, ns, MAXA);
    if (!ns) {
        if (all) { printf("rozos-build: no .c or .cpp file in this folder\n"); return 2; }
        usage();
        return 2;
    }
    if (!out[0] && all) folder_name(out, sizeof out);
    if (!out[0]) {
        const char *b = srcs[0], *s;
        char *dot;
        for (s = b; *s; s++) if (*s == '/' || *s == '\\') b = s + 1;
        snprintf(out, sizeof out, "%s", b);
        dot = strrchr(out, '.');
        if (dot) *dot = 0;
    } else {
        size_t l = strlen(out);
        if (l > 4 && !strcmp(out + l - 4, ".exe")) out[l - 4] = 0;
    }
    snprintf(outexe, sizeof outexe, "%s.exe", out);
    for (i = 0; i < ns; i++) scan(srcs[i]);

#ifndef _WIN32
    if (want_win) { want_win = 0; printf("rozos-build: the Windows .exe is made by the Windows kit only - building for rozOS\n"); }
#endif
    printf("rozos-build: %s%s%s%s%s%s\n", use_cpp ? "C++" : "C", use_sdl3 ? " + SDL3" : "", use_sdl2 ? " + SDL2" : "",
           use_gl ? " + OpenGL" : "", use_win32 ? " + win32" : "", use_rozgfx ? " + rozgfx" : "");
    if (use_gl && n_unknown) {
        printf("rozos-build: WARNING - not in rozOS's OpenGL (TinyGL, OpenGL 1.x):");
        for (i = 0; i < n_unknown; i++) printf(" %s", unknown_gl[i]);
        printf("\n             they work on Windows, but the rozOS program will not link (help opengl)\n");
    }

    /* ---------- Windows ---------- */
    if (want_win) {
        int k = 0;
        wingcc = join(kit, use_cpp ? "windows\\w64devkit\\bin\\g++.exe" : "windows\\w64devkit\\bin\\gcc.exe");
        sdl = join(kit, "windows\\SDL3");
        if (use_rozgfx || use_rozui) {
            printf("rozos-build: rozgfx/rozui exist only on rozOS - skipping the Windows .exe\n");
        } else if (use_sdl2) {
            printf("rozos-build: SDL2 for Windows is not in the kit - use SDL3 (skipping the .exe)\n");
        } else if (!exists(wingcc)) {
            printf("rozos-build: %s is missing - skipping the .exe\n", wingcc);
        } else {
            static char incl[2200], libd[2200];
            cmd[k++] = wingcc;
            for (i = 0; i < ns; i++) cmd[k++] = srcs[i];
            cmd[k++] = "-o";
            cmd[k++] = outexe;
            if (use_sdl3) {
                snprintf(incl, sizeof incl, "-I%s\\include", sdl);
                snprintf(libd, sizeof libd, "-L%s\\lib", sdl);
                cmd[k++] = incl;
            }
            for (i = 0; i < nf; i++) cmd[k++] = flags[i];
            if (use_sdl3) { cmd[k++] = libd; cmd[k++] = "-lSDL3"; }
            if (use_glu) cmd[k++] = "-lglu32";
            if (use_gl) cmd[k++] = "-lopengl32";
            if (gui) cmd[k++] = "-mwindows";
            cmd[k] = NULL;
            rc_win = run(cmd);
            if (rc_win == 0 && use_sdl3) {   /* SDL3.dll প্রোগ্রামের পাশে */
                char *dll = join(sdl, "bin\\SDL3.dll"), dst[1200];
                const char *s = strrchr(outexe, '\\') ? strrchr(outexe, '\\') : strrchr(outexe, '/');
                if (s) snprintf(dst, sizeof dst, "%.*sSDL3.dll", (int)(s - outexe + 1), outexe);
                else snprintf(dst, sizeof dst, "SDL3.dll");
                if (!exists(dst) && copy_file(dll, dst) != 0) printf("rozos-build: could not copy SDL3.dll next to %s\n", outexe);
            }
        }
    }

    /* ---------- rozOS ---------- */
    if (want_roz) {
        int k = 0;
        {
            char p[2300];
            snprintf(p, sizeof p, "%s%cbin%cx86_64-rozos-%s%s", kit, SEP, SEP, use_cpp ? "g++" : "gcc", EXE);
            rozgcc = strdup(p);
        }
        cmd[k++] = rozgcc;
        for (i = 0; i < ns; i++) cmd[k++] = srcs[i];
        cmd[k++] = "-o";
        cmd[k++] = out;
        for (i = 0; i < nf; i++) cmd[k++] = flags[i];
        if (use_sdl3) cmd[k++] = "-lSDL3";
        if (use_sdl2) { cmd[k++] = "-lSDL2"; }
        if (use_gl) cmd[k++] = "-lGL";
        if (use_win32) cmd[k++] = "-lrozwin32";
        if (use_rozui) cmd[k++] = "-lrozui";
        if (use_sdl3 || use_sdl2 || use_rozgfx) cmd[k++] = "-lrozgfx";
        cmd[k++] = "-lm";
        cmd[k] = NULL;
        rc_roz = run(cmd);
    }

    printf("\n");
    if (rc_win >= 0) printf("  Windows: %s  %s\n", outexe, rc_win == 0 ? "OK" : "FAILED");
    if (rc_roz >= 0) printf("  rozOS:   %s  %s%s\n", out, rc_roz == 0 ? "OK" : "FAILED",
                            rc_roz == 0 ? "  (copy it to rozOS, e.g. on a USB stick: /mnt/usb/...)" : "");
    if (runit && rc_win == 0) {
        char *r[2];
        r[0] = outexe;
        r[1] = NULL;
        printf("\n");
        run(r);
    }
    return (rc_win > 0 || rc_roz > 0) ? 1 : 0;
}
