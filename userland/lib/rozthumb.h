/* rozOS — librozthumb (librozui-র ভেতরে): ছবির থাম্বনেইল, দ্রুত (ধাপ ২৮চ-১)
 *
 * তিন স্তর, দ্রুত থেকে ধীর:
 *   1. RAM — একই প্রোগ্রামে আবার চাইলে সাথে সাথে (ফোল্ডার আবার পড়লেও — Paste/Delete-এর পরে)
 *   2. ডিস্ক-ক্যাশ — $HOME/.cache/thumbnails/<hash>.rzt (১২৮×১০০ RGB, ~৩৮ KB), সর্বোচ্চ
 *      ২৫৬ MB (পুরোনোটা আগে মোছে)। চাবি = পুরো পথ + মাপ + বদলের সময় — ছবি বদলালে নতুন।
 *   3. তৈরি — JPEG-এর ভেতরের EXIF থাম্বনেইল (ফোন/ক্যামেরা, পুরো ছবি খুলতে হয় না),
 *      নইলে (২৮চ-২) JPEG-এর DC থেকে ১/৮ মাপ, নইলে পুরো ছবি খুলে ছোট করা (তারপর ডিস্ক-ক্যাশে)।
 *      EXIF orientation মেনে ঘোরানো। পেছনের থ্রেডে (rozthumb_request) — উইন্ডো থামে না।
 * গোপনীয়তা: নামের কোনো অংশ '.' দিয়ে শুরু হলে (লুকানো) ডিস্কে রাখা হয় না; ফোল্ডারে তালা
 * দিলে librozlock তার ভেতরের সব থাম্বনেইল ক্যাশ থেকে মোছে (ফাইলে মূল পথ লেখা থাকে)।
 *
 * ব্যবহার (প্রতি ফ্রেমে):
 *   int st;
 *   const gfx_surface *t = rozthumb_peek(path, size, mtime, &st);   // RAM-এ থাকলে
 *   if (st == ROZTHUMB_NONE && !made_one) made_one = rozthumb_make(path, size, mtime), redraw;
 * ফেরত surface লাইব্রেরির — free কোরো না, ফ্রেমের বাইরে রেখে দিও না।
 * লিংক: -lrozui -lrozgfx */
#ifndef ROZTHUMB_H_INCLUDED
#define ROZTHUMB_H_INCLUDED

#include "rozgfx.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ROZTHUMB_W 128
#define ROZTHUMB_H 100

enum { ROZTHUMB_NONE = 0, ROZTHUMB_OK = 1, ROZTHUMB_BAD = 2, ROZTHUMB_PENDING = 3 };   /* ২৮চ-২: PENDING = তৈরি হচ্ছে */

/* RAM-এ থাকলে surface (না থাকলে NULL); state = NONE (এখনো হয়নি) / OK / BAD (পড়া যায় না) */
const gfx_surface *rozthumb_peek(const char *path, long size, long mtime, int *state);
/* একটা থাম্বনেইল তৈরি (ডিস্ক-ক্যাশ → EXIF → পুরো ছবি); ফেরত state */
int rozthumb_make(const char *path, long size, long mtime);
/* ধাপ ২৮চ-২: পেছনের থ্রেডে তৈরি করতে বলা (সাথে সাথে ফেরে); শেষে চাওয়াটা আগে হয় —
 * তাই প্রতি ফ্রেমে দেখা ছবিগুলো চাইলে সেগুলোই আগে আসে। NONE হলে তবেই তালিকায় যায় */
void rozthumb_request(const char *path, long size, long mtime);
/* তালিকায় আর তৈরি হচ্ছে মিলিয়ে কয়টা বাকি — > 0 হলে একটু পরে আবার আঁকো */
int rozthumb_pending(void);
/* EXIF orientation (১..৮) অনুযায়ী ঘোরানো নতুন surface (পুরোনোটা ছাড়ে); ফাইলের orientation */
gfx_surface *rozthumb_orient(gfx_surface *s, int orientation);
int rozthumb_file_orientation(const char *path);
/* ধাপ ২৮চ-৩: ইউজার এইমাত্র কিছু করল (চাকা, ক্লিক, কী) — পেছনের থ্রেড ২০০ ms থামে */
void rozthumb_busy(void);
/* নতুন থাম্বনেইল তৈরি হলে বাড়ে — বদলায়নি তো আবার আঁকার দরকার নেই */
unsigned rozthumb_generation(void);
/* maxw×maxh-এ মসৃণ করে ছোট করা কপি (একবার বানিয়ে মনে রাখে) — Files-এর ছোট ঘরের জন্য */
const gfx_surface *rozthumb_peek_fit(const char *path, long size, long mtime, int maxw, int maxh, int *state);
/* dir-এর ভেতরের সব থাম্বনেইল ভুলে যাওয়া (RAM আর ডিস্ক) — যেমন ফোল্ডারে তালা দেওয়ার পরে */
void rozthumb_forget_dir(const char *dir);
/* গণনা: RAM-এ কয়টা, তার মধ্যে কয়টা ডিস্ক-ক্যাশ থেকে, EXIF থেকে, পুরো ছবি খুলে */
void rozthumb_stats(int *in_ram, int *from_disk, int *from_exif, int *from_full);

#ifdef __cplusplus
}
#endif
#endif
