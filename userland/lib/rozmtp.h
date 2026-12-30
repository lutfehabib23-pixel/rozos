/* rozOS — librozmtp: USB-তে লাগানো ফোন বা ক্যামেরার ফাইল (MTP/PTP) — ধাপ ৪১ভ
 *
 * কার্নেল শুধু বাইট পৌঁছায় (/dev/mtp0, kernel/drivers/usb/xhci.c); পুরো প্রোটোকল এখানে, তাই ফোনের
 * ভুল উত্তরে শুধু এই প্রোগ্রাম ব্যর্থ হয়, কার্নেল নয়। একসাথে একজনই ব্যবহার করে (lock ফাইল)।
 *
 *   struct mtp *m = mtp_open(err, sizeof(err));     // NULL = err-এ কারণ
 *   mtp_find(m, "DCIM/Camera", &o); mtp_list(m, o.storage, o.handle, fn, ctx);
 *   mtp_get(m, &o, fd); mtp_put(m, storage, parent, "a.jpg", fd, size, mtime);
 *   mtp_close(m);
 *
 * ব্যর্থ হলে ফাংশন -1 দেয়, কারণ mtp_error(m)-এ। ফোন থেকে মোছার কোনো ফাংশন ইচ্ছা করেই নেই। */
#ifndef ROZMTP_H
#define ROZMTP_H

#include <stddef.h>
#include <stdint.h>
#include <time.h>

#define MTP_ROOT 0xFFFFFFFFu             /* storage-এর মূল ফোল্ডার */
#define MTP_MAX_STORAGE 8
#define MTP_NAME 768                     /* ২৫৫টা UTF-16 একক = সর্বোচ্চ ৭৬৫ বাইট UTF-8 */

struct mtp;

struct mtp_storage {
    uint32_t id;
    uint64_t capacity, free_bytes;
    int read_only;
    char name[128];
};

struct mtp_obj {                         /* handle শুধু এই সংযোগেই খাটে (mtp_close পর্যন্ত) */
    uint32_t handle, storage, parent;
    int is_dir;
    uint64_t size;
    time_t mtime;                        /* 0 = ফোন জানায়নি */
    char name[MTP_NAME];
};

/* যন্ত্রের সাথে কথা বলার পথ — সাধারণত /dev/mtp0, `phone -T`-এ নকল ফোন */
struct mtp_io {
    void *ctx;
    long (*rd)(void *ctx, void *buf, size_t n, int ms);        /* একটা bulk IN; ms ০ = লম্বা অপেক্ষা; <0 = ভুল */
    long (*wr)(void *ctx, const void *buf, size_t n, int last); /* last: ডেটার শেষ (দরকারে শূন্য packet) */
    int  (*cancel)(void *ctx, uint32_t txid);                  /* চলতি কাজ বাতিল; -1 = যন্ত্র বোঝে না */
    void (*shut)(void *ctx);
};

/* অন্য প্রোগ্রাম ফোন ধরে থাকলে ৩ সেকেন্ড পর্যন্ত চায় (MTP_WANT ফাইল): বসে থাকা Files তখন ছেড়ে দেয় (ধাপ ৪১ম) */
#define MTP_WANT "/tmp/.rozmtp.want"
struct mtp *mtp_open(char *err, size_t errlen);
struct mtp *mtp_open_io(const struct mtp_io *io, char *err, size_t errlen);
void mtp_close(struct mtp *m);
const char *mtp_error(const struct mtp *m);
const char *mtp_maker(const struct mtp *m);
const char *mtp_model(const struct mtp *m);
const char *mtp_version(const struct mtp *m);

int mtp_storages(struct mtp *m, struct mtp_storage *out, int max);      /* কয়টা; 0 = ফোন লক বা অনুমতি দেয়নি */
/* প্রতিটা জিনিসের জন্য fn; fn ০ ছাড়া কিছু দিলে থামে আর সেটাই ফেরে */
int mtp_list(struct mtp *m, uint32_t storage, uint32_t parent, int (*fn)(void *ctx, const struct mtp_obj *o), void *ctx);
/* "DCIM/Camera/a.jpg" (প্রথম storage) বা "2:/Music"; মূল ফোল্ডারে handle = MTP_ROOT, is_dir = 1 */
int mtp_find(struct mtp *m, const char *path, struct mtp_obj *out);
int mtp_get(struct mtp *m, const struct mtp_obj *o, int fd);
int mtp_put(struct mtp *m, uint32_t storage, uint32_t parent, const char *name, int fd, uint64_t size, time_t mtime);

/* ধাপ ৪১ম: ফাইলের প্রথম n বাইট (EXIF পড়তে), আর ফোনের নিজের বানানো ছোট ছবি (JPEG; সব যন্ত্র দেয় না) */
int mtp_get_start(struct mtp *m, const struct mtp_obj *o, uint32_t n, int fd);
int mtp_get_thumb(struct mtp *m, uint32_t handle, int fd);
int mtp_ok(const struct mtp *m);         /* 0 = সংযোগ নষ্ট: বন্ধ করে আবার খুলুন */
/* অনেক ফাইল পরপর পাঠাতে: "নাম আছে কিনা" কলকারী নিজে দেখেছে, mtp_put আর গোটা তালিকা পড়ে না */
void mtp_names_checked(struct mtp *m, int on);

/* কপির অগ্রগতি; fn ০ ছাড়া কিছু দিলে কপি থামে (Ctrl+C, বাতিল বোতাম) */
void mtp_set_progress(struct mtp *m, int (*fn)(void *ctx, uint64_t done, uint64_t total), void *ctx);

/* ফোনের দেওয়া নাম → rozOS-এ নিরাপদ নাম ('/' , নিয়ন্ত্রণ-অক্ষর, "." আর ".." নয়; ২৫৫ বাইটের মধ্যে) */
void mtp_safe_name(const char *name, char *out, size_t n);

#endif
