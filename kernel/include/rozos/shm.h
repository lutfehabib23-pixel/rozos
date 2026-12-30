/* rozOS — shared memory (ধাপ ১৩): shm_open / mmap(MAP_SHARED) / shm_unlink
 * বিস্তারিত kernel/mm/shm.c-এর মাথায়। */
#ifndef ROZOS_SHM_H
#define ROZOS_SHM_H

#include <stdint.h>
#include <stddef.h>
#include <rozos/vfs.h>
#include <rozos/vmm.h>

#define SHM_NAME_MAX 63
#define SHM_MAX_SIZE (256ULL * 1024 * 1024)   /* একটা বস্তু সর্বোচ্চ 256 MiB */

struct shm_obj;

void shm_init(void);                          /* vmm-এ hook বসানো */
int  shm_open_fd(const char *name, int flags);   /* fd বা -ERRNO */
int  shm_unlink_name(const char *name);
struct shm_obj *shm_from_vnode(struct vnode *vn);   /* shm-এর vnode না হলে NULL */
struct shm_obj *shm_anon_create(uint64_t size);     /* MAP_SHARED|MAP_ANONYMOUS */
void shm_anon_done(struct shm_obj *o);
/* off (পেজ-সীমায়) থেকে len বাইট sp-এর va-তে VMM_SHARED দিয়ে ম্যাপ */
int  shm_map(struct shm_obj *o, struct vmm_space *sp, uint64_t va, uint64_t off,
             uint64_t len, uint32_t flags);
/* ধাপ ৪০জ: memfd_create — নামহীন বস্তুর fd (O_RDWR); flags = MFD_* */
#define MFD_CLOEXEC       0x01u
#define MFD_ALLOW_SEALING 0x02u
#define MFD_NOEXEC_SEAL   0x08u
#define MFD_EXEC          0x10u
#define F_SEAL_SEAL         0x01
#define F_SEAL_SHRINK       0x02
#define F_SEAL_GROW         0x04
#define F_SEAL_WRITE        0x08
#define F_SEAL_FUTURE_WRITE 0x10
int  shm_memfd_create(unsigned flags);
int  shm_seals(struct shm_obj *o);               /* বসানো সিল (memfd না হলে -EINVAL) */
int  shm_add_seals(struct shm_obj *o, int seals);

/* ধাপ ৪০জ: সাধারণ ফাইলের MAP_SHARED (বিস্তারিত shm.c-এর মাথায়) */
int  shm_file_map(struct vnode *vn, struct vmm_space *sp, uint64_t va, uint64_t off, uint64_t len,
                  uint32_t flags);                /* flags-এ VMM_NOWR নেই = লেখা হতে পারে */
int  shm_file_sync(struct vnode *vn);             /* NULL = সব ফাইল; ফেরত 0 বা -ERRNO */
int  shm_msync(struct vmm_space *sp, uint64_t start, uint64_t end);
void shm_file_sweep(void);                        /* আর ম্যাপ নেই এমন ফাইল: লিখে মুক্ত (munmap, exec, exit-এর পরে) */
/* vfs.c থেকে, vn-এর mount-এর lock ধরে, শুধু vn->fmap থাকলে: ম্যাপের পাতা আর read/write/truncate মেলানো */
void shm_file_read(struct vnode *vn, uint64_t off, void *buf, size_t len);
void shm_file_written(struct vnode *vn, uint64_t off, const void *buf, size_t len);
void shm_file_truncated(struct vnode *vn, uint64_t size);
void shm_dump(void);                          /* kmon: shm */

#endif
