/* rozOS — devfs: ডিভাইসগুলোকে /dev-এ ফাইল হিসেবে দেখানো
 *
 * ডিফল্ট ডিভাইস (devfs_init):
 *   /dev/null     লেখা হারায়, পড়লে শেষ (EOF)
 *   /dev/zero     পড়লে শূন্য বাইট
 *   /dev/console  লেখা → স্ক্রিন + serial; পড়া → কিবোর্ড/serial-এর ASCII অক্ষর
 *   /dev/serial0  COM1 সরাসরি
 *   /dev/kbd      কিবোর্ডের কাঁচা কী-কোড (int32, KEY_* সহ) — এডিটরের জন্য
 * পরে ড্রাইভাররা (ডিস্ক, নেটওয়ার্ক) devfs_register() দিয়ে নিজেদের যোগ করবে। */
#ifndef ROZOS_DEVFS_H
#define ROZOS_DEVFS_H

#include <stdint.h>
#include <stddef.h>
#include <rozos/vfs.h>

#define DEVFS_MAX_DEVICES 48   /* ধাপ ১৮ক: 32 → 48 (keyev ইত্যাদি) */

typedef int64_t (*devfs_read_fn)(void *ctx, uint64_t offset, void *buf, size_t len);
typedef int64_t (*devfs_write_fn)(void *ctx, uint64_t offset, const void *buf, size_t len);

int devfs_init(void);   /* ফাইলসিস্টেম নিবন্ধন + ডিফল্ট ডিভাইস */
int devfs_register(const char *name, devfs_read_fn read, devfs_write_fn write, void *ctx);
/* ধাপ ১৫ক: /dev থেকে সরানো (মডিউল বের হওয়ার সময়); খোলা থাকলে পড়া/লেখা -ENODEV দেয় */
int devfs_unregister(const char *name);
/* ধাপ ১৩: poll() — ডিভাইস এখন কোন ঘটনার জন্য তৈরি (VFS_POLL*); না দিলে IN|OUT ধরা হয় */
typedef int (*devfs_poll_fn)(void *ctx, int events);
int devfs_set_poll(const char *name, devfs_poll_fn poll);
int devfs_set_nobkl(const char *name);   /* ধাপ ৩৪ঙ-৫: ডিভাইসের op BKL ছাড়া (ড্রাইভারের নিজের lock) */
/* ধাপ ১৩: নাম দিয়ে ডিভাইস চেনা (ioctl/mmap-এ /dev/fb0 ধরার জন্য); না হলে NULL */
const char *devfs_vnode_name(struct vnode *vn);

extern const struct filesystem devfs_filesystem;

/* ধাপ ১২: serial টার্মিনালের মাপ (ESC[6n দিয়ে জিজ্ঞেস); 0 = পাওয়া গেছে */
#include <stdint.h>
int console_query_size(uint32_t *rows, uint32_t *cols);

#endif
