/*
  wintool — একই কোড Windows আর rozOS-এ চলে (rozwin32-এর উদাহরণ, ধাপ ৩৭ঞ)। zlib লাইসেন্স।
  একটা ফোল্ডারের (ভেতরের ফোল্ডারসহ) ফাইল গোনে, সবচেয়ে বড় ৫টা দেখায়, report.txt লেখে।

    rozOS:    gcc wintool.c -lrozwin32 -o wintool        ./wintool FOLDER
    Windows:  gcc wintool.c -o wintool.exe              wintool.exe FOLDER
    দুটো একসাথে (SDK): rozos-build wintool.c
*/
#include <windows.h>
#include <stdio.h>
#include <string.h>

struct big { char name[MAX_PATH * 2]; ULONGLONG size; };
static struct big top[5];
static ULONGLONG total_size;
static DWORD files, folders;

static void remember(const char *path, ULONGLONG size)
{
    int i, j;
    for (i = 0; i < 5; i++) {
        if (size > top[i].size) {
            for (j = 4; j > i; j--) top[j] = top[j - 1];
            snprintf(top[i].name, sizeof top[i].name, "%s", path);
            top[i].size = size;
            return;
        }
    }
}

static void walk(const char *dir, int depth)
{
    char pattern[MAX_PATH * 2];
    WIN32_FIND_DATAA fd;
    HANDLE h;
    snprintf(pattern, sizeof pattern, "%s\\*", dir);
    h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        char path[MAX_PATH * 2];
        if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
        snprintf(path, sizeof path, "%s\\%s", dir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            folders++;
            if (depth < 32) walk(path, depth + 1);
        } else {
            ULONGLONG sz = ((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
            files++;
            total_size += sz;
            remember(path, sz);
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    char report[4096], line[MAX_PATH * 3];
    LARGE_INTEGER t0, t1, freq;
    HANDLE out;
    DWORD written;
    SYSTEMTIME st;
    int i;

    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    walk(dir, 0);
    QueryPerformanceCounter(&t1);
    GetLocalTime(&st);

    snprintf(report, sizeof report, "wintool report %04u-%02u-%02u %02u:%02u\nFolder: %s\n"
             "%u files in %u folders, %.1f MB, counted in %.0f ms\n\nBiggest files:\n",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, dir, (unsigned)files, (unsigned)folders,
             total_size / 1048576.0, (t1.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart);
    for (i = 0; i < 5 && top[i].size; i++) {
        snprintf(line, sizeof line, "  %10.1f KB  %s\n", top[i].size / 1024.0, top[i].name);
        strncat(report, line, sizeof report - strlen(report) - 1);
    }
    fputs(report, stdout);

    out = CreateFileA("report.txt", GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (out == INVALID_HANDLE_VALUE) {
        printf("could not write report.txt (error %u)\n", (unsigned)GetLastError());
        return 1;
    }
    WriteFile(out, report, (DWORD)strlen(report), &written, NULL);
    CloseHandle(out);
    printf("saved report.txt (%u bytes)\n", (unsigned)written);
    if (argc > 2 && !strcmp(argv[2], "--box"))
        MessageBoxA(NULL, report, "wintool", MB_OK | MB_ICONINFORMATION);
    return 0;
}
