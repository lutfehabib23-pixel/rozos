/* rozDroplet — তার-বাহিত প্রোটোকলের ধ্রুবক (বিস্তারিত PROTOCOL.md) আর daemon ↔ প্রোগ্রামের ছোট সাহায্যকারী */
#ifndef ROZDL_PROTO_H
#define ROZDL_PROTO_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>

#define DL_VERSION      "1.0.0"
#define DL_PORT         47474             /* UDP খোঁজা আর TCP সংযোগ — দুটোই */
#define DL_PROLOGUE     "rozDroplet/1"
#define DL_MAGIC        "RZDL"
#define DL_DISC_VER     1
#define DL_DISC_ASK     0x01              /* খোঁজার প্যাকেটে: "উত্তর দাও" */
#define DL_NAME_MAX     48
#define DL_TEXT_MAX     4000
#define DL_SOCK         "/tmp/.rozdropletd"

/* পরিবহনের ভেতরের বার্তা: type(1) id(8, big-endian) তারপর TLV: tag(1) len(2, big-endian) value */
enum {
    DLM_HELLO = 1,                        /* handshake-এর ২য়/৩য় বার্তার payload-ও এটা */
    DLM_TEXT = 2,
    DLM_ACK = 3,                          /* ref = যে বার্তা পৌঁছাল */
    DLM_PING = 4,
    DLM_PONG = 5,
    DLM_TYPING = 6,
    DLM_BYE = 7
    /* 16–31: ফাইল (ধাপ ২) */
};
enum {
    DLT_NAME = 1, DLT_TEXT = 2, DLT_REF = 3, DLT_TIME = 4, DLT_DEVICE = 5, DLT_VERSION = 6
};

/* daemon ↔ প্রোগ্রাম: এক লাইনে এক বার্তা, ঘর ট্যাবে আলাদা; লেখার ভেতরের \ ট্যাব নতুন-লাইন ঢাকা থাকে */
static inline void dl_esc(const char *in, char *out, size_t cap)
{
    size_t o = 0;
    for (; *in && o + 3 < cap; in++) {
        if (*in == '\\') { out[o++] = '\\'; out[o++] = '\\'; }
        else if (*in == '\n') { out[o++] = '\\'; out[o++] = 'n'; }
        else if (*in == '\t') { out[o++] = '\\'; out[o++] = 't'; }
        else if (*in == '\r') continue;
        else out[o++] = *in;
    }
    out[o] = 0;
}

static inline void dl_unesc(char *s)
{
    char *o = s;
    for (; *s; s++) {
        if (*s == '\\' && s[1]) {
            s++;
            *o++ = *s == 'n' ? '\n' : *s == 't' ? '\t' : *s;
        } else *o++ = *s;
    }
    *o = 0;
}

/* fingerprint: SHA-256(স্থায়ী পাবলিক চাবি)-র প্রথম ২০ বাইট থেকে ৫ ঘর × ৪ অঙ্ক — মুখে মিলিয়ে নেওয়ার জন্য */
static inline void dl_fingerprint(const uint8_t hash[32], char *out, size_t cap)
{
    int i;
    size_t o = 0;
    for (i = 0; i < 5 && o + 6 < cap; i++) {
        uint32_t v = ((uint32_t)hash[i * 4] << 24) | ((uint32_t)hash[i * 4 + 1] << 16) |
                     ((uint32_t)hash[i * 4 + 2] << 8) | hash[i * 4 + 3];
        o += (size_t)snprintf(out + o, cap - o, "%s%04u", i ? " " : "", (unsigned)(v % 10000u));
    }
}

static inline void dl_hex(const uint8_t *b, size_t n, char *out)
{
    static const char hx[] = "0123456789abcdef";
    size_t i;
    for (i = 0; i < n; i++) { out[2 * i] = hx[b[i] >> 4]; out[2 * i + 1] = hx[b[i] & 15]; }
    out[2 * n] = 0;
}

static inline int dl_unhex(const char *s, uint8_t *b, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        int v = 0, k;
        for (k = 0; k < 2; k++) {
            char c = s[2 * i + k];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0';
            else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
            else return -1;
        }
        b[i] = (uint8_t)v;
    }
    return 0;
}
#endif
