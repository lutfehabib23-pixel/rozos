/*
  rozos-new — নতুন প্রোজেক্ট, VS Code-এর জন্য তৈরি (rozOS SDK, ধাপ ৩৭ঞ)। zlib লাইসেন্স।

    rozos-new mygame          ফোল্ডার mygame\: mygame.c (SDL3 + OpenGL শুরু) + .vscode\ (Ctrl+Shift+B,
                              IntelliSense) + README.txt; তারপর VS Code-এ খোলে (code থাকলে)
    rozos-new mytool --console   শুরুর ফাইল সাধারণ console প্রোগ্রাম (windows.h দিয়ে ফাইলের কাজ)
    rozos-new mygame --cpp    শুরুর ফাইল C++ (mygame.cpp)

  .vscode\tasks.json: "rozOS: build + run" (Ctrl+Shift+B) = rozos-build --all -o NAME --run;
  c_cpp_properties.json: দুটো রূপ — "rozOS" (rozOS-এ যা নেই তাতে লাল দাগ) আর "Windows"।
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#define SEP "\\"
#else
#include <unistd.h>
#define MKDIR(p) mkdir(p, 0755)
#define SEP "/"
#endif

static char kit[2048];     /* কিটের ফোল্ডার */
static char kitj[4200];    /* JSON-এর জন্য (\ → \\) */

static void find_kit(const char *argv0)
{
    char *p;
#ifdef _WIN32
    GetModuleFileNameA(NULL, kit, sizeof kit);
    (void)argv0;
#else
    ssize_t n = readlink("/proc/self/exe", kit, sizeof kit - 1);
    if (n > 0) kit[n] = 0; else snprintf(kit, sizeof kit, "%s", argv0);
#endif
    for (p = kit; *p; p++) if (*p == '/' || *p == '\\') *p = SEP[0];
    p = strrchr(kit, SEP[0]); if (p) *p = 0;     /* ...\bin\rozos-new.exe → ...\bin */
    p = strrchr(kit, SEP[0]); if (p) *p = 0;     /* → কিট */
    {
        size_t k = 0;
        for (p = kit; *p && k + 2 < sizeof kitj; p++) {
            if (*p == '\\' || *p == '"') kitj[k++] = '\\';
            kitj[k++] = *p;
        }
        kitj[k] = 0;
    }
}

/* টেমপ্লেট লেখা: @KIT@ → কিট (JSON-নিরাপদ), @NAME@ → নাম, @EXT@ → c/cpp */
static int write_tpl(const char *path, const char *tpl, const char *name, const char *ext)
{
    FILE *f = fopen(path, "wb");
    const char *t;
    if (!f) { printf("rozos-new: cannot write %s\n", path); return -1; }
    for (t = tpl; *t; t++) {
        if (!strncmp(t, "@KIT@", 5)) { fputs(kitj, f); t += 4; }
        else if (!strncmp(t, "@NAME@", 6)) { fputs(name, f); t += 5; }
        else if (!strncmp(t, "@EXT@", 5)) { fputs(ext, f); t += 4; }
#ifdef _WIN32
        else if (*t == '\n') fputs("\r\n", f);
#endif
        else fputc(*t, f);
    }
    return fclose(f);
}

/* ---------- টেমপ্লেট ---------- */
#ifdef _WIN32
static const char TASKS[] =
"{\n"
"    \"version\": \"2.0.0\",\n"
"    \"tasks\": [\n"
"        {\n"
"            \"label\": \"rozOS: build + run\",\n"
"            \"detail\": \"@NAME@.exe for Windows (then runs it) + @NAME@ for rozOS\",\n"
"            \"type\": \"process\",\n"
"            \"command\": \"@KIT@\\\\bin\\\\rozos-build.exe\",\n"
"            \"args\": [\"--all\", \"-o\", \"@NAME@\", \"--run\"],\n"
"            \"options\": { \"cwd\": \"${workspaceFolder}\" },\n"
"            \"group\": { \"kind\": \"build\", \"isDefault\": true },\n"
"            \"presentation\": { \"clear\": true, \"reveal\": \"always\" },\n"
"            \"problemMatcher\": { \"base\": \"$gcc\", \"fileLocation\": [\"autoDetect\", \"${workspaceFolder}\"] }\n"
"        },\n"
"        {\n"
"            \"label\": \"rozOS: build only\",\n"
"            \"type\": \"process\",\n"
"            \"command\": \"@KIT@\\\\bin\\\\rozos-build.exe\",\n"
"            \"args\": [\"--all\", \"-o\", \"@NAME@\"],\n"
"            \"options\": { \"cwd\": \"${workspaceFolder}\" },\n"
"            \"group\": \"build\",\n"
"            \"presentation\": { \"clear\": true },\n"
"            \"problemMatcher\": { \"base\": \"$gcc\", \"fileLocation\": [\"autoDetect\", \"${workspaceFolder}\"] }\n"
"        },\n"
"        {\n"
"            \"label\": \"rozOS: rozOS program only\",\n"
"            \"type\": \"process\",\n"
"            \"command\": \"@KIT@\\\\bin\\\\rozos-build.exe\",\n"
"            \"args\": [\"--all\", \"-o\", \"@NAME@\", \"--rozos-only\"],\n"
"            \"options\": { \"cwd\": \"${workspaceFolder}\" },\n"
"            \"group\": \"build\",\n"
"            \"presentation\": { \"clear\": true },\n"
"            \"problemMatcher\": { \"base\": \"$gcc\", \"fileLocation\": [\"autoDetect\", \"${workspaceFolder}\"] }\n"
"        }\n"
"    ]\n"
"}\n";

static const char PROPS[] =
"{\n"
"    \"configurations\": [\n"
"        {\n"
"            \"name\": \"rozOS\",\n"
"            \"compilerPath\": \"@KIT@\\\\bin\\\\x86_64-rozos-gcc.exe\",\n"
"            \"intelliSenseMode\": \"linux-gcc-x64\",\n"
"            \"includePath\": [\"${workspaceFolder}/**\"],\n"
"            \"cStandard\": \"gnu17\",\n"
"            \"cppStandard\": \"gnu++20\"\n"
"        },\n"
"        {\n"
"            \"name\": \"Windows\",\n"
"            \"compilerPath\": \"@KIT@\\\\windows\\\\w64devkit\\\\bin\\\\gcc.exe\",\n"
"            \"intelliSenseMode\": \"windows-gcc-x64\",\n"
"            \"includePath\": [\"${workspaceFolder}/**\", \"@KIT@\\\\windows\\\\SDL3\\\\include\"],\n"
"            \"cStandard\": \"gnu17\",\n"
"            \"cppStandard\": \"gnu++20\"\n"
"        }\n"
"    ],\n"
"    \"version\": 4\n"
"}\n";
#else
static const char TASKS[] =
"{\n"
"    \"version\": \"2.0.0\",\n"
"    \"tasks\": [\n"
"        {\n"
"            \"label\": \"rozOS: build\",\n"
"            \"detail\": \"@NAME@ for rozOS\",\n"
"            \"type\": \"process\",\n"
"            \"command\": \"@KIT@/bin/rozos-build\",\n"
"            \"args\": [\"--all\", \"-o\", \"@NAME@\"],\n"
"            \"options\": { \"cwd\": \"${workspaceFolder}\" },\n"
"            \"group\": { \"kind\": \"build\", \"isDefault\": true },\n"
"            \"presentation\": { \"clear\": true, \"reveal\": \"always\" },\n"
"            \"problemMatcher\": { \"base\": \"$gcc\", \"fileLocation\": [\"autoDetect\", \"${workspaceFolder}\"] }\n"
"        }\n"
"    ]\n"
"}\n";

static const char PROPS[] =
"{\n"
"    \"configurations\": [\n"
"        {\n"
"            \"name\": \"rozOS\",\n"
"            \"compilerPath\": \"@KIT@/bin/x86_64-rozos-gcc\",\n"
"            \"intelliSenseMode\": \"linux-gcc-x64\",\n"
"            \"includePath\": [\"${workspaceFolder}/**\"],\n"
"            \"cStandard\": \"gnu17\",\n"
"            \"cppStandard\": \"gnu++20\"\n"
"        }\n"
"    ],\n"
"    \"version\": 4\n"
"}\n";
#endif

static const char SETTINGS[] =
"{\n"
"    \"files.encoding\": \"utf8\",\n"
"    \"C_Cpp.default.configurationProvider\": \"\",\n"
"    \"files.exclude\": { \"**/*.exe\": true, \"**/*.o\": true }\n"
"}\n";

static const char EXTENSIONS[] =
"{\n"
"    \"recommendations\": [\"ms-vscode.cpptools\"]\n"
"}\n";

static const char GAME_C[] =
"/*\n"
"  @NAME@ - SDL3 + OpenGL 1.x. The same code runs on Windows (@NAME@.exe) and rozOS (@NAME@).\n"
"  VS Code: Ctrl+Shift+B builds both and starts the .exe.\n"
"\n"
"  Rules so that it also runs on rozOS:\n"
"    - window, keys, mouse, timing, sound: SDL3\n"
"    - drawing: OpenGL 1.x (glBegin/glEnd, glOrtho, glFrustum, textures) - no shaders\n"
"    - files, folders, time, threads, MessageBox: windows.h (on rozOS: rozwin32)\n"
"    - Windows-only code goes inside #ifdef _WIN32 ... #endif\n"
"*/\n"
"#include <SDL3/SDL.h>\n"
"#include <SDL3/SDL_opengl.h>\n"
"#include <stdio.h>\n"
"\n"
"int main(int argc, char **argv)\n"
"{\n"
"    SDL_Window *win;\n"
"    SDL_GLContext gl;\n"
"    int running = 1, w = 800, h = 600;\n"
"    float angle = 0.0f;\n"
"    Uint64 last;\n"
"\n"
"    (void)argc; (void)argv;\n"
"    if (!SDL_Init(SDL_INIT_VIDEO)) { printf(\"SDL_Init: %s\\n\", SDL_GetError()); return 1; }\n"
"    win = SDL_CreateWindow(\"@NAME@\", w, h, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);\n"
"    gl = win ? SDL_GL_CreateContext(win) : NULL;\n"
"    if (!gl) { printf(\"OpenGL: %s\\n\", SDL_GetError()); SDL_Quit(); return 1; }\n"
"    last = SDL_GetTicks();\n"
"\n"
"    while (running) {\n"
"        SDL_Event e;\n"
"        Uint64 now = SDL_GetTicks();\n"
"        float dt = (now - last) / 1000.0f;\n"
"        last = now;\n"
"\n"
"        while (SDL_PollEvent(&e)) {\n"
"            if (e.type == SDL_EVENT_QUIT) running = 0;\n"
"            if (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE) running = 0;\n"
"        }\n"
"        SDL_GetWindowSizeInPixels(win, &w, &h);\n"
"        angle += 90.0f * dt;                       /* 90 degrees per second */\n"
"\n"
"        glViewport(0, 0, w, h);\n"
"        glMatrixMode(GL_PROJECTION);\n"
"        glLoadIdentity();\n"
"        glOrtho(-w / 2.0, w / 2.0, -h / 2.0, h / 2.0, -1, 1);   /* (0,0) = middle, in pixels */\n"
"        glMatrixMode(GL_MODELVIEW);\n"
"        glLoadIdentity();\n"
"        glClearColor(0.08f, 0.09f, 0.13f, 1.0f);\n"
"        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);\n"
"\n"
"        glRotatef(angle, 0.0f, 0.0f, 1.0f);\n"
"        glBegin(GL_TRIANGLES);\n"
"        glColor3f(1.0f, 0.3f, 0.2f); glVertex2f(0.0f, 150.0f);\n"
"        glColor3f(0.2f, 0.9f, 0.3f); glVertex2f(-130.0f, -75.0f);\n"
"        glColor3f(0.2f, 0.4f, 1.0f); glVertex2f(130.0f, -75.0f);\n"
"        glEnd();\n"
"\n"
"        SDL_GL_SwapWindow(win);\n"
"    }\n"
"    SDL_GL_DestroyContext(gl);\n"
"    SDL_DestroyWindow(win);\n"
"    SDL_Quit();\n"
"    return 0;\n"
"}\n";

static const char TOOL_C[] =
"/*\n"
"  @NAME@ - a console tool. The same code runs on Windows (@NAME@.exe) and rozOS (@NAME@).\n"
"  VS Code: Ctrl+Shift+B builds both and starts the .exe.\n"
"  windows.h works on rozOS too (rozwin32): files, folders, time, threads, MessageBox.\n"
"*/\n"
"#include <windows.h>\n"
"#include <stdio.h>\n"
"\n"
"int main(int argc, char **argv)\n"
"{\n"
"    WIN32_FIND_DATAA fd;\n"
"    HANDLE h;\n"
"    int n = 0;\n"
"    const char *dir = argc > 1 ? argv[1] : \".\";\n"
"    char pattern[MAX_PATH];\n"
"    SYSTEMTIME st;\n"
"\n"
"    GetLocalTime(&st);\n"
"    printf(\"@NAME@ - %04u-%02u-%02u %02u:%02u\\n\", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);\n"
"    snprintf(pattern, sizeof pattern, \"%s\\\\*\", dir);\n"
"    h = FindFirstFileA(pattern, &fd);\n"
"    if (h == INVALID_HANDLE_VALUE) { printf(\"cannot read %s (error %u)\\n\", dir, (unsigned)GetLastError()); return 1; }\n"
"    do {\n"
"        if (fd.cFileName[0] == '.') continue;\n"
"        printf(\"  %s%s\\n\", fd.cFileName, (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? \"\\\\\" : \"\");\n"
"        n++;\n"
"    } while (FindNextFileA(h, &fd));\n"
"    FindClose(h);\n"
"    printf(\"%d names\\n\", n);\n"
"    return 0;\n"
"}\n";

static const char GAME_CPP[] =
"// @NAME@ - C++ with SDL3 + OpenGL 1.x. The same code runs on Windows (@NAME@.exe) and rozOS (@NAME@).\n"
"// VS Code: Ctrl+Shift+B builds both and starts the .exe.\n"
"#include <SDL3/SDL.h>\n"
"#include <SDL3/SDL_opengl.h>\n"
"#include <cstdio>\n"
"#include <vector>\n"
"\n"
"struct Dot { float x, y, vx, vy; };\n"
"\n"
"int main(int, char **)\n"
"{\n"
"    if (!SDL_Init(SDL_INIT_VIDEO)) { std::printf(\"SDL_Init: %s\\n\", SDL_GetError()); return 1; }\n"
"    SDL_Window *win = SDL_CreateWindow(\"@NAME@\", 800, 600, SDL_WINDOW_OPENGL);\n"
"    SDL_GLContext gl = win ? SDL_GL_CreateContext(win) : nullptr;\n"
"    if (!gl) { std::printf(\"OpenGL: %s\\n\", SDL_GetError()); SDL_Quit(); return 1; }\n"
"    std::vector<Dot> dots;\n"
"    for (int i = 0; i < 40; i++) dots.push_back({400.0f, 300.0f, (i % 9 - 4) * 40.0f, (i % 7 - 3) * 50.0f});\n"
"    Uint64 last = SDL_GetTicks();\n"
"    bool running = true;\n"
"    while (running) {\n"
"        SDL_Event e;\n"
"        while (SDL_PollEvent(&e))\n"
"            if (e.type == SDL_EVENT_QUIT || (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE)) running = false;\n"
"        Uint64 now = SDL_GetTicks();\n"
"        float dt = (now - last) / 1000.0f;\n"
"        last = now;\n"
"        for (auto &d : dots) {\n"
"            d.x += d.vx * dt; d.y += d.vy * dt;\n"
"            if (d.x < 0 || d.x > 800) d.vx = -d.vx;\n"
"            if (d.y < 0 || d.y > 600) d.vy = -d.vy;\n"
"        }\n"
"        glMatrixMode(GL_PROJECTION); glLoadIdentity(); glOrtho(0, 800, 600, 0, -1, 1);\n"
"        glMatrixMode(GL_MODELVIEW); glLoadIdentity();\n"
"        glClearColor(0.08f, 0.09f, 0.13f, 1.0f);\n"
"        glClear(GL_COLOR_BUFFER_BIT);\n"
"        glColor3f(1.0f, 0.8f, 0.2f);\n"
"        glBegin(GL_QUADS);\n"
"        for (const auto &d : dots) {\n"
"            glVertex2f(d.x - 5, d.y - 5); glVertex2f(d.x + 5, d.y - 5);\n"
"            glVertex2f(d.x + 5, d.y + 5); glVertex2f(d.x - 5, d.y + 5);\n"
"        }\n"
"        glEnd();\n"
"        SDL_GL_SwapWindow(win);\n"
"    }\n"
"    SDL_GL_DestroyContext(gl);\n"
"    SDL_DestroyWindow(win);\n"
"    SDL_Quit();\n"
"    return 0;\n"
"}\n";

static const char README[] =
"@NAME@ - a rozOS SDK project\n"
"\n"
"Open this folder in VS Code (File > Open Folder) and press Ctrl+Shift+B:\n"
"  @NAME@.exe  is built and started - test it on Windows\n"
"  @NAME@      is built for rozOS - copy it to a USB stick, on rozOS: /mnt/usb/@NAME@\n"
"Every .c/.cpp file in this folder is part of the program (rozos-build --all).\n"
"Terminal > Run Task... also has \"build only\" and \"rozOS program only\".\n"
"\n"
"IntelliSense: the box at the bottom right (\"rozOS\" / \"Windows\") picks which headers\n"
"VS Code checks against. \"rozOS\" underlines what rozOS does not have - keep it on\n"
"to be sure the program also builds for rozOS.\n";

int main(int argc, char **argv)
{
    const char *name = NULL, *body = GAME_C, *ext = "c";
    char path[4096], dir[2048];
    struct stat sb;
    int i;

    find_kit(argv[0]);
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--console")) body = TOOL_C;
        else if (!strcmp(argv[i], "--cpp")) { body = GAME_CPP; ext = "cpp"; }
        else if (argv[i][0] == '-') { name = NULL; break; }
        else name = argv[i];
    }
    if (!name || !*name || strpbrk(name, "\\/:*?\"<>| ")) {
        puts("usage: rozos-new NAME [--console | --cpp]\n"
             "  makes the folder NAME with NAME.c (SDL3 + OpenGL start), VS Code settings and a README,\n"
             "  then opens it in VS Code. --console: a console tool (windows.h); --cpp: C++.\n"
             "  NAME: letters, digits, - and _ (no spaces).");
        return 2;
    }
    snprintf(dir, sizeof dir, "%s", name);
    snprintf(path, sizeof path, "%s" SEP "%s.%s", dir, name, ext);
    if (stat(path, &sb) == 0) { printf("rozos-new: %s already exists - nothing changed\n", path); return 1; }
    MKDIR(dir);
    snprintf(path, sizeof path, "%s" SEP ".vscode", dir);
    MKDIR(path);

    snprintf(path, sizeof path, "%s" SEP "%s.%s", dir, name, ext);
    if (write_tpl(path, body, name, ext)) return 1;
    snprintf(path, sizeof path, "%s" SEP "README.txt", dir);
    write_tpl(path, README, name, ext);
    snprintf(path, sizeof path, "%s" SEP ".vscode" SEP "tasks.json", dir);
    write_tpl(path, TASKS, name, ext);
    snprintf(path, sizeof path, "%s" SEP ".vscode" SEP "c_cpp_properties.json", dir);
    write_tpl(path, PROPS, name, ext);
    snprintf(path, sizeof path, "%s" SEP ".vscode" SEP "settings.json", dir);
    write_tpl(path, SETTINGS, name, ext);
    snprintf(path, sizeof path, "%s" SEP ".vscode" SEP "extensions.json", dir);
    write_tpl(path, EXTENSIONS, name, ext);

    printf("rozos-new: made %s" SEP " (%s.%s, .vscode, README.txt)\n", dir, name, ext);
#ifdef _WIN32
    snprintf(path, sizeof path, "code \"%s\" \"%s\\%s.%s\" >nul 2>&1", dir, dir, name, ext);
#else
    snprintf(path, sizeof path, "code '%s' '%s/%s.%s' >/dev/null 2>&1", dir, dir, name, ext);
#endif
    if (system(path) != 0)
        printf("Open it in VS Code: File > Open Folder > %s  - then Ctrl+Shift+B\n", dir);
    else
        printf("Opened in VS Code - press Ctrl+Shift+B to build and run.\n");
    return 0;
}
