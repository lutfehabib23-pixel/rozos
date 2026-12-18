/*
  rozOS — rozwin32-এর পরীক্ষা (ধাপ ৩৭ঞ)। Windows-এ (mingw) আর rozOS-এ একই ফল দেওয়ার কথা।
    rozOS:    gcc w32test.c -lrozwin32 -lpthread -o w32test && ./w32test
    Windows:  gcc w32test.c -o w32test.exe && w32test.exe
  শেষ লাইন: "w32test: N passed, 0 failed"
*/
#define UNICODE
#include <windows.h>
#include <stdio.h>
#include <string.h>

static int pass, fail;
#define CHECK(c, what) do { if (c) pass++; else { fail++; printf("FAIL: %s (line %d, GetLastError %u)\n", what, __LINE__, (unsigned)GetLastError()); } } while (0)

static LONG counter;
static CRITICAL_SECTION cs;
static int plain;

static DWORD WINAPI worker(LPVOID p)
{
    int i;
    for (i = 0; i < 10000; i++) {
        InterlockedIncrement(&counter);
        EnterCriticalSection(&cs);
        plain++;
        LeaveCriticalSection(&cs);
    }
    return (DWORD)(INT_PTR)p;
}

static HANDLE ev;
static DWORD WINAPI waiter(LPVOID p)
{
    (void)p;
    return WaitForSingleObject(ev, 5000) == WAIT_OBJECT_0 ? 7 : 8;
}

int main(int argc, char **argv)
{
    HANDLE h, th[4];
    DWORD n, code;
    char buf[256];
    WCHAR wbuf[MAX_PATH];
    LARGE_INTEGER li, f1, f2;
    WIN32_FIND_DATAA fd;
    WIN32_FIND_DATAW fdw;
    int i, found;
    SYSTEMTIME st;
    FILETIME ft;
    ULONGLONG t0;

    /* ---- ফোল্ডার ---- */
    DeleteFileA("w32t_dir\\a.txt");
    DeleteFileA("w32t_dir\\b.txt");
    DeleteFileW(L"w32t_dir\\\x09AC\x09BE\x0982\x09B2\x09BE.txt");   /* বাংলা.txt */
    RemoveDirectoryA("w32t_dir");
    CHECK(CreateDirectoryA("w32t_dir", NULL), "CreateDirectoryA");
    CHECK(!CreateDirectoryA("w32t_dir", NULL) && GetLastError() == ERROR_ALREADY_EXISTS, "CreateDirectory twice -> ALREADY_EXISTS");
    CHECK(GetFileAttributesA("w32t_dir") & FILE_ATTRIBUTE_DIRECTORY, "GetFileAttributes(dir)");

    /* ---- ফাইল লেখা/পড়া ---- */
    h = CreateFileA("w32t_dir\\a.txt", GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    CHECK(h != INVALID_HANDLE_VALUE, "CreateFileA CREATE_NEW");
    CHECK(WriteFile(h, "hello rozOS\n", 12, &n, NULL) && n == 12, "WriteFile");
    CHECK(CloseHandle(h), "CloseHandle(file)");
    h = CreateFileA("w32t_dir\\a.txt", GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    CHECK(h == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_EXISTS, "CREATE_NEW on existing -> FILE_EXISTS");
    h = CreateFileA("w32t_dir/a.txt", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    CHECK(h != INVALID_HANDLE_VALUE, "CreateFileA OPEN_EXISTING (forward slash)");
    CHECK(GetFileSize(h, NULL) == 12, "GetFileSize");
    CHECK(GetFileSizeEx(h, &li) && li.QuadPart == 12, "GetFileSizeEx");
    memset(buf, 0, sizeof buf);
    CHECK(ReadFile(h, buf, sizeof buf, &n, NULL) && n == 12 && strcmp(buf, "hello rozOS\n") == 0, "ReadFile");
    CHECK(ReadFile(h, buf, 10, &n, NULL) && n == 0, "ReadFile at EOF -> TRUE, 0 bytes");
    CHECK(SetFilePointer(h, 6, NULL, FILE_BEGIN) == 6, "SetFilePointer");
    CHECK(SetEndOfFile(h) && GetFileSize(h, NULL) == 6, "SetEndOfFile");
    li.QuadPart = 0;
    CHECK(SetFilePointerEx(h, li, &f1, FILE_END) && f1.QuadPart == 6, "SetFilePointerEx FILE_END");
    CHECK(GetFileTime(h, NULL, NULL, &ft) && ft.dwHighDateTime > 0, "GetFileTime");
    CHECK(FlushFileBuffers(h), "FlushFileBuffers");
    CloseHandle(h);
    h = CreateFileA("w32t_dir\\nope.txt", GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
    CHECK(h == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_NOT_FOUND, "missing file -> FILE_NOT_FOUND");
    h = CreateFileA("w32t_dir\\a.txt", FILE_APPEND_DATA, 0, NULL, OPEN_ALWAYS, 0, NULL);
    CHECK(h != INVALID_HANDLE_VALUE && GetLastError() == ERROR_ALREADY_EXISTS, "OPEN_ALWAYS existing -> ALREADY_EXISTS");
    CHECK(WriteFile(h, "XY", 2, &n, NULL), "append");
    CloseHandle(h);
    CHECK(CopyFileA("w32t_dir\\a.txt", "w32t_dir\\b.txt", TRUE), "CopyFileA");
    CHECK(!CopyFileA("w32t_dir\\a.txt", "w32t_dir\\b.txt", TRUE) && GetLastError() == ERROR_FILE_EXISTS, "CopyFile fail_if_exists");
    h = CreateFileA("w32t_dir\\b.txt", GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
    memset(buf, 0, sizeof buf);
    ReadFile(h, buf, sizeof buf, &n, NULL);
    CloseHandle(h);
    CHECK(n == 8 && memcmp(buf, "hello XY", 8) == 0, "copied content (truncate + append)");

    /* ---- W: বাংলা নামের ফাইল ---- */
    h = CreateFileW(L"w32t_dir\\\x09AC\x09BE\x0982\x09B2\x09BE.txt", GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    CHECK(h != INVALID_HANDLE_VALUE, "CreateFileW (Bengali name)");
    WriteFile(h, "bn", 2, &n, NULL);
    CloseHandle(h);
    CHECK(GetFileAttributesW(L"w32t_dir\\\x09AC\x09BE\x0982\x09B2\x09BE.txt") != INVALID_FILE_ATTRIBUTES, "GetFileAttributesW");

    /* ---- FindFirstFile ---- */
    found = 0;
    h = FindFirstFileA("w32t_dir\\*.txt", &fd);
    CHECK(h != INVALID_HANDLE_VALUE, "FindFirstFileA");
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!strcmp(fd.cFileName, "a.txt") && fd.nFileSizeLow == 8) found |= 1;
            if (!strcmp(fd.cFileName, "b.txt")) found |= 2;
        } while (FindNextFileA(h, &fd));
        CHECK(GetLastError() == ERROR_NO_MORE_FILES, "FindNextFile end -> NO_MORE_FILES");
        FindClose(h);
    }
    CHECK(found == 3, "found a.txt and b.txt");
    found = 0;
    h = FindFirstFileW(L"w32t_dir\\*", &fdw);
    if (h != INVALID_HANDLE_VALUE) {
        do { if (!wcscmp(fdw.cFileName, L"\x09AC\x09BE\x0982\x09B2\x09BE.txt")) found = 1; } while (FindNextFileW(h, &fdw));
        FindClose(h);
    }
    CHECK(found, "FindFirstFileW finds the Bengali name");
    CHECK(FindFirstFileA("w32t_dir\\*.zzz", &fd) == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_NOT_FOUND, "no match -> FILE_NOT_FOUND");

    /* ---- নাম বদল, মোছা ---- */
    CHECK(MoveFileA("w32t_dir\\b.txt", "w32t_dir\\c.txt"), "MoveFileA");
    CHECK(GetFileAttributesA("w32t_dir\\b.txt") == INVALID_FILE_ATTRIBUTES, "old name gone");
    CHECK(!RemoveDirectoryA("w32t_dir") && GetLastError() == ERROR_DIR_NOT_EMPTY, "RemoveDirectory non-empty");
    CHECK(DeleteFileA("w32t_dir\\a.txt") && DeleteFileA("w32t_dir\\c.txt"), "DeleteFileA");
    CHECK(DeleteFileW(L"w32t_dir\\\x09AC\x09BE\x0982\x09B2\x09BE.txt"), "DeleteFileW");
    CHECK(RemoveDirectoryA("w32t_dir"), "RemoveDirectoryA");

    /* ---- ফোল্ডার, পথ ---- */
    n = GetCurrentDirectoryA(sizeof buf, buf);
    CHECK(n > 0 && n < sizeof buf, "GetCurrentDirectoryA");
    n = GetCurrentDirectoryW(MAX_PATH, wbuf);
    CHECK(n > 0 && n < MAX_PATH, "GetCurrentDirectoryW");
    n = GetModuleFileNameA(NULL, buf, sizeof buf);
    {
        const char *me = argv[0], *s;   /* প্রোগ্রামের নিজের নাম (যে নামেই বানানো হোক) */
        char base[64];
        for (s = me; *s; s++) if (*s == '/' || *s == '\\') me = s + 1;
        snprintf(base, sizeof base, "%s", me);
        if (strlen(base) > 4 && !strcmp(base + strlen(base) - 4, ".exe")) base[strlen(base) - 4] = 0;
        CHECK(argc >= 1 && n > 0 && strstr(buf, base) != NULL, "GetModuleFileNameA");
    }
    n = GetTempPathA(sizeof buf, buf);
    CHECK(n > 0 && (buf[n - 1] == '\\' || buf[n - 1] == '/'), "GetTempPathA ends with a slash");
    CHECK(GetCurrentDirectoryA(2, buf) > 2, "GetCurrentDirectory too small -> needed size");

    /* ---- সময় ---- */
    t0 = GetTickCount64();
    QueryPerformanceFrequency(&f1);
    QueryPerformanceCounter(&f2);
    Sleep(120);
    QueryPerformanceCounter(&li);
    n = (DWORD)(GetTickCount64() - t0);
    CHECK(n >= 100 && n < 1000, "Sleep(120) + GetTickCount64");
    CHECK(f1.QuadPart > 0 && (li.QuadPart - f2.QuadPart) * 1000 / f1.QuadPart >= 100, "QueryPerformanceCounter");
    GetLocalTime(&st);
    CHECK(st.wYear >= 2024 && st.wMonth >= 1 && st.wMonth <= 12, "GetLocalTime");
    GetSystemTimeAsFileTime(&ft);
    CHECK(FileTimeToSystemTime(&ft, &st) && st.wYear >= 2024, "FileTimeToSystemTime");
    {
        SYSTEMTIME s2 = { 2000, 1, 0, 1, 0, 0, 0, 0 };
        FILETIME f;
        CHECK(SystemTimeToFileTime(&s2, &f) &&
              (((ULONGLONG)f.dwHighDateTime << 32) | f.dwLowDateTime) == 125911584000000000ull, "SystemTimeToFileTime 2000-01-01");
    }

    /* ---- থ্রেড, লক, Interlocked ---- */
    InitializeCriticalSection(&cs);
    for (i = 0; i < 4; i++) th[i] = CreateThread(NULL, 0, worker, (LPVOID)(INT_PTR)(40 + i), 0, NULL);
    for (i = 0; i < 4; i++) CHECK(th[i] != NULL, "CreateThread");
    CHECK(WaitForMultipleObjects(4, th, TRUE, 10000) == WAIT_OBJECT_0, "WaitForMultipleObjects(all)");
    for (i = 0; i < 4; i++) {
        CHECK(GetExitCodeThread(th[i], &code) && code == (DWORD)(40 + i), "GetExitCodeThread");
        CloseHandle(th[i]);
    }
    CHECK(counter == 40000, "InterlockedIncrement x 40000");
    CHECK(plain == 40000, "CRITICAL_SECTION x 40000");
    EnterCriticalSection(&cs);
    CHECK(TryEnterCriticalSection(&cs), "CRITICAL_SECTION is recursive");
    LeaveCriticalSection(&cs);
    LeaveCriticalSection(&cs);
    DeleteCriticalSection(&cs);
    {
        LONG v = 5;
        CHECK(InterlockedCompareExchange(&v, 9, 5) == 5 && v == 9, "InterlockedCompareExchange");
        CHECK(InterlockedExchangeAdd(&v, 3) == 9 && v == 12, "InterlockedExchangeAdd");
    }

    ev = CreateEventA(NULL, TRUE, FALSE, NULL);
    th[0] = CreateThread(NULL, 0, waiter, NULL, 0, NULL);
    CHECK(WaitForSingleObject(th[0], 50) == WAIT_TIMEOUT, "thread still waiting -> WAIT_TIMEOUT");
    SetEvent(ev);
    CHECK(WaitForSingleObject(th[0], 5000) == WAIT_OBJECT_0 && GetExitCodeThread(th[0], &code) && code == 7, "Event wakes thread");
    CloseHandle(th[0]);
    CHECK(WaitForSingleObject(ev, 0) == WAIT_OBJECT_0, "manual-reset event stays set");
    ResetEvent(ev);
    CHECK(WaitForSingleObject(ev, 0) == WAIT_TIMEOUT, "ResetEvent");
    CloseHandle(ev);

    h = CreateMutexA(NULL, FALSE, NULL);
    CHECK(WaitForSingleObject(h, 0) == WAIT_OBJECT_0 && WaitForSingleObject(h, 0) == WAIT_OBJECT_0, "Mutex (recursive)");
    CHECK(ReleaseMutex(h) && ReleaseMutex(h) && !ReleaseMutex(h), "ReleaseMutex x2, third fails");
    CloseHandle(h);
    h = CreateSemaphoreA(NULL, 1, 2, NULL);
    CHECK(WaitForSingleObject(h, 0) == WAIT_OBJECT_0 && WaitForSingleObject(h, 0) == WAIT_TIMEOUT, "Semaphore count");
    CHECK(ReleaseSemaphore(h, 2, NULL) && !ReleaseSemaphore(h, 1, NULL), "ReleaseSemaphore max");
    CloseHandle(h);

    /* ---- লেখা রূপান্তর, পরিবেশ, তথ্য ---- */
    n = (DWORD)MultiByteToWideChar(CP_UTF8, 0, "\xE0\xA6\xAC\xE0\xA6\xBE\xE0\xA6\x82", -1, wbuf, MAX_PATH);   /* বাং */
    CHECK(n == 4 && wbuf[0] == 0x09AC && wbuf[2] == 0x0982 && wbuf[3] == 0, "MultiByteToWideChar UTF-8");
    n = (DWORD)WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, buf, sizeof buf, NULL, NULL);
    CHECK(n == 10 && strcmp(buf, "\xE0\xA6\xAC\xE0\xA6\xBE\xE0\xA6\x82") == 0, "WideCharToMultiByte UTF-8");
    CHECK(SetEnvironmentVariableA("W32TEST_X", "42"), "SetEnvironmentVariableA");
    CHECK(GetEnvironmentVariableA("W32TEST_X", buf, sizeof buf) == 2 && !strcmp(buf, "42"), "GetEnvironmentVariableA");
    CHECK(GetEnvironmentVariableW(L"W32TEST_X", wbuf, MAX_PATH) == 2 && !wcscmp(wbuf, L"42"), "GetEnvironmentVariableW");
    CHECK(GetEnvironmentVariableA("W32TEST_NOPE", buf, sizeof buf) == 0 && GetLastError() == ERROR_ENVVAR_NOT_FOUND, "missing env");
    {
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        CHECK(si.dwNumberOfProcessors >= 1 && si.dwPageSize == 4096, "GetSystemInfo");
    }
    n = sizeof buf;
    CHECK(GetComputerNameA(buf, &n) && n > 0, "GetComputerNameA");
    OutputDebugStringA("w32test: OutputDebugString works\n");
    CHECK(sizeof(DWORD) == 4 && sizeof(LONG) == 4 && sizeof(WORD) == 2 && sizeof(LONGLONG) == 8, "type sizes like Windows");

    printf("w32test: %d passed, %d failed\n", pass, fail);
    return fail != 0;
}
