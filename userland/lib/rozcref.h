/* rozOS — rozcref: C সহায়িকার ডেটা পড়া (ধাপ ১৯ক)
 *
 * সহায়িকা থাকে /usr/share/cref-এর .ref ফাইলে (উৎস: docs/cref)। প্রতিটা ফাইলে অনেকগুলো এন্ট্রি:
 *
 *   @entry printf                 নাম (ফাংশন বা বিষয়)
 *   @also vprintf                 একই পাতায় আরও নাম (খুঁজলে এই পাতাই আসে)
 *   @header stdio.h               হেডার; ভাষার বিষয়ে "language"
 *   @syntax int printf(const char *format, ...);     (একাধিক লাইন হতে পারে)
 *   @summary Print formatted text.
 *   @desc                         এর পরের লাইনগুলো @ পর্যন্ত — ব্যাখ্যা
 *   @returns ...
 *   @see fprintf sprintf
 *   @check run | compile | none   যাচাই-টুল উদাহরণটা কী করবে (ডিফল্ট run)
 *   @input ...                    উদাহরণ চালানোর সময় stdin-এ যাবে (একাধিক লাইন)
 *   @example                      এর পরের লাইনগুলো @end পর্যন্ত — পুরো চালানো যায় এমন প্রোগ্রাম
 *   @end
 *
 * ব্যবহার করে: cref (টার্মিনাল), crefview (উইন্ডো), Code আর edit-এর Ctrl+F1। */
#ifndef ROZCREF_H
#define ROZCREF_H

#ifdef __cplusplus
extern "C" {
#endif

#define CREF_DIR "/usr/share/cref"

typedef struct cref_entry {
    char *name;
    char *also;          /* স্পেস দিয়ে আলাদা নাম, না থাকলে "" */
    char *header;        /* "stdio.h", "language" ... */
    char *syntax;        /* একাধিক লাইন '\n' দিয়ে */
    char *summary;
    char *desc;
    char *returns;
    char *see;
    char *example;
    char *check;         /* "run", "compile", "none" */
    char *input;
    const char *file;    /* কোন .ref ফাইল থেকে */
    int seq;             /* পড়ার ক্রম (ভাষার বিষয় এই ক্রমেই দেখানো হয়) */
    /* ধাপ ৪০ঞ: বাংলা (CREF_DIR/bn-এর .ref) — cref_set_lang summary/desc/returns/example এই দুইয়ের মধ্যে বদলায়।
     * [0] summary, [1] desc, [2] returns, [3] example; bn_text[k] NULL = বাংলা নেই (ইংরেজিই দেখায়) */
    char *en_text[4], *bn_text[4];
} cref_entry;

int  cref_load(const char *dir);                  /* NULL = CREF_DIR; এন্ট্রির সংখ্যা, ব্যর্থ হলে −1 */
int  cref_load_file(const char *path);            /* একটা ফাইল যোগ; এন্ট্রির সংখ্যা */
int  cref_count(void);
const cref_entry *cref_at(int i);                 /* হেডার, তারপর নাম অনুযায়ী সাজানো */
const cref_entry *cref_find(const char *name);    /* নাম বা @also; না পেলে NULL */
/* name/summary/desc/syntax-এ word আছে এমন এন্ট্রি (নামে মিল আগে); পাওয়া সংখ্যা */
int  cref_search(const char *word, const cref_entry **out, int max);
/* পড়ার মতো লেখা (প্রতিটা লাইন ≤ width অক্ষর); malloc করা — free করো */
char *cref_format(const cref_entry *e, int width);
/* হেডারের তালিকা (সাজানো); সংখ্যা ফেরত */
int  cref_headers(const char **out, int max);
/* ধাপ ১৭গ: C++-এর পাতা কিনা — @header "c++" (ভাষা) বা C++-এর লাইব্রেরি হেডার (iostream,
 * vector …, ".h" ছাড়া)। উদাহরণ .cpp, g++ দিয়ে বানাতে হয় */
int  cref_is_cpp(const cref_entry *e);

/* ধাপ ৪০ঞ: বাংলা সহায়িকা। cref_load CREF_DIR/bn-এর ফাইলও পড়ে (একই @entry নাম; শুধু @summary, @desc,
 * @returns আর মন্তব্য বাংলা করা @example)। ভাষা মনে থাকে ~/.config/cref.conf-এ ("lang=bn"); CREF_LANG=bn|en
 * পরিবেশ-চলক আগে মানা হয়। বাংলা না থাকা পাতা বাংলা মোডেও ইংরেজিতে। */
int  cref_set_lang(int bn);                       /* 1 = বাংলা, 0 = ইংরেজি; আগেরটা ফেরত */
int  cref_lang(void);                             /* 1 = বাংলা */
int  cref_has_bn(const cref_entry *e);
int  cref_bn_count(void);                         /* কয়টা পাতার বাংলা আছে */
void cref_save_lang(void);                        /* এখনকার ভাষা ~/.config/cref.conf-এ */

#ifdef __cplusplus
}
#endif

#endif
