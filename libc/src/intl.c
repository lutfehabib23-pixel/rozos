/* rozlibc — libintl-এর ফাংশন (ধাপ ৪২as; libintl.h)
 *
 * rozOS-এ অনুবাদের ক্যাটালগ (.mo) নেই: সব ফাংশন মূল লেখাটাই ফেরত দেয় (n == 1 হলে একবচন, নইলে বহুবচন)।
 * হেডারের macro-গুলো একই কাজ করে; এগুলো থাকে যাতে লিংক-পরীক্ষা (configure, meson) আর ফাংশনের ঠিকানা কাজ করে।
 * textdomain(NULL) এখনকার নাম ফেরত দেয়; bindtextdomain/bind_textdomain_codeset দেওয়া মান মনে রাখে না (অনুবাদ নেই)। */
#include <libintl.h>
#include <string.h>

static char cur_domain[64] = "messages";

char *(gettext)(const char *msgid) { return (char *)msgid; }
char *(dgettext)(const char *domain, const char *msgid) { (void)domain; return (char *)msgid; }
char *(dcgettext)(const char *domain, const char *msgid, int category) { (void)domain; (void)category; return (char *)msgid; }

char *(ngettext)(const char *msgid, const char *plural, unsigned long n)
{
    return (char *)(n == 1 ? msgid : plural);
}

char *(dngettext)(const char *domain, const char *msgid, const char *plural, unsigned long n)
{
    (void)domain;
    return (char *)(n == 1 ? msgid : plural);
}

char *(dcngettext)(const char *domain, const char *msgid, const char *plural, unsigned long n, int category)
{
    (void)domain; (void)category;
    return (char *)(n == 1 ? msgid : plural);
}

char *(textdomain)(const char *domain)
{
    if (domain && domain[0]) {
        strncpy(cur_domain, domain, sizeof(cur_domain) - 1);
        cur_domain[sizeof(cur_domain) - 1] = '\0';
    }
    return cur_domain;
}

char *(bindtextdomain)(const char *domain, const char *dir) { (void)domain; return (char *)dir; }
char *(bind_textdomain_codeset)(const char *domain, const char *codeset) { (void)domain; return (char *)codeset; }
