/* rozOS — rozlang.h: help আর C reference-এর একটাই ভাষার পছন্দ (ধাপ ৪০ড)
 *
 *   rozlang_get()        1 = বাংলা, 0 = ইংরেজি। ক্রম: পরিবেশ-চলক ROZ_LANG (bn/en),
 *                        $HOME/.config/rozlang.conf ("lang=bn"), তারপর পুরোনো
 *                        $HOME/.config/cref.conf (ধাপ ৪০ঞ — আগের পছন্দ হারায় না)
 *   rozlang_save(bn)     rozlang.conf-এ লেখা (~/.config না থাকলে বানায়); 0 বা -1
 *   rozlang_term_ok()    এই টার্মিনাল বাংলা দেখাতে পারে কিনা: rozterm TERM=rozos বসায়;
 *                        কার্নেলের লেখার কনসোল আর serial বাংলাকে '?' দেখায় — তখন ইংরেজি
 *
 * শুধু header (static ফাংশন) — rozhelp, cref, librozcref আর Settings একই নিয়ম পায়। */
#ifndef ROZLANG_H
#define ROZLANG_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static inline void rozlang_path_(char *p, size_t n, const char *file)
{
    const char *h = getenv("HOME");
    snprintf(p, n, "%s/.config/%s", h && *h ? h : "/root", file);
}

/* -1 = ফাইল নেই বা "lang=" লাইন নেই */
static inline int rozlang_read_(const char *file)
{
    char p[300], line[64];
    int r = -1;
    FILE *f;
    rozlang_path_(p, sizeof(p), file);
    f = fopen(p, "r");
    if (!f) return -1;
    while (fgets(line, sizeof(line), f)) {
        if (!strncmp(line, "lang=bn", 7)) r = 1;
        else if (!strncmp(line, "lang=en", 7)) r = 0;
    }
    fclose(f);
    return r;
}

static inline int rozlang_get(void)
{
    const char *e = getenv("ROZ_LANG");
    int r;
    if (e && *e) return !strcmp(e, "bn");
    r = rozlang_read_("rozlang.conf");
    if (r < 0) r = rozlang_read_("cref.conf");
    return r > 0;
}

static inline int rozlang_save(int bn)
{
    char d[300], p[300];
    const char *h = getenv("HOME");
    FILE *f;
    snprintf(d, sizeof(d), "%s/.config", h && *h ? h : "/root");
    mkdir(d, 0755);
    rozlang_path_(p, sizeof(p), "rozlang.conf");
    f = fopen(p, "w");
    if (!f) return -1;
    fprintf(f, "lang=%s\n", bn ? "bn" : "en");
    return fclose(f) == 0 ? 0 : -1;
}

static inline int rozlang_term_ok(void)
{
    const char *t = getenv("TERM");
    return t && !strcmp(t, "rozos");
}

#endif
