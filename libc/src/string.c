/* rozlibc — string.h ও ctype.h */

#include <string.h>
#include <stdlib.h>
#include <ctype.h>

#if defined(__SSE2__) && !defined(__TINYC__)
/* ধাপ ৪০দ: ১৬ বাইট করে (SSE2)। আগে memset/memcmp সবসময় আর memcpy ৮-এর ঘরে না মিললে এক বাইট করে চলত — ছবি, ভিডিও
 * আর নেটওয়ার্কের বড় কপিতে কয়েক গুণ ধীর। LIBC_CFLAGS-এর -fno-builtin না থাকলে gcc লুপকে আবার এই ফাংশনেরই ডাক বানাত। */
#include <stdint.h>
#include <emmintrin.h>

typedef uint64_t __attribute__((may_alias, aligned(1))) u64u;
typedef uint32_t __attribute__((may_alias, aligned(1))) u32u;
typedef uint16_t __attribute__((may_alias, aligned(1))) u16u;
#define L(p) _mm_loadu_si128((const __m128i *)(p))
#define S(p, v) _mm_storeu_si128((__m128i *)(p), v)
#define SA(p, v) _mm_store_si128((__m128i *)(p), v)

/* ওভারল্যাপ হলেও ঠিক: সব পড়া লেখার আগে। n <= 32 */
static inline void small(unsigned char *d, const unsigned char *s, size_t n)
{
    if (n >= 16) { __m128i a = L(s), b = L(s + n - 16); S(d, a); S(d + n - 16, b); }
    else if (n >= 8) { uint64_t a = *(const u64u *)s, b = *(const u64u *)(s + n - 8); *(u64u *)d = a; *(u64u *)(d + n - 8) = b; }
    else if (n >= 4) { uint32_t a = *(const u32u *)s, b = *(const u32u *)(s + n - 4); *(u32u *)d = a; *(u32u *)(d + n - 4) = b; }
    else if (n >= 2) { uint16_t a = *(const u16u *)s, b = *(const u16u *)(s + n - 2); *(u16u *)d = a; *(u16u *)(d + n - 2) = b; }
    else if (n) *d = *s;
}

void *memmove(void *dst, const void *src, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    if (n <= 32) { small(d, s, n); return dst; }
    if ((uintptr_t)d - (uintptr_t)s >= n) {     /* সামনের দিকে: d < s, বা একে অন্যের বাইরে */
        __m128i first = L(s), last = L(s + n - 16);
        unsigned char *e = d + n - 16, *b = d;
        size_t skip = 16 - ((uintptr_t)d & 15);
        s += skip; d += skip;
        for (; d + 64 <= e; d += 64, s += 64) {
            __m128i w = L(s), x = L(s + 16), y = L(s + 32), z = L(s + 48);
            SA(d, w); SA(d + 16, x); SA(d + 32, y); SA(d + 48, z);
        }
        for (; d < e; d += 16, s += 16) SA(d, L(s));
        S(e, last);
        S(b, first);
    } else {
        __m128i first = L(s), last = L(s + n - 16);
        unsigned char *b = d, *q = d + n;
        const unsigned char *p = s + n;
        size_t skip = (uintptr_t)q & 15;
        if (!skip) skip = 16;
        q -= skip; p -= skip;
        for (; q >= b + 16 + 64; q -= 64, p -= 64) {
            __m128i w = L(p - 16), x = L(p - 32), y = L(p - 48), z = L(p - 64);
            SA(q - 16, w); SA(q - 32, x); SA(q - 48, y); SA(q - 64, z);
        }
        for (; q > b + 16; q -= 16, p -= 16) SA(q - 16, L(p - 16));
        S(b, first);
        S(b + n - 16, last);
    }
    return dst;
}

void *memcpy(void *dst, const void *src, size_t n) { return memmove(dst, src, n); }

void *memset(void *dst, int c, size_t n)
{
    unsigned char *d = dst, *e = d + n;
    uint64_t v = (unsigned char)c * 0x0101010101010101ULL;
    __m128i x;
    if (n < 16) {
        if (n >= 8) { *(u64u *)d = v; *(u64u *)(e - 8) = v; }
        else if (n >= 4) { *(u32u *)d = (uint32_t)v; *(u32u *)(e - 4) = (uint32_t)v; }
        else if (n >= 2) { *(u16u *)d = (uint16_t)v; *(u16u *)(e - 2) = (uint16_t)v; }
        else if (n) *d = (unsigned char)c;
        return dst;
    }
    x = _mm_set1_epi8((char)c);
    S(d, x);
    d += 16 - ((uintptr_t)d & 15);
    for (; d + 64 <= e; d += 64) { SA(d, x); SA(d + 16, x); SA(d + 32, x); SA(d + 48, x); }
    for (; d + 16 <= e; d += 16) SA(d, x);
    S(e - 16, x);
    return dst;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *p = (const unsigned char *)a, *q = (const unsigned char *)b;
    for (; n >= 16; n -= 16, p += 16, q += 16) {
        unsigned m = (unsigned)_mm_movemask_epi8(_mm_cmpeq_epi8(L(p), L(q)));
        if (m != 0xffff) { int i = __builtin_ctz(~m); return p[i] - q[i]; }
    }
    for (; n; n--, p++, q++) if (*p != *q) return *p - *q;
    return 0;
}

#undef L
#undef S
#undef SA
#else
void *memcpy(void *dst, const void *src, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    /* ৮ বাইট করে (দুটোই aligned হলে) */
    if ((((unsigned long)d | (unsigned long)s) & 7) == 0) {
        while (n >= 8) {
            *(unsigned long *)d = *(const unsigned long *)s;
            d += 8; s += 8; n -= 8;
        }
    }
    while (n--) *d++ = *s++;
    return dst;
}

void *memmove(void *dst, const void *src, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    if (d == s || n == 0) return dst;
    if (d < s || d >= s + n) return memcpy(dst, src, n);
    while (n--) d[n] = s[n];
    return dst;
}

void *memset(void *dst, int c, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    while (n--) *d++ = (unsigned char)c;
    return dst;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *p = (const unsigned char *)a, *q = (const unsigned char *)b;
    for (; n; n--, p++, q++) {
        if (*p != *q) return *p - *q;
    }
    return 0;
}
#endif

void *memchr(const void *s, int c, size_t n)
{
    const unsigned char *p = (const unsigned char *)s;
    for (; n; n--, p++) {
        if (*p == (unsigned char)c) return (void *)p;
    }
    return NULL;
}

size_t strlen(const char *s)
{
    const char *p = s;
    while (*p) p++;
    return (size_t)(p - s);
}

size_t strnlen(const char *s, size_t max)
{
    size_t n = 0;
    while (n < max && s[n]) n++;
    return n;
}

char *strcpy(char *dst, const char *src)
{
    char *d = dst;
    while ((*d++ = *src++)) {}
    return dst;
}

char *strncpy(char *dst, const char *src, size_t n)
{
    size_t i = 0;
    for (; i < n && src[i]; i++) dst[i] = src[i];
    for (; i < n; i++) dst[i] = '\0';
    return dst;
}

char *strcat(char *dst, const char *src)
{
    strcpy(dst + strlen(dst), src);
    return dst;
}

char *strncat(char *dst, const char *src, size_t n)
{
    char *d = dst + strlen(dst);
    while (n-- && *src) *d++ = *src++;
    *d = '\0';
    return dst;
}

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t n)
{
    for (; n; n--, a++, b++) {
        if (*a != *b || !*a) return (unsigned char)*a - (unsigned char)*b;
    }
    return 0;
}

int strcoll(const char *a, const char *b) { return strcmp(a, b); }

int strcasecmp(const char *a, const char *b)
{
    while (*a && tolower((unsigned char)*a) == tolower((unsigned char)*b)) { a++; b++; }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

int strncasecmp(const char *a, const char *b, size_t n)
{
    for (; n; n--, a++, b++) {
        int x = tolower((unsigned char)*a), y = tolower((unsigned char)*b);
        if (x != y || !*a) return x - y;
    }
    return 0;
}

char *strchr(const char *s, int c)
{
    for (;; s++) {
        if (*s == (char)c) return (char *)s;
        if (!*s) return NULL;
    }
}

char *strrchr(const char *s, int c)
{
    const char *last = NULL;
    for (;; s++) {
        if (*s == (char)c) last = s;
        if (!*s) return (char *)last;
    }
}

char *strstr(const char *hay, const char *needle)
{
    size_t n = strlen(needle);
    if (n == 0) return (char *)hay;
    for (; *hay; hay++) {
        if (*hay == *needle && !strncmp(hay, needle, n)) return (char *)hay;
    }
    return NULL;
}

size_t strspn(const char *s, const char *accept)
{
    size_t n = 0;
    while (s[n] && strchr(accept, s[n])) n++;
    return n;
}

size_t strcspn(const char *s, const char *reject)
{
    size_t n = 0;
    while (s[n] && !strchr(reject, s[n])) n++;
    return n;
}

char *strpbrk(const char *s, const char *accept)
{
    s += strcspn(s, accept);
    return *s ? (char *)s : NULL;
}

char *strtok_r(char *s, const char *delim, char **save)
{
    char *end;
    if (!s) s = *save;
    s += strspn(s, delim);
    if (!*s) { *save = s; return NULL; }
    end = s + strcspn(s, delim);
    if (*end) { *end = '\0'; *save = end + 1; } else { *save = end; }
    return s;
}

char *strtok(char *s, const char *delim)
{
    static char *save;
    return strtok_r(s, delim, &save);
}

char *strdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *d = (char *)malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}

char *strndup(const char *s, size_t n)
{
    size_t len = strnlen(s, n);
    char *d = (char *)malloc(len + 1);
    if (d) { memcpy(d, s, len); d[len] = '\0'; }
    return d;
}

/* ---------- ctype ---------- */

int isdigit(int c)  { return c >= '0' && c <= '9'; }
int islower(int c)  { return c >= 'a' && c <= 'z'; }
int isupper(int c)  { return c >= 'A' && c <= 'Z'; }
int isalpha(int c)  { return islower(c) || isupper(c); }
int isalnum(int c)  { return isalpha(c) || isdigit(c); }
int isblank(int c)  { return c == ' ' || c == '\t'; }
int isascii(int c)  { return (unsigned)c < 128; }      /* ধাপ ১৯ছ */
int toascii(int c)  { return c & 0x7f; }
int isspace(int c)  { return c == ' ' || (c >= '\t' && c <= '\r'); }
int iscntrl(int c)  { return (c >= 0 && c < 32) || c == 127; }
int isprint(int c)  { return c >= 32 && c < 127; }
int isgraph(int c)  { return c > 32 && c < 127; }
int ispunct(int c)  { return isgraph(c) && !isalnum(c); }
int isxdigit(int c) { return isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int tolower(int c)  { return isupper(c) ? c + 32 : c; }
int toupper(int c)  { return islower(c) ? c - 32 : c; }
