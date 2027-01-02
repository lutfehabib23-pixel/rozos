/* rozOS — display স্তরের সাধারণ অংশ (ধাপ ৪২aw), rozos/display.h দেখুন
 *
 * বদলানো অংশ পাঠানো: display_damage একটা "জমা" আয়তক্ষেত্রে মেশায় আর যন্ত্রের লাইনে জায়গা থাকলে তখনই পাঠায়। জায়গা না
 * থাকলে জমাই থাকে, "display" থ্রেড (১৬ ms পরপর) পাঠায় — তাই আঁকার প্রোগ্রাম কখনো যন্ত্রের জন্য দাঁড়ায় না।
 *
 * পুরোনো প্রোগ্রাম /dev/fb0 mmap করে সরাসরি আঁকে, কিছু জানায় না। এমন কেউ থাকলে (fbdev_raw_users) থ্রেড পুরো পর্দা
 * ৩২ ms পরপর পাঠায়। librozgfx জানায় (FBIO_ROZ_FLUSH), তাই ডেস্কটপে এটা লাগে না। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/display.h>
#include <rozos/console.h>
#include <rozos/fbdev.h>
#include <rozos/pmm.h>
#include <rozos/vmm.h>
#include <rozos/sched.h>
#include <rozos/timer.h>
#include <rozos/mouse.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <rozos/printf.h>
#include <rozos/spinlock.h>
#include <arch/x86_64/cpu.h>

int kernel_cmdline_has(const char *word);        /* main.c */

static const struct display_mode std_modes[] = {
    { 800, 600 }, { 1024, 768 }, { 1280, 720 }, { 1280, 800 }, { 1280, 1024 }, { 1366, 768 }, { 1440, 900 }, { 1600, 900 },
    { 1680, 1050 }, { 1920, 1080 }, { 1920, 1200 }, { 2560, 1080 }, { 2560, 1440 }, { 2560, 1600 }, { 3440, 1440 }, { 3840, 2160 },
};

static spinlock_t lock;
static const struct display_ops *ops;            /* NULL = শুধু বুটলোডারের ফ্রেমবাফার */
static struct display_mode modes[DISPLAY_MAX_MODES];
static int nmodes;
static uint64_t reg_phys, reg_bytes;             /* আঁকার জায়গা: সবচেয়ে বড় মোডের মাপে, কখনো মুক্ত হয় না */
static uint32_t cur_w, cur_h, bufs, front;
static uint64_t buf_bytes;
static uint32_t dx0, dy0, dx1, dy1;              /* জমা আয়তক্ষেত্র; dx1 == 0 = কিছু নেই */
static volatile int in_panic;

static uint64_t take(void)
{
    uint64_t f = cpu_irq_save();
    if (!in_panic) spin_lock(&lock);
    else {                                       /* থামানো কোর lock ধরে থাকতে পারে: একটু দেখে এগিয়ে যাওয়া */
        unsigned n = 0;
        while (!spin_trylock(&lock) && ++n < 1000000) cpu_pause();
    }
    return f;
}

static void give(uint64_t f)
{
    if (!in_panic || spin_is_locked(&lock)) spin_unlock(&lock);
    cpu_irq_restore(f);
}

static uint64_t page_up(uint64_t n) { return (n + VMM_PAGE_SIZE - 1) & ~(uint64_t)(VMM_PAGE_SIZE - 1); }

/* lock ধরা */
static void push_locked(void)
{
    if (dx1 && ops->flush(front, dx0, dy0, dx1 - dx0, dy1 - dy0)) dx0 = dy0 = dx1 = dy1 = 0;
}

static void add_locked(uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
    if (x >= cur_w || y >= cur_h || !w || !h) return;
    if (w > cur_w - x) w = cur_w - x;
    if (h > cur_h - y) h = cur_h - y;
    if (!dx1) { dx0 = x; dy0 = y; dx1 = x + w; dy1 = y + h; return; }
    if (x < dx0) dx0 = x;
    if (y < dy0) dy0 = y;
    if (x + w > dx1) dx1 = x + w;
    if (y + h > dy1) dy1 = y + h;
}

void display_damage(uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
    uint64_t f;
    if (!ops) return;
    f = take();
    add_locked(x, y, w, h);
    push_locked();
    give(f);
}

static int display_thread(void *arg)
{
    unsigned tick = 0;
    (void)arg;
    for (;;) {
        int raw = (++tick & 1) && fbdev_raw_users();
        uint64_t f = take();
        if (raw) add_locked(0, 0, cur_w, cur_h);
        push_locked();
        give(f);
        sched_sleep_ms(16);
    }
    return 0;
}

/* lock ধরা নয়; BKL বা বুটের একমাত্র থ্রেড */
static int apply(uint32_t w, uint32_t h)
{
    struct fb_info_k fi;
    uint64_t one = page_up((uint64_t)w * 4 * h), f;
    uint32_t n = one * 2 <= reg_bytes ? 2 : 1;
    int r;
    f = take();
    ops->wait(1000);
    r = ops->set_mode(w, h, reg_phys, one, n);
    if (r == 0) {
        cur_w = w; cur_h = h; bufs = n; buf_bytes = one;
        front = 0;
        dx0 = dy0 = dx1 = dy1 = 0;
    }
    give(f);
    if (r < 0) return r;
    memset(pmm_phys_to_virt(reg_phys), 0, (size_t)(one * n));
    memset(&fi, 0, sizeof(fi));
    fi.phys = reg_phys;
    fi.virt = (uint64_t)(uintptr_t)pmm_phys_to_virt(reg_phys);
    fi.width = w; fi.height = h; fi.pitch = w * 4; fi.bpp = 32;
    fi.red_size = fi.green_size = fi.blue_size = 8;
    fi.red_shift = 16; fi.green_shift = 8;
    fi.size = (uint64_t)fi.pitch * h;
    fi.map_bytes = reg_bytes;
    fi.ram = 1;
    fb_attach(&fi);
    tty_resized();
    mouse_set_bounds((int32_t)w, (int32_t)h);
    display_damage(0, 0, w, h);
    return 0;
}

static void add_mode(uint32_t w, uint32_t h)
{
    int i, k;
    if (w < 640 || h < 400 || (w & 1) || (uint64_t)w * 4 * h > reg_bytes) return;
    for (i = 0; i < nmodes && (modes[i].width < w || (modes[i].width == w && modes[i].height < h)); i++) ;
    if (i < nmodes && modes[i].width == w && modes[i].height == h) return;
    if (nmodes >= DISPLAY_MAX_MODES) return;
    for (k = nmodes++; k > i; k--) modes[k] = modes[k - 1];
    modes[i].width = w;
    modes[i].height = h;
}

int display_register(const struct display_ops *o, uint32_t pw, uint32_t ph)
{
    const struct fb_info_k *old = fb_info();
    uint64_t mib = pmm_total_pages() / 256;
    uint32_t w = old ? old->width : pw, h = old ? old->height : ph;
    unsigned i;
    int r;
    if (ops) return -EBUSY;
    /* জায়গা একবারই, সবচেয়ে বড় মোডের মাপে (আর fbdev-এর লুকানো কপি আরেকটা): ছোট মেমোরির VM-এ ছোট সীমা */
    reg_bytes = page_up(mib >= 3000 ? 3840ull * 2160 * 4 : mib >= 900 ? 2560ull * 1600 * 4 : 1920ull * 1200 * 4);
    if ((uint64_t)w * h * 4 > reg_bytes) reg_bytes = page_up((uint64_t)w * h * 4);
    reg_phys = pmm_alloc_contiguous(reg_bytes / VMM_PAGE_SIZE, 0);
    if (!reg_phys) return -ENOMEM;
    for (i = 0; i < sizeof(std_modes) / sizeof(std_modes[0]); i++) add_mode(std_modes[i].width, std_modes[i].height);
    add_mode(pw, ph);
    add_mode(w, h);
    if (!w || !h) { w = 1024; h = 768; }
    ops = o;
    r = apply(w, h);                             /* বুটের পর্দার মাপই থাকে, তাই কিছু লাফায় না */
    if (r < 0) {
        ops = NULL;
        nmodes = 0;
        pmm_free_pages(reg_phys, reg_bytes / VMM_PAGE_SIZE);
        reg_phys = 0;
        return r;
    }
    sched_create_kthread("display", display_thread, NULL);
    return 0;
}

int display_active(void) { return ops != NULL; }
const char *display_driver(void) { return ops ? ops->name : "boot framebuffer"; }
uint32_t display_buffers(void) { return ops ? bufs : 1; }
uint64_t display_buffer_bytes(void) { return ops ? buf_bytes : 0; }
uint32_t display_front(void) { return ops ? front : 0; }

int display_modes(struct display_mode *out, int max)
{
    const struct fb_info_k *fi = fb_info();
    int i;
    if (!ops) {
        if (!fi || max < 1) return 0;
        out[0].width = fi->width;
        out[0].height = fi->height;
        return 1;
    }
    for (i = 0; i < nmodes && i < max; i++) out[i] = modes[i];
    return i;
}

int display_set_mode(uint32_t w, uint32_t h)
{
    int i, r;
    if (!ops) return -EOPNOTSUPP;
    for (i = 0; i < nmodes && (modes[i].width != w || modes[i].height != h); i++) ;
    if (i == nmodes) return -EINVAL;
    if (w == cur_w && h == cur_h) return 0;
    r = apply(w, h);
    if (r < 0) kprintf("display: %s could not set %ux%u: %s\n", ops->name, w, h, kstrerror(r));
    else kprintf("display: %s, %ux%u\n", ops->name, w, h);
    return r;
}

int display_flip(uint32_t buf)
{
    uint64_t f;
    int r;
    if (!ops) return buf ? -EINVAL : 0;
    if (buf >= bufs) return -EINVAL;
    f = take();
    r = ops->wait(200);
    if (r == 0 && ops->flush(buf, 0, 0, cur_w, cur_h)) {     /* আগে ছবি পৌঁছায়, তারপর দেখানো: আধা ছবি দেখা যায় না */
        r = ops->show(buf);
        if (r == 0) {
            front = buf;
            dx0 = dy0 = 0; dx1 = cur_w; dy1 = cur_h;
            push_locked();
            r = ops->wait(200);
        }
    }
    give(f);
    return r;
}

void display_panic(void) { in_panic = 1; }

void display_sync(void)
{
    uint64_t f;
    if (!ops) return;
    f = take();
    ops->wait(500);
    push_locked();
    ops->wait(500);
    give(f);
}

void display_init(void)
{
    if (kernel_cmdline_has("nogpu")) {
        kprintf("display: 'nogpu' - no graphics driver, the boot framebuffer stays\n");
        return;
    }
    virtio_gpu_init();
    nvidia_probe_init();
}
