/* rozOS — ext3-এর journal (JBD2 বিন্যাস), fs/journal.c (ধাপ ৪১ণ) */
#ifndef ROZOS_JOURNAL_H
#define ROZOS_JOURNAL_H

#include <stdint.h>

struct block_device;

/* mount-এর আগে: journal-এর পুরো হওয়া বদলগুলো আসল জায়গায় বসানো (replay), তারপর needs_recovery চিহ্ন মোছা।
 * sb_raw: ডিস্কের superblock (১০২৪ বাইট), সফল হলে নতুনটা। ফেরত: 0 = হলো; 1 = হলো, তবে পুরো fsck দরকার;
 * <0 = হলো না (journal-এর কাঠামো বা কোনো ঠিকানা ভুল হলে ডিস্কে কিছুই লেখা হয়নি) */
int journal_recover(struct block_device *dev, uint8_t *sb_raw);

/* ---------- ধাপ ৪১থ: journal-এ লেখা ----------
 * journal_* সব সেই ডিস্কের mount-এর lock-এর ভেতরে (vfs_dev_hold, ধাপ ৪১স); fs_sync বাইরে থেকে। j = NULL (journal ছাড়া ডিস্ক) হলে read/write সরাসরি block layer-এ */
struct journal;
/* sb_raw: ext2-র হাতের superblock (চলতি থাকে); max_op: একটা কাজে সবচেয়ে বেশি যত metadata block বদলাতে পারে;
 * ro: journal লেখায় ভুল হলে 1 হয় (ফাইলসিস্টেম শুধু-পড়া)। NULL = চালু করা গেল না (কারণ লেখা হয়) */
struct journal *journal_start(struct block_device *dev, uint8_t *sb_raw, uint32_t max_op, int *ro);
int  journal_stop(struct journal *j);                 /* শেষ commit, log খালি, সব মুক্ত; <0 = পরিষ্কারভাবে হয়নি */
int  journal_read(struct journal *j, struct block_device *dev, uint64_t off, void *buf, size_t len);
int  journal_write(struct journal *j, struct block_device *dev, uint64_t off, const void *buf, size_t len);
void journal_forget(struct journal *j, uint32_t blk);  /* metadata block মুক্ত হলো */
void journal_older(struct journal *j, uint32_t blk, uint8_t *bits);   /* bits |= commit না-হওয়া বদলের আগের bitmap */
void journal_room(struct journal *j);                 /* একটা কাজের শুরুতে: চলতি transaction বড় হলে আগে commit */
int  journal_commit_now(struct journal *j);           /* 1 = commit হলো (আটকে থাকা মুক্ত block পাওয়া যাবে) */
uint32_t journal_gen(const struct journal *j);        /* প্রতি commit-এ বাড়ে */
void journal_info(const struct journal *j);           /* kmon disks */

/* ধাপ ৪১ধ: বানানোর জন্য — off-এ blocks-টা block-এর খালি journal-এর superblock (uuid = ফাইলসিস্টেমের) */
int journal_blank(struct block_device *dev, uint64_t off, uint32_t bs, uint32_t blocks, const uint8_t *uuid);
/* ডিস্কের journal-টা পড়ে যাচাই (কিছু বদলায় না): কয়টা block, বা <0 = নষ্ট */
int journal_size(struct block_device *dev, const uint8_t *sb_raw);

/* ধাপ ৪১ফ: ফাইলসিস্টেম বড় হলে — max_op-এর কাজ এই journal-এ ধরে কিনা; নতুন মাপ জানানো; অসম্পূর্ণ বদলের পরে থামানো (শুধু-পড়া) */
int  journal_fits(const struct journal *j, uint32_t max_op);
void journal_resized(struct journal *j, uint32_t max_op);
void journal_give_up(struct journal *j);

/* sync/fsync: dev-এর (NULL = সব) journal commit, তারপর block_sync */
int fs_sync(struct block_device *dev);

#endif
