/* rozOS — /dev/fb0: ফ্রেমবাফার ইউজার প্রোগ্রামের জন্য (ধাপ ১৩, rozos/fbdev.h)
 *
 *   ioctl(fd, FBIO_ROZ_GETINFO, &info)   মাপ, pitch, bpp, রঙের বিন্যাস (struct rozos_fb_info)
 *   mmap(NULL, info.size, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0)
 *                                        পর্দার পিক্সেল সরাসরি (write-combining, VMM_SHARED)
 *   ioctl(fd, KDSETMODE, KD_GRAPHICS / KD_TEXT)   কনসোলের আঁকা বন্ধ / ফেরত
 *   read/write/lseek                     offset = পর্দার বাইট (Linux fbdev-এর মতো)
 *
 * mmap করলেই গ্রাফিক্স মোড (কনসোল আর আঁকে না, যাতে প্রোগ্রামের ছবি নষ্ট না হয়)।
 * মালিক প্রসেস শেষ হলে (crash হলেও) কনসোল নিজে থেকেই ফিরে আসে (fbdev_proc_exit),
 * KD_TEXT দিলেও। কনসোলের অক্ষর-গ্রিড আর serial সবসময় চলে, তাই পরে কিছু হারায় না।
 *
 * ধাপ ৪২ধ — অনুমতির জানালার আলাদা পর্দা (FBIO_ROZ_SECURE, শুধু root): যতক্ষণ একটা প্রসেস (মালিক) এটা ধরে রাখে,
 * বাকি সবার mmap করা পর্দা RAM-এর একটা লুকানো কপিতে (shadow) সরানো থাকে, read/write-ও সেখানে, আর কীবোর্ড/মাউসের
 * কিছুই তারা পায় না (devfs.c, fbdev_input_blocked)। তাই কোনো প্রোগ্রাম পাসওয়ার্ড দেখতে, জানালার ওপর আঁকতে, ছবি তুলতে
 * বা নিজে "Yes" চাপতে পারে না; তবে তারা চলতে থাকে, আটকে যায় না। মালিক ছাড়লে বা মরলে (crash, kill) সব নিজে ফেরে।
 * আসল পর্দা পড়া হয় না (ভিডিও মেমোরি পড়া খুব ধীর): ডেস্কটপকে "পুরোটা আবার আঁকো" বলা হয় (DRAWN সংখ্যা), সে shadow-তে
 * আঁকে, মালিক read() দিয়ে সেটাই পায় (পেছনের ছবি), আর শেষে shadow থেকে আসল পর্দায় কপি।
 *
 * ধাপ ৪২y — পর্দা লক (SECURE 2 আর 3; rozlogin): অনুমতির জানালা মরলে পর্দা খুলে যায়, লক পর্দা মরলে খোলা চলবে না। তাই লকের মালিক
 * হলো বাবা (rozlogin, SECURE 2), সে কিছু আঁকে না; তার সন্তান (লক পর্দা) SECURE 3 দিয়ে পর্দা আর কীবোর্ড ধার নেয়। সন্তান যেভাবেই শেষ
 * হোক সব বাবার কাছে ফেরে, ডেস্কটপের কাছে নয়; খোলে শুধু বাবা (SECURE 0)। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/fbdev.h>
#include <rozos/console.h>
#include <rozos/devfs.h>
#include <rozos/vmm.h>
#include <rozos/proc.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <rozos/ttyctl.h>
#include <rozos/pmm.h>
#include <rozos/sched.h>
#include <rozos/timer.h>
#include <rozos/keyboard.h>
#include <rozos/mouse.h>
#include <rozos/display.h>
#include <arch/x86_64/cpu.h>

static struct vnode *fb_vn;
static int owner_pid;                 /* গ্রাফিক্স মোডের মালিক (0 = কেউ না) */

/* ধাপ ৪২ধ; বদলায় শুধু BKL ধরে */
static uint64_t shadow_phys;          /* লুকানো কপি (0 = জায়গা হয়নি, তাই SECURE চলে না); কখনো মুক্ত হয় না */
static volatile int secure_pid;       /* মালিক (0 = বন্ধ) */
static int secure_home;               /* ধাপ ৪২y: লকের মালিক (rozlogin); 0 = লক নয়, সাধারণ জানালা */
static int secure_busy;               /* পাতা সরানো চলছে (মাঝে ঘুমাতে পারে) */
static int text_pending;              /* মাঝে ডেস্কটপ শেষ হয়েছে: ছাড়ার পরে টেক্সট */
static uint32_t hidden_front;           /* ধাপ ৪২aw: জানালা খোলার সময় কোন বাফার দেখা যাচ্ছিল */
static uint32_t draw_gen = 1, drawn_gen = 1;

static int is_holder(void)
{
    struct process *p = proc_current();
    return secure_pid && p && p->pid == secure_pid;
}

int fbdev_input_blocked(void)
{
    return secure_pid && !is_holder();
}

static uint64_t fb_pages_size(const struct fb_info_k *fi)
{
    return (fi->map_bytes + VMM_PAGE_SIZE - 1) & ~(VMM_PAGE_SIZE - 1);
}

/* ধাপ ৪২aw: এই মোডের সব বাফার (একটাই হলে পর্দার মাপ) */
static uint64_t shown_bytes(const struct fb_info_k *fi)
{
    return display_buffers() > 1 ? display_buffer_bytes() * display_buffers() : fi->size;
}

/* মালিক ছাড়া সবার ম্যাপ from থেকে to-তে। fork মাঝপথে থাকলে সন্তান পুরোনো ঠিকানা পেতে পারে (মা-র mm_lock ধরা), তাই যতক্ষণ
 * কিছু বদলায় ততক্ষণ আবার। mm_lock-এর অপেক্ষায় ঘুমালে প্রসেসটা মুছে যেতে পারে, তাই ধরা না গেলে নতুন করে দেখা */
static int move_all(uint64_t from, uint64_t to, uint64_t size, int wc)
{
    uint64_t until = timer_uptime_ms() + 5000, n;
    size_t i;
    do {
        n = 0;
        for (i = 0; i < proc_count(); i++) {
            struct process *p = proc_at(i);
            if (!p || !p->fb_mapped || !p->space || p->pid == secure_pid) continue;
            if (!kmutex_trylock(&p->mm_lock)) {
                if (timer_uptime_ms() > until) return -ETIMEDOUT;
                sched_relax();
                n = 1;
                i--;
                continue;
            }
            n += vmm_move_shared(p->space, from, size, to, wc);
            kmutex_unlock(&p->mm_lock);
        }
    } while (n && timer_uptime_ms() <= until);
    return n ? -ETIMEDOUT : 0;
}

static void set_text(void);

static void secure_leave(void)
{
    const struct fb_info_k *fi = fb_info();
    int text = text_pending;
    secure_busy = 1;
    if (!text) memcpy((void *)(uintptr_t)fi->virt, pmm_phys_to_virt(shadow_phys), (size_t)shown_bytes(fi));
    if (display_front() != hidden_front) display_flip(hidden_front);
    display_damage(0, 0, fi->width, fi->height);
    move_all(shadow_phys, fi->phys, fb_pages_size(fi), !fi->ram);
    draw_gen++;                       /* কপি আর সরানোর মাঝে যা আঁকা হলো তা-ও যেন আসে */
    keyboard_secure(0);               /* জানালায় চাপা কী বাকিদের কাছে যায় না */
    mouse_flush(1);
    text_pending = 0;
    secure_pid = 0;
    secure_home = 0;
    secure_busy = 0;
    if (text) set_text();
    sched_event();
}

static int secure_enter(void)
{
    const struct fb_info_k *fi = fb_info();
    struct process *p = proc_current();
    int r;
    if (!p || p->cred.euid != 0) return -EPERM;
    if (is_holder()) return 0;
    if (secure_pid || secure_busy) return -EBUSY;
    if (!shadow_phys) return -ENOMEM;
    if (!fb_graphics_mode()) return -EINVAL;          /* টেক্সট মোডে কনসোল নিজে আঁকে */
    memset(pmm_phys_to_virt(shadow_phys), 0, (size_t)shown_bytes(fi));
    hidden_front = display_front();
    if (hidden_front) display_flip(0);                /* ধাপ ৪২aw: জানালা সবসময় প্রথম বাফারে আঁকে */
    text_pending = 0;
    secure_busy = 1;
    secure_pid = p->pid;              /* আগে: এখন থেকে নতুন ম্যাপ shadow-তে */
    keyboard_secure(1);
    mouse_flush(0);
    r = move_all(fi->phys, shadow_phys, fb_pages_size(fi), 0);
    secure_busy = 0;
    if (r < 0) { secure_leave(); return r; }
    draw_gen++;
    sched_event();
    return 0;
}

/* ধাপ ৪২y: লক পর্দা (বাবার সন্তান) ধার নেয়। বাবা পর্দা ম্যাপ করে না, আর বাকি সবাই আগেই shadow-তে, তাই পাতা সরাতে হয় না */
static int secure_borrow(void)
{
    struct process *p = proc_current();
    if (!p || p->cred.euid != 0) return -EPERM;
    if (!secure_home || p->ppid != secure_home) return -EINVAL;
    if (secure_busy || secure_pid != secure_home) return -EBUSY;
    secure_pid = p->pid;
    keyboard_secure(1);               /* আগে চাপা কী লক পর্দায় যায় না */
    mouse_flush(0);
    return 0;
}

static void set_text(void)
{
    if (secure_pid) {                 /* জানালা খোলা থাকতে ডেস্কটপ শেষ: পর্দা এখনো জানালার */
        if (!is_holder()) { text_pending = 1; owner_pid = 0; }
        return;
    }
    if (fb_graphics_mode()) {
        fb_set_graphics(0);
        if (display_front()) display_flip(0);    /* ধাপ ৪২aw: কনসোল প্রথম বাফারে আঁকে */
        tty_refresh();
    }
    owner_pid = 0;
    ttyctl_graphics(console_ttyctl(), 0);        /* ধাপ ৩৮প: কনসোলের আগের line discipline */
}

static void set_graphics(void)
{
    struct process *p = proc_current();
    if (is_holder()) return;          /* ধাপ ৪২ধ: মালিকানা ডেস্কটপেরই থাকে */
    /* ধাপ ৪২ধ-২: মালিক (ডেস্কটপ) চলছে (শেষ হলে fbdev_proc_exit এটা 0 করে) — আরেকজন ম্যাপ করলে মালিক বদলায় না; বদলালে
     * তার শেষে ডেস্কটপের ওপর টেক্সট কনসোল আসত */
    if (owner_pid && p && p->pid != owner_pid && fb_graphics_mode()) return;
    text_pending = 0;
    if (display_front()) display_flip(0);
    fb_set_graphics(1);
    owner_pid = p ? p->pid : 0;
    ttyctl_graphics(console_ttyctl(), 1);        /* ধাপ ৩৮প: গ্রাফিক্স প্রোগ্রাম কী সরাসরি পড়ে (raw) */
}

static int64_t fb0_read(void *ctx, uint64_t off, void *buf, size_t len)
{
    const struct fb_info_k *fi = fb_info();
    (void)ctx;
    if (!fi) return -ENODEV;
    if (off >= fi->size) return 0;
    if (len > fi->size - off) len = (size_t)(fi->size - off);
    memcpy(buf, secure_pid ? (const char *)pmm_phys_to_virt(shadow_phys) + off : (const char *)(uintptr_t)(fi->virt + off), len);   /* ৪২ধ */
    return (int64_t)len;
}

static int64_t fb0_write(void *ctx, uint64_t off, const void *buf, size_t len)
{
    const struct fb_info_k *fi = fb_info();
    (void)ctx;
    if (!fi) return -ENODEV;
    if (off >= fi->size) return -ENOSPC;
    if (len > fi->size - off) len = (size_t)(fi->size - off);
    memcpy(fbdev_input_blocked() ? (char *)pmm_phys_to_virt(shadow_phys) + off : (char *)(uintptr_t)(fi->virt + off), buf, len);   /* ৪২ধ */
    if (len && !fbdev_input_blocked()) display_damage(0, (uint32_t)(off / fi->pitch), fi->width, (uint32_t)((off + len - 1) / fi->pitch - off / fi->pitch + 1));
    return (int64_t)len;
}

/* offset = ফাইলের অবস্থান (ধাপ ১৩-এ vfs: ডিভাইসেও lseek চলে, read/write-এ এগোয়) */

void fbdev_init(void)
{
    struct vnode *vn;
    if (!fb_info()) return;
    if (devfs_register("fb0", fb0_read, fb0_write, NULL) < 0) return;
    if (vfs_lookup("/dev/fb0", &vn) == 0) {
        fb_vn = vn;                    /* devfs-এর vnode কখনো মুক্ত হয় না */
    }
    /* ধাপ ৪২ধ: এখনই, পরে RAM টুকরো হয়ে গেলে একটানা জায়গা মেলে না (1080p-তে ৮ MiB) */
    if (!(fb_info()->phys & (VMM_PAGE_SIZE - 1)))
        shadow_phys = pmm_alloc_contiguous(fb_pages_size(fb_info()) / VMM_PAGE_SIZE, 0);
}

int fbdev_is_vnode(struct vnode *vn)
{
    return vn && vn == fb_vn;
}

int fbdev_map(struct vmm_space *sp, uint64_t va, uint64_t off, uint64_t len, uint32_t flags)
{
    const struct fb_info_k *fi = fb_info();
    struct process *p = proc_current();
    uint64_t i, size, base;
    int hidden;
    if (!fi) return -ENODEV;
    size = fb_pages_size(fi);
    if (off >= size || len > size - off) return -ENXIO;
    if (p) p->fb_flushes = 0;          /* ধাপ ৪২aw: প্রথম FLUSH পর্যন্ত ধরা হয় সে জানায় না */
    if (p) p->fb_mapped = 1;           /* ধাপ ৪২ধ: আগে এটা, তারপর কোথায় ম্যাপ তা দেখা (mm_lock ধরা, তাই move_all অপেক্ষা করে) */
    hidden = fbdev_input_blocked();
    base = hidden ? shadow_phys : fi->phys;
    for (i = 0; i < len; i += VMM_PAGE_SIZE) {
        if (!vmm_map_page(sp, va + i, base + off + i, flags | VMM_SHARED | (hidden || fi->ram ? 0 : VMM_WC))) {
            uint64_t j;
            for (j = 0; j < i; j += VMM_PAGE_SIZE) vmm_unmap_page(sp, va + j);
            return -ENOMEM;
        }
    }
    set_graphics();
    return 0;
}

int fbdev_ioctl(struct vnode *vn, uint64_t req, uint64_t arg, int (*copy_out)(void *, const void *, size_t))
{
    const struct fb_info_k *fi = fb_info();
    if (!fbdev_is_vnode(vn)) return -ENOTTY;
    if (!fi) return -ENODEV;
    if (req == FBIO_ROZ_GETINFO) {
        struct rozos_fb_info info;
        memset(&info, 0, sizeof(info));
        info.width = fi->width;
        info.height = fi->height;
        info.pitch = fi->pitch;
        info.bpp = fi->bpp;
        info.red_size = fi->red_size;     info.red_shift = fi->red_shift;
        info.green_size = fi->green_size; info.green_shift = fi->green_shift;
        info.blue_size = fi->blue_size;   info.blue_shift = fi->blue_shift;
        info.size = fi->size;
        info.text_cols = tty_cols();
        info.text_rows = tty_rows();
        info.reserved[0] = display_buffers();         /* ধাপ ৪২aw */
        info.reserved[1] = (uint32_t)display_buffer_bytes();
        info.reserved[2] = display_active() ? ROZ_FB_CAN_SETMODE | ROZ_FB_NEEDS_FLUSH : 0;
        info.reserved[3] = secure_pid && !is_holder() ? hidden_front : display_front();
        return copy_out((void *)(uintptr_t)arg, &info, sizeof(info));
    }
    if (req == FBIO_ROZ_FLUSH) {       /* ধাপ ৪২aw: রেজিস্টারের মতো এক সংখ্যা, তাই কপি নেই (মাউস নড়লেও এটা আসে) */
        struct process *p = proc_current();
        if (p) p->fb_flushes = 1;
        if (fbdev_input_blocked()) return 0;          /* সে লুকানো কপিতে এঁকেছে */
        if (!arg) display_damage(0, 0, fi->width, fi->height);
        else display_damage((uint32_t)(arg & 0xFFFF), (uint32_t)(arg >> 16 & 0xFFFF), (uint32_t)(arg >> 32 & 0xFFFF), (uint32_t)(arg >> 48));
        return 0;
    }
    if (req == FBIO_ROZ_MODES) {
        struct rozos_fb_modes m;
        struct display_mode dm[ROZ_FB_MAX_MODES];
        int i, n = display_modes(dm, ROZ_FB_MAX_MODES);
        memset(&m, 0, sizeof(m));
        m.count = (uint32_t)n;
        strncpy(m.driver, display_driver(), sizeof(m.driver) - 1);
        for (i = 0; i < n; i++) { m.mode[i].width = dm[i].width; m.mode[i].height = dm[i].height; }
        return copy_out((void *)(uintptr_t)arg, &m, sizeof(m));
    }
    if (req == FBIO_ROZ_SETMODE) {
        int r;
        if (secure_pid || secure_busy) return -EBUSY; /* লক বা অনুমতির জানালা খোলা */
        r = display_set_mode((uint32_t)(arg & 0xFFFF), (uint32_t)(arg >> 16 & 0xFFFF));
        if (r == 0) { draw_gen++; sched_event(); }
        return r;
    }
    if (req == FBIO_ROZ_FLIP) {
        struct process *p = proc_current();
        if (fbdev_input_blocked()) return -EBUSY;
        if (arg > 1) return -EINVAL;
        if (p) p->fb_flushes = 1;
        return display_flip((uint32_t)arg);
    }
    if (req == KDSETMODE) {
        if (arg == KD_GRAPHICS) set_graphics();
        else if (arg == KD_TEXT) set_text();
        else return -EINVAL;
        return 0;
    }
    if (req == FBIO_ROZ_SECURE) {      /* ধাপ ৪২ধ */
        if (arg == 1) return secure_enter();
        if (arg == 2) {                /* ধাপ ৪২y */
            int r = is_holder() ? -EINVAL : secure_enter();
            if (r == 0) secure_home = secure_pid;
            return r;
        }
        if (arg == 3) return secure_borrow();
        if (secure_home && secure_pid != secure_home) return -EPERM;     /* লক খোলে শুধু বাবা */
        if (arg || !is_holder()) return -EINVAL;
        secure_leave();
        return 0;
    }
    if (req == FBIO_ROZ_DRAWN) {
        if (arg && (uint32_t)arg <= draw_gen && !is_holder()) drawn_gen = (uint32_t)arg;
        return (int)draw_gen;
    }
    if (req == FBIO_ROZ_PENDING) return drawn_gen != draw_gen;
    if (req == KDGETMODE) {
        int m = fb_graphics_mode() ? KD_GRAPHICS : KD_TEXT;
        return copy_out((void *)(uintptr_t)arg, &m, sizeof(m));
    }
    return -ENOTTY;
}

void fbdev_proc_exit(int pid)
{
    if (secure_home && pid == secure_home && secure_pid != pid) secure_home = 0;        /* বাবা নেই: লক পর্দা যতক্ষণ আছে লকই থাকে */
    else if (secure_home && pid == secure_pid && pid != secure_home) secure_pid = secure_home;     /* ধাপ ৪২y: লক পর্দা শেষ — লক থাকে */
    else if (secure_pid && pid == secure_pid) secure_leave();      /* ধাপ ৪২ধ: জানালা ক্র্যাশ করলেও পর্দা আর কীবোর্ড ফেরে */
    if (owner_pid && pid == owner_pid) set_text();
}

/* display থ্রেড থেকে। তালিকা পড়া lock ছাড়া: ভুল হলে এক পর্দা বেশি বা ৩২ ms দেরিতে যায়, আর কিছু নয় */
int fbdev_raw_users(void)
{
    size_t i;
    if (!owner_pid && !secure_pid) return 0;
    for (i = 0; i < proc_count(); i++) {
        const struct process *p = proc_at(i);
        if (p && p->fb_mapped && !p->fb_flushes) return 1;
    }
    return 0;
}

void fbdev_force_text(void)
{
    secure_pid = 0;
    secure_home = 0;
    set_text();
}
