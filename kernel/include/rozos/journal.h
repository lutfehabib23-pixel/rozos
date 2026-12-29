/* rozOS — ext3-এর journal (JBD2 বিন্যাস), fs/journal.c (ধাপ ৪১ণ) */
#ifndef ROZOS_JOURNAL_H
#define ROZOS_JOURNAL_H

#include <stdint.h>

struct block_device;

/* mount-এর আগে: journal-এর পুরো হওয়া বদলগুলো আসল জায়গায় বসানো (replay), তারপর needs_recovery চিহ্ন মোছা।
 * sb_raw: ডিস্কের superblock (১০২৪ বাইট), সফল হলে নতুনটা। ফেরত: 0 = হলো; 1 = হলো, তবে পুরো fsck দরকার;
 * <0 = হলো না (journal-এর কাঠামো বা কোনো ঠিকানা ভুল হলে ডিস্কে কিছুই লেখা হয়নি) */
int journal_recover(struct block_device *dev, uint8_t *sb_raw);

#endif
