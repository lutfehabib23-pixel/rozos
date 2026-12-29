/* rozOS — ext2 ফাইলসিস্টেম (fs/ext2.c)
 * vfs_mount(path, "ext2", "sda") — arg হলো ব্লক ডিভাইসের নাম। */
#ifndef ROZOS_EXT2_H
#define ROZOS_EXT2_H

#include <rozos/vfs.h>

extern const struct filesystem ext2_filesystem;

/* ধাপ ২৪খ: নতুন ext2 বানানো (৪ KiB block, sparse_super) আর নাম যাচাই */
struct block_device;
/* progress (ঐচ্ছিক): প্রতি group শেষে (done, total) — ধাপ ২৪গ */
int ext2_mkfs(struct block_device *dev, const char *label, void (*progress)(unsigned done, unsigned total));
/* ধাপ ৪১ধ: ext3-এর journal। dev = mount করা ext2-র ডিভাইস ("/"-ও); যোগ করলে সাথে সাথে চালু */
int ext2_journal_add(struct block_device *dev);
int ext2_journal_remove(struct block_device *dev);
int ext2_journal_status(struct block_device *dev);  /* বিট 1 আছে, 2 চালু, 4 ভুলের পরে বন্ধ; মাপ (MiB) << 8 */
int ext2_mkfs_journal(struct block_device *dev, const char *label);   /* ext2_mkfs + journal */
/* ধাপ ৪১ফ: mount করা ext2-কে তার partition-এর শেষ পর্যন্ত বড় করা (journal লাগে) */
int ext2_grow(struct block_device *dev);
int ext2_has_label(struct block_device *dev, const char *label);

#endif
