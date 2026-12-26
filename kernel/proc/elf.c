/* rozOS — ELF64 লোডার (rozos/elf.h দেখুন)
 *
 * স্ট্যাটিক, non-PIE x86-64 এক্সিকিউটেবল (ET_EXEC)। ধাপ ৩৮ধ: PIE (ET_DYN, ELF_PIE_BASE-এ) আর
 * dynamic প্রোগ্রাম — PT_INTERP থাকলে সেই interpreter-ও (/lib/ld-rozos.so, ET_DYN) ELF_INTERP_BASE-এ
 * লোড হয়, প্রথম নির্দেশ তার entry; প্রোগ্রামের entry/phdr auxv-তে (AT_ENTRY, AT_PHDR, AT_BASE)।
 * প্রতিটি PT_LOAD সেগমেন্টের
 * পেজগুলো নতুন শূন্য ফ্রেমে ম্যাপ হয় (VMM_USER, PF_W → VMM_WRITE, PF_X → VMM_EXEC),
 * ফাইলের অংশ HHDM দিয়ে সরাসরি ফ্রেমে পড়া হয়, বাকিটা (.bss) শূন্য থাকে।
 * দুটো সেগমেন্ট একই পেজ ভাগ করলে পেজটা একবারই বরাদ্দ হয়, permission মিলিয়ে নেওয়া হয়। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/elf.h>
#include <rozos/vmm.h>
#include <rozos/pmm.h>
#include <rozos/vfs.h>
#include <rozos/proc.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <rozos/printf.h>
#include <rozos/fcache.h>    /* ধাপ ৩৮প: শুধু-পড়ার পাতা ভাগ */

#define EI_NIDENT   16
#define ELFCLASS64  2
#define ELFDATA2LSB 1
#define ET_EXEC     2
#define ET_DYN      3                     /* ধাপ ৩৮ধ: PIE প্রোগ্রাম আর ld-rozos.so */
#define EM_X86_64   62
#define PT_LOAD     1
#define PT_INTERP   3                     /* ধাপ ৩৮ধ */
#define PT_PHDR     6
#define PF_X        1
#define PF_W        2

struct elf64_ehdr {
    uint8_t  e_ident[EI_NIDENT];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint64_t e_entry;
    uint64_t e_phoff;
    uint64_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
};

struct elf64_phdr {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
};

/* কম্পাইল-সময়ের আকার যাচাই (TCC-বান্ধব: _Static_assert নয়) */
typedef char elf_ehdr_size_check[(sizeof(struct elf64_ehdr) == 64) ? 1 : -1];
typedef char elf_phdr_size_check[(sizeof(struct elf64_phdr) == 56) ? 1 : -1];

static int read_at(int fd, uint64_t off, void *buf, size_t len)
{
    int64_t n;
    if (vfs_seek(fd, (int64_t)off, SEEK_SET) < 0) {
        return -EIO;
    }
    while (len > 0) {
        n = vfs_read(fd, buf, len);
        if (n <= 0) {
            return n < 0 ? (int)n : -ENOEXEC;    /* ফাইল ছোট — ভাঙা ELF */
        }
        buf = (uint8_t *)buf + n;
        len -= (size_t)n;
    }
    return 0;
}

/* একটা পেজ নিশ্চিত করা: না থাকলে নতুন শূন্য ফ্রেম; থাকলে permission বাড়ানো */
static int ensure_page(struct vmm_space *sp, uint64_t va, uint32_t flags, uint64_t *phys_out)
{
    uint64_t phys;
    uint32_t old;

    if (vmm_query(sp, va, &phys, &old)) {
        if ((old | flags) != old) {
            if (!vmm_map_page(sp, va, phys, old | flags)) {
                return -ENOMEM;
            }
        }
        *phys_out = phys;
        return 0;
    }
    phys = pmm_alloc_zeroed_page();
    if (!phys) {
        return -ENOMEM;
    }
    if (!vmm_map_page(sp, va, phys, flags)) {
        pmm_free_page(phys);
        return -ENOMEM;
    }
    *phys_out = phys;
    return 0;
}

/* ধাপ ৩৮প: শুধু-পড়ার সেগমেন্টের va পেজটা ফাইলের ভাগ করা পাতা (fcache) হতে পারে কিনা —
 * পুরো পেজ ফাইলের লেখা (শেষে .bss নয়), আর অন্য কোনো সেগমেন্ট এই পেজ ছোঁয় না (তাহলে লেখা-যোগ্য হতে পারে) */
static int page_alone(const struct elf64_phdr *ph, const struct elf64_phdr *all, int nall, uint64_t bias, uint64_t va);

static int page_shareable(const struct elf64_phdr *ph, const struct elf64_phdr *all, int nall,
                          uint64_t bias, uint64_t va)
{
    uint64_t vaddr = ph->p_vaddr + bias, file_end = vaddr + ph->p_filesz;
    if (((ph->p_offset ^ vaddr) & (VMM_PAGE_SIZE - 1)) || (va < vaddr && ph->p_offset < vaddr - va))
        return 0;
    if (va + VMM_PAGE_SIZE > file_end && !(ph->p_memsz == ph->p_filesz && va < file_end)) return 0;
    return page_alone(ph, all, nall, bias, va);
}

/* অন্য কোনো সেগমেন্ট va পেজটা ছোঁয় না */
static int page_alone(const struct elf64_phdr *ph, const struct elf64_phdr *all, int nall, uint64_t bias, uint64_t va)
{
    int j;
    for (j = 0; j < nall; j++) {
        uint64_t s, e;
        if (&all[j] == ph || all[j].p_type != PT_LOAD || !all[j].p_memsz) continue;
        s = (all[j].p_vaddr + bias) & ~(VMM_PAGE_SIZE - 1);
        e = (all[j].p_vaddr + bias + all[j].p_memsz + VMM_PAGE_SIZE - 1) & ~(VMM_PAGE_SIZE - 1);
        if (va >= s && va < e) return 0;
    }
    return 1;
}

/* ধাপ ৩৮ধ: bias = ET_DYN-এর লোড-ঠিকানা (ET_EXEC-এ 0); limit = এই বস্তু এর ওপরে যেতে পারবে না
 * ধাপ ৩৮প: all/nall = সব program header (ভাগ করা পাতার যাচাই) */
static int load_segment(int fd, struct vmm_space *sp, const struct elf64_phdr *ph, uint64_t bias,
                        uint64_t limit, const struct elf64_phdr *all, int nall)
{
    uint32_t flags = VMM_USER;
    uint64_t va, start, end, file_end, vaddr = ph->p_vaddr + bias;
    int err;

    if (ph->p_memsz == 0) {
        return 0;
    }
    if (ph->p_filesz > ph->p_memsz || vaddr < ph->p_vaddr || vaddr < USER_MIN_ADDR ||
        vaddr + ph->p_memsz < vaddr || vaddr + ph->p_memsz > limit) {
        return -ENOEXEC;
    }
    if (ph->p_flags & PF_W) flags |= VMM_WRITE;
    if (ph->p_flags & PF_X) flags |= VMM_EXEC;

    start = vaddr & ~(VMM_PAGE_SIZE - 1);
    end = (vaddr + ph->p_memsz + VMM_PAGE_SIZE - 1) & ~(VMM_PAGE_SIZE - 1);
    file_end = vaddr + ph->p_filesz;

    for (va = start; va < end; va += VMM_PAGE_SIZE) {
        uint64_t phys, lo, hi;
        /* ধাপ ৪০ন: ফাইলে নেই এমন বড় অংশ (.bss) — পেজ আসবে প্রথম ছোঁয়ায় */
        if (vmm_lazy_enabled() && va >= file_end && page_alone(ph, all, nall, bias, va)) {
            uint64_t n = 1;
            while (va + n * VMM_PAGE_SIZE < end && page_alone(ph, all, nall, bias, va + n * VMM_PAGE_SIZE)) n++;
            if (n > 16) {
                if (!vmm_lazy_set(sp, va, n, flags, 0, 0)) return -ENOMEM;
                va += (n - 1) * VMM_PAGE_SIZE;
                continue;
            }
        }
        /* ধাপ ৪০ন: লেখার সেগমেন্টও (.data), বড় হলে: লিখলে সেই পাতার নিজের কপি */
        if ((!(ph->p_flags & PF_W) || (vmm_lazy_enabled() && file_end > va && file_end - va > 65 * VMM_PAGE_SIZE)) &&
            page_shareable(ph, all, nall, bias, va) && !vmm_query(sp, va, NULL, NULL)) {
            /* ধাপ ৩৮প: পরপর যত পেজ পারা যায় একসাথে — সব প্রসেস একই পাতা */
            uint64_t n = VMM_PAGE_SIZE;
            while (va + n < end && page_shareable(ph, all, nall, bias, va + n) && !vmm_query(sp, va + n, NULL, NULL))
                n += VMM_PAGE_SIZE;
            if (fcache_map(fd, sp, va, ph->p_offset + va - vaddr, n, flags) == 0) {
                va += n - VMM_PAGE_SIZE;
                continue;
            }
        }
        err = ensure_page(sp, va, flags, &phys);
        if (err < 0) {
            return err;
        }
        /* এই পেজে ফাইলের কোন অংশ পড়বে: [max(va, vaddr), min(va+4K, file_end)) */
        lo = va > vaddr ? va : vaddr;
        hi = va + VMM_PAGE_SIZE < file_end ? va + VMM_PAGE_SIZE : file_end;
        if (lo < hi) {
            uint8_t *dst = (uint8_t *)pmm_phys_to_virt(phys) + (lo - va);
            err = read_at(fd, ph->p_offset + (lo - vaddr), dst, (size_t)(hi - lo));
            if (err < 0) {
                return err;
            }
        }
    }
    return 0;
}

/* ধাপ ৩৮ধ: একটা ELF বস্তু (প্রোগ্রাম বা interpreter) লোড।
 * want_dyn = 1: interpreter — শুধু ET_DYN, নিজের PT_INTERP চলবে না, base-এ বসে।
 * interp != NULL: প্রোগ্রামের PT_INTERP-এর পথ এখানে (না থাকলে interp[0] = 0)।
 * ফেরত: *entry, *top (সবচেয়ে উঁচু ঠিকানা), *bias, *phdr_va, *phnum। */
static int load_object(struct vmm_space *space, const char *path, int want_dyn, uint64_t base,
                       uint64_t limit, char *interp, uint64_t *entry, uint64_t *top_out,
                       uint64_t *bias_out, uint64_t *phdr_va, uint16_t *phnum)
{
    struct elf64_ehdr eh;
    struct elf64_phdr ph[ELF_MAX_PHDRS];
    struct vfs_stat st;
    uint64_t top = 0, bias = 0, minv = ~0ULL, phdr = 0;
    int fd, err, i;

    if (interp) {
        interp[0] = '\0';
    }
    fd = vfs_open(path, O_RDONLY);
    if (fd < 0) {
        return fd;
    }
    err = vfs_fstat(fd, &st);
    if (err == 0 && st.type != VNODE_FILE) {
        err = -EACCES;
    }
    if (err == 0) {
        err = read_at(fd, 0, &eh, sizeof(eh));
    }
    if (err == 0) {
        if (eh.e_ident[0] != 0x7F || eh.e_ident[1] != 'E' || eh.e_ident[2] != 'L' ||
            eh.e_ident[3] != 'F' || eh.e_ident[4] != ELFCLASS64 || eh.e_ident[5] != ELFDATA2LSB ||
            !(eh.e_type == ET_DYN || (eh.e_type == ET_EXEC && !want_dyn)) ||
            eh.e_machine != EM_X86_64 ||
            eh.e_phentsize != sizeof(struct elf64_phdr) ||
            eh.e_phnum == 0 || eh.e_phnum > ELF_MAX_PHDRS) {
            err = -ENOEXEC;
        }
    }
    if (err == 0) {
        err = read_at(fd, eh.e_phoff, ph, (size_t)eh.e_phnum * sizeof(ph[0]));
    }
    /* PT_INTERP (শুধু প্রোগ্রামে) আর ET_DYN-এর সবচেয়ে নিচের ঠিকানা */
    for (i = 0; err == 0 && i < eh.e_phnum; i++) {
        if (ph[i].p_type == PT_LOAD && ph[i].p_memsz && ph[i].p_vaddr < minv) {
            minv = ph[i].p_vaddr;
        } else if (ph[i].p_type == PT_INTERP) {
            if (!interp || ph[i].p_filesz < 2 || ph[i].p_filesz > ELF_INTERP_MAX) {
                err = -ENOEXEC;                  /* interpreter-এর নিজের interpreter চলবে না */
            } else {
                err = read_at(fd, ph[i].p_offset, interp, (size_t)ph[i].p_filesz);
                if (err == 0 && (interp[ph[i].p_filesz - 1] != '\0' || interp[0] != '/')) {
                    err = -ENOEXEC;              /* NUL-এ শেষ, পুরো পথ */
                }
            }
        }
    }
    if (err == 0 && minv == ~0ULL) {
        err = -ENOEXEC;                          /* একটাও PT_LOAD নেই */
    }
    if (err == 0 && eh.e_type == ET_DYN) {
        minv &= ~(VMM_PAGE_SIZE - 1);
        if (minv > base) {
            err = -ENOEXEC;
        } else {
            bias = base - minv;
        }
    }
    for (i = 0; err == 0 && i < eh.e_phnum; i++) {
        if (ph[i].p_type == PT_LOAD) {
            err = load_segment(fd, space, &ph[i], bias, limit, ph, eh.e_phnum);
            if (ph[i].p_vaddr + bias + ph[i].p_memsz > top) {
                top = ph[i].p_vaddr + bias + ph[i].p_memsz;
            }
            /* প্রথম সেগমেন্টে ELF হেডার থাকলে phdr-এর ঠিকানা জানা যায় (AT_PHDR) */
            if (ph[i].p_offset == 0 && eh.e_phoff < ph[i].p_filesz && !phdr) {
                phdr = ph[i].p_vaddr + bias + eh.e_phoff;
            }
        } else if (ph[i].p_type == PT_PHDR) {
            phdr = ph[i].p_vaddr + bias;
        }
    }
    if (err == 0 && top == 0) {
        err = -ENOEXEC;
    }
    if (err == 0 && (eh.e_entry + bias < USER_MIN_ADDR || eh.e_entry + bias >= top)) {
        err = -ENOEXEC;
    }
    vfs_close(fd);
    if (err < 0) {
        return err;
    }
    *entry = eh.e_entry + bias;
    *top_out = top;
    *bias_out = bias;
    *phdr_va = phdr;
    *phnum = eh.e_phnum;
    return 0;
}

int elf_load(struct vmm_space *space, const char *path, struct elf_image *out)
{
    return elf_load_at(space, path, out, ELF_PIE_BASE, ELF_INTERP_BASE, USER_MMAP_BASE);
}

int elf_load_at(struct vmm_space *space, const char *path, struct elf_image *out,
                uint64_t pie_base, uint64_t interp_base, uint64_t mmap_base)
{
    char interp[ELF_INTERP_MAX];
    uint64_t entry, top, bias, phdr, ientry, itop, ibias, iphdr;
    uint16_t phnum, iphnum;
    int err;

    memset(out, 0, sizeof(*out));
    /* প্রোগ্রাম: ET_EXEC নিজের ঠিকানায়, PIE (ET_DYN) ELF_PIE_BASE-এ; interpreter-এর জায়গার নিচে থাকতে হবে */
    err = load_object(space, path, 0, pie_base, interp_base, interp, &entry, &top, &bias,
                      &phdr, &phnum);
    if (err < 0) {
        return err;
    }
    out->entry = out->prog_entry = entry;
    out->brk_start = (top + VMM_PAGE_SIZE - 1) & ~(VMM_PAGE_SIZE - 1);
    out->phdr_vaddr = phdr;
    out->phnum = phnum;
    out->load_bias = bias;
    if (interp[0]) {
        /* ধাপ ৩৮ধ: dynamic প্রোগ্রাম — interpreter (ld-rozos.so) প্রথমে চলে, সে লাইব্রেরি এনে প্রোগ্রামে যায় */
        err = load_object(space, interp, 1, interp_base, mmap_base, NULL, &ientry, &itop,
                          &ibias, &iphdr, &iphnum);
        if (err < 0) {
            kprintf("[exec] %s: dynamic linker %s: %s\n", path, interp,
                    err == -ENOENT ? "not found" : "cannot load");
            return err == -ENOENT ? -ENOENT : -ENOEXEC;
        }
        out->entry = ientry;
        out->interp_base = ibias;
    }
    return 0;
}
