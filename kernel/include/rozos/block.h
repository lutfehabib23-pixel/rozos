/* rozOS — ব্লক ডিভাইস স্তর
 *
 * ডিস্ক ড্রাইভার (AHCI, পরে ATA PIO, NVMe) নিচে, ফাইলসিস্টেম (ext2) ওপরে। ড্রাইভার
 * শুধু "sector n থেকে count টা পড়ো/লেখো" দেয়; বাকিটা এই স্তরের:
 *   - নাম (sda, sdb ...) আর /dev-এ কাঁচা ডিভাইস ফাইল
 *   - বাইট-ভিত্তিক পড়া/লেখা (block_read_bytes) — sector-এর মাঝখান থেকেও
 *   - 4 KiB-এর cache: পড়া দ্রুত। ধাপ ২৫খ থেকে write-back — ছোট লেখা cache-এ জমে,
 *     "bflush" থ্রেড ~২ সেকেন্ডে ঠিকানার ক্রমে বড় কমান্ডে লেখে; sync/umount/reboot/
 *     poweroff সাথে সাথে লেখে। বড় একটানা লেখা সরাসরি ডিস্কে।
 *   - ধাপ ১১খ: partition (sda1, sda2 ...) — নিজস্ব ড্রাইভার নেই, parent ডিস্কের একটা
 *     অংশ; পড়া/লেখা parent-এর cache দিয়েই যায়, তাই /dev/sda আর /dev/sda2 সবসময় এক। */
#ifndef ROZOS_BLOCK_H
#define ROZOS_BLOCK_H

#include <stdint.h>
#include <stddef.h>

#define BLOCK_MAX_DEVICES 32      /* ধাপ ১১খ: ডিস্ক + partition (আগে 8) */
#define BLOCK_NAME_MAX    16

struct block_device;

struct block_ops {
    /* ফেরত: 0 = সফল, <0 = -ERRNO */
    int (*read)(struct block_device *dev, uint64_t lba, uint32_t count, void *buf);
    int (*write)(struct block_device *dev, uint64_t lba, uint32_t count, const void *buf);
    int (*flush)(struct block_device *dev);          /* ডিস্কের নিজস্ব cache খালি করা */
    /* ধাপ ৩৭প (ঐচ্ছিক): কার্নেল প্যানিকের সময় লেখা — ইন্টারাপ্ট বন্ধ, অন্য কোর থামা: ঘুম নয় (polling), lock
     * শুধু trylock (না পেলে -EBUSY), লিখে flush। NULL = এই ডিস্কে ক্র্যাশ-লগ হয় না */
    int (*panic_write)(struct block_device *dev, uint64_t lba, uint32_t count, const void *buf);
};

struct block_device {
    char     name[BLOCK_NAME_MAX];
    char     model[41];                              /* ডিস্কের মডেলের নাম */
    uint32_t sector_size;                            /* সাধারণত 512 */
    uint64_t sector_count;
    const struct block_ops *ops;
    void    *driver_data;
    /* পরিসংখ্যান */
    uint64_t reads, writes, cache_hits, cache_misses;
    /* ধাপ ১১খ: partition হলে parent != NULL, ops == NULL */
    struct block_device *parent;
    uint64_t start_lba;                              /* parent-এর sector-এ */
    uint32_t part_number;                            /* 1, 2 ... */
    char     part_type[24];                          /* "EFI System", "Linux data", "FAT32" ... */
    char     part_label[40];                         /* GPT-র নাম (ASCII) */
    /* ডিস্কের জন্য: partition table ("gpt", "mbr", "" = নেই) আর কয়টা partition */
    char     table[8];
    uint32_t partitions;
    /* ধাপ ১৫খ */
    int      read_only;                              /* লেখা -EROFS (আসল কম্পিউটারের অন্য OS-এর ডিস্ক) */
    int      removable;                              /* USB পেন ড্রাইভ ইত্যাদি */
    int      offline;                                /* খুলে নেওয়া হয়েছে — পড়া/লেখা -ENODEV */
    int      batch_depth;                            /* ধাপ ২৪ঘ (২৪চ থেকে ব্যবহার নেই) */
    /* ধাপ ৩০ক: GPT-র GUID (ডিস্কের বাইট-ক্রমে; MBR/না থাকলে সব শূন্য) — ডিস্কে disk_guid,
     * partition-এ part_guid। বুটের ডিস্ক চেনায় (installer-এর "disk id") */
    uint8_t  disk_guid[16];
    uint8_t  part_guid[16];
    /* ধাপ ৩৬ণ: read-ahead — পরের প্রত্যাশিত chunk (4 KiB) আর এখনকার জানালা (chunk) */
    uint64_t ra_next;
    uint32_t ra_win;
    /* ধাপ ৩৮ঢ: ডিস্ক নিজে যা জানায় — 0 অজানা, 1 SSD (ঘোরে না), >1 = ঘূর্ণন (rpm) */
    uint32_t rotation;
    /* ধাপ ৪১ঠ: পেছনে লেখা — শুধু আসল ডিস্কে (partition-এ নয়), block_lock-এর ভেতরে বদলায় */
    volatile uint32_t dirty_n, wb_n;                 /* না-লেখা chunk; এই মুহূর্তে ডিস্কে যাচ্ছে এমন chunk */
    volatile uint32_t lost_seq;                      /* না-লেখা ডেটা হারালে বাড়ে (block_dev_err_seq) */
    int      flushing, fl_busy;                      /* একটা লেখার কমান্ড চলছে; একটা bflush এই ডিস্কে ব্যস্ত */
    int      io_busy;                                /* lock ছাড়া কয়টা পড়া চলছে */
    uint64_t wb_pos, wb_sweep_ms;                    /* পরের লেখার জায়গা (ঠিকানার ক্রমে), এই ঘোরার শুরু */
    uint32_t wb_rate;                                /* মাপা লেখার গতি (KiB/সে.) */
    /* ধাপ ৪১ল: CD/DVD — optical = 1; session_lba = শেষ session কোথায় শুরু (২০৪৮-এর sector) */
    int      optical;
    uint32_t session_lba;
};

/* ধাপ ৩৬ণ: read-ahead আর cache-এর হিসাব */
struct block_ra_stats {
    uint64_t commands;            /* read-ahead-এর বড় পড়ার কমান্ড */
    uint64_t chunks;              /* সেগুলোয় কত 4 KiB */
    uint64_t reclaimed_pages;     /* RAM কম হওয়ায় ফেরত দেওয়া পেজ */
    uint64_t cache_bytes;         /* এখন cache-এর হাতে */
    uint64_t cache_max_bytes;     /* সর্বোচ্চ */
};
void block_ra_get_stats(struct block_ra_stats *out);

/* ড্রাইভার নিবন্ধন: নাম নিজে দেয় ("sd" + a, b, c ...), /dev-এও যোগ করে */
int block_register(struct block_device *dev, const char *prefix);
/* ধাপ ১১খ: partition নিবন্ধন — part->parent, start_lba, sector_count, part_number আগে বসানো;
 * নাম = parent-এর নাম + নম্বর ("sda2"), /dev-এও যোগ হয় */
int block_register_partition(struct block_device *part);
int block_release(struct block_device *disk);     /* ধাপ ৩৮ণ: খুলে নেওয়া ডিস্ক তালিকা থেকে (নাম আবার পাওয়া যায়) */
/* ধাপ ১১খ: ডিস্কের GPT বা MBR পড়ে partition-গুলো নিবন্ধন; ফেরত: কয়টা পাওয়া গেল */
int partition_scan(struct block_device *disk);
/* ধাপ ৩০ক: partition table আবার পড়া (installer নতুন GPT লেখার পরে)। ডিস্কের কোনো
 * partition mount থাকলে -EBUSY। পুরোনো partition-গুলো offline, নতুন table-এর একই
 * নম্বর আগের struct/নামেই ফেরে (sdb1 …), তাই devfs-এর নাম স্থির থাকে। ফেরত: কয়টা পাওয়া গেল */
int partition_rescan(struct block_device *disk);
size_t block_device_count(void);
struct block_device *block_device_at(size_t index);
struct block_device *block_find(const char *name);

/* sector-ভিত্তিক (cache হয়ে) */
int block_read(struct block_device *dev, uint64_t lba, uint32_t count, void *buf);
int block_write(struct block_device *dev, uint64_t lba, uint32_t count, const void *buf);
/* বাইট-ভিত্তিক — offset/len যেকোনো হতে পারে */
int block_read_bytes(struct block_device *dev, uint64_t offset, void *buf, size_t len);
int block_write_bytes(struct block_device *dev, uint64_t offset, const void *buf, size_t len);
/* ধাপ ২৪গ: cache এড়িয়ে বড় একটানা লেখা (sector-এর গুণিতক) */
/* ধাপ ২৪ঘ-এর batch; ধাপ ২৫খ: begin কিছু করে না, end সেই ডিস্কের জমা লেখা পাঠায় */
void block_batch_begin(struct block_device *dev);
int  block_batch_end(struct block_device *dev);
int block_write_direct(struct block_device *dev, uint64_t offset, const void *buf, size_t len);
/* ধাপ ১৫খ: ডিস্ক (বা partition-এর ডিস্ক) শুধু পড়া যায় কিনা */
int block_is_read_only(struct block_device *dev);

int block_sync(struct block_device *dev);           /* NULL = সব ডিভাইস; আগে cache-এর dirty অংশ */
uint32_t block_dev_err_seq(struct block_device *dev);   /* ধাপ ৪১ঠ: শুধু এই ডিস্কের */
/* ধাপ ৪১ঠ: বড় লেখা এখন cache-এ জমে, bflush পেছনে লেখে। অনেক জমলে লেখক এখানে (কোনো lock না ধরে) অপেক্ষা করে */
int  block_must_wait(struct block_device *dev, size_t len);
void block_throttle(struct block_device *dev, size_t len);
/* ধাপ ৪১ঠ: ডিস্কের এই অংশ cache-এ আনা, পড়ার সময় block_lock ছাড়া। শুধু cache গরম করা — ভুল হলেও ক্ষতি নেই */
int  block_range_cached(struct block_device *dev, uint64_t offset, size_t len);
void block_prefetch(struct block_device *dev, uint64_t offset, size_t len);
/* ধাপ ৪২ঝ: পুরোটা cache-এ থাকলে কপি (0), নইলে -EAGAIN; ডিস্কে যায় না */
int block_read_cached(struct block_device *dev, uint64_t offset, void *buf, size_t len);
uint32_t block_err_seq(void);                       /* ধাপ ৪১জ: না-লেখা ডেটা হারানোর গণনা */

/* ধাপ ২৫খ: write-back cache-এর হিসাব (kmon usbstat) */
struct block_wb_stats {
    uint64_t cached_writes;      /* cache-এ জমা ছোট লেখা */
    uint64_t absorbed;           /* আগে থেকেই dirty chunk-এ আবার লেখা (ডিস্কে একবারই যাবে) */
    uint64_t commands;           /* flush-এ ডিস্ক কমান্ড */
    uint64_t chunks;             /* flush-এ লেখা 4 KiB chunk */
    uint64_t flushes;            /* bflush কতবার জেগে লিখল */
    uint64_t forced;             /* অনেক জমায় লেখক নিজেই লিখল */
    uint64_t errors, lost_chunks;
    uint64_t dirty_kib;          /* এই মুহূর্তে না-লেখা */
    int enabled;                 /* bflush চালু */
};
void block_wb_get_stats(struct block_wb_stats *out);
void block_wb_reset_stats(void);
/* ধাপ ২০গ: বুট থেকে ডিস্কে পড়া/লেখা বাইট, cache-এ কত, তার কত এখনো লেখা বাকি */
void block_io_stats(uint64_t *read_bytes, uint64_t *write_bytes, uint64_t *cache_bytes, uint64_t *dirty_bytes);

#endif
