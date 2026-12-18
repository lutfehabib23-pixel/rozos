/*
  rozOS — rozwin32: Win32-এর ছোট অংশ POSIX-এর ওপর (ধাপ ৩৭ঞ)। zlib লাইসেন্স। ঘোষণা: windows.h।
  সব HANDLE একটা struct w32obj-এর ঠিকানা (ধরন: ফাইল, থ্রেড, mutex, event, semaphore, খোঁজা)।
  MessageBox আলাদা প্রক্রিয়ায় (/usr/bin/rozwin32-msgbox) — rozOS-এ এক প্রোগ্রামে একটাই জানালা।
*/
#include "windows.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define W32_MAGIC 0x57333221u
enum { W32_FILE = 1, W32_THREAD, W32_MUTEX, W32_EVENT, W32_SEM, W32_FIND };

struct w32obj {
    unsigned magic;
    int kind;
    int fd;                          /* ফাইল */
    int append;
    /* থ্রেড / mutex / event / semaphore — একটা mutex + cond দিয়ে অপেক্ষা */
    pthread_mutex_t lock;
    pthread_cond_t cond;
    pthread_t th;
    LPTHREAD_START_ROUTINE fn;
    LPVOID param;
    int done, joined;
    DWORD exit_code;
    pthread_t owner;                 /* mutex */
    int owned, depth;
    int manual, signaled;            /* event */
    LONG count, maxcount;            /* semaphore */
    /* খোঁজা */
    DIR *dir;
    char dirpath[MAX_PATH * 4];
    char pattern[MAX_PATH * 4];
    struct dirent *pending;          /* FindFirstFile-এর প্রথম মিল */
};

/* ---------- GetLastError (প্রতি থ্রেডে আলাদা) ---------- */
static pthread_key_t w32_err_key;
static pthread_once_t w32_err_once = PTHREAD_ONCE_INIT;
static void w32_err_init(void) { pthread_key_create(&w32_err_key, NULL); }

void SetLastError(DWORD e)
{
    pthread_once(&w32_err_once, w32_err_init);
    pthread_setspecific(w32_err_key, (void *)(uintptr_t)e);
}

DWORD GetLastError(void)
{
    pthread_once(&w32_err_once, w32_err_init);
    return (DWORD)(uintptr_t)pthread_getspecific(w32_err_key);
}

static DWORD w32_from_errno(int e)
{
    switch (e) {
    case 0: return ERROR_SUCCESS;
    case ENOENT: return ERROR_FILE_NOT_FOUND;
    case ENOTDIR: return ERROR_PATH_NOT_FOUND;
    case EACCES: case EPERM: case EROFS: return ERROR_ACCESS_DENIED;
    case EBADF: return ERROR_INVALID_HANDLE;
    case ENOMEM: return ERROR_NOT_ENOUGH_MEMORY;
    case EEXIST: return ERROR_ALREADY_EXISTS;
    case ENOTEMPTY: return ERROR_DIR_NOT_EMPTY;
    case EINVAL: return ERROR_INVALID_PARAMETER;
    case ENOSPC: return ERROR_DISK_FULL;
    case EMFILE: case ENFILE: return ERROR_TOO_MANY_OPEN_FILES;
    case EBUSY: return ERROR_BUSY;
    case ENAMETOOLONG: return ERROR_INVALID_NAME;
    case EISDIR: return ERROR_ACCESS_DENIED;
    case EPIPE: return ERROR_BROKEN_PIPE;
    default: return ERROR_INVALID_FUNCTION;
    }
}
static BOOL w32_fail_errno(void) { SetLastError(w32_from_errno(errno)); return FALSE; }

static struct w32obj *w32_new(int kind)
{
    struct w32obj *o = (struct w32obj *)calloc(1, sizeof *o);
    if (!o) { SetLastError(ERROR_NOT_ENOUGH_MEMORY); return NULL; }
    o->magic = W32_MAGIC;
    o->kind = kind;
    o->fd = -1;
    pthread_mutex_init(&o->lock, NULL);
    pthread_cond_init(&o->cond, NULL);
    return o;
}

static struct w32obj *w32_get(HANDLE h, int kind)
{
    struct w32obj *o = (struct w32obj *)h;
    if (!h || h == INVALID_HANDLE_VALUE || o->magic != W32_MAGIC || (kind && o->kind != kind)) {
        SetLastError(ERROR_INVALID_HANDLE);
        return NULL;
    }
    return o;
}

/* ---------- লেখা: UTF-8 ↔ wchar_t ---------- */
static size_t w32_w2u(const WCHAR *s, long n, char *out, size_t outn)   /* n < 0 = '\0' পর্যন্ত; ফেরত বাইট (শেষ '\0' ছাড়া) */
{
    size_t k = 0;
    long i;
    for (i = 0; n < 0 ? s[i] != 0 : i < n; i++) {
        unsigned long c = (unsigned long)s[i];
        unsigned char b[4];
        int m, j;
        if (c >= 0xD800 && c <= 0xDBFF && (n < 0 || i + 1 < n) &&
            (unsigned long)s[i + 1] >= 0xDC00 && (unsigned long)s[i + 1] <= 0xDFFF) {   /* UTF-16 জোড়া (Windows থেকে আনা) */
            c = 0x10000 + ((c - 0xD800) << 10) + ((unsigned long)s[i + 1] - 0xDC00);
            i++;
        }
        if (c < 0x80) { b[0] = (unsigned char)c; m = 1; }
        else if (c < 0x800) { b[0] = (unsigned char)(0xC0 | (c >> 6)); b[1] = (unsigned char)(0x80 | (c & 0x3F)); m = 2; }
        else if (c < 0x10000) { b[0] = (unsigned char)(0xE0 | (c >> 12)); b[1] = (unsigned char)(0x80 | ((c >> 6) & 0x3F));
                                b[2] = (unsigned char)(0x80 | (c & 0x3F)); m = 3; }
        else if (c < 0x110000) { b[0] = (unsigned char)(0xF0 | (c >> 18)); b[1] = (unsigned char)(0x80 | ((c >> 12) & 0x3F));
                                 b[2] = (unsigned char)(0x80 | ((c >> 6) & 0x3F)); b[3] = (unsigned char)(0x80 | (c & 0x3F)); m = 4; }
        else { b[0] = '?'; m = 1; }
        for (j = 0; j < m; j++) { if (out && k < outn) out[k] = (char)b[j]; k++; }
    }
    return k;
}

static size_t w32_u2w(const char *s, long n, WCHAR *out, size_t outn)   /* ফেরত wchar সংখ্যা (শেষ 0 ছাড়া) */
{
    const unsigned char *p = (const unsigned char *)s;
    const unsigned char *e = n < 0 ? NULL : p + n;
    size_t k = 0;
    while (e ? p < e : *p) {
        unsigned long c = *p++;
        int more = 0;
        if (c >= 0xF0 && c < 0xF8) { c &= 0x07; more = 3; }
        else if (c >= 0xE0) { c &= 0x0F; more = 2; }
        else if (c >= 0xC0) { c &= 0x1F; more = 1; }
        else if (c >= 0x80) c = '?';
        while (more-- > 0 && (e ? p < e : *p) && (*p & 0xC0) == 0x80) c = (c << 6) | (*p++ & 0x3F);
        if (out && k < outn) out[k] = (WCHAR)c;
        k++;
    }
    return k;
}

/* malloc করা UTF-8 কপি (W ফাংশনের জন্য) */
static char *w32_wdup(LPCWSTR s)
{
    size_t n;
    char *r;
    if (!s) return NULL;
    n = w32_w2u(s, -1, NULL, 0);
    r = (char *)malloc(n + 1);
    if (!r) return NULL;
    w32_w2u(s, -1, r, n);
    r[n] = 0;
    return r;
}

/* UTF-8 → buf (wchar, size জায়গা); Windows-এর মতো ফেরত: লেগেছে (0 ছাড়া), না আঁটলে দরকারি মাপ (0 সহ) */
static DWORD w32_put_w(const char *s, LPWSTR buf, DWORD size)
{
    size_t n = w32_u2w(s, -1, NULL, 0);
    if (!buf || size < n + 1) return (DWORD)(n + 1);
    w32_u2w(s, -1, buf, n);
    buf[n] = 0;
    return (DWORD)n;
}

static DWORD w32_put_a(const char *s, LPSTR buf, DWORD size)
{
    size_t n = strlen(s);
    if (!buf || size < n + 1) return (DWORD)(n + 1);
    memcpy(buf, s, n + 1);
    return (DWORD)n;
}

/* Windows-এর পথ → rozOS-এর: '\' → '/', "C:" বাদ। malloc করা */
static char *w32_path(const char *p)
{
    char *r, *q;
    if (!p) return NULL;
    if (((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) && p[1] == ':') p += 2;
    r = strdup(*p ? p : ".");
    if (!r) return NULL;
    for (q = r; *q; q++) if (*q == '\\') *q = '/';
    return r;
}

static char *w32_wpath(LPCWSTR p)
{
    char *u = w32_wdup(p), *r;
    if (!u) return NULL;
    r = w32_path(u);
    free(u);
    return r;
}

/* ---------- সময় ---------- */
static ULONGLONG w32_mono_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (ULONGLONG)ts.tv_sec * 1000000000ull + (ULONGLONG)ts.tv_nsec;
}

ULONGLONG GetTickCount64(void) { return w32_mono_ns() / 1000000ull; }
DWORD GetTickCount(void) { return (DWORD)GetTickCount64(); }

void Sleep(DWORD ms)
{
    struct timespec ts, rem;
    if (ms == 0) { sched_yield(); return; }
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    while (nanosleep(&ts, &rem) != 0 && errno == EINTR) ts = rem;
}

BOOL QueryPerformanceCounter(LARGE_INTEGER *c) { if (!c) return FALSE; c->QuadPart = (LONGLONG)w32_mono_ns(); return TRUE; }
BOOL QueryPerformanceFrequency(LARGE_INTEGER *f) { if (!f) return FALSE; f->QuadPart = 1000000000LL; return TRUE; }

#define W32_EPOCH_DIFF 11644473600ULL   /* ১৬০১ থেকে ১৯৭০ — সেকেন্ড */

static void w32_tm_to_st(const struct tm *t, int ms, LPSYSTEMTIME st)
{
    st->wYear = (WORD)(t->tm_year + 1900);
    st->wMonth = (WORD)(t->tm_mon + 1);
    st->wDayOfWeek = (WORD)t->tm_wday;
    st->wDay = (WORD)t->tm_mday;
    st->wHour = (WORD)t->tm_hour;
    st->wMinute = (WORD)t->tm_min;
    st->wSecond = (WORD)t->tm_sec;
    st->wMilliseconds = (WORD)ms;
}

static void w32_now(struct timespec *ts) { clock_gettime(CLOCK_REALTIME, ts); }

void GetLocalTime(LPSYSTEMTIME st)
{
    struct timespec ts;
    struct tm t;
    time_t s;
    if (!st) return;
    w32_now(&ts);
    s = ts.tv_sec;
    localtime_r(&s, &t);
    w32_tm_to_st(&t, (int)(ts.tv_nsec / 1000000), st);
}

void GetSystemTime(LPSYSTEMTIME st)
{
    struct timespec ts;
    struct tm t;
    time_t s;
    if (!st) return;
    w32_now(&ts);
    s = ts.tv_sec;
    gmtime_r(&s, &t);
    w32_tm_to_st(&t, (int)(ts.tv_nsec / 1000000), st);
}

static void w32_ft_set(LPFILETIME ft, ULONGLONG v) { ft->dwLowDateTime = (DWORD)v; ft->dwHighDateTime = (DWORD)(v >> 32); }
static void w32_ft_from_time(LPFILETIME ft, time_t t, long ns)
{
    w32_ft_set(ft, ((ULONGLONG)t + W32_EPOCH_DIFF) * 10000000ull + (ULONGLONG)(ns / 100));
}

void GetSystemTimeAsFileTime(LPFILETIME ft)
{
    struct timespec ts;
    if (!ft) return;
    w32_now(&ts);
    w32_ft_from_time(ft, ts.tv_sec, ts.tv_nsec);
}

BOOL FileTimeToSystemTime(const FILETIME *ft, LPSYSTEMTIME st)
{
    ULONGLONG v;
    time_t s;
    struct tm t;
    if (!ft || !st) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    v = ((ULONGLONG)ft->dwHighDateTime << 32) | ft->dwLowDateTime;
    if (v / 10000000ull < W32_EPOCH_DIFF) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    s = (time_t)(v / 10000000ull - W32_EPOCH_DIFF);
    gmtime_r(&s, &t);
    w32_tm_to_st(&t, (int)((v % 10000000ull) / 10000ull), st);
    return TRUE;
}

/* UTC-র struct tm → time_t (timegm ছাড়া) */
static time_t w32_timegm(int y, int mon, int d, int h, int mi, int s)
{
    long long days;
    y -= mon <= 2;
    days = (long long)(365 * y + y / 4 - y / 100 + y / 400) + (153 * (mon + (mon > 2 ? -3 : 9)) + 2) / 5 + d - 1 - 719468;
    return (time_t)(days * 86400 + h * 3600 + mi * 60 + s);
}

BOOL SystemTimeToFileTime(const SYSTEMTIME *st, LPFILETIME ft)
{
    time_t t;
    if (!st || !ft || st->wMonth < 1 || st->wMonth > 12) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    t = w32_timegm(st->wYear, st->wMonth, st->wDay, st->wHour, st->wMinute, st->wSecond);
    w32_ft_from_time(ft, t, (long)st->wMilliseconds * 1000000L);
    return TRUE;
}

/* ---------- ফাইল ---------- */
static int access_exists(const char *p);

static HANDLE w32_open(const char *path, DWORD access, DWORD disp)
{
    struct w32obj *o;
    int fl, fd;
    struct stat sb;
    int rd = (access & (GENERIC_READ | GENERIC_ALL)) != 0;
    int wr = (access & (GENERIC_WRITE | GENERIC_ALL | FILE_APPEND_DATA)) != 0;

    if (!path) { SetLastError(ERROR_INVALID_PARAMETER); return INVALID_HANDLE_VALUE; }
    fl = rd && wr ? O_RDWR : wr ? O_WRONLY : O_RDONLY;
    switch (disp) {
    case CREATE_NEW: fl |= O_CREAT | O_EXCL; break;
    case CREATE_ALWAYS: fl |= O_CREAT | O_TRUNC; break;
    case OPEN_EXISTING: break;
    case OPEN_ALWAYS: fl |= O_CREAT; break;
    case TRUNCATE_EXISTING: fl |= O_TRUNC; break;
    default: SetLastError(ERROR_INVALID_PARAMETER); return INVALID_HANDLE_VALUE;
    }
    if (stat(path, &sb) == 0 && S_ISDIR(sb.st_mode)) { SetLastError(ERROR_ACCESS_DENIED); return INVALID_HANDLE_VALUE; }
    {
        int existed = access_exists(path);
        fd = open(path, fl, 0644);
        if (fd < 0) {
            DWORD e = w32_from_errno(errno);
            if (errno == EEXIST) e = ERROR_FILE_EXISTS;
            SetLastError(e);
            return INVALID_HANDLE_VALUE;
        }
        o = w32_new(W32_FILE);
        if (!o) { close(fd); return INVALID_HANDLE_VALUE; }
        o->fd = fd;
        o->append = (access & FILE_APPEND_DATA) && !(access & (GENERIC_WRITE | GENERIC_ALL));
        /* Windows: CREATE_ALWAYS/OPEN_ALWAYS-এ ফাইল আগে থাকলে কাজ হয়, কিন্তু GetLastError = ALREADY_EXISTS */
        SetLastError(existed && (disp == CREATE_ALWAYS || disp == OPEN_ALWAYS) ? ERROR_ALREADY_EXISTS : ERROR_SUCCESS);
    }
    return o;
}

HANDLE CreateFileA(LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD flags, HANDLE templ)
{
    char *p = w32_path(name);
    HANDLE h;
    (void)share; (void)sa; (void)flags; (void)templ;
    h = w32_open(p, access, disp);
    free(p);
    return h;
}

HANDLE CreateFileW(LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD flags, HANDLE templ)
{
    char *p = w32_wpath(name);
    HANDLE h;
    (void)share; (void)sa; (void)flags; (void)templ;
    h = w32_open(p, access, disp);
    free(p);
    return h;
}

BOOL ReadFile(HANDLE h, LPVOID buf, DWORD n, LPDWORD got, LPOVERLAPPED ov)
{
    struct w32obj *o = w32_get(h, W32_FILE);
    ssize_t r;
    size_t done = 0;
    (void)ov;
    if (got) *got = 0;
    if (!o) return FALSE;
    while (done < n) {
        r = read(o->fd, (char *)buf + done, n - done);
        if (r < 0) { if (errno == EINTR) continue; return w32_fail_errno(); }
        if (r == 0) break;   /* ফাইলের শেষ: Windows-এর মতো TRUE, *got কম */
        done += (size_t)r;
    }
    if (got) *got = (DWORD)done;
    return TRUE;
}

BOOL WriteFile(HANDLE h, LPCVOID buf, DWORD n, LPDWORD put, LPOVERLAPPED ov)
{
    struct w32obj *o = w32_get(h, W32_FILE);
    ssize_t r;
    size_t done = 0;
    (void)ov;
    if (put) *put = 0;
    if (!o) return FALSE;
    if (o->append) lseek(o->fd, 0, SEEK_END);
    while (done < n) {
        r = write(o->fd, (const char *)buf + done, n - done);
        if (r < 0) { if (errno == EINTR) continue; if (put) *put = (DWORD)done; return w32_fail_errno(); }
        done += (size_t)r;
    }
    if (put) *put = (DWORD)done;
    return TRUE;
}

BOOL FlushFileBuffers(HANDLE h)
{
    struct w32obj *o = w32_get(h, W32_FILE);
    if (!o) return FALSE;
    if (fsync(o->fd) != 0) return w32_fail_errno();
    return TRUE;
}

static int w32_size(struct w32obj *o, long long *sz)
{
    struct stat sb;
    if (fstat(o->fd, &sb) != 0) { w32_fail_errno(); return -1; }
    *sz = (long long)sb.st_size;
    return 0;
}

DWORD GetFileSize(HANDLE h, LPDWORD high)
{
    struct w32obj *o = w32_get(h, W32_FILE);
    long long sz;
    if (!o || w32_size(o, &sz) != 0) return INVALID_FILE_SIZE;
    if (high) *high = (DWORD)((unsigned long long)sz >> 32);
    SetLastError(ERROR_SUCCESS);
    return (DWORD)sz;
}

BOOL GetFileSizeEx(HANDLE h, PLARGE_INTEGER size)
{
    struct w32obj *o = w32_get(h, W32_FILE);
    long long sz;
    if (!o || !size || w32_size(o, &sz) != 0) return FALSE;
    size->QuadPart = sz;
    return TRUE;
}

static int w32_whence(DWORD m) { return m == FILE_CURRENT ? SEEK_CUR : m == FILE_END ? SEEK_END : SEEK_SET; }

DWORD SetFilePointer(HANDLE h, LONG dist, PLONG dist_high, DWORD method)
{
    struct w32obj *o = w32_get(h, W32_FILE);
    long long off = dist_high ? (((long long)*dist_high) << 32) | (DWORD)dist : (long long)dist;
    off_t r;
    if (!o) return INVALID_SET_FILE_POINTER;
    r = lseek(o->fd, (off_t)off, w32_whence(method));
    if (r < 0) { w32_fail_errno(); return INVALID_SET_FILE_POINTER; }
    if (dist_high) *dist_high = (LONG)((long long)r >> 32);
    SetLastError(ERROR_SUCCESS);
    return (DWORD)r;
}

BOOL SetFilePointerEx(HANDLE h, LARGE_INTEGER dist, PLARGE_INTEGER newpos, DWORD method)
{
    struct w32obj *o = w32_get(h, W32_FILE);
    off_t r;
    if (!o) return FALSE;
    r = lseek(o->fd, (off_t)dist.QuadPart, w32_whence(method));
    if (r < 0) return w32_fail_errno();
    if (newpos) newpos->QuadPart = (LONGLONG)r;
    return TRUE;
}

BOOL SetEndOfFile(HANDLE h)
{
    struct w32obj *o = w32_get(h, W32_FILE);
    off_t pos;
    if (!o) return FALSE;
    pos = lseek(o->fd, 0, SEEK_CUR);
    if (pos < 0 || ftruncate(o->fd, pos) != 0) return w32_fail_errno();
    return TRUE;
}

BOOL GetFileTime(HANDLE h, LPFILETIME created, LPFILETIME accessed, LPFILETIME written)
{
    struct w32obj *o = w32_get(h, W32_FILE);
    struct stat sb;
    if (!o) return FALSE;
    if (fstat(o->fd, &sb) != 0) return w32_fail_errno();
    if (created) w32_ft_from_time(created, sb.st_ctime, 0);
    if (accessed) w32_ft_from_time(accessed, sb.st_atime, 0);
    if (written) w32_ft_from_time(written, sb.st_mtime, 0);
    return TRUE;
}

/* ---------- নাম দিয়ে ফাইল/ফোল্ডারের কাজ ---------- */
static int access_exists(const char *p) { struct stat sb; return p && stat(p, &sb) == 0; }

static BOOL w32_ok(int r) { return r == 0 ? (SetLastError(ERROR_SUCCESS), TRUE) : w32_fail_errno(); }

static BOOL w32_delete(const char *p)
{
    struct stat sb;
    if (!p) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    if (stat(p, &sb) == 0 && S_ISDIR(sb.st_mode)) { SetLastError(ERROR_ACCESS_DENIED); return FALSE; }
    return w32_ok(unlink(p));
}

static BOOL w32_copy(const char *from, const char *to, BOOL fail_if_exists)
{
    int in, out;
    char buf[65536];
    ssize_t r;
    struct stat sb;
    if (!from || !to) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    in = open(from, O_RDONLY);
    if (in < 0) return w32_fail_errno();
    if (fstat(in, &sb) != 0 || S_ISDIR(sb.st_mode)) { close(in); SetLastError(ERROR_ACCESS_DENIED); return FALSE; }
    out = open(to, O_WRONLY | O_CREAT | (fail_if_exists ? O_EXCL : O_TRUNC), sb.st_mode & 0777);
    if (out < 0) {
        DWORD e = errno == EEXIST ? ERROR_FILE_EXISTS : w32_from_errno(errno);
        close(in);
        SetLastError(e);
        return FALSE;
    }
    while ((r = read(in, buf, sizeof buf)) > 0) {
        char *p = buf;
        while (r > 0) {
            ssize_t w = write(out, p, (size_t)r);
            if (w < 0) { if (errno == EINTR) continue; close(in); close(out); return w32_fail_errno(); }
            p += w;
            r -= w;
        }
    }
    close(in);
    if (close(out) != 0 || r < 0) return w32_fail_errno();
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

static BOOL w32_move(const char *from, const char *to, DWORD flags)
{
    if (!from || !to) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    if (!(flags & MOVEFILE_REPLACE_EXISTING) && access_exists(to)) { SetLastError(ERROR_ALREADY_EXISTS); return FALSE; }
    if (rename(from, to) == 0) { SetLastError(ERROR_SUCCESS); return TRUE; }
    if (errno == EXDEV) {   /* অন্য ডিস্কে: কপি + মোছা (Windows-এর MoveFile-ও তাই করে) */
        if (!w32_copy(from, to, !(flags & MOVEFILE_REPLACE_EXISTING))) return FALSE;
        return w32_ok(unlink(from));
    }
    return w32_fail_errno();
}

static DWORD w32_attrs_stat(const char *name, const struct stat *sb)
{
    const char *base = strrchr(name, '/');
    DWORD a = 0;
    base = base ? base + 1 : name;
    if (S_ISDIR(sb->st_mode)) a |= FILE_ATTRIBUTE_DIRECTORY;
    if (!(sb->st_mode & 0222)) a |= FILE_ATTRIBUTE_READONLY;
    if (base[0] == '.' && strcmp(base, ".") != 0 && strcmp(base, "..") != 0) a |= FILE_ATTRIBUTE_HIDDEN;
    if (!a) a = FILE_ATTRIBUTE_NORMAL;
    else if (!(a & FILE_ATTRIBUTE_DIRECTORY)) a |= FILE_ATTRIBUTE_ARCHIVE;
    return a;
}

static DWORD w32_attrs(const char *p)
{
    struct stat sb;
    if (!p) { SetLastError(ERROR_INVALID_PARAMETER); return INVALID_FILE_ATTRIBUTES; }
    if (stat(p, &sb) != 0) { w32_fail_errno(); return INVALID_FILE_ATTRIBUTES; }
    SetLastError(ERROR_SUCCESS);
    return w32_attrs_stat(p, &sb);
}

#define W32_A1(ret, name, call) ret name##A(LPCSTR a) { char *p = w32_path(a); ret r = call; free(p); return r; } \
                                ret name##W(LPCWSTR a) { char *p = w32_wpath(a); ret r = call; free(p); return r; }
W32_A1(BOOL, DeleteFile, w32_delete(p))
W32_A1(BOOL, RemoveDirectory, (p ? w32_ok(rmdir(p)) : FALSE))
W32_A1(DWORD, GetFileAttributes, w32_attrs(p))
W32_A1(BOOL, SetCurrentDirectory, (p ? w32_ok(chdir(p)) : FALSE))

BOOL CreateDirectoryA(LPCSTR name, LPSECURITY_ATTRIBUTES sa)
{
    char *p = w32_path(name);
    BOOL r = p ? w32_ok(mkdir(p, 0755)) : FALSE;
    (void)sa;
    free(p);
    return r;
}

BOOL CreateDirectoryW(LPCWSTR name, LPSECURITY_ATTRIBUTES sa)
{
    char *p = w32_wpath(name);
    BOOL r = p ? w32_ok(mkdir(p, 0755)) : FALSE;
    (void)sa;
    free(p);
    return r;
}

BOOL CopyFileA(LPCSTR from, LPCSTR to, BOOL fail)
{
    char *a = w32_path(from), *b = w32_path(to);
    BOOL r = w32_copy(a, b, fail);
    free(a); free(b);
    return r;
}

BOOL CopyFileW(LPCWSTR from, LPCWSTR to, BOOL fail)
{
    char *a = w32_wpath(from), *b = w32_wpath(to);
    BOOL r = w32_copy(a, b, fail);
    free(a); free(b);
    return r;
}

BOOL MoveFileExA(LPCSTR from, LPCSTR to, DWORD flags)
{
    char *a = w32_path(from), *b = w32_path(to);
    BOOL r = w32_move(a, b, flags);
    free(a); free(b);
    return r;
}

BOOL MoveFileExW(LPCWSTR from, LPCWSTR to, DWORD flags)
{
    char *a = w32_wpath(from), *b = w32_wpath(to);
    BOOL r = w32_move(a, b, flags);
    free(a); free(b);
    return r;
}

BOOL MoveFileA(LPCSTR from, LPCSTR to) { return MoveFileExA(from, to, MOVEFILE_COPY_ALLOWED); }
BOOL MoveFileW(LPCWSTR from, LPCWSTR to) { return MoveFileExW(from, to, MOVEFILE_COPY_ALLOWED); }

/* ---------- FindFirstFile / FindNextFile ---------- */
/* "dir\*.txt" → dirpath "dir", pattern "*.txt"; "*.*" আর "*" Windows-এর মতো সব নাম */
static int w32_find_next(struct w32obj *o, char *name, size_t namesz, struct stat *sb)
{
    struct dirent *de;
    for (;;) {
        char full[MAX_PATH * 8];
        if (o->pending) { de = o->pending; o->pending = NULL; }
        else de = readdir(o->dir);
        if (!de) return 0;
        if (strcmp(o->pattern, "*") != 0 && strcmp(o->pattern, "*.*") != 0 &&
            fnmatch(o->pattern, de->d_name, 0) != 0)
            continue;
        snprintf(full, sizeof full, "%s/%s", o->dirpath, de->d_name);
        if (stat(full, sb) != 0) memset(sb, 0, sizeof *sb);
        snprintf(name, namesz, "%s", de->d_name);
        return 1;
    }
}

static struct w32obj *w32_find_open(char *pat)
{
    struct w32obj *o;
    char *slash;
    if (!pat) { SetLastError(ERROR_INVALID_PARAMETER); return NULL; }
    o = w32_new(W32_FIND);
    if (!o) return NULL;
    slash = strrchr(pat, '/');
    if (slash) {
        *slash = 0;
        snprintf(o->dirpath, sizeof o->dirpath, "%s", slash == pat ? "/" : pat);
        snprintf(o->pattern, sizeof o->pattern, "%s", slash + 1);
    } else {
        snprintf(o->dirpath, sizeof o->dirpath, ".");
        snprintf(o->pattern, sizeof o->pattern, "%s", pat);
    }
    if (!o->pattern[0]) snprintf(o->pattern, sizeof o->pattern, "*");
    o->dir = opendir(o->dirpath);
    if (!o->dir) {
        SetLastError(errno == ENOENT || errno == ENOTDIR ? ERROR_PATH_NOT_FOUND : w32_from_errno(errno));
        free(o);
        return NULL;
    }
    return o;
}

static void w32_fill_common(DWORD *attrs, FILETIME *c, FILETIME *a, FILETIME *w, DWORD *hi, DWORD *lo,
                            const char *name, const struct stat *sb)
{
    *attrs = w32_attrs_stat(name, sb);
    w32_ft_from_time(c, sb->st_ctime, 0);
    w32_ft_from_time(a, sb->st_atime, 0);
    w32_ft_from_time(w, sb->st_mtime, 0);
    *hi = S_ISDIR(sb->st_mode) ? 0 : (DWORD)((unsigned long long)sb->st_size >> 32);
    *lo = S_ISDIR(sb->st_mode) ? 0 : (DWORD)sb->st_size;
}

static void w32_fill_a(LPWIN32_FIND_DATAA fd, const char *name, const struct stat *sb)
{
    memset(fd, 0, sizeof *fd);
    w32_fill_common(&fd->dwFileAttributes, &fd->ftCreationTime, &fd->ftLastAccessTime, &fd->ftLastWriteTime,
                    &fd->nFileSizeHigh, &fd->nFileSizeLow, name, sb);
    snprintf(fd->cFileName, sizeof fd->cFileName, "%s", name);
}

static void w32_fill_w(LPWIN32_FIND_DATAW fd, const char *name, const struct stat *sb)
{
    memset(fd, 0, sizeof *fd);
    w32_fill_common(&fd->dwFileAttributes, &fd->ftCreationTime, &fd->ftLastAccessTime, &fd->ftLastWriteTime,
                    &fd->nFileSizeHigh, &fd->nFileSizeLow, name, sb);
    w32_put_w(name, fd->cFileName, MAX_PATH);
    fd->cFileName[MAX_PATH - 1] = 0;
}

HANDLE FindFirstFileA(LPCSTR pattern, LPWIN32_FIND_DATAA fd)
{
    char *p = w32_path(pattern), name[MAX_PATH * 4];
    struct w32obj *o = w32_find_open(p);
    struct stat sb;
    free(p);
    if (!o) return INVALID_HANDLE_VALUE;
    if (!w32_find_next(o, name, sizeof name, &sb)) {
        closedir(o->dir); free(o);
        SetLastError(ERROR_FILE_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    w32_fill_a(fd, name, &sb);
    SetLastError(ERROR_SUCCESS);
    return o;
}

HANDLE FindFirstFileW(LPCWSTR pattern, LPWIN32_FIND_DATAW fd)
{
    char *p = w32_wpath(pattern), name[MAX_PATH * 4];
    struct w32obj *o = w32_find_open(p);
    struct stat sb;
    free(p);
    if (!o) return INVALID_HANDLE_VALUE;
    if (!w32_find_next(o, name, sizeof name, &sb)) {
        closedir(o->dir); free(o);
        SetLastError(ERROR_FILE_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    w32_fill_w(fd, name, &sb);
    SetLastError(ERROR_SUCCESS);
    return o;
}

BOOL FindNextFileA(HANDLE h, LPWIN32_FIND_DATAA fd)
{
    struct w32obj *o = w32_get(h, W32_FIND);
    char name[MAX_PATH * 4];
    struct stat sb;
    if (!o) return FALSE;
    if (!w32_find_next(o, name, sizeof name, &sb)) { SetLastError(ERROR_NO_MORE_FILES); return FALSE; }
    w32_fill_a(fd, name, &sb);
    return TRUE;
}

BOOL FindNextFileW(HANDLE h, LPWIN32_FIND_DATAW fd)
{
    struct w32obj *o = w32_get(h, W32_FIND);
    char name[MAX_PATH * 4];
    struct stat sb;
    if (!o) return FALSE;
    if (!w32_find_next(o, name, sizeof name, &sb)) { SetLastError(ERROR_NO_MORE_FILES); return FALSE; }
    w32_fill_w(fd, name, &sb);
    return TRUE;
}

BOOL FindClose(HANDLE h)
{
    struct w32obj *o = w32_get(h, W32_FIND);
    if (!o) return FALSE;
    if (o->dir) closedir(o->dir);
    o->magic = 0;
    free(o);
    return TRUE;
}

/* ---------- ফোল্ডার, প্রোগ্রামের পথ ---------- */
DWORD GetCurrentDirectoryA(DWORD size, LPSTR buf)
{
    char cwd[4096];
    if (!getcwd(cwd, sizeof cwd)) { w32_fail_errno(); return 0; }
    return w32_put_a(cwd, buf, size);
}

DWORD GetCurrentDirectoryW(DWORD size, LPWSTR buf)
{
    char cwd[4096];
    if (!getcwd(cwd, sizeof cwd)) { w32_fail_errno(); return 0; }
    return w32_put_w(cwd, buf, size);
}

/* argv[0] থেকে পূর্ণ পথ (প্রথম ডাকেই মনে রাখা — পরে cd করলেও ঠিক থাকে) */
extern char *program_invocation_name;
static char w32_exe[4096];

static void w32_exe_path(void)
{
    const char *a = program_invocation_name;
    if (w32_exe[0]) return;
    if (!a || !*a) { snprintf(w32_exe, sizeof w32_exe, "/unknown"); return; }
    if (a[0] == '/') snprintf(w32_exe, sizeof w32_exe, "%s", a);
    else if (strchr(a, '/')) {
        char cwd[2048];
        if (!getcwd(cwd, sizeof cwd)) cwd[0] = 0;
        snprintf(w32_exe, sizeof w32_exe, "%s/%s", cwd, a);
    } else {
        const char *path = getenv("PATH");
        char try_[4096];
        if (!path) path = "/bin:/usr/bin";
        while (*path) {
            size_t n = strcspn(path, ":");
            snprintf(try_, sizeof try_, "%.*s/%s", (int)n, path, a);
            if (access(try_, X_OK) == 0) { snprintf(w32_exe, sizeof w32_exe, "%s", try_); return; }
            path += n + (path[n] == ':');
        }
        snprintf(w32_exe, sizeof w32_exe, "%s", a);
    }
}

__attribute__((constructor)) static void w32_ctor(void) { w32_exe_path(); }

DWORD GetModuleFileNameA(HMODULE m, LPSTR buf, DWORD size)
{
    size_t n;
    (void)m;
    w32_exe_path();
    n = strlen(w32_exe);
    if (!buf || !size) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
    if (n >= size) { memcpy(buf, w32_exe, size - 1); buf[size - 1] = 0; SetLastError(ERROR_INSUFFICIENT_BUFFER); return size; }
    memcpy(buf, w32_exe, n + 1);
    SetLastError(ERROR_SUCCESS);
    return (DWORD)n;
}

DWORD GetModuleFileNameW(HMODULE m, LPWSTR buf, DWORD size)
{
    size_t n;
    (void)m;
    w32_exe_path();
    n = w32_u2w(w32_exe, -1, NULL, 0);
    if (!buf || !size) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
    if (n >= size) { w32_u2w(w32_exe, -1, buf, size - 1); buf[size - 1] = 0; SetLastError(ERROR_INSUFFICIENT_BUFFER); return size; }
    w32_u2w(w32_exe, -1, buf, n);
    buf[n] = 0;
    SetLastError(ERROR_SUCCESS);
    return (DWORD)n;
}

static const char *w32_tmp(void)
{
    const char *t = getenv("TMPDIR");
    static char b[1024];
    if (!t || !*t) t = "/tmp";
    snprintf(b, sizeof b, "%s%s", t, t[strlen(t) - 1] == '/' ? "" : "/");
    return b;
}
DWORD GetTempPathA(DWORD size, LPSTR buf) { return w32_put_a(w32_tmp(), buf, size); }
DWORD GetTempPathW(DWORD size, LPWSTR buf) { return w32_put_w(w32_tmp(), buf, size); }

static void w32_full(const char *p, char *out, size_t outn)
{
    if (p[0] == '/') snprintf(out, outn, "%s", p);
    else {
        char cwd[2048];
        if (!getcwd(cwd, sizeof cwd)) snprintf(cwd, sizeof cwd, ".");
        snprintf(out, outn, "%s%s%s", cwd, strcmp(cwd, "/") ? "/" : "", p);
    }
}

DWORD GetFullPathNameA(LPCSTR name, DWORD size, LPSTR buf, LPSTR *filepart)
{
    char *p = w32_path(name), full[4096];
    DWORD r;
    if (!p) { SetLastError(ERROR_INVALID_PARAMETER); return 0; }
    w32_full(p, full, sizeof full);
    free(p);
    r = w32_put_a(full, buf, size);
    if (filepart && buf && r < size) { char *s = strrchr(buf, '/'); *filepart = s ? s + 1 : buf; }
    return r;
}

DWORD GetFullPathNameW(LPCWSTR name, DWORD size, LPWSTR buf, LPWSTR *filepart)
{
    char *p = w32_wpath(name), full[4096];
    DWORD r;
    if (!p) { SetLastError(ERROR_INVALID_PARAMETER); return 0; }
    w32_full(p, full, sizeof full);
    free(p);
    r = w32_put_w(full, buf, size);
    if (filepart && buf && r < size) { WCHAR *s = wcsrchr(buf, L'/'); *filepart = s ? s + 1 : buf; }
    return r;
}

/* ---------- থ্রেড ---------- */
static void *w32_thread_main(void *arg)
{
    struct w32obj *o = (struct w32obj *)arg;
    DWORD code = o->fn(o->param);
    pthread_mutex_lock(&o->lock);
    o->exit_code = code;
    o->done = 1;
    pthread_cond_broadcast(&o->cond);
    pthread_mutex_unlock(&o->lock);
    return NULL;
}

HANDLE CreateThread(LPSECURITY_ATTRIBUTES sa, SIZE_T stack, LPTHREAD_START_ROUTINE fn, LPVOID param, DWORD flags, LPDWORD id)
{
    struct w32obj *o;
    pthread_attr_t at;
    int e;
    (void)sa;
    if (!fn || (flags & CREATE_SUSPENDED)) { SetLastError(flags & CREATE_SUSPENDED ? ERROR_NOT_SUPPORTED : ERROR_INVALID_PARAMETER); return NULL; }
    o = w32_new(W32_THREAD);
    if (!o) return NULL;
    o->fn = fn;
    o->param = param;
    o->exit_code = STILL_ACTIVE;
    pthread_attr_init(&at);
    if (stack >= 65536) pthread_attr_setstacksize(&at, stack);
    e = pthread_create(&o->th, &at, w32_thread_main, o);
    pthread_attr_destroy(&at);
    if (e != 0) { free(o); SetLastError(w32_from_errno(e)); return NULL; }
    if (id) *id = (DWORD)(uintptr_t)o->th;
    return o;
}

void ExitThread(DWORD code)
{
    (void)code;   /* rozOS: থ্রেডের ফেরত কোড শুধু ফাংশন থেকে ফিরলে পাওয়া যায় */
    pthread_exit(NULL);
}

BOOL GetExitCodeThread(HANDLE h, LPDWORD code)
{
    struct w32obj *o = w32_get(h, W32_THREAD);
    if (!o || !code) return FALSE;
    pthread_mutex_lock(&o->lock);
    *code = o->done ? o->exit_code : STILL_ACTIVE;
    pthread_mutex_unlock(&o->lock);
    return TRUE;
}

DWORD GetCurrentThreadId(void) { return (DWORD)(uintptr_t)pthread_self(); }
DWORD GetCurrentProcessId(void) { return (DWORD)getpid(); }
BOOL SwitchToThread(void) { sched_yield(); return TRUE; }

/* ms পরের সময় (CLOCK_REALTIME — pthread_cond_timedwait-এর জন্য) */
static void w32_deadline(DWORD ms, struct timespec *ts)
{
    clock_gettime(CLOCK_REALTIME, ts);
    ts->tv_sec += ms / 1000;
    ts->tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts->tv_nsec >= 1000000000L) { ts->tv_sec++; ts->tv_nsec -= 1000000000L; }
}

/* o->lock ধরা অবস্থায়: অবস্থা তৈরি কিনা; তৈরি হলে নিয়ে নেয় (mutex/semaphore/auto event) */
static int w32_try_take(struct w32obj *o)
{
    switch (o->kind) {
    case W32_THREAD: return o->done;
    case W32_MUTEX:
        if (!o->owned) { o->owned = 1; o->owner = pthread_self(); o->depth = 1; return 1; }
        if (pthread_equal(o->owner, pthread_self())) { o->depth++; return 1; }
        return 0;
    case W32_EVENT:
        if (!o->signaled) return 0;
        if (!o->manual) o->signaled = 0;
        return 1;
    case W32_SEM:
        if (o->count <= 0) return 0;
        o->count--;
        return 1;
    default: return 1;
    }
}

DWORD WaitForSingleObject(HANDLE h, DWORD ms)
{
    struct w32obj *o = w32_get(h, 0);
    struct timespec dl;
    int got;
    if (!o) return WAIT_FAILED;
    if (o->kind == W32_FILE || o->kind == W32_FIND) return WAIT_OBJECT_0;
    if (ms != INFINITE) w32_deadline(ms, &dl);
    pthread_mutex_lock(&o->lock);
    while (!(got = w32_try_take(o))) {
        if (ms == 0) break;
        if (ms == INFINITE) pthread_cond_wait(&o->cond, &o->lock);
        else if (pthread_cond_timedwait(&o->cond, &o->lock, &dl) == ETIMEDOUT) { got = w32_try_take(o); break; }
    }
    pthread_mutex_unlock(&o->lock);
    if (got && o->kind == W32_THREAD && !o->joined) { o->joined = 1; pthread_join(o->th, NULL); }
    return got ? WAIT_OBJECT_0 : WAIT_TIMEOUT;
}

/* একাধিকের জন্য অপেক্ষা: ছোট বিরতিতে দেখা (সরল, কিন্তু ঠিক) */
DWORD WaitForMultipleObjects(DWORD n, const HANDLE *hs, BOOL all, DWORD ms)
{
    ULONGLONG start = GetTickCount64();
    DWORD i;
    if (!hs || n == 0 || n > 64) { SetLastError(ERROR_INVALID_PARAMETER); return WAIT_FAILED; }
    for (i = 0; i < n; i++) if (!w32_get(hs[i], 0)) return WAIT_FAILED;
    for (;;) {
        if (all) {
            int ready = 1;
            for (i = 0; i < n && ready; i++) {
                struct w32obj *o = (struct w32obj *)hs[i];
                pthread_mutex_lock(&o->lock);
                ready = o->kind == W32_THREAD ? o->done : o->kind == W32_EVENT ? o->signaled :
                        o->kind == W32_SEM ? o->count > 0 :
                        o->kind == W32_MUTEX ? (!o->owned || pthread_equal(o->owner, pthread_self())) : 1;
                pthread_mutex_unlock(&o->lock);
            }
            if (ready) {
                for (i = 0; i < n; i++) WaitForSingleObject(hs[i], 0);
                return WAIT_OBJECT_0;
            }
        } else {
            for (i = 0; i < n; i++)
                if (WaitForSingleObject(hs[i], 0) == WAIT_OBJECT_0) return WAIT_OBJECT_0 + i;
        }
        if (ms != INFINITE && GetTickCount64() - start >= ms) return WAIT_TIMEOUT;
        Sleep(1);
    }
}

/* ---------- CRITICAL_SECTION ---------- */
void InitializeCriticalSection(LPCRITICAL_SECTION cs)
{
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);   /* Windows-এর মতো: একই থ্রেড আবার ঢুকতে পারে */
    pthread_mutex_init(&cs->m, &a);
    pthread_mutexattr_destroy(&a);
    cs->inited = 1;
}
BOOL InitializeCriticalSectionAndSpinCount(LPCRITICAL_SECTION cs, DWORD spin) { (void)spin; InitializeCriticalSection(cs); return TRUE; }
void EnterCriticalSection(LPCRITICAL_SECTION cs) { pthread_mutex_lock(&cs->m); }
BOOL TryEnterCriticalSection(LPCRITICAL_SECTION cs) { return pthread_mutex_trylock(&cs->m) == 0; }
void LeaveCriticalSection(LPCRITICAL_SECTION cs) { pthread_mutex_unlock(&cs->m); }
void DeleteCriticalSection(LPCRITICAL_SECTION cs) { if (cs->inited) pthread_mutex_destroy(&cs->m); cs->inited = 0; }

/* ---------- Mutex, Event, Semaphore (নাম উপেক্ষা — এক প্রোগ্রামের ভেতরেই) ---------- */
static HANDLE w32_mutex(BOOL owned)
{
    struct w32obj *o = w32_new(W32_MUTEX);
    if (!o) return NULL;
    if (owned) { o->owned = 1; o->owner = pthread_self(); o->depth = 1; }
    SetLastError(ERROR_SUCCESS);
    return o;
}
HANDLE CreateMutexA(LPSECURITY_ATTRIBUTES sa, BOOL owned, LPCSTR name) { (void)sa; (void)name; return w32_mutex(owned); }
HANDLE CreateMutexW(LPSECURITY_ATTRIBUTES sa, BOOL owned, LPCWSTR name) { (void)sa; (void)name; return w32_mutex(owned); }

BOOL ReleaseMutex(HANDLE h)
{
    struct w32obj *o = w32_get(h, W32_MUTEX);
    if (!o) return FALSE;
    pthread_mutex_lock(&o->lock);
    if (!o->owned || !pthread_equal(o->owner, pthread_self())) {
        pthread_mutex_unlock(&o->lock);
        SetLastError(ERROR_NOT_OWNER);
        return FALSE;
    }
    if (--o->depth == 0) { o->owned = 0; pthread_cond_broadcast(&o->cond); }
    pthread_mutex_unlock(&o->lock);
    return TRUE;
}

static HANDLE w32_event(BOOL manual, BOOL initial)
{
    struct w32obj *o = w32_new(W32_EVENT);
    if (!o) return NULL;
    o->manual = manual ? 1 : 0;
    o->signaled = initial ? 1 : 0;
    SetLastError(ERROR_SUCCESS);
    return o;
}
HANDLE CreateEventA(LPSECURITY_ATTRIBUTES sa, BOOL manual, BOOL initial, LPCSTR name) { (void)sa; (void)name; return w32_event(manual, initial); }
HANDLE CreateEventW(LPSECURITY_ATTRIBUTES sa, BOOL manual, BOOL initial, LPCWSTR name) { (void)sa; (void)name; return w32_event(manual, initial); }

static BOOL w32_event_set(HANDLE h, int v)
{
    struct w32obj *o = w32_get(h, W32_EVENT);
    if (!o) return FALSE;
    pthread_mutex_lock(&o->lock);
    o->signaled = v;
    if (v) pthread_cond_broadcast(&o->cond);
    pthread_mutex_unlock(&o->lock);
    return TRUE;
}
BOOL SetEvent(HANDLE h) { return w32_event_set(h, 1); }
BOOL ResetEvent(HANDLE h) { return w32_event_set(h, 0); }

static HANDLE w32_sem(LONG initial, LONG maximum)
{
    struct w32obj *o;
    if (maximum <= 0 || initial < 0 || initial > maximum) { SetLastError(ERROR_INVALID_PARAMETER); return NULL; }
    o = w32_new(W32_SEM);
    if (!o) return NULL;
    o->count = initial;
    o->maxcount = maximum;
    SetLastError(ERROR_SUCCESS);
    return o;
}
HANDLE CreateSemaphoreA(LPSECURITY_ATTRIBUTES sa, LONG i, LONG m, LPCSTR name) { (void)sa; (void)name; return w32_sem(i, m); }
HANDLE CreateSemaphoreW(LPSECURITY_ATTRIBUTES sa, LONG i, LONG m, LPCWSTR name) { (void)sa; (void)name; return w32_sem(i, m); }

BOOL ReleaseSemaphore(HANDLE h, LONG count, LPLONG previous)
{
    struct w32obj *o = w32_get(h, W32_SEM);
    if (!o) return FALSE;
    pthread_mutex_lock(&o->lock);
    if (count <= 0 || o->count + count > o->maxcount) {
        pthread_mutex_unlock(&o->lock);
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (previous) *previous = o->count;
    o->count += count;
    pthread_cond_broadcast(&o->cond);
    pthread_mutex_unlock(&o->lock);
    return TRUE;
}

/* ---------- CloseHandle ---------- */
BOOL CloseHandle(HANDLE h)
{
    struct w32obj *o = w32_get(h, 0);
    if (!o) return FALSE;
    switch (o->kind) {
    case W32_FILE:
        if (close(o->fd) != 0) { o->magic = 0; free(o); return w32_fail_errno(); }
        break;
    case W32_FIND:
        return FindClose(h);
    case W32_THREAD:
        /* Windows-এ থ্রেড চলতে থাকে — rozOS-এও: detach, শেষ হলে নিজে মুছবে না (ছোট ফাঁস, নিরাপদ) */
        pthread_mutex_lock(&o->lock);
        if (!o->joined) { o->joined = 1; pthread_detach(o->th); }
        if (!o->done) { o->magic = 0; pthread_mutex_unlock(&o->lock); return TRUE; }
        pthread_mutex_unlock(&o->lock);
        break;
    default:
        break;
    }
    o->magic = 0;
    pthread_cond_destroy(&o->cond);
    pthread_mutex_destroy(&o->lock);
    free(o);
    return TRUE;
}

/* ---------- Interlocked ---------- */
LONG InterlockedIncrement(LONG volatile *p) { return __atomic_add_fetch(p, 1, __ATOMIC_SEQ_CST); }
LONG InterlockedDecrement(LONG volatile *p) { return __atomic_sub_fetch(p, 1, __ATOMIC_SEQ_CST); }
LONG InterlockedExchange(LONG volatile *p, LONG v) { return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST); }
LONG InterlockedExchangeAdd(LONG volatile *p, LONG v) { return __atomic_fetch_add(p, v, __ATOMIC_SEQ_CST); }
LONG InterlockedCompareExchange(LONG volatile *p, LONG v, LONG cmp)
{
    __atomic_compare_exchange_n(p, &cmp, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return cmp;   /* আগের মান */
}
LONGLONG InterlockedIncrement64(LONGLONG volatile *p) { return __atomic_add_fetch(p, 1, __ATOMIC_SEQ_CST); }
LONGLONG InterlockedDecrement64(LONGLONG volatile *p) { return __atomic_sub_fetch(p, 1, __ATOMIC_SEQ_CST); }
LONGLONG InterlockedExchange64(LONGLONG volatile *p, LONGLONG v) { return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST); }
LONGLONG InterlockedExchangeAdd64(LONGLONG volatile *p, LONGLONG v) { return __atomic_fetch_add(p, v, __ATOMIC_SEQ_CST); }
LONGLONG InterlockedCompareExchange64(LONGLONG volatile *p, LONGLONG v, LONGLONG cmp)
{
    __atomic_compare_exchange_n(p, &cmp, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return cmp;
}
PVOID InterlockedExchangePointer(PVOID volatile *p, PVOID v) { return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST); }
PVOID InterlockedCompareExchangePointer(PVOID volatile *p, PVOID v, PVOID cmp)
{
    __atomic_compare_exchange_n(p, &cmp, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return cmp;
}

/* ---------- MessageBox ---------- */
#ifndef ROZWIN32_MSGBOX
#define ROZWIN32_MSGBOX "/usr/bin/rozwin32-msgbox"
#endif

static int w32_first_button(UINT type)
{
    switch (type & 0xF) { case MB_YESNO: case MB_YESNOCANCEL: return IDYES; default: return IDOK; }
}

int MessageBoxA(HWND owner, LPCSTR text, LPCSTR caption, UINT type)
{
    pid_t pid;
    int st;
    char tbuf[16];
    (void)owner;
    if (!text) text = "";
    if (!caption) caption = "Error";
    snprintf(tbuf, sizeof tbuf, "%u", type);
    fflush(stdout);
    fflush(stderr);
    pid = fork();
    if (pid == 0) {
        execl(ROZWIN32_MSGBOX, "rozwin32-msgbox", caption, text, tbuf, (char *)NULL);
        _exit(127);
    }
    if (pid > 0) {
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
        if (WIFEXITED(st)) {
            int c = WEXITSTATUS(st);
            if (c == IDOK || c == IDCANCEL || c == IDYES || c == IDNO) return c;
        }
    }
    /* জানালা দেখানো গেল না (প্যাকেজ নেই / ডেস্কটপ নেই): লেখাটা stderr-এ, প্রথম বোতামের উত্তর */
    fprintf(stderr, "[%s] %s\n", caption, text);
    return w32_first_button(type);
}

int MessageBoxW(HWND owner, LPCWSTR text, LPCWSTR caption, UINT type)
{
    char *t = w32_wdup(text ? text : L""), *c = w32_wdup(caption ? caption : L"Error");
    int r = MessageBoxA(owner, t ? t : "", c ? c : "Error", type);
    free(t);
    free(c);
    return r;
}

void OutputDebugStringA(LPCSTR s) { if (s) { fputs(s, stderr); fflush(stderr); } }
void OutputDebugStringW(LPCWSTR s) { char *u = w32_wdup(s); if (u) { OutputDebugStringA(u); free(u); } }

/* ---------- পরিবেশ, তথ্য ---------- */
DWORD GetEnvironmentVariableA(LPCSTR name, LPSTR buf, DWORD size)
{
    const char *v = name ? getenv(name) : NULL;
    if (!v) { SetLastError(ERROR_ENVVAR_NOT_FOUND); return 0; }
    return w32_put_a(v, buf, size);
}

DWORD GetEnvironmentVariableW(LPCWSTR name, LPWSTR buf, DWORD size)
{
    char *n = w32_wdup(name);
    const char *v = n ? getenv(n) : NULL;
    free(n);
    if (!v) { SetLastError(ERROR_ENVVAR_NOT_FOUND); return 0; }
    return w32_put_w(v, buf, size);
}

BOOL SetEnvironmentVariableA(LPCSTR name, LPCSTR value)
{
    if (!name) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    return w32_ok(value ? setenv(name, value, 1) : unsetenv(name));
}

BOOL SetEnvironmentVariableW(LPCWSTR name, LPCWSTR value)
{
    char *n = w32_wdup(name), *v = value ? w32_wdup(value) : NULL;
    BOOL r = SetEnvironmentVariableA(n, v);
    free(n);
    free(v);
    return r;
}

void ExitProcess(UINT code) { exit((int)code); }

void GetSystemInfo(LPSYSTEM_INFO si)
{
    long n;
    if (!si) return;
    memset(si, 0, sizeof *si);
    n = sysconf(_SC_NPROCESSORS_ONLN);
    si->wProcessorArchitecture = 9;   /* PROCESSOR_ARCHITECTURE_AMD64 */
    si->dwPageSize = 4096;
    si->dwAllocationGranularity = 65536;
    si->dwNumberOfProcessors = n > 0 ? (DWORD)n : 1;
    si->dwActiveProcessorMask = si->dwNumberOfProcessors >= 64 ? ~(DWORD_PTR)0 : (((DWORD_PTR)1 << si->dwNumberOfProcessors) - 1);
    si->dwProcessorType = 8664;
    si->lpMinimumApplicationAddress = (LPVOID)0x10000;
    si->lpMaximumApplicationAddress = (LPVOID)0x7FFFFFFEFFFFull;
}

static const char *w32_hostname(void)
{
    static char h[64];
    FILE *f;
    if (h[0]) return h;
    f = fopen("/etc/hostname", "r");
    if (f) { if (fgets(h, sizeof h, f)) h[strcspn(h, "\r\n")] = 0; fclose(f); }
    if (!h[0]) snprintf(h, sizeof h, "rozos");
    return h;
}

BOOL GetComputerNameA(LPSTR buf, LPDWORD size)
{
    DWORD r;
    if (!size) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    r = w32_put_a(w32_hostname(), buf, *size);
    if (!buf || r >= *size) { *size = r; SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
    *size = r;
    return TRUE;
}

BOOL GetComputerNameW(LPWSTR buf, LPDWORD size)
{
    DWORD r;
    if (!size) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    r = w32_put_w(w32_hostname(), buf, *size);
    if (!buf || r >= *size) { *size = r; SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
    *size = r;
    return TRUE;
}

BOOL Beep(DWORD freq, DWORD ms) { (void)freq; (void)ms; return TRUE; }

/* ---------- MultiByteToWideChar / WideCharToMultiByte ---------- */
int MultiByteToWideChar(UINT cp, DWORD flags, LPCSTR s, int n, LPWSTR out, int outn)
{
    size_t k;
    (void)cp; (void)flags;
    if (!s) { SetLastError(ERROR_INVALID_PARAMETER); return 0; }
    /* n = -1: শেষের '\0'-সহ গোনে (Windows-এর মতো) */
    k = w32_u2w(s, n < 0 ? (long)strlen(s) + 1 : n, NULL, 0);
    if (outn == 0) return (int)k;
    if (!out || (int)k > outn) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
    w32_u2w(s, n < 0 ? (long)strlen(s) + 1 : n, out, (size_t)outn);
    return (int)k;
}

int WideCharToMultiByte(UINT cp, DWORD flags, LPCWSTR s, int n, LPSTR out, int outn, LPCSTR defchar, LPBOOL used)
{
    size_t k;
    long len;
    (void)cp; (void)flags; (void)defchar;
    if (used) *used = FALSE;
    if (!s) { SetLastError(ERROR_INVALID_PARAMETER); return 0; }
    len = n < 0 ? (long)wcslen(s) + 1 : n;
    k = w32_w2u(s, len, NULL, 0);
    if (outn == 0) return (int)k;
    if (!out || (int)k > outn) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
    w32_w2u(s, len, out, (size_t)outn);
    return (int)k;
}
