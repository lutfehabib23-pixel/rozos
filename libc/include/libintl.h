/* rozlibc — libintl.h (ধাপ ১৬ক): অনুবাদ নেই — gettext মূল লেখাটাই ফেরত দেয় */
#ifndef _LIBINTL_H
#define _LIBINTL_H
#ifdef __cplusplus
extern "C" {
#endif
/* ধাপ ৪২as: আসল ফাংশনও আছে (libc/src/intl.c) — configure/meson "ngettext আছে কি" লিংক করে দেখে, আর কেউ কেউ
 * ঠিকানা নেয়। নিচের macro-গুলো আগের মতোই (একই কাজ, ডাক ছাড়াই); (নাম) লিখলে ফাংশনটা ডাকা হয় */
char *(gettext)(const char *msgid);
char *(dgettext)(const char *domain, const char *msgid);
char *(dcgettext)(const char *domain, const char *msgid, int category);
char *(ngettext)(const char *msgid, const char *plural, unsigned long n);
char *(dngettext)(const char *domain, const char *msgid, const char *plural, unsigned long n);
char *(dcngettext)(const char *domain, const char *msgid, const char *plural, unsigned long n, int category);
char *(textdomain)(const char *domain);
char *(bindtextdomain)(const char *domain, const char *dir);
char *(bind_textdomain_codeset)(const char *domain, const char *codeset);
#define gettext(s)                ((char *)(s))
#define dgettext(d, s)            ((char *)(s))
#define dcgettext(d, s, c)        ((char *)(s))
#define ngettext(s, p, n)         ((char *)((n) == 1 ? (s) : (p)))
#define dngettext(d, s, p, n)     ((char *)((n) == 1 ? (s) : (p)))
#define dcngettext(d, s, p, n, c) ((char *)((n) == 1 ? (s) : (p)))
/* ধাপ ৪২as: textdomain আর macro নয় — ফাংশনটা দেওয়া নাম মনে রাখে (textdomain(NULL) সেটা দেয়; আগে সবসময় "messages") */
#define bindtextdomain(d, dir)    ((char *)(dir))
#define bind_textdomain_codeset(d, c) ((char *)(c))
#ifdef __cplusplus
}
#endif
#endif
