/* rozOS — rozdbg: C/C++ প্রোগ্রামের debugger (ধাপ ৩৮থ)
 *
 *   rozdbg ./prog [args]      প্রোগ্রাম লোড করে প্রম্পট দেয় (run দিলে চলে)
 *   rozdbg --io 3,4 ...       প্রোগ্রামের stdin = fd 3, stdout/stderr = fd 4 (Code-এর পাইপ; ধাপ ৩৮দ)
 *   rozdbg --mi ./prog        Code-এর জন্য: প্রতিটা ঘটনা এক লাইনে "@ঘটনা\tkey=value\tkey=value…"
 *                             (ট্যাবে ভাগ, মানের ভেতরের নতুন লাইন = \n); প্রম্পট নেই
 *
 * প্রোগ্রাম বানাতে হবে debug তথ্যসহ, অপ্টিমাইজেশন ছাড়া:
 *   tcc -g prog.c -o prog          (rozOS-এর tcc-তে -g = DWARF 5, ধাপ ৩৮থ থেকে)
 *   gcc -g -O0 prog.c -o prog
 * কার্নেলের ptrace (ধাপ ৩৮ত) দিয়ে চলে: fork → সন্তান PTRACE_TRACEME → execv → execve-র পরে থামা।
 * breakpoint = কোডে int3 (0xCC); থামলে সব breakpoint সরানো হয়, চালানোর আগে আবার বসানো।
 * DWARF (২–৫): .debug_line (কোন ঠিকানা কোন লাইন), .debug_info (ফাংশন, ভেরিয়েবল, টাইপ)।
 * call stack: rbp-এর শিকল (tcc আর gcc -O0 সবসময় frame pointer রাখে)।
 *
 * কমান্ড (help দেখায়): run, break, tbreak, delete, info breakpoints, continue, next, step, finish,
 * bt, frame/up/down, print, locals, args, info registers, list, kill, quit */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/ptrace.h>
#include <sys/user.h>
#include <termios.h>                         /* ধাপ ৩৮প */

#define RD_VERSION "1.2"

/* ====================================================================
 * সাধারণ
 * ==================================================================== */

static int mi;                       /* --mi: Code-এর জন্য লাইন-প্রটোকল */

static void out(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    fflush(stdout);
}

/* MI-তে মান এক লাইনে রাখা: নতুন লাইন আর \ বদলে দেওয়া */
static void mi_str(const char *s, char *o, size_t n)
{
    size_t k = 0;
    while (*s && k + 3 < n) {
        if (*s == '\n') { o[k++] = '\\'; o[k++] = 'n'; }
        else if (*s == '\\') { o[k++] = '\\'; o[k++] = '\\'; }
        else if (*s == '\t') o[k++] = ' ';
        else o[k++] = *s;
        s++;
    }
    o[k] = '\0';
}

static void err_msg(const char *fmt, ...)
{
    char b[512], e[600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    if (mi) { mi_str(b, e, sizeof(e)); out("@error\tmsg=%s\n", e); }
    else out("%s\n", b);
}

/* ====================================================================
 * ELF
 * ==================================================================== */

struct span { const unsigned char *p; uint64_t n; };

static unsigned char *img;
static size_t img_len;
static struct span s_info, s_abbrev, s_line, s_str, s_line_str, s_str_off, s_addr;

struct sym { char *name; uint64_t addr, size; int func; };
/* ধাপ ৩৮প: প্রতিটা অংশ কোন ফাইলের (প্রোগ্রাম বা .so) ছবিতে — data/len; ঠিকানা লোডের পরের (bias সহ) */
struct seg { uint64_t vaddr, off, filesz; const unsigned char *data; size_t len; };
#define MAX_SEGS 128
static struct seg segs[MAX_SEGS];
static int nsegs;
static struct sym *syms;
static int nsyms;
/* ধাপ ৩৮প: shared library (.so) — প্রোগ্রাম আর প্রতিটা লাইব্রেরি একটা "module"; সব টেবিল (লাইন, ফাংশন,
 * symbol, DIE) এক জায়গায়, ঠিকানায় লাইব্রেরির লোড-সরানো (bias) যোগ করা; DIE-র অফসেট module-এর নম্বর
 * দিয়ে আলাদা (module << 40)। পড়ার সময় cur_bias/cur_info_base সেই module-এর */
#define MAX_MODS 64
struct module { char path[256]; uint64_t bias; int lines, funcs; };
static struct module mods[MAX_MODS];
static int nmods;
static uint64_t cur_bias, cur_info_base;
static char interp_path[256];             /* প্রোগ্রামের PT_INTERP (dynamic হলে /lib/ld-rozos.so) */

static uint16_t g16(const unsigned char *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t g32(const unsigned char *p) { return (uint32_t)g16(p) | (uint32_t)g16(p + 2) << 16; }
static uint64_t g64(const unsigned char *p) { return (uint64_t)g32(p) | (uint64_t)g32(p + 4) << 32; }

/* ৩৮প: এই ফাইলে .symtab আছে কিনা (না থাকলে .dynsym পড়া হয়) */
static int have_symtab(const unsigned char *sh, unsigned shnum, unsigned shent)
{
    unsigned i;
    for (i = 0; i < shnum; i++) if (g32(sh + i * shent + 4) == 2) return 1;
    return 0;
}

static int load_elf(const char *path)
{
    FILE *f = fopen(path, "rb");
    long len;
    uint64_t shoff;
    unsigned shnum, shent, shstr, i;
    const unsigned char *sh, *strs;
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len < 64 || !(img = (unsigned char *)malloc((size_t)len))) { fclose(f); return -1; }   /* ৩৮প: module-এর ছবি থেকে যায় (DIE-র নাম/location সেখানে) */
    if (fread(img, 1, (size_t)len, f) != (size_t)len) { fclose(f); return -1; }
    fclose(f);
    img_len = (size_t)len;
    if (memcmp(img, "\177ELF", 4) || img[4] != 2 || g16(img + 18) != 62) return -2;   /* ELF64 x86-64 */
    shoff = g64(img + 40);
    shent = g16(img + 58);
    shnum = g16(img + 60);
    shstr = g16(img + 62);
    if (!shoff || shent < 64 || shoff + (uint64_t)shnum * shent > img_len || shstr >= shnum) return -2;
    memset(&s_info, 0, sizeof(s_info)); memset(&s_abbrev, 0, sizeof(s_abbrev)); memset(&s_line, 0, sizeof(s_line));
    memset(&s_str, 0, sizeof(s_str)); memset(&s_line_str, 0, sizeof(s_line_str));
    memset(&s_str_off, 0, sizeof(s_str_off)); memset(&s_addr, 0, sizeof(s_addr));   /* ৩৮প: আগের module-এরটা নয় */
    {                                                /* PT_LOAD: ফাইলের কোড ঠিকানা দিয়ে পড়া (চালানোর আগে prologue দেখতে) */
        uint64_t phoff = g64(img + 32);
        unsigned phent = g16(img + 54), phnum = g16(img + 56), k;
        for (k = 0; k < phnum && nsegs < MAX_SEGS && phoff + (uint64_t)(k + 1) * phent <= img_len; k++) {
            const unsigned char *ph = img + phoff + k * phent;
            if (g32(ph) == 3 && !nmods && g64(ph + 32) < sizeof(interp_path) && g64(ph + 8) + g64(ph + 32) <= img_len)
                memcpy(interp_path, img + g64(ph + 8), (size_t)g64(ph + 32));   /* ৩৮প: PT_INTERP */
            if (g32(ph) != 1) continue;
            segs[nsegs].off = g64(ph + 8);
            segs[nsegs].vaddr = g64(ph + 16) + cur_bias;
            segs[nsegs].filesz = g64(ph + 32);
            segs[nsegs].data = img;
            segs[nsegs].len = img_len;
            nsegs++;
        }
    }
    sh = img + shoff;
    strs = img + g64(sh + shstr * shent + 24);
    for (i = 0; i < shnum; i++) {
        const unsigned char *s = sh + i * shent;
        const char *nm = (const char *)strs + g32(s);
        uint64_t off = g64(s + 24), sz = g64(s + 32);
        struct span sp;
        if (g32(s + 4) == 8 /* NOBITS */ || off + sz > img_len) continue;
        sp.p = img + off;
        sp.n = sz;
        if (!strcmp(nm, ".debug_info")) s_info = sp;
        else if (!strcmp(nm, ".debug_abbrev")) s_abbrev = sp;
        else if (!strcmp(nm, ".debug_line")) s_line = sp;
        else if (!strcmp(nm, ".debug_str")) s_str = sp;
        else if (!strcmp(nm, ".debug_line_str")) s_line_str = sp;
        else if (!strcmp(nm, ".debug_str_offsets")) s_str_off = sp;
        else if (!strcmp(nm, ".debug_addr")) s_addr = sp;
        else if (g32(s + 4) == 2 /* SYMTAB */ || (g32(s + 4) == 11 /* DYNSYM */ && !have_symtab(sh, shnum, shent))) {
            /* ৩৮প: strip করা .so-তে .symtab নেই — তখন .dynsym (export করা ফাংশনের নাম) */
            unsigned link = g32(s + 40);
            uint64_t k, cnt = sz / 24;
            const unsigned char *ls;
            struct sym *ns;
            if (link >= shnum) continue;
            ls = sh + link * shent;
            if (g64(ls + 24) + g64(ls + 32) > img_len) continue;
            ns = (struct sym *)realloc(syms, ((size_t)nsyms + (size_t)cnt + 1) * sizeof(*syms));   /* ৩৮প: module যোগ হয় */
            if (!ns) continue;
            syms = ns;
            for (k = 0; k < cnt; k++) {
                const unsigned char *e = img + off + k * 24;
                int type = e[4] & 15;
                uint32_t no = g32(e);
                if ((type != 2 && type != 1) || !g64(e + 8) || no >= g64(ls + 32) || g16(e + 6) == 0) continue;   /* FUNC, OBJECT; সংজ্ঞা */
                syms[nsyms].name = (char *)img + g64(ls + 24) + no;
                syms[nsyms].addr = g64(e + 8) + cur_bias;
                syms[nsyms].size = g64(e + 16);
                syms[nsyms].func = type == 2;
                nsyms++;
            }
        }
    }
    return 0;
}

/* ফাইল থেকে কোডের বাইট; -1 = নেই */
static int code_byte(uint64_t a)
{
    int i;
    for (i = 0; i < nsegs; i++)
        if (a >= segs[i].vaddr && a < segs[i].vaddr + segs[i].filesz && segs[i].off + (a - segs[i].vaddr) < segs[i].len)
            return segs[i].data[segs[i].off + (a - segs[i].vaddr)];
    return -1;
}

static const struct sym *sym_at(uint64_t a)
{
    int i;
    const struct sym *best = NULL;
    for (i = 0; i < nsyms; i++) {
        if (!syms[i].func || syms[i].addr > a) continue;
        if (syms[i].size ? a < syms[i].addr + syms[i].size : 1)
            if (!best || syms[i].addr > best->addr) best = &syms[i];
    }
    return best;
}

static const struct sym *sym_named(const char *n)
{
    int i;
    for (i = 0; i < nsyms; i++) if (!strcmp(syms[i].name, n)) return &syms[i];
    return NULL;
}

/* ====================================================================
 * DWARF পড়ার সাহায্য
 * ==================================================================== */

struct rd { const unsigned char *p, *end; };

static unsigned r8(struct rd *r) { return r->p < r->end ? *r->p++ : 0; }
static unsigned r16(struct rd *r) { unsigned v = 0; if (r->end - r->p >= 2) { v = g16(r->p); r->p += 2; } else r->p = r->end; return v; }
static uint64_t r32(struct rd *r) { uint64_t v = 0; if (r->end - r->p >= 4) { v = g32(r->p); r->p += 4; } else r->p = r->end; return v; }
static uint64_t r64(struct rd *r) { uint64_t v = 0; if (r->end - r->p >= 8) { v = g64(r->p); r->p += 8; } else r->p = r->end; return v; }
static uint64_t ruleb(struct rd *r)
{
    uint64_t v = 0;
    int sh = 0;
    while (r->p < r->end) {
        unsigned b = *r->p++;
        if (sh < 64) v |= (uint64_t)(b & 0x7F) << sh;
        sh += 7;
        if (!(b & 0x80)) break;
    }
    return v;
}
static int64_t rsleb(struct rd *r)
{
    int64_t v = 0;
    int sh = 0;
    unsigned b = 0;
    while (r->p < r->end) {
        b = *r->p++;
        if (sh < 64) v |= (int64_t)(b & 0x7F) << sh;
        sh += 7;
        if (!(b & 0x80)) break;
    }
    if (sh < 64 && (b & 0x40)) v |= -((int64_t)1 << sh);
    return v;
}
static const char *rstr(struct rd *r)
{
    const char *s = (const char *)r->p;
    while (r->p < r->end && *r->p) r->p++;
    if (r->p < r->end) r->p++;
    else return "";
    return s;
}
static uint64_t roff(struct rd *r, int dw64) { return dw64 ? r64(r) : r32(r); }

static const char *str_at(struct span s, uint64_t off)
{
    if (!s.p || off >= s.n) return "";
    return (const char *)s.p + off;
}

/* ====================================================================
 * লাইন টেবিল
 * ==================================================================== */

struct lrow { uint64_t addr; int file, line, stmt; };
static struct lrow *rows;
static int nrows, caprows;
static char **files;                 /* সব CU-র ফাইল একসাথে (পুরো পথ, একবার করে) */
static int nfiles;

static int file_id(const char *dir, const char *name)
{
    char path[1024];
    int i;
    if (name[0] == '/' || !dir || !dir[0]) snprintf(path, sizeof(path), "%s", name);
    else snprintf(path, sizeof(path), "%s/%s", dir, name);
    for (i = 0; i < nfiles; i++) if (!strcmp(files[i], path)) return i;
    files = (char **)realloc(files, (size_t)(nfiles + 1) * sizeof(*files));
    files[nfiles] = strdup(path);
    return nfiles++;
}

static void add_row(uint64_t addr, int file, int line, int stmt)
{
    if (nrows == caprows) {
        caprows = caprows ? caprows * 2 : 1024;
        rows = (struct lrow *)realloc(rows, (size_t)caprows * sizeof(*rows));
    }
    rows[nrows].addr = addr;
    rows[nrows].file = file;
    rows[nrows].line = line;
    rows[nrows].stmt = stmt;
    nrows++;
}

/* একটা form-এর মান (লাইন টেবিলের v5 entry আর .debug_info দুই জায়গায়) */
struct fval { uint64_t u; int64_t s; const char *str; const unsigned char *blk; uint64_t blen; int is_str, is_blk, is_ref; };

struct cuinfo {
    const unsigned char *start;      /* CU-র শুরু (ref4-এর ভিত্তি) */
    int dw64, ver, asz;
    uint64_t str_off_base, addr_base, low_pc;
    const char *comp_dir;
    int file0;                       /* এই CU-র ফাইল-তালিকার প্রথমটা files[]-এ কোথায় */
    int *fmap;                       /* DW_AT_decl_file নম্বর → files[] */
    int nfmap;
    uint64_t bias;                   /* ৩৮প: এই CU-র module-এর লোড-সরানো (DW_OP_addr-এ যোগ) */
};

static uint64_t strx(const struct cuinfo *cu, uint64_t i)
{
    uint64_t o = cu->str_off_base + i * (cu->dw64 ? 8 : 4);
    if (!s_str_off.p || o + 4 > s_str_off.n) return (uint64_t)-1;
    return cu->dw64 ? g64(s_str_off.p + o) : g32(s_str_off.p + o);
}
static uint64_t addrx(const struct cuinfo *cu, uint64_t i)
{
    uint64_t o = cu->addr_base + i * (uint64_t)cu->asz;
    if (!s_addr.p || o + 8 > s_addr.n) return 0;
    return cu->asz == 8 ? g64(s_addr.p + o) : g32(s_addr.p + o);
}

/* ফেরত 0 = অচেনা form (থামা উচিত) */
static int read_form(struct rd *r, unsigned form, const struct cuinfo *cu, int64_t implicit, struct fval *v)
{
    memset(v, 0, sizeof(*v));
    switch (form) {
    case 0x01: v->u = (cu->asz == 8 ? r64(r) : r32(r)) + cur_bias; break;          /* addr (৩৮প: + লোড-সরানো) */
    case 0x0b: v->u = r8(r); break;                                                 /* data1 */
    case 0x05: v->u = r16(r); break;                                                /* data2 */
    case 0x06: v->u = r32(r); break;                                                /* data4 */
    case 0x07: v->u = r64(r); break;                                                /* data8 */
    case 0x1e: r->p += 16; if (r->p > r->end) r->p = r->end; break;                 /* data16 */
    case 0x0d: v->s = rsleb(r); v->u = (uint64_t)v->s; break;                       /* sdata */
    case 0x0f: v->u = ruleb(r); break;                                              /* udata */
    case 0x21: v->s = implicit; v->u = (uint64_t)implicit; break;                   /* implicit_const */
    case 0x0c: v->u = r8(r); break;                                                 /* flag */
    case 0x19: v->u = 1; break;                                                     /* flag_present */
    case 0x08: v->str = rstr(r); v->is_str = 1; break;                              /* string */
    case 0x0e: v->str = str_at(s_str, roff(r, cu->dw64)); v->is_str = 1; break;     /* strp */
    case 0x1f: v->str = str_at(s_line_str, roff(r, cu->dw64)); v->is_str = 1; break;/* line_strp */
    case 0x1a: v->str = str_at(s_str, strx(cu, ruleb(r))); v->is_str = 1; break;    /* strx */
    case 0x25: v->str = str_at(s_str, strx(cu, r8(r))); v->is_str = 1; break;
    case 0x26: v->str = str_at(s_str, strx(cu, r16(r))); v->is_str = 1; break;
    case 0x27: { uint64_t i = r16(r); i |= (uint64_t)r8(r) << 16; v->str = str_at(s_str, strx(cu, i)); v->is_str = 1; break; }
    case 0x28: v->str = str_at(s_str, strx(cu, r32(r))); v->is_str = 1; break;
    case 0x1b: v->u = addrx(cu, ruleb(r)) + cur_bias; break;                        /* addrx */
    case 0x29: v->u = addrx(cu, r8(r)) + cur_bias; break;
    case 0x2a: v->u = addrx(cu, r16(r)) + cur_bias; break;
    case 0x2b: { uint64_t i = r16(r); i |= (uint64_t)r8(r) << 16; v->u = addrx(cu, i) + cur_bias; break; }
    case 0x2c: v->u = addrx(cu, r32(r)) + cur_bias; break;
    case 0x11: v->u = (uint64_t)(cu->start - s_info.p) + r8(r) + cur_info_base; v->is_ref = 1; break;   /* ref1 */
    case 0x12: v->u = (uint64_t)(cu->start - s_info.p) + r16(r) + cur_info_base; v->is_ref = 1; break;
    case 0x13: v->u = (uint64_t)(cu->start - s_info.p) + r32(r) + cur_info_base; v->is_ref = 1; break;
    case 0x14: v->u = (uint64_t)(cu->start - s_info.p) + r64(r) + cur_info_base; v->is_ref = 1; break;
    case 0x15: v->u = (uint64_t)(cu->start - s_info.p) + ruleb(r) + cur_info_base; v->is_ref = 1; break;
    case 0x10: v->u = roff(r, cu->dw64) + cur_info_base; v->is_ref = 1; break;     /* ref_addr */
    case 0x20: r64(r); break;                                                       /* ref_sig8 */
    case 0x17: case 0x1d: case 0x22: case 0x23: v->u = roff(r, cu->dw64); break;    /* sec_offset, line_ptr …, loclistx/rnglistx (udata) */
    case 0x0a: v->blen = r8(r); goto blk;                                           /* block1 */
    case 0x03: v->blen = r16(r); goto blk;
    case 0x04: v->blen = r32(r); goto blk;
    case 0x09: case 0x18: v->blen = ruleb(r);                                       /* block, exprloc */
    blk:
        v->blk = r->p;
        v->is_blk = 1;
        if ((uint64_t)(r->end - r->p) < v->blen) v->blen = (uint64_t)(r->end - r->p);
        r->p += v->blen;
        break;
    default:
        return 0;
    }
    if (form == 0x22 || form == 0x23) { r->p -= cu->dw64 ? 8 : 4; v->u = ruleb(r); } /* loclistx/rnglistx are uleb */
    return 1;
}

/* .debug_line-এর এক প্রোগ্রাম; ফাইল-নম্বর → files[] টেবিল fmap-এ */
static void parse_lines(uint64_t off, struct cuinfo *cu)
{
    struct rd r, h;
    uint64_t len, hlen, addr = 0;
    int dw64 = 0, ver, minlen, maxops, defstmt, lbase, lrange, opbase, i, file = 1, line = 1, stmt;
    unsigned char oplen[256];
    const char *dirs[256];
    int ndirs = 0, *fmap = NULL, nf = 0;
    if (!s_line.p || off >= s_line.n) return;
    r.p = s_line.p + off;
    r.end = s_line.p + s_line.n;
    len = r32(&r);
    if (len == 0xFFFFFFFFu) { dw64 = 1; len = r64(&r); }
    if (len > (uint64_t)(r.end - r.p)) return;
    r.end = r.p + len;
    ver = (int)r16(&r);
    if (ver >= 5) { r8(&r); r8(&r); }                  /* address_size, seg_sel_size */
    hlen = roff(&r, dw64);
    if (hlen > (uint64_t)(r.end - r.p)) return;
    h.p = r.p;
    h.end = r.p + hlen;
    r.p += hlen;                                         /* r = প্রোগ্রাম */
    minlen = (int)r8(&h);
    maxops = ver >= 4 ? (int)r8(&h) : 1;
    (void)maxops;
    defstmt = (int)r8(&h);
    lbase = (signed char)r8(&h);
    lrange = (int)r8(&h);
    opbase = (int)r8(&h);
    if (!lrange) return;
    memset(oplen, 0, sizeof(oplen));
    for (i = 1; i < opbase; i++) oplen[i] = (unsigned char)r8(&h);
    if (ver >= 5) {
        struct cuinfo lc = *cu;
        unsigned fmt[32][2], nfmt, k, j;
        uint64_t cnt;
        lc.dw64 = dw64;
        nfmt = r8(&h);
        for (k = 0; k < nfmt && k < 32; k++) { fmt[k][0] = (unsigned)ruleb(&h); fmt[k][1] = (unsigned)ruleb(&h); }
        cnt = ruleb(&h);
        for (j = 0; j < cnt; j++) {
            const char *d = "";
            for (k = 0; k < nfmt && k < 32; k++) {
                struct fval v;
                if (!read_form(&h, fmt[k][1], &lc, 0, &v)) return;
                if (fmt[k][0] == 1 && v.is_str) d = v.str;
            }
            if (ndirs < 256) dirs[ndirs++] = d;
        }
        nfmt = r8(&h);
        for (k = 0; k < nfmt && k < 32; k++) { fmt[k][0] = (unsigned)ruleb(&h); fmt[k][1] = (unsigned)ruleb(&h); }
        cnt = ruleb(&h);
        fmap = (int *)calloc((size_t)cnt + 2, sizeof(int));
        for (j = 0; fmap && j < cnt; j++) {
            const char *nm = "?";
            uint64_t di = 0;
            for (k = 0; k < nfmt && k < 32; k++) {
                struct fval v;
                if (!read_form(&h, fmt[k][1], &lc, 0, &v)) { free(fmap); return; }
                if (fmt[k][0] == 1 && v.is_str) nm = v.str;
                else if (fmt[k][0] == 2) di = v.u;
            }
            {
                const char *d = di < (uint64_t)ndirs ? dirs[di] : "";
                char full[1024];
                if (d[0] != '/' && cu->comp_dir && cu->comp_dir[0] && nm[0] != '/') {
                    snprintf(full, sizeof(full), "%s/%s", cu->comp_dir, d);
                    fmap[j] = file_id(d[0] ? full : cu->comp_dir, nm);
                } else fmap[j] = file_id(d, nm);
            }
            nf++;
        }
        file = 1;
    } else {
        dirs[ndirs++] = cu->comp_dir ? cu->comp_dir : "";
        for (;;) {
            const char *d = rstr(&h);
            if (!d[0]) break;
            if (ndirs < 256) dirs[ndirs++] = d;
        }
        fmap = (int *)calloc(256, sizeof(int));
        nf = 1;                                         /* v2-4: ১ থেকে গোনা */
        for (;;) {
            const char *nm = rstr(&h);
            uint64_t di;
            char full[1024];
            if (!nm[0] || !fmap) break;
            di = ruleb(&h);
            ruleb(&h);
            ruleb(&h);
            if (nf >= 255) continue;
            if (di && di < (uint64_t)ndirs && dirs[di][0] != '/' && cu->comp_dir) {
                snprintf(full, sizeof(full), "%s/%s", cu->comp_dir, dirs[di]);
                fmap[nf++] = file_id(full, nm);
            } else fmap[nf++] = file_id(di < (uint64_t)ndirs ? dirs[di] : "", nm);
        }
    }
    if (!fmap) return;
    cu->fmap = fmap;
    cu->nfmap = nf;
    stmt = defstmt;
    while (r.p < r.end) {
        unsigned op = r8(&r);
        if (op >= (unsigned)opbase) {
            unsigned adj = op - (unsigned)opbase;
            addr += (uint64_t)(adj / (unsigned)lrange) * (uint64_t)minlen;
            line += lbase + (int)(adj % (unsigned)lrange);
            add_row(addr, file >= 0 && file < nf ? fmap[file] : -1, line, stmt);
        } else if (op == 0) {
            uint64_t n = ruleb(&r);
            const unsigned char *e = r.p + n;
            unsigned sub = n ? r8(&r) : 0;
            if (sub == 1) {                                  /* end_sequence */
                add_row(addr, -1, 0, 0);
                addr = 0; file = 1; line = 1; stmt = defstmt;
            } else if (sub == 2) addr = (n >= 9 ? r64(&r) : r32(&r)) + cur_bias;   /* ৩৮প: + লোড-সরানো */
            if (e <= r.end) r.p = e;
        } else {
            switch (op) {
            case 1: add_row(addr, file >= 0 && file < nf ? fmap[file] : -1, line, stmt); break;   /* copy */
            case 2: addr += ruleb(&r) * (uint64_t)minlen; break;
            case 3: line += (int)rsleb(&r); break;
            case 4: file = (int)ruleb(&r); break;
            case 5: ruleb(&r); break;
            case 6: stmt = !stmt; break;
            case 7: break;
            case 8: addr += (uint64_t)((255 - opbase) / lrange) * (uint64_t)minlen; break;
            case 9: addr += r16(&r); break;
            case 10: case 11: break;
            case 12: ruleb(&r); break;
            default:
                for (i = 0; i < oplen[op]; i++) ruleb(&r);
            }
        }
    }
}

/* ====================================================================
 * .debug_info: সব DIE এক তালিকায়
 * ==================================================================== */

enum { T_CU = 0x11, T_SUB = 0x2e, T_VAR = 0x34, T_PARAM = 0x05, T_BLOCK = 0x0b, T_BASE = 0x24, T_PTR = 0x0f,
       T_STRUCT = 0x13, T_UNION = 0x17, T_MEMBER = 0x0d, T_ARRAY = 0x01, T_SUBRANGE = 0x21, T_TYPEDEF = 0x16,
       T_CONST = 0x26, T_VOLATILE = 0x35, T_ENUM = 0x04, T_ENUMERATOR = 0x28, T_REF = 0x10, T_RESTRICT = 0x37,
       T_SUBTYPE = 0x15, T_CLASS = 0x02, T_INLINED = 0x1d };

struct die {
    uint64_t off;
    int tag, parent, cu;
    const char *name;
    uint64_t type;                   /* ref (অফসেট) বা 0 */
    uint64_t low, high;
    int has_low, has_high;
    const unsigned char *loc, *fb;  uint64_t loclen, fblen;
    int64_t member_off; int has_member_off;
    uint64_t size, count; int has_count, has_upper; int64_t upper;
    int enc, decl_file, decl_line, external, declaration;
    int64_t cval; int has_cval;
    uint64_t spec;                   /* DW_AT_specification / abstract_origin */
};
static struct die *dies;
static int ndies, capdies;
static struct cuinfo *cus;
static int ncus;

struct abbr { uint64_t code; unsigned tag; int kids; int nat; unsigned at[64], form[64]; int64_t imp[64]; };

static int find_die(uint64_t off)
{
    int lo = 0, hi = ndies - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (dies[m].off == off) return m;
        if (dies[m].off < off) lo = m + 1; else hi = m - 1;
    }
    return -1;
}

static struct abbr *load_abbrev(uint64_t off, int *n)
{
    struct rd r;
    struct abbr *a = NULL;
    int cnt = 0, cap = 0;
    *n = 0;
    if (!s_abbrev.p || off >= s_abbrev.n) return NULL;
    r.p = s_abbrev.p + off;
    r.end = s_abbrev.p + s_abbrev.n;
    for (;;) {
        uint64_t code = ruleb(&r);
        struct abbr *x;
        if (!code || r.p >= r.end) break;
        if (cnt == cap) { cap = cap ? cap * 2 : 64; a = (struct abbr *)realloc(a, (size_t)cap * sizeof(*a)); }
        x = &a[cnt++];
        x->code = code;
        x->tag = (unsigned)ruleb(&r);
        x->kids = (int)r8(&r);
        x->nat = 0;
        for (;;) {
            unsigned at = (unsigned)ruleb(&r), fm = (unsigned)ruleb(&r);
            int64_t imp = 0;
            if (fm == 0x21) imp = rsleb(&r);
            if (!at && !fm) break;
            if (x->nat < 64) { x->at[x->nat] = at; x->form[x->nat] = fm; x->imp[x->nat] = imp; x->nat++; }
        }
    }
    *n = cnt;
    return a;
}

static void add_die(const struct die *d)
{
    if (ndies == capdies) {
        capdies = capdies ? capdies * 2 : 4096;
        dies = (struct die *)realloc(dies, (size_t)capdies * sizeof(*dies));
    }
    dies[ndies++] = *d;
}

static void parse_info(void)
{
    struct rd r;
    if (!s_info.p) return;
    r.p = s_info.p;
    r.end = s_info.p + s_info.n;
    while (r.p < r.end) {
        struct cuinfo cu;
        struct rd u;
        uint64_t len, aoff;
        int nab = 0, stack[256], sp = 0, utype = 1, first = 1;
        struct abbr *ab;
        memset(&cu, 0, sizeof(cu));
        cu.start = r.p;
        cu.bias = cur_bias;                      /* ৩৮প */
        len = r32(&r);
        if (len == 0xFFFFFFFFu) { cu.dw64 = 1; len = r64(&r); }
        if (!len || len > (uint64_t)(r.end - r.p)) break;
        u.p = r.p;
        u.end = r.p + len;
        r.p += len;
        cu.ver = (int)r16(&u);
        if (cu.ver >= 5) { utype = (int)r8(&u); cu.asz = (int)r8(&u); aoff = roff(&u, cu.dw64); }
        else { aoff = roff(&u, cu.dw64); cu.asz = (int)r8(&u); }
        if (cu.ver < 2 || cu.ver > 5 || (utype != 1 && utype != 3)) continue;   /* compile/partial unit */
        ab = load_abbrev(aoff, &nab);
        if (!ab) continue;
        cus = (struct cuinfo *)realloc(cus, (size_t)(ncus + 1) * sizeof(*cus));
        stack[0] = -1;
        while (u.p < u.end) {
            uint64_t doff = (uint64_t)(u.p - s_info.p) + cur_info_base, code = ruleb(&u), slo = 0;   /* ৩৮প */
            struct abbr *x = NULL;
            struct die d;
            int i, stmt_list = -1;
            if (!code) { if (sp > 0) sp--; continue; }
            for (i = 0; i < nab; i++) if (ab[i].code == code) { x = &ab[i]; break; }
            if (!x) break;
            memset(&d, 0, sizeof(d));
            d.off = doff;
            d.tag = (int)x->tag;
            d.parent = sp > 0 ? stack[sp] : -1;
            d.cu = ncus;
            for (i = 0; i < x->nat; i++) {
                struct fval v;
                unsigned at = x->at[i];
                if (!read_form(&u, x->form[i], &cu, x->imp[i], &v)) { u.p = u.end; break; }
                switch (at) {
                case 0x03: if (v.is_str) d.name = v.str; break;                 /* name */
                case 0x49: d.type = v.u; break;                                  /* type */
                case 0x11: d.low = v.u; d.has_low = 1; break;                    /* low_pc */
                case 0x12:                                                       /* high_pc */
                    d.high = v.u; d.has_high = (x->form[i] == 0x01 || x->form[i] == 0x1b ||
                                                (x->form[i] >= 0x29 && x->form[i] <= 0x2c)) ? 1 : 2;
                    break;
                case 0x02: if (v.is_blk) { d.loc = v.blk; d.loclen = v.blen; } break;      /* location */
                case 0x40: if (v.is_blk) { d.fb = v.blk; d.fblen = v.blen; } break;        /* frame_base */
                case 0x38:                                                       /* data_member_location */
                    if (v.is_blk) {
                        struct rd e; e.p = v.blk; e.end = v.blk + v.blen;
                        if (r8(&e) == 0x23) { d.member_off = (int64_t)ruleb(&e); d.has_member_off = 1; }
                    } else { d.member_off = (int64_t)v.u; d.has_member_off = 1; }
                    break;
                case 0x0b: d.size = v.u; break;                                  /* byte_size */
                case 0x37: d.count = v.u; d.has_count = 1; break;                /* count */
                case 0x2f: d.upper = (int64_t)v.u; d.has_upper = 1; break;       /* upper_bound */
                case 0x3e: d.enc = (int)v.u; break;                              /* encoding */
                case 0x3a: d.decl_file = (int)v.u; break;
                case 0x3b: d.decl_line = (int)v.u; break;
                case 0x3f: d.external = 1; break;
                case 0x3c: d.declaration = 1; break;
                case 0x1c: d.cval = v.s ? v.s : (int64_t)v.u; d.has_cval = 1; break;   /* const_value */
                case 0x47: case 0x31: d.spec = v.u; break;                       /* specification, abstract_origin */
                case 0x10: stmt_list = 1; slo = v.u; break;                      /* stmt_list */
                case 0x1b: if (v.is_str) cu.comp_dir = v.str; break;             /* comp_dir */
                case 0x72: cu.str_off_base = v.u; break;
                case 0x73: cu.addr_base = v.u; break;
                }
            }
            if (d.has_high == 2) d.high = d.low + d.high;
            if (first && d.tag == T_CU) {
                cu.low_pc = d.low;
                first = 0;
                cus[ncus] = cu;
                if (stmt_list > 0) parse_lines(slo, &cus[ncus]);
                cu.fmap = cus[ncus].fmap;
                cu.nfmap = cus[ncus].nfmap;
            }
            add_die(&d);
            if (x->kids && sp < 255) stack[++sp] = ndies - 1;
        }
        if (first) { cus[ncus] = cu; }
        ncus++;
        free(ab);
    }
}

/* ====================================================================
 * খোঁজা: লাইন, ফাংশন, ভেরিয়েবল
 * ==================================================================== */

struct func { const char *name; uint64_t low, high; int die, cu, file, line; };
static struct func *funcs;
static int nfuncs;

static int cmp_row(const void *a, const void *b)
{
    const struct lrow *x = (const struct lrow *)a, *y = (const struct lrow *)b;
    return x->addr < y->addr ? -1 : x->addr > y->addr ? 1 : 0;
}

static void build_index_from(int d0)
{
    int i;
    /* স্থিতিশীল সাজানো দরকার নেই: একই ঠিকানার শেষ সারিটাই আসল (end_sequence-এর file -1 আলাদা থাকে) */
    if (nrows) qsort(rows, (size_t)nrows, sizeof(*rows), cmp_row);
    for (i = d0; i < ndies; i++) {                 /* ৩৮প: নতুন module-এর DIE থেকে */
        struct die *d = &dies[i];
        if (d->tag != T_SUB || !d->has_low || !d->high || d->declaration) continue;
        funcs = (struct func *)realloc(funcs, (size_t)(nfuncs + 1) * sizeof(*funcs));
        funcs[nfuncs].low = d->low;
        funcs[nfuncs].high = d->high;
        funcs[nfuncs].die = i;
        funcs[nfuncs].cu = d->cu;
        funcs[nfuncs].name = d->name;
        if (!funcs[nfuncs].name && d->spec) {
            int s = find_die(d->spec);
            if (s >= 0) funcs[nfuncs].name = dies[s].name;
        }
        if (!funcs[nfuncs].name) funcs[nfuncs].name = "?";
        nfuncs++;
    }
}

/* ধাপ ৩৮প: একটা module (প্রোগ্রাম, ld-rozos.so বা .so) bias-এ পড়া — সব টেবিলে যোগ */
static int load_module(const char *path, uint64_t bias)
{
    int d0 = ndies, f0 = nfuncs, r0 = nrows, r;
    if (nmods >= MAX_MODS) return -1;
    cur_bias = bias;
    cur_info_base = (uint64_t)nmods << 40;
    r = load_elf(path);
    if (r == 0) {
        parse_info();
        build_index_from(d0);
    }
    snprintf(mods[nmods].path, sizeof(mods[nmods].path), "%s", path);
    mods[nmods].bias = bias;
    mods[nmods].lines = nrows - r0;
    mods[nmods].funcs = nfuncs - f0;
    nmods++;
    cur_bias = 0;
    cur_info_base = 0;
    return r;
}

static int mod_loaded(const char *path)
{
    int i;
    for (i = 0; i < nmods; i++) if (!strcmp(mods[i].path, path)) return 1;
    return 0;
}

static const struct func *func_at(uint64_t pc)
{
    int i;
    for (i = 0; i < nfuncs; i++) if (pc >= funcs[i].low && pc < funcs[i].high) return &funcs[i];
    return NULL;
}

static const struct func *func_named(const char *n)
{
    int i;
    for (i = 0; i < nfuncs; i++) if (!strcmp(funcs[i].name, n)) return &funcs[i];
    return NULL;
}

/* pc-এর লাইন: pc-এর সমান বা তার আগের শেষ সারি (একই sequence-এর ভেতরে) */
static const struct lrow *row_at(uint64_t pc)
{
    int lo = 0, hi = nrows - 1, best = -1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (rows[m].addr <= pc) { best = m; lo = m + 1; } else hi = m - 1;
    }
    while (best >= 0 && rows[best].file < 0 && rows[best].addr == pc) best--;   /* end_sequence-এর সারি নয় */
    if (best < 0 || rows[best].file < 0) return NULL;
    return &rows[best];
}

/* pc ঠিক কোনো লাইনের শুরুতে (is_stmt) */
static int row_start(uint64_t pc)
{
    int lo = 0, hi = nrows - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (rows[m].addr == pc) {
            int k = m;
            while (k > 0 && rows[k - 1].addr == pc) k--;
            for (; k < nrows && rows[k].addr == pc; k++) if (rows[k].stmt && rows[k].file >= 0) return 1;
            return 0;
        }
        if (rows[m].addr < pc) lo = m + 1; else hi = m - 1;
    }
    return 0;
}

/* এক লাইনের ফাংশনে (tcc দ্বিতীয় সারি দেয় না) prologue নিজে পড়া: push %rbp; mov %rsp,%rbp;
 * sub $N,%rsp; তারপর প্যারামিটার রেজিস্টার থেকে [rbp-x]-এ রাখা (mov / movss / movsd) */
static uint64_t skip_prologue_code(uint64_t a, uint64_t end)
{
    int b0, b1, b2, b3;
    if (code_byte(a) != 0x55) return 0;
    a++;
    if (code_byte(a) != 0x48 || code_byte(a + 1) != 0x89 || code_byte(a + 2) != 0xe5) return 0;
    a += 3;
    if (code_byte(a) == 0x48 && code_byte(a + 1) == 0x81 && code_byte(a + 2) == 0xec) a += 7;
    else if (code_byte(a) == 0x48 && code_byte(a + 1) == 0x83 && code_byte(a + 2) == 0xec) a += 4;
    while (a < end) {
        int k = 0, m;
        b0 = code_byte(a); b1 = code_byte(a + 1); b2 = code_byte(a + 2); b3 = code_byte(a + 3);
        if ((b0 == 0xf2 || b0 == 0xf3 || b0 == 0x66) && b1 == 0x0f && (b2 == 0x11 || b2 == 0xd6)) k = 3;          /* movsd/movss/movq xmm → mem */
        else if ((b0 & 0xf0) == 0x40 && b1 == 0x89) k = 2;                                                      /* REX mov */
        else if (b0 == 0x89 || b0 == 0x88) k = 1;
        else if (b0 == 0x66 && b1 == 0x89) k = 2;
        else break;
        m = k == 3 ? b3 : k == 2 ? b2 : b1;
        if ((m & 0xc7) == 0x45) a += (uint64_t)k + 2;            /* [rbp+disp8] */
        else if ((m & 0xc7) == 0x85) a += (uint64_t)k + 5;       /* [rbp+disp32] */
        else break;
    }
    return a;
}

/* ফাংশনের prologue-এর পরের প্রথম লাইন (gdb-এর মতো: দ্বিতীয় লাইন-সারি; না থাকলে prologue পড়ে) */
static uint64_t after_prologue(const struct func *f)
{
    int i, firstline = -1;
    uint64_t best = 0, second = 0, k;
    for (i = 0; i < nrows; i++) {
        if (rows[i].addr < f->low || rows[i].addr >= f->high || rows[i].file < 0 || !rows[i].stmt) continue;
        if (firstline < 0) { firstline = rows[i].line; best = rows[i].addr; continue; }
        if (rows[i].addr <= best) continue;
        if (rows[i].line != firstline) return rows[i].addr;     /* '{'-এর লাইন পেরিয়ে প্রথম আসল লাইন */
        if (!second) second = rows[i].addr;
    }
    if (second) return second;                                  /* এক লাইনের ফাংশন (gcc) */
    if ((k = skip_prologue_code(f->low, f->high)) > f->low) return k;
    return best ? best : f->low;
}

static const char *base_name(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

/* "file.c" বা পুরো পথ মেলানো */
static int file_match(int id, const char *want)
{
    const char *f;
    size_t a, b;
    if (id < 0 || id >= nfiles) return 0;
    f = files[id];
    if (!strcmp(f, want)) return 1;
    if (!strchr(want, '/')) return !strcmp(base_name(f), want);
    a = strlen(f);
    b = strlen(want);
    return a > b && !strcmp(f + a - b, want) && f[a - b - 1] == '/';
}

/* file:line-এর ঠিকানা; কোড না থাকলে পরের ৫০ লাইনের মধ্যে প্রথম যেটায় আছে (gdb-এর মতো) */
static uint64_t line_addr(const char *file, int line, int *real_line, int *fid)
{
    int l, i;
    for (l = line; l < line + 50; l++) {
        uint64_t best = 0;
        int bf = -1;
        for (i = 0; i < nrows; i++) {
            if (rows[i].line != l || !rows[i].stmt || !file_match(rows[i].file, file)) continue;
            if (!best || rows[i].addr < best) { best = rows[i].addr; bf = rows[i].file; }
        }
        if (best) {
            const struct func *f = func_at(best);
            if (f && best == f->low) best = after_prologue(f);   /* ফাংশনের প্রথম লাইন: prologue পেরিয়ে */
            *real_line = l;
            *fid = bf;
            return best;
        }
    }
    return 0;
}

/* ====================================================================
 * চলমান প্রোগ্রাম
 * ==================================================================== */

static pid_t child;
static int alive;
static struct user_regs_struct regs;
static int pending_sig;               /* পরের চালানোয় প্রোগ্রাম যে signal পাবে */
static char prog_path[512];
static char **prog_args;
static int prog_nargs;
static int io_in = -1, io_out = -1;   /* --io: প্রোগ্রামের ইনপুট/আউটপুট (Code-এর Output প্যানেল) */

static int mem_read(uint64_t a, void *buf, size_t n)
{
    unsigned char *b = (unsigned char *)buf;
    while (n) {
        uint64_t base = a & ~7ULL;
        long w;
        size_t o = (size_t)(a - base), k = 8 - o;
        errno = 0;
        w = ptrace(PTRACE_PEEKDATA, child, (void *)base, 0);
        if (w == -1 && errno) return -1;
        if (k > n) k = n;
        memcpy(b, (unsigned char *)&w + o, k);
        a += k;
        b += k;
        n -= k;
    }
    return 0;
}

static int poke_byte(uint64_t a, unsigned char v, unsigned char *old)
{
    uint64_t base = a & ~7ULL;
    long w;
    errno = 0;
    w = ptrace(PTRACE_PEEKTEXT, child, (void *)base, 0);
    if (w == -1 && errno) return -1;
    if (old) *old = ((unsigned char *)&w)[a - base];
    ((unsigned char *)&w)[a - base] = v;
    return ptrace(PTRACE_POKETEXT, child, (void *)base, (void *)w) < 0 ? -1 : 0;
}

static void get_regs(void) { ptrace(PTRACE_GETREGS, child, 0, &regs); }
static void set_regs(void) { ptrace(PTRACE_SETREGS, child, 0, &regs); }

/* ---------- breakpoint ---------- */

/* temp: 0 সাধারণ, 1 rozdbg-এর সাময়িক, 2 tbreak, 3 (৩৮প) ভেতরের — ld-rozos.so-র _dl_debug_state (লাইব্রেরি লোড হলো)।
 * pending (৩৮প): এখনো লোড না হওয়া লাইব্রেরির ফাংশন/লাইন — লাইব্রেরি এলে বসে (spec মনে রাখা) */
struct bp { int id, enabled, temp, inserted, hits, pending; uint64_t addr; unsigned char orig; char where[200], spec[200]; };
#define MAX_BP 64
static struct bp bps[MAX_BP];
static int nbps, next_bp_id = 1;

static void insert_bps(uint64_t skip)
{
    int i;
    for (i = 0; i < nbps; i++) {
        struct bp *b = &bps[i];
        if (!b->enabled || b->inserted || b->addr == skip || !b->addr) continue;   /* ৩৮প: pending-এর ঠিকানা নেই */
        if (poke_byte(b->addr, 0xCC, &b->orig) == 0) b->inserted = 1;
    }
}

static void remove_bps(void)
{
    int i;
    for (i = nbps - 1; i >= 0; i--) {
        struct bp *b = &bps[i];
        if (!b->inserted) continue;
        poke_byte(b->addr, b->orig, NULL);
        b->inserted = 0;
    }
}

static struct bp *bp_at(uint64_t a)
{
    int i;
    for (i = 0; i < nbps; i++) if (bps[i].enabled && bps[i].addr && bps[i].addr == a) return &bps[i];
    return NULL;
}

static void drop_temp_bps(void)
{
    int i, j = 0;
    for (i = 0; i < nbps; i++) if (bps[i].temp != 1) bps[j++] = bps[i];   /* 1 = rozdbg-এর নিজের; 2 = tbreak */
    nbps = j;
}

static void describe(uint64_t pc, char *o, size_t n)
{
    const struct lrow *r = row_at(pc);
    const struct func *f = func_at(pc);
    const struct sym *s;
    if (f && r) snprintf(o, n, "%s () at %s:%d", f->name, base_name(files[r->file]), r->line);
    else if ((s = sym_at(pc))) snprintf(o, n, "%s+%llu (no line info)", s->name, (unsigned long long)(pc - s->addr));
    else snprintf(o, n, "0x%llx", (unsigned long long)pc);
}

/* ধাপ ৩৮প: ফাংশন বা file:line-এর ঠিকানা খোঁজা (চুপচাপ); 0 = এখনো জানা নেই */
static uint64_t resolve_spec(const char *spec)
{
    const char *colon = strrchr(spec, ':');
    int rl = 0, fid = -1;
    if (colon && isdigit((unsigned char)colon[1])) {
        char file[256];
        snprintf(file, sizeof(file), "%.*s", (int)(colon - spec), spec);
        return line_addr(file, atoi(colon + 1), &rl, &fid);
    } else {
        const struct func *f = func_named(spec);
        const struct sym *s;
        if (f) return after_prologue(f);
        if ((s = sym_named(spec)) && s->func) return s->addr;
    }
    return 0;
}

/* ধাপ ৩৮প: নতুন লাইব্রেরি এলো — pending breakpoint বসানো যায় কিনা */
static void resolve_pending(void)
{
    int i;
    for (i = 0; i < nbps; i++) {
        struct bp *b = &bps[i];
        const struct lrow *r;
        uint64_t a;
        if (!b->pending || !(a = resolve_spec(b->spec))) continue;
        b->addr = a;
        b->pending = 0;
        describe(a, b->where, sizeof(b->where));
        r = row_at(a);
        if (mi) out("@bpresolved\tid=%d\taddr=0x%llx\tfile=%s\tline=%d\n", b->id, (unsigned long long)a,
                    r ? files[r->file] : "", r ? r->line : 0);
        else out("Breakpoint %d is now set at 0x%llx: %s\n", b->id, (unsigned long long)a, b->where);
    }
}

/* ধাপ ৩৮প: dynamic প্রোগ্রামে না পাওয়া জায়গা — লাইব্রেরি লোড হলে বসবে */
static int add_pending(const char *spec)
{
    struct bp *b = &bps[nbps++];
    memset(b, 0, sizeof(*b));
    b->id = next_bp_id++;
    b->enabled = 1;
    b->pending = 1;
    snprintf(b->spec, sizeof(b->spec), "%s", spec);
    snprintf(b->where, sizeof(b->where), "%s (pending: set when a library with it is loaded)", spec);
    if (mi) out("@breakpoint\tid=%d\taddr=0x0\tfile=\tline=0\tpending=1\n", b->id);
    else out("Breakpoint %d (%s) pending - it is set when a shared library that has it is loaded\n", b->id, spec);
    return b->id;
}

static int add_bp(const char *spec, int temp)
{
    struct bp *b;
    uint64_t a = 0;
    int line = 0, fid = -1, rl = 0;
    char file[256] = "";
    const char *colon = strrchr(spec, ':');
    if (nbps >= MAX_BP) { err_msg("Too many breakpoints"); return -1; }
    if (spec[0] == '*') a = strtoull(spec + 1, NULL, 0);
    else if (colon && isdigit((unsigned char)colon[1])) {
        snprintf(file, sizeof(file), "%.*s", (int)(colon - spec), spec);
        line = atoi(colon + 1);
    } else if (isdigit((unsigned char)spec[0])) {
        const struct lrow *r = NULL;
        line = atoi(spec);
        if (alive) { get_regs(); r = row_at(regs.rip); }
        if (!r) { const struct func *m = func_named("main"); if (m) r = row_at(m->low); }
        if (!r) { err_msg("No source file known; use file.c:%d", line); return -1; }
        snprintf(file, sizeof(file), "%s", files[r->file]);
    } else {
        const struct func *f = func_named(spec);
        const struct sym *s;
        if (f) a = after_prologue(f);
        else if ((s = sym_named(spec)) && s->func) a = s->addr;
        else if (interp_path[0] && !temp) return add_pending(spec);   /* ৩৮প: হয়তো কোনো .so-তে */
        else { err_msg("Function \"%s\" not found", spec); return -1; }
    }
    if (line) {
        a = line_addr(file, line, &rl, &fid);
        if (!a && interp_path[0] && !temp) return add_pending(spec);   /* ৩৮প */
        if (!a) { err_msg("No code at %s:%d (is it built with -g? or another file name?)", file, line); return -1; }
    }
    b = &bps[nbps++];
    memset(b, 0, sizeof(*b));
    b->id = temp ? 0 : next_bp_id++;
    b->enabled = 1;
    b->temp = temp;
    b->addr = a;
    describe(a, b->where, sizeof(b->where));
    if (!temp) {
        const struct lrow *r = row_at(a);
        if (mi) out("@breakpoint\tid=%d\taddr=0x%llx\tfile=%s\tline=%d\n", b->id, (unsigned long long)a,
                    r ? files[r->file] : "", r ? r->line : 0);
        else out("Breakpoint %d at 0x%llx: %s\n", b->id, (unsigned long long)a, b->where);
    }
    return b->id;
}

/* ---------- চালানো আর থামা ---------- */

enum { EV_STOP, EV_EXIT, EV_KILLED, EV_BP, EV_STEP, EV_SIGNAL, EV_ERR };
static int last_sig, exit_code;

static const char *sig_name(int s)
{
    switch (s) {
    case SIGSEGV: return "SIGSEGV (bad memory access)";
    case SIGFPE: return "SIGFPE (arithmetic error, e.g. divide by zero)";
    case SIGILL: return "SIGILL (illegal instruction)";
    case SIGABRT: return "SIGABRT (abort)";
    case SIGBUS: return "SIGBUS";
    case SIGINT: return "SIGINT (Ctrl+C)";
    case SIGTRAP: return "SIGTRAP";
    case SIGTERM: return "SIGTERM";
    case SIGKILL: return "SIGKILL";
    case SIGPIPE: return "SIGPIPE";
    case SIGALRM: return "SIGALRM";
    default: return "signal";
    }
}

static int wait_event(void)
{
    int st;
    for (;;) {
        pid_t r = waitpid(child, &st, 0);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) { alive = 0; return EV_ERR; }
        break;
    }
    if (WIFEXITED(st)) { alive = 0; exit_code = WEXITSTATUS(st); return EV_EXIT; }
    if (WIFSIGNALED(st)) { alive = 0; last_sig = WTERMSIG(st); return EV_KILLED; }
    last_sig = WSTOPSIG(st);
    get_regs();
    if (last_sig == SIGTRAP) {
        siginfo_t si;
        memset(&si, 0, sizeof(si));
        ptrace(PTRACE_GETSIGINFO, child, 0, &si);
        if (si.si_code == TRAP_TRACE) return EV_STEP;
        /* int3: rip = তার পরের বাইট — আমাদের breakpoint হলে ফেরত */
        if (bp_at(regs.rip - 1)) {
            regs.rip -= 1;
            set_regs();
            return EV_BP;
        }
        return EV_STOP;
    }
    return EV_SIGNAL;
}

static int step_insn(void)
{
    int ev, sig = pending_sig;
    pending_sig = 0;
    if (ptrace(PTRACE_SINGLESTEP, child, 0, (void *)(long)sig) < 0) return EV_ERR;
    ev = wait_event();
    if (ev == EV_SIGNAL && last_sig != SIGINT) pending_sig = last_sig;
    return ev;
}

/* ---------- ধাপ ৩৮প: shared library — ld-rozos.so-র r_debug দেখে লাইব্রেরির তালিকা ---------- */
static uint64_t rdebug_addr;          /* ld-rozos.so-র _r_debug (চলমান প্রোগ্রামে) */

/* link_map-এর তালিকায় নতুন যা আছে পড়া (ld-rozos.so _dl_debug_state ডাকলে, বা শুরুতে) */
static void sync_libs(void)
{
    uint64_t lm = 0;
    int k, added = 0;
    if (!rdebug_addr || mem_read(rdebug_addr + 8, &lm, 8) < 0) return;
    for (k = 0; lm && k < 256; k++) {
        uint64_t l_addr = 0, l_name = 0, next = 0;
        char name[256];
        int i;
        if (mem_read(lm, &l_addr, 8) < 0 || mem_read(lm + 8, &l_name, 8) < 0 || mem_read(lm + 24, &next, 8) < 0) break;
        name[0] = '\0';
        for (i = 0; l_name && i < (int)sizeof(name) - 1; i++) {
            char c;
            if (mem_read(l_name + (uint64_t)i, &c, 1) < 0 || !c) break;
            name[i] = c;
            name[i + 1] = '\0';
        }
        if (name[0] && !mod_loaded(name) && load_module(name, l_addr) == 0) {
            const struct module *m = &mods[nmods - 1];
            added++;
            if (mi) out("@library\tpath=%s\taddr=0x%llx\tlines=%d\n", name, (unsigned long long)l_addr, m->lines);
            else if (m->lines) out("[library %s: %d functions with line information]\n", name, m->funcs);
        }
        lm = next;
    }
    if (added) resolve_pending();
}

/* শুরুতে (execve-র পরে থামা): auxv থেকে ld-rozos.so কোথায় (AT_BASE), তার _dl_debug_state-এ ভেতরের breakpoint */
static void setup_dyn(void)
{
    uint64_t sp, argc = 0, v[2], base = 0, p;
    const struct sym *ds;
    int k;
    if (!interp_path[0]) return;
    get_regs();
    sp = regs.rsp;
    if (mem_read(sp, &argc, 8) < 0 || argc > 100000) return;
    p = sp + 8 + (argc + 1) * 8;
    for (k = 0; k < 100000; k++, p += 8) if (mem_read(p, &v[0], 8) < 0 || !v[0]) break;   /* envp */
    p += 8;
    for (k = 0; k < 64; k++, p += 16) {
        if (mem_read(p, v, 16) < 0 || v[0] == 0) break;
        if (v[0] == 7) base = v[1];                       /* AT_BASE */
    }
    if (!base) return;
    if (!mod_loaded(interp_path) && load_module(interp_path, base) != 0) return;
    ds = sym_named("_dl_debug_state");
    if (!ds || !sym_named("_r_debug")) return;
    rdebug_addr = sym_named("_r_debug")->addr;
    for (k = 0; k < nbps; k++) if (bps[k].temp == 3) break;
    if (k == nbps && nbps < MAX_BP) {
        struct bp *b = &bps[nbps++];
        memset(b, 0, sizeof(*b));
        b->enabled = 1;
        b->temp = 3;
        snprintf(b->where, sizeof(b->where), "library list");
    }
    bps[k].addr = ds->addr;
}

/* breakpoint বসিয়ে চালানো (এখনকার জায়গায় breakpoint থাকলে আগে এক নির্দেশ এগোনো);
 * ধাপ ৩৮প: লাইব্রেরি লোডের ভেতরের breakpoint ধরা পড়লে তালিকা পড়ে চুপচাপ চালিয়ে যাওয়া */
static int cont(void)
{
    int ev, sig;
    for (;;) {
        struct bp *b;
        get_regs();
        if (bp_at(regs.rip)) {
            ev = step_insn();
            if (ev != EV_STEP) return ev;
        }
        insert_bps(0);
        sig = pending_sig;
        pending_sig = 0;
        if (ptrace(PTRACE_CONT, child, 0, (void *)(long)sig) < 0) { remove_bps(); return EV_ERR; }
        ev = wait_event();
        if (alive) remove_bps();
        if (ev == EV_SIGNAL && last_sig != SIGINT) pending_sig = last_sig;   /* Ctrl+C প্রোগ্রামে যায় না */
        if (ev == EV_BP && (b = bp_at(regs.rip)) && b->temp == 3) {
            sync_libs();
            if (bp_at(regs.rip) && bp_at(regs.rip)->temp != 3) return EV_BP;   /* নতুন breakpoint ঠিক এখানেই */
            continue;
        }
        return ev;
    }
}

static int frame_sel;                 /* bt/up/down: কোন ফ্রেম দেখা হচ্ছে */

static void report(int ev)
{
    char d[300], e[600];
    const struct lrow *r;
    frame_sel = 0;
    if (ev == EV_EXIT) {
        if (mi) out("@exited\tcode=%d\n", exit_code);
        else out("[Program exited with code %d]\n", exit_code);
        drop_temp_bps();
        return;
    }
    if (ev == EV_KILLED) {
        if (mi) out("@exited\tsignal=%d\n", last_sig);
        else out("[Program ended by %s]\n", sig_name(last_sig));
        drop_temp_bps();
        return;
    }
    if (ev == EV_ERR) { err_msg("Lost the program"); return; }
    drop_temp_bps();
    r = row_at(regs.rip);
    describe(regs.rip, d, sizeof(d));
    if (ev == EV_BP) {
        struct bp *b = bp_at(regs.rip);
        if (b && b->id) b->hits++;
        if (mi && b && b->temp == 2) { b->enabled = 0; b->temp = 1; drop_temp_bps(); }
    }
    if (mi) {
        const struct func *f = func_at(regs.rip);
        mi_str(d, e, sizeof(e));
        out("@stopped\treason=%s\tsignal=%d\taddr=0x%llx\tfile=%s\tline=%d\tfunc=%s\n",
            ev == EV_BP ? "breakpoint" : ev == EV_SIGNAL ? "signal" : "step", ev == EV_SIGNAL ? last_sig : 0,
            (unsigned long long)regs.rip, r ? files[r->file] : "", r ? r->line : 0, f ? f->name : "?");
        return;
    }
    if (ev == EV_BP) {
        struct bp *b = bp_at(regs.rip);
        if (b && b->id) out("\nBreakpoint %d, %s\n", b->id, d);
        else out("%s\n", d);
        if (b && b->temp == 2) { b->enabled = 0; b->temp = 1; drop_temp_bps(); }   /* tbreak: একবার */
    } else if (ev == EV_SIGNAL) {
        out("\nProgram received %s at %s\n", sig_name(last_sig), d);
        if (last_sig != SIGINT) out("(continue passes it on to the program; kill ends it)\n");
    } else out("%s\n", d);
    if (r) {
        FILE *f = fopen(files[r->file], "r");
        char line[512];
        int n = 0;
        while (f && fgets(line, sizeof(line), f)) {
            if (++n == r->line) { out("%d\t%s", n, line); if (!strchr(line, '\n')) out("\n"); break; }
        }
        if (f) fclose(f);
    }
}

/* প্রোগ্রাম শুরু: fork → TRACEME → execv; execve-র পরে থামা পর্যন্ত */
/* ধাপ ৪০ভ-২: PIE প্রোগ্রাম (ET_DYN — gcc -pie, static-pie) প্রতি চালুতে অন্য ঠিকানায় বসে। module ০ পড়া হয় bias 0 ধরে
 * (চালানোর আগে `break main`, `list` চলে); চালু হয়ে প্রথম থামায় auxv-র AT_ENTRY − ELF-এর e_entry = আসল bias।
 * তফাতটা প্রোগ্রামের সব ঠিকানায় যোগ: segment, symbol, function, DIE, CU (DW_OP_addr-এর bias), line টেবিল আর
 * এখনো না-বসানো breakpoint। পরের run-এ নতুন ঠিকানা হলে আবার। tcc-র প্রোগ্রাম (ET_EXEC) — কিছুই বদলায় না। */
static int m0_pie, m0_nsegs, m0_nsyms, m0_nfuncs, m0_ndies, m0_ncus;
static uint64_t m0_entry;

static void note_prog_module(void)           /* main-এ load_module(prog_path, 0)-এর ঠিক পরে */
{
    unsigned char h[32];
    FILE *f = fopen(prog_path, "rb");
    m0_pie = 0;
    if (f) {
        if (fread(h, 1, sizeof(h), f) == sizeof(h) && !memcmp(h, "\177ELF", 4) && g16(h + 16) == 3) {
            m0_pie = 1;
            m0_entry = g64(h + 24);
        }
        fclose(f);
    }
    m0_nsegs = nsegs; m0_nsyms = nsyms; m0_nfuncs = nfuncs; m0_ndies = ndies; m0_ncus = ncus;
}

/* থামা প্রোগ্রামের auxv-তে type-এর মান (execve-র পরে, স্ট্যাকে) — 0 = নেই */
static uint64_t child_auxv(uint64_t type)
{
    uint64_t sp, argc = 0, v[2], p;
    int k;
    get_regs();
    sp = regs.rsp;
    if (mem_read(sp, &argc, 8) < 0 || argc > 100000) return 0;
    p = sp + 8 + (argc + 1) * 8;
    for (k = 0; k < 100000; k++, p += 8) if (mem_read(p, &v[0], 8) < 0 || !v[0]) break;   /* envp */
    p += 8;
    for (k = 0; k < 64; k++, p += 16) {
        if (mem_read(p, v, 16) < 0 || v[0] == 0) break;
        if (v[0] == type) return v[1];
    }
    return 0;
}

static void rebias_prog(void)
{
    uint64_t entry, delta, lo = ~0ULL, hi = 0;
    int i;
    if (!m0_pie || !nmods) return;
    entry = child_auxv(9);                       /* AT_ENTRY (প্রোগ্রামের, interpreter-এর নয়) */
    if (!entry) return;
    delta = entry - m0_entry - mods[0].bias;
    if (!delta) return;
    for (i = 0; i < m0_nsegs; i++) {             /* পুরোনো কোড-সীমা (line টেবিল সাজানো — ঠিকানা দিয়ে চেনা) */
        if (segs[i].vaddr < lo) lo = segs[i].vaddr;
        if (segs[i].vaddr + segs[i].filesz > hi) hi = segs[i].vaddr + segs[i].filesz;
        segs[i].vaddr += delta;
    }
    for (i = 0; i < nrows; i++) if (rows[i].addr >= lo && rows[i].addr < hi) rows[i].addr += delta;
    if (nrows) qsort(rows, (size_t)nrows, sizeof(*rows), cmp_row);
    for (i = 0; i < m0_nsyms; i++) syms[i].addr += delta;
    for (i = 0; i < m0_nfuncs; i++) { funcs[i].low += delta; funcs[i].high += delta; }
    for (i = 0; i < m0_ndies; i++) if (dies[i].has_low) { dies[i].low += delta; if (dies[i].high) dies[i].high += delta; }
    for (i = 0; i < m0_ncus; i++) { cus[i].bias += delta; cus[i].low_pc += delta; }
    for (i = 0; i < nbps; i++) if (!bps[i].inserted && bps[i].addr >= lo && bps[i].addr < hi) bps[i].addr += delta;
    mods[0].bias += delta;
}

static int start_prog(void)
{
    int ev;
    child = fork();
    if (child < 0) { err_msg("fork failed"); return -1; }
    if (child == 0) {
        signal(SIGINT, SIG_DFL);
        if (io_in >= 0) { dup2(io_in, 0); close(io_in); }
        if (io_out >= 0) { dup2(io_out, 1); dup2(io_out, 2); close(io_out); }
        ptrace(PTRACE_TRACEME, 0, 0, 0);
        execv(prog_path, prog_args);
        fprintf(stderr, "rozdbg: cannot run %s\n", prog_path);
        _exit(127);
    }
    alive = 1;
    pending_sig = 0;
    ev = wait_event();
    if (ev != EV_STOP) {
        report(ev);
        return -1;
    }
    ptrace(PTRACE_SETOPTIONS, child, 0, (void *)(long)PTRACE_O_EXITKILL);
    rebias_prog();                                       /* ধাপ ৪০ভ-২: PIE প্রোগ্রামের আসল ঠিকানা */
    setup_dyn();                                         /* ধাপ ৩৮প */
    return 0;
}

static void kill_prog(void)
{
    int st;
    if (!alive) return;
    ptrace(PTRACE_KILL, child, 0, 0);
    kill(child, SIGKILL);
    waitpid(child, &st, 0);
    alive = 0;
    drop_temp_bps();
}

/* ---------- step / next / finish ---------- */

/* এখনকার ফ্রেমের CFA (ফাংশনে ঢোকার আগে rsp + 8 = ফেরার ঠিকানার পরে) */
static uint64_t cfa_of(uint64_t pc, uint64_t rsp, uint64_t rbp)
{
    const struct func *f = func_at(pc);
    unsigned char c = 0;
    if (f && pc == f->low) return rsp + 8;            /* push rbp-এর আগে */
    if (f && pc == f->low + 1) return rsp + 16;       /* push rbp-এর পরে */
    if (alive && mem_read(pc, &c, 1) == 0 && c == 0xC3) return rsp + 8;   /* ret: leave হয়ে গেছে (tcc-র '}' লাইন) */
    return rbp + 16;
}

/* ফেরার ঠিকানায় সাময়িক breakpoint দিয়ে চালানো, যতক্ষণ না এই ফ্রেম থেকে বেরোয় (রিকার্শন সামলে) */
static int run_to_return(uint64_t cfa)
{
    uint64_t ra = 0;
    int ev;
    mem_read(cfa - 8, &ra, 8);
    if (!ra) return EV_ERR;
    for (;;) {
        struct bp *b;
        int had = bp_at(ra) != NULL;
        if (!had) {
            b = &bps[nbps++];
            memset(b, 0, sizeof(*b));
            b->enabled = 1;
            b->temp = 1;
            b->addr = ra;
        }
        ev = cont();
        if (ev != EV_BP) { if (!had) drop_temp_bps(); return ev; }
        if (regs.rip == ra && regs.rsp >= cfa) { if (!had) drop_temp_bps(); return EV_STEP; }
        if (regs.rip != ra) { if (!had) drop_temp_bps(); return EV_BP; }   /* অন্য breakpoint আগে */
        if (!had) drop_temp_bps();
    }
}

/* over = 1: next (ফাংশনের ভেতরে ঢোকে না), 0: step */
static int do_step(int over)
{
    const struct lrow *r0;
    const struct func *f0;
    uint64_t cfa0;
    int line0, file0, ev;
    long guard = 0;
    get_regs();
    r0 = row_at(regs.rip);
    f0 = func_at(regs.rip);
    if (!r0 || !f0) {                                    /* debug তথ্য নেই — বেরিয়ে আসা */
        return run_to_return(cfa_of(regs.rip, regs.rsp, regs.rbp));
    }
    line0 = r0->line;
    file0 = r0->file;
    cfa0 = cfa_of(regs.rip, regs.rsp, regs.rbp);
    for (;;) {
        uint64_t prev_rsp = regs.rsp;
        const struct func *f;
        const struct lrow *r;
        if (++guard > 2000000) { err_msg("Stopped stepping after 2 million instructions"); return EV_STEP; }
        if (bp_at(regs.rip) && guard > 1) return EV_BP;
        ev = step_insn();
        if (ev != EV_STEP) return ev;
    landed:                                              /* ৩৮প: ডাক পেরিয়ে ফেরার জায়গাটাও দেখা */
        f = func_at(regs.rip);
        /* call: rsp ৮ কমেছে আর নতুন জায়গা কোনো ফাংশনের শুরু / অন্য ফাংশন */
        if (regs.rsp == prev_rsp - 8 && (!f || regs.rip == f->low || f != f0)) {
            if (!over && !f) {
                /* ধাপ ৩৮প: shared library-র ফাংশন ডাকা হয় PLT-এর ছোট লাফ দিয়ে — কয়েকটা নির্দেশ এগিয়ে দেখা
                 * debug তথ্যওয়ালা ফাংশনে পৌঁছায় কিনা; না পৌঁছালে আগের মতো পুরো ডাক পেরিয়ে যাওয়া */
                uint64_t crsp = regs.rsp;
                int k;
                for (k = 0; k < 8 && !func_at(regs.rip) && regs.rsp == crsp; k++) {
                    ev = step_insn();
                    if (ev != EV_STEP) return ev;
                }
                f = func_at(regs.rip);
                if (!(f && regs.rsp == crsp && regs.rip == f->low)) {
                    ev = run_to_return(crsp + 8);
                    if (ev != EV_STEP) return ev;
                    goto landed;
                }
            } else if (over || !f) {
                ev = run_to_return(regs.rsp + 8);
                if (ev != EV_STEP) return ev;
                /* ৩৮প: ফেরার ঠিকানাটাই পরের লাইনের শুরু হতে পারে (ডাকটা লাইনের শেষ নির্দেশ) — আগে এখানে
                 * আরেকটা নির্দেশ এগিয়ে যেত, সেই লাইন বাদ পড়ত */
                goto landed;
            }
            /* step: নতুন ফাংশনে — prologue পেরিয়ে থামা */
            {
                uint64_t a = after_prologue(f);
                while (regs.rip != a) {
                    ev = step_insn();
                    if (ev != EV_STEP) return ev;
                    if (regs.rip < f->low || regs.rip >= f->high) break;
                }
                return EV_STEP;
            }
        }
        if (!f) {                                        /* debug তথ্যহীন জায়গা (ret-এ libc-তে?) */
            ev = run_to_return(cfa_of(regs.rip, regs.rsp, regs.rbp));
            if (ev != EV_STEP) return ev;
            continue;
        }
        r = row_at(regs.rip);
        if (!r || !row_start(regs.rip)) continue;
        if (f != f0) return EV_STEP;                     /* ফিরে এসেছি (return) */
        if (cfa_of(regs.rip, regs.rsp, regs.rbp) != cfa0) {
            if (cfa_of(regs.rip, regs.rsp, regs.rbp) > cfa0) return EV_STEP;   /* ফাংশন থেকে বেরিয়েছি */
            continue;
        }
        if (r->line != line0 || r->file != file0) return EV_STEP;
    }
}

static int do_finish(void)
{
    const struct func *f;
    int ev;
    get_regs();
    f = func_at(regs.rip);
    ev = run_to_return(cfa_of(regs.rip, regs.rsp, regs.rbp));
    if (ev == EV_STEP && f && !mi) out("Run till exit from %s; value returned in rax: %lld\n", f->name, (long long)regs.rax);
    else if (ev == EV_STEP && f && mi) out("@returned\tfunc=%s\tvalue=%lld\n", f->name, (long long)regs.rax);
    /* ফেরার পরে লাইনের মাঝখানে — পরের লাইনের শুরু পর্যন্ত নয় (gdb-ও এখানে থামে) */
    return ev;
}

/* ====================================================================
 * ফ্রেম, ভেরিয়েবল আর মান দেখানো
 * ==================================================================== */

struct frame { uint64_t pc, rsp, rbp, cfa; };   /* rbp = এই ফ্রেমের নিজের (cfa - 16), ভেরিয়েবলের জন্য */

static int frames(struct frame *fr, int max)
{
    int n = 0;
    uint64_t pc, rsp, rbp;
    get_regs();
    pc = regs.rip;
    rsp = regs.rsp;
    rbp = regs.rbp;
    while (n < max) {
        uint64_t cfa = cfa_of(pc, rsp, rbp), ra = 0, nrbp = rbp;
        fr[n].pc = pc;
        fr[n].rsp = rsp;
        fr[n].rbp = cfa - 16;                          /* frame pointer-এর নিয়মে সবসময় এখানে */
        fr[n].cfa = cfa;
        n++;
        if (mem_read(cfa - 8, &ra, 8) < 0 || !ra) break;
        if (cfa == rbp + 16 && mem_read(rbp, &nrbp, 8) < 0) break;
        if (cfa <= rsp && n > 1) break;
        {
            const struct func *f = func_at(pc);
            if (f && f->name && !strcmp(f->name, "main")) break;
        }
        pc = ra;
        rsp = cfa;
        rbp = nrbp;
        if (!sym_at(pc) && !func_at(pc)) break;
    }
    return n;
}

static uint64_t reg_val(int dw, const struct frame *fr)
{
    if (dw == 6) return fr->rbp;
    if (dw == 7) return fr->rsp;
    if (dw == 16) return fr->pc;
    if (fr->rsp != regs.rsp) return 0;                   /* অন্য ফ্রেমে বাকি রেজিস্টার জানা নেই */
    switch (dw) {
    case 0: return regs.rax; case 1: return regs.rdx; case 2: return regs.rcx; case 3: return regs.rbx;
    case 4: return regs.rsi; case 5: return regs.rdi; case 8: return regs.r8; case 9: return regs.r9;
    case 10: return regs.r10; case 11: return regs.r11; case 12: return regs.r12; case 13: return regs.r13;
    case 14: return regs.r14; case 15: return regs.r15;
    }
    return 0;
}

static uint64_t loc_bias;             /* ধাপ ৩৮প: যে ভেরিয়েবল দেখা হচ্ছে তার module-এর লোড-সরানো */

/* DWARF location: ফেরত 1 = মেমোরির ঠিকানা (*addr), 2 = রেজিস্টারে মান (*addr = মান), 0 = বোঝা গেল না */
static int eval_loc(const unsigned char *p, uint64_t n, const struct func *fn, const struct frame *fr, uint64_t *addr)
{
    struct rd r;
    uint64_t st[16];
    int sp = 0;
    r.p = p;
    r.end = p + n;
    while (r.p < r.end) {
        unsigned op = r8(&r);
        if (sp >= 15) return 0;
        if (op == 0x03) st[sp++] = r64(&r) + loc_bias;                   /* addr (৩৮প: + লোড-সরানো) */
        else if (op == 0x91) {                                           /* fbreg */
            int64_t o = rsleb(&r);
            uint64_t fb = fr->cfa;
            if (fn) {
                const struct die *d = &dies[fn->die];
                if (d->fb && d->fblen) {
                    unsigned b = d->fb[0];
                    if (b >= 0x50 && b <= 0x6f) fb = reg_val((int)b - 0x50, fr);          /* reg6 = rbp (tcc) */
                    else if (b >= 0x70 && b <= 0x8f) {
                        struct rd q; q.p = d->fb + 1; q.end = d->fb + d->fblen;
                        fb = reg_val((int)b - 0x70, fr) + (uint64_t)rsleb(&q);
                    } else if (b == 0x9c) fb = fr->cfa;                                  /* call_frame_cfa (gcc) */
                }
            }
            st[sp++] = fb + (uint64_t)o;
        } else if (op >= 0x70 && op <= 0x8f) st[sp++] = reg_val((int)op - 0x70, fr) + (uint64_t)rsleb(&r);
        else if (op >= 0x50 && op <= 0x6f) { *addr = reg_val((int)op - 0x50, fr); return 2; }
        else if (op == 0x9c) st[sp++] = fr->cfa;
        else if (op == 0x23) { if (!sp) return 0; st[sp - 1] += ruleb(&r); }        /* plus_uconst */
        else if (op >= 0x30 && op <= 0x4f) st[sp++] = op - 0x30;                   /* lit */
        else if (op == 0x08) st[sp++] = r8(&r);
        else if (op == 0x0a) st[sp++] = r16(&r);
        else if (op == 0x0c) st[sp++] = r32(&r);
        else if (op == 0x10) st[sp++] = ruleb(&r);
        else if (op == 0x11) st[sp++] = (uint64_t)rsleb(&r);
        else if (op == 0x22) { if (sp < 2) return 0; sp--; st[sp - 1] += st[sp]; }  /* plus */
        else if (op == 0x06) { if (!sp || mem_read(st[sp - 1], &st[sp - 1], 8) < 0) return 0; }   /* deref */
        else if (op == 0x9f) { if (!sp) return 0; *addr = st[sp - 1]; return 2; }   /* stack_value */
        else return 0;
    }
    if (!sp) return 0;
    *addr = st[sp - 1];
    return 1;
}

static int strip_type(int t)
{
    int k = 0;
    while (t >= 0 && k++ < 32) {
        int tag = dies[t].tag;
        if (tag == T_TYPEDEF || tag == T_CONST || tag == T_VOLATILE || tag == T_RESTRICT) {
            t = dies[t].type ? find_die(dies[t].type) : -1;
            continue;
        }
        break;
    }
    return t;
}

static void type_name(int t, char *o, size_t n)
{
    char sub[200];
    if (t < 0) { snprintf(o, n, "void"); return; }
    switch (dies[t].tag) {
    case T_BASE: case T_TYPEDEF: snprintf(o, n, "%s", dies[t].name ? dies[t].name : "?"); break;
    case T_STRUCT: snprintf(o, n, "struct %s", dies[t].name ? dies[t].name : "{...}"); break;
    case T_UNION: snprintf(o, n, "union %s", dies[t].name ? dies[t].name : "{...}"); break;
    case T_ENUM: snprintf(o, n, "enum %s", dies[t].name ? dies[t].name : "{...}"); break;
    case T_CLASS: snprintf(o, n, "class %s", dies[t].name ? dies[t].name : "{...}"); break;
    case T_PTR: case T_REF:
        type_name(dies[t].type ? find_die(dies[t].type) : -1, sub, sizeof(sub));
        snprintf(o, n, "%s %s", sub, dies[t].tag == T_PTR ? "*" : "&");
        break;
    case T_CONST: case T_VOLATILE:
        type_name(dies[t].type ? find_die(dies[t].type) : -1, sub, sizeof(sub));
        snprintf(o, n, "%s %s", dies[t].tag == T_CONST ? "const" : "volatile", sub);
        break;
    case T_ARRAY: {
        int i;
        uint64_t cnt = 0;
        type_name(dies[t].type ? find_die(dies[t].type) : -1, sub, sizeof(sub));
        for (i = t + 1; i < ndies && dies[i].parent == t; i++)
            if (dies[i].tag == T_SUBRANGE) { cnt = dies[i].has_count ? dies[i].count : dies[i].has_upper ? (uint64_t)dies[i].upper + 1 : 0; break; }
        if (cnt) snprintf(o, n, "%s [%llu]", sub, (unsigned long long)cnt);
        else snprintf(o, n, "%s []", sub);
        break;
    }
    case T_SUBTYPE: snprintf(o, n, "function"); break;
    default: snprintf(o, n, "?");
    }
}

static uint64_t type_size(int t)
{
    t = strip_type(t);
    if (t < 0) return 0;
    if (dies[t].tag == T_PTR || dies[t].tag == T_REF) return 8;
    if (dies[t].tag == T_ARRAY) {
        int i;
        uint64_t cnt = 0;
        for (i = t + 1; i < ndies && dies[i].parent == t; i++)
            if (dies[i].tag == T_SUBRANGE) { cnt = dies[i].has_count ? dies[i].count : dies[i].has_upper ? (uint64_t)dies[i].upper + 1 : 0; break; }
        return cnt * type_size(dies[t].type ? find_die(dies[t].type) : -1);
    }
    return dies[t].size;
}

struct sbuf { char *p; size_t n, k; };
static void sb(struct sbuf *b, const char *fmt, ...)
{
    va_list ap;
    if (b->k + 1 >= b->n) return;
    va_start(ap, fmt);
    vsnprintf(b->p + b->k, b->n - b->k, fmt, ap);
    va_end(ap);
    b->k += strlen(b->p + b->k);
}

static void fmt_value(int t, uint64_t addr, int isreg, uint64_t regval, struct sbuf *b, int depth);

static void fmt_cstring(uint64_t a, struct sbuf *b, int space)
{
    char s[80];
    int i;
    sb(b, space ? " \"" : "\"");
    for (i = 0; i < 64; i++) {
        if (mem_read(a + (uint64_t)i, &s[i], 1) < 0) { sb(b, "<unreadable>"); break; }
        if (!s[i]) break;
        if (s[i] == '"' || s[i] == '\\') sb(b, "\\%c", s[i]);
        else if (s[i] == '\n') sb(b, "\\n");
        else if ((unsigned char)s[i] < 32) sb(b, "\\%03o", (unsigned char)s[i]);
        else sb(b, "%c", s[i]);
    }
    sb(b, i == 64 ? "\"..." : "\"");
}

static void fmt_value(int t, uint64_t addr, int isreg, uint64_t regval, struct sbuf *b, int depth)
{
    unsigned char raw[16];
    int st = strip_type(t), i;
    uint64_t sz;
    if (st < 0) { sb(b, "(void)"); return; }
    sz = type_size(st);
    if (dies[st].tag == T_BASE || dies[st].tag == T_PTR || dies[st].tag == T_ENUM || dies[st].tag == T_REF) {
        if (sz > 16 || !sz) { sb(b, "?"); return; }
        memset(raw, 0, sizeof(raw));
        if (isreg) memcpy(raw, &regval, sz > 8 ? 8 : sz);
        else if (mem_read(addr, raw, sz) < 0) { sb(b, "<unreadable 0x%llx>", (unsigned long long)addr); return; }
        if (dies[st].tag == T_PTR || dies[st].tag == T_REF) {
            uint64_t p;
            int pt = strip_type(dies[st].type ? find_die(dies[st].type) : -1);
            memcpy(&p, raw, 8);
            sb(b, "0x%llx", (unsigned long long)p);
            if (p && pt >= 0 && dies[pt].tag == T_BASE && dies[pt].size == 1) fmt_cstring(p, b, 1);
            return;
        }
        if (dies[st].tag == T_ENUM) {
            int64_t v = 0;
            memcpy(&v, raw, sz > 8 ? 8 : sz);
            if (sz == 4) v = (int32_t)v;
            for (i = st + 1; i < ndies && dies[i].parent == st; i++)
                if (dies[i].tag == T_ENUMERATOR && dies[i].has_cval && dies[i].cval == v) { sb(b, "%s", dies[i].name); return; }
            sb(b, "%lld", (long long)v);
            return;
        }
        switch (dies[st].enc) {
        case 0x04:                                       /* float */
            if (sz == 4) { float f; memcpy(&f, raw, 4); sb(b, "%g", (double)f); }
            else if (sz == 8) { double f; memcpy(&f, raw, 8); sb(b, "%g", f); }
            else { long double f; memcpy(&f, raw, sizeof(f) < 16 ? sizeof(f) : 16); sb(b, "%g", (double)f); }   /* long double */
            return;
        case 0x02: sb(b, raw[0] ? "true" : "false"); return;          /* boolean */
        case 0x06: case 0x08: {                                        /* signed char / unsigned char */
            unsigned c = raw[0];
            if (sz == 1) {
                sb(b, "%d", dies[st].enc == 0x06 ? (int)(signed char)c : (int)c);
                if (c >= 32 && c < 127) sb(b, " '%c'", c); else if (c == '\n') sb(b, " '\\n'"); else if (!c) sb(b, " '\\0'");
                return;
            }
        }
        /* fall through */
        default: {
            int sgn = dies[st].enc == 0x05 || dies[st].enc == 0x06 || dies[st].enc == 0x0d;
            uint64_t u = 0;
            memcpy(&u, raw, sz > 8 ? 8 : sz);
            if (sgn && sz < 8 && (u >> (sz * 8 - 1)) & 1) u |= ~0ULL << (sz * 8);
            if (sgn) sb(b, "%lld", (long long)u); else sb(b, "%llu", (unsigned long long)u);
            return;
        }
        }
    }
    if (isreg) { sb(b, "<in a register>"); return; }
    if (depth > 3) { sb(b, "{...}"); return; }
    if (dies[st].tag == T_STRUCT || dies[st].tag == T_UNION || dies[st].tag == T_CLASS) {
        int first = 1;
        sb(b, "{");
        for (i = st + 1; i < ndies && b->k + 8 < b->n; i++) {
            if (dies[i].parent != st) { if (dies[i].off > dies[st].off && dies[i].parent < st) break; continue; }
            if (dies[i].tag != T_MEMBER) continue;
            sb(b, first ? "%s = " : ", %s = ", dies[i].name ? dies[i].name : "?");
            first = 0;
            fmt_value(dies[i].type ? find_die(dies[i].type) : -1, addr + (uint64_t)dies[i].member_off, 0, 0, b, depth + 1);
        }
        sb(b, "}");
        return;
    }
    if (dies[st].tag == T_ARRAY) {
        int et = dies[st].type ? find_die(dies[st].type) : -1, set = strip_type(et);
        uint64_t es = type_size(et), cnt = es ? sz / es : 0, k;
        if (set >= 0 && dies[set].tag == T_BASE && es == 1) {         /* char[] = লেখা */
            fmt_cstring(addr, b, 0);
            return;
        }
        sb(b, "{");
        for (k = 0; k < cnt && k < 32 && b->k + 8 < b->n; k++) {
            if (k) sb(b, ", ");
            fmt_value(et, addr + k * es, 0, 0, b, depth + 1);
        }
        if (cnt > 32) sb(b, ", ...");
        sb(b, "}");
        return;
    }
    sb(b, "?");
}

/* স্কোপে থাকা ভেরিয়েবল: ফাংশনের প্যারামিটার আর লোকাল (lexical block pc-তে থাকলে), তারপর গ্লোবাল */
struct var { int die; const struct func *fn; };

static int in_block(int blk, uint64_t pc)
{
    for (; blk >= 0; blk = dies[blk].parent) {
        if (dies[blk].tag == T_SUB) return 1;
        if (dies[blk].tag == T_BLOCK && dies[blk].has_low && dies[blk].high && (pc < dies[blk].low || pc >= dies[blk].high)) return 0;
    }
    return 1;
}

static int scope_vars(const struct func *fn, uint64_t pc, int which, int *out_ids, int max)
{
    int i, n = 0;
    if (!fn) return 0;
    for (i = fn->die + 1; i < ndies && n < max; i++) {
        int p = dies[i].parent, inside = 0;
        while (p >= 0) { if (p == fn->die) { inside = 1; break; } if (p < fn->die) break; p = dies[p].parent; }
        if (!inside) { if (dies[i].off > dies[fn->die].off && dies[i].parent <= dies[fn->die].parent) break; continue; }
        if ((which == 1 && dies[i].tag != T_PARAM) || (which == 2 && dies[i].tag != T_VAR)) continue;
        if (dies[i].tag != T_PARAM && dies[i].tag != T_VAR) continue;
        if (!dies[i].name || !dies[i].loc) continue;
        if (!in_block(dies[i].parent, pc)) continue;
        out_ids[n++] = i;
    }
    return n;
}

static int find_var(const char *name, const struct func *fn, uint64_t pc)
{
    int ids[512], n, i, best = -1;
    n = scope_vars(fn, pc, 0, ids, 512);
    for (i = 0; i < n; i++) if (!strcmp(dies[ids[i]].name, name)) best = ids[i];   /* ভেতরের block শেষে আসে */
    if (best >= 0) return best;
    for (i = 0; i < ndies; i++)
        if (dies[i].tag == T_VAR && dies[i].name && !strcmp(dies[i].name, name) && dies[i].loc &&
            dies[i].parent >= 0 && dies[dies[i].parent].tag == T_CU) return i;
    return -1;
}

static void show_var(int id, const struct func *fn, const struct frame *fr, const char *label)
{
    char tn[200], val[2048], e[2200];
    struct sbuf b;
    uint64_t a = 0;
    int k, t = dies[id].type ? find_die(dies[id].type) : -1;
    b.p = val;
    b.n = sizeof(val);
    b.k = 0;
    val[0] = '\0';
    type_name(t, tn, sizeof(tn));
    loc_bias = cus[dies[id].cu].bias;                    /* ৩৮প */
    k = eval_loc(dies[id].loc, dies[id].loclen, fn, fr, &a);
    if (!k) sb(&b, "<optimized out>");
    else fmt_value(t, a, k == 2, a, &b, 0);
    if (mi) {
        mi_str(val, e, sizeof(e));
        out("@var\tkind=%s\tname=%s\ttype=%s\tvalue=%s\n", label, dies[id].name, tn, e);
    } else out("%s = %s\n", dies[id].name, val);
}

/* print: নাম, তারপর .সদস্য, ->সদস্য, [সংখ্যা]; সামনে * থাকলে dereference */
static void print_expr(const char *ex, const struct func *fn, const struct frame *fr)
{
    char name[128], tn[200], val[2048], e[2200];
    struct sbuf b;
    int deref = 0, id, t, k, isreg;
    size_t i = 0;
    uint64_t a = 0;
    const char *p = ex;
    while (*p == ' ') p++;
    while (*p == '*') { deref++; p++; }
    while (isalnum((unsigned char)p[i]) || p[i] == '_') i++;
    if (!i || i >= sizeof(name)) { err_msg("Cannot read \"%s\"", ex); return; }
    memcpy(name, p, i);
    name[i] = '\0';
    p += i;
    id = find_var(name, fn, fr->pc);
    if (id < 0) { err_msg("No variable \"%s\" here", name); return; }
    t = dies[id].type ? find_die(dies[id].type) : -1;
    loc_bias = cus[dies[id].cu].bias;                    /* ৩৮প */
    k = eval_loc(dies[id].loc, dies[id].loclen, fn, fr, &a);
    if (!k) { err_msg("%s is optimized out", name); return; }
    isreg = k == 2;
    while (*p) {
        int st = strip_type(t);
        if (*p == ' ') { p++; continue; }
        if (*p == '[') {
            long idx = strtol(p + 1, (char **)&p, 0);
            int et;
            if (*p == ']') p++;
            if (st >= 0 && dies[st].tag == T_ARRAY) {
                et = dies[st].type ? find_die(dies[st].type) : -1;
            } else if (st >= 0 && dies[st].tag == T_PTR) {
                uint64_t pv = isreg ? a : 0;
                if (!isreg && mem_read(a, &pv, 8) < 0) { err_msg("Cannot read %s", name); return; }
                a = pv;
                isreg = 0;
                et = dies[st].type ? find_die(dies[st].type) : -1;
            } else { err_msg("[] needs an array or a pointer"); return; }
            if (isreg) { err_msg("The array is in a register"); return; }
            a += (uint64_t)idx * type_size(et);
            t = et;
            continue;
        }
        if (*p == '.' || (p[0] == '-' && p[1] == '>')) {
            char mem[128];
            size_t j = 0;
            int m, found = -1;
            if (*p == '-') {
                uint64_t pv = isreg ? a : 0;
                if (st < 0 || dies[st].tag != T_PTR) { err_msg("-> needs a pointer"); return; }
                if (!isreg && mem_read(a, &pv, 8) < 0) { err_msg("Cannot read %s", name); return; }
                a = pv;
                isreg = 0;
                t = dies[st].type ? find_die(dies[st].type) : -1;
                st = strip_type(t);
                p += 2;
            } else p++;
            while (isalnum((unsigned char)p[j]) || p[j] == '_') j++;
            if (!j || j >= sizeof(mem)) { err_msg("Member name missing"); return; }
            memcpy(mem, p, j);
            mem[j] = '\0';
            p += j;
            if (st < 0 || (dies[st].tag != T_STRUCT && dies[st].tag != T_UNION && dies[st].tag != T_CLASS)) { err_msg("Not a struct"); return; }
            for (m = st + 1; m < ndies; m++) {
                if (dies[m].parent != st) { if (dies[m].parent < st) break; continue; }
                if (dies[m].tag == T_MEMBER && dies[m].name && !strcmp(dies[m].name, mem)) { found = m; break; }
            }
            if (found < 0) { err_msg("No member \"%s\"", mem); return; }
            if (isreg) { err_msg("The struct is in a register"); return; }
            a += (uint64_t)dies[found].member_off;
            t = dies[found].type ? find_die(dies[found].type) : -1;
            continue;
        }
        err_msg("Cannot read \"%s\"", p);
        return;
    }
    while (deref--) {
        int st = strip_type(t);
        uint64_t pv = isreg ? a : 0;
        if (st < 0 || dies[st].tag != T_PTR) { err_msg("* needs a pointer"); return; }
        if (!isreg && mem_read(a, &pv, 8) < 0) { err_msg("Cannot read the pointer"); return; }
        a = pv;
        isreg = 0;
        t = dies[st].type ? find_die(dies[st].type) : -1;
    }
    b.p = val;
    b.n = sizeof(val);
    b.k = 0;
    val[0] = '\0';
    fmt_value(t, a, isreg, a, &b, 0);
    type_name(t, tn, sizeof(tn));
    if (mi) { mi_str(val, e, sizeof(e)); out("@value\texpr=%s\ttype=%s\tvalue=%s\n", ex, tn, e); }
    else out("%s = (%s) %s\n", ex, tn, val);
}

/* ====================================================================
 * কমান্ড
 * ==================================================================== */

static void list_src(const char *file, int center)
{
    FILE *f = fopen(file, "r");
    char line[512];
    int n = 0, from = center - 5 < 1 ? 1 : center - 5;
    if (!f) { err_msg("Cannot open %s", file); return; }
    while (fgets(line, sizeof(line), f)) {
        if (++n < from) continue;
        if (n > from + 9) break;
        out("%s%d\t%s", n == center ? ">" : " ", n, line);
        if (!strchr(line, '\n')) out("\n");
    }
    fclose(f);
}

static void help(void)
{
    out("rozdbg " RD_VERSION " - commands (short forms in brackets)\n"
        "  run [args]              (r) start the program (again)\n"
        "  break WHERE             (b) stop at a place: main, file.c:42, 42, *0x401234\n"
        "  tbreak WHERE            stop there once\n"
        "  delete [N]              (d) remove breakpoint N, or all\n"
        "  info breakpoints        (i b) list them\n"
        "  continue                (c) go on to the next breakpoint\n"
        "  next                    (n) next line, over function calls\n"
        "  step                    (s) next line, into function calls\n"
        "  finish                  (fin) run until this function returns\n"
        "  bt                      call stack (where)\n"
        "  frame N / up / down     look at another function of the stack\n"
        "  print EXPR              (p) x, p.x, ptr->next, arr[3], *ptr\n"
        "  locals / args           all local variables / the arguments\n"
        "  info registers          (i r) the CPU registers\n"
        "  info sharedlibrary      (i shared) the shared libraries (.so) and where they are\n"
        "  list [N]                (l) the source around the current line (or line N)\n"
        "  kill                    end the program\n"
        "  quit                    (q) leave rozdbg (also Ctrl+D on an empty line)\n"
        "Up/Down arrows bring back earlier commands.\n"
        "Build with debug info and without optimizing: tcc -g x.c   or   gcc -g -O0 x.c\n");
}

/* ধাপ ৩৮ধ (rozdbg 1.1): rozOS-এর টার্মিনাল নিজে টাইপ করা অক্ষর দেখায় না (line discipline নেই —
 * shell নিজেই দেখায়)। তাই টার্মিনালে (MI নয়) shell-এর মতো নিজের ছোট লাইন-এডিটর: অক্ষর দেখানো,
 * Backspace, Ctrl+U (সব মোছা), ↑/↓ = আগের কমান্ড, Ctrl+D (ফাঁকা লাইনে) = বের হওয়া। */
#define HIST_MAX 32
static char hist[HIST_MAX][256];
static int nhist;

static void echo_str(const char *s, size_t n)
{
    while (n > 0) {
        ssize_t w = write(1, s, n);
        if (w <= 0) return;
        s += w;
        n -= (size_t)w;
    }
}

static void erase_line(size_t n)
{
    while (n--) echo_str("\b \b", 3);
}

/* ফেরত 1 = একটা লাইন, 0 = শেষ (EOF বা Ctrl+D) */
static int read_command_edit(char *buf, size_t size)
{
    size_t n = 0;
    int hpos = nhist;
    fflush(stdout);
    for (;;) {
        unsigned char c;
        ssize_t r = read(0, &c, 1);
        if (r <= 0) {
            if (r < 0 && errno == EINTR) continue;
            buf[n] = '\0';
            return n > 0;
        }
        if (c == '\r' || c == '\n') {
            echo_str("\n", 1);
            buf[n] = '\0';
            if (n && (!nhist || strcmp(hist[(nhist - 1) % HIST_MAX], buf))) {
                snprintf(hist[nhist % HIST_MAX], sizeof(hist[0]), "%s", buf);
                nhist++;
            }
            return 1;
        }
        if (c == 4) {                               /* Ctrl+D */
            if (!n) { echo_str("quit\n", 5); return 0; }
            continue;
        }
        if (c == 0x7f || c == 8) {                  /* Backspace */
            if (n) { n--; erase_line(1); }
            continue;
        }
        if (c == 0x15) {                            /* Ctrl+U */
            erase_line(n);
            n = 0;
            continue;
        }
        if (c == 0x1b) {                            /* ESC [ A/B (তীর), বাকি সব উপেক্ষা */
            unsigned char s[8];
            int k = 0;
            while (k < 7 && read(0, &s[k], 1) == 1) {
                if ((s[k] >= 'A' && s[k] <= 'Z') || (s[k] >= 'a' && s[k] <= 'z') || s[k] == '~') { k++; break; }
                k++;
            }
            if (k >= 2 && s[0] == '[' && (s[k - 1] == 'A' || s[k - 1] == 'B')) {
                int oldest = nhist > HIST_MAX ? nhist - HIST_MAX : 0;
                if (s[k - 1] == 'A' && hpos > oldest) hpos--;
                else if (s[k - 1] == 'B' && hpos < nhist) hpos++;
                else continue;
                erase_line(n);
                if (hpos < nhist) snprintf(buf, size, "%s", hist[hpos % HIST_MAX]);
                else buf[0] = '\0';
                n = strlen(buf);
                echo_str(buf, n);
            }
            continue;
        }
        if (c >= 32 && n + 1 < size) {
            buf[n++] = (char)c;
            echo_str((const char *)&c, 1);
        }
    }
}

/* ধাপ ৩৮প (rozdbg 1.2): টার্মিনাল এখন নিজেও লেখা দেখায় — কমান্ড লেখার সময় সেটা বন্ধ (নিজের এডিটর),
 * তারপর আগের অবস্থা: প্রোগ্রাম চলার সময় তার scanf/fgets লেখা দেখায় */
static int read_command(char *buf, size_t size)
{
    struct termios o, t;
    int have, r;
    if (mi || !isatty(0)) return fgets(buf, (int)size, stdin) != NULL;
    have = tcgetattr(0, &o) == 0;
    if (have) {
        t = o;
        t.c_lflag &= ~(tcflag_t)(ICANON | ECHO);
        tcsetattr(0, TCSANOW, &t);
    }
    r = read_command_edit(buf, size);
    if (have) tcsetattr(0, TCSANOW, &o);
    return r;
}

static int need_alive(void)
{
    if (!alive) { err_msg("The program is not running (type run)"); return 0; }
    return 1;
}

static int cmd_is(const char *c, const char *full, const char *shortf)
{
    return !strcmp(c, full) || (shortf && !strcmp(c, shortf));
}

static void command(char *line)
{
    char *cmd, *arg;
    struct frame fr[64];
    int nf;
    while (*line == ' ' || *line == '\t') line++;
    line[strcspn(line, "\r\n")] = '\0';
    if (!line[0]) return;
    cmd = line;
    arg = line + strcspn(line, " \t");
    if (*arg) { *arg++ = '\0'; while (*arg == ' ') arg++; }
    if (cmd_is(cmd, "help", "h")) { help(); return; }
    if (cmd_is(cmd, "quit", "q")) { kill_prog(); exit(0); }
    if (cmd_is(cmd, "run", "r")) {
        if (alive) kill_prog();
        if (*arg) {                                     /* নতুন আর্গুমেন্ট */
            char *s = strdup(arg), *tok;
            prog_nargs = 1;
            prog_args = (char **)realloc(prog_args, 2 * sizeof(char *));
            for (tok = strtok(s, " \t"); tok; tok = strtok(NULL, " \t")) {
                prog_args = (char **)realloc(prog_args, (size_t)(prog_nargs + 2) * sizeof(char *));
                prog_args[prog_nargs++] = tok;
            }
            prog_args[prog_nargs] = NULL;
        }
        if (start_prog() < 0) return;
        if (mi) out("@running\n");
        report(cont());
        return;
    }
    if (cmd_is(cmd, "break", "b") || cmd_is(cmd, "tbreak", NULL)) {
        if (!*arg) { err_msg("break WHERE - e.g. break main, break 12, break file.c:12"); return; }
        add_bp(arg, cmd[0] == 't');
        if (cmd[0] == 't' && nbps && bps[nbps - 1].temp == 1) { bps[nbps - 1].id = next_bp_id++; bps[nbps - 1].temp = 2; }
        return;
    }
    if (cmd_is(cmd, "delete", "d")) {
        int i, j = 0, id = *arg ? atoi(arg) : 0;
        for (i = 0; i < nbps; i++) if ((id && bps[i].id != id) || bps[i].temp == 3) bps[j++] = bps[i];   /* ৩৮প: ভেতরেরটা থাকে */
        if (id && j == nbps) { err_msg("No breakpoint %d", id); return; }
        nbps = j;
        if (mi) out("@ok\n");
        return;
    }
    if ((cmd_is(cmd, "info", "i") && (!strcmp(arg, "breakpoints") || !strcmp(arg, "b"))) ) {
        int i, shown = 0;
        for (i = 0; i < nbps; i++) {
            const struct lrow *r = row_at(bps[i].addr);
            if (bps[i].temp == 3) continue;              /* ৩৮প: লাইব্রেরি দেখার ভেতরের breakpoint */
            shown++;
            if (mi) out("@bp\tid=%d\taddr=0x%llx\tfile=%s\tline=%d\thits=%d\n", bps[i].id, (unsigned long long)bps[i].addr,
                        r ? files[r->file] : "", r ? r->line : 0, bps[i].hits);
            else out("%d\t0x%llx  %s%s  (hit %d times)\n", bps[i].id, (unsigned long long)bps[i].addr, bps[i].where,
                     bps[i].temp ? " [once]" : "", bps[i].hits);
        }
        if (!shown && !mi) out("No breakpoints.\n");
        if (mi) out("@ok\n");
        return;
    }
    if (cmd_is(cmd, "info", "i") && (!strcmp(arg, "sharedlibrary") || !strcmp(arg, "shared"))) {   /* ধাপ ৩৮প */
        int i;
        if (nmods <= 1 && !mi) out("No shared libraries loaded (a static program, or it is not running yet).\n");
        for (i = 1; i < nmods; i++) {
            if (mi) out("@library\tpath=%s\taddr=0x%llx\tlines=%d\n", mods[i].path, (unsigned long long)mods[i].bias, mods[i].lines);
            else out("0x%012llx  %s  %s\n", (unsigned long long)mods[i].bias, mods[i].path,
                     mods[i].lines ? "(debug information)" : "(no debug information - names only)");
        }
        if (mi) out("@ok\n");
        return;
    }
    if (cmd_is(cmd, "info", "i") && (!strcmp(arg, "registers") || !strcmp(arg, "r"))) {
        if (!need_alive()) return;
        get_regs();
        out("rip 0x%llx  rsp 0x%llx  rbp 0x%llx\nrax 0x%llx  rbx 0x%llx  rcx 0x%llx  rdx 0x%llx\n"
            "rsi 0x%llx  rdi 0x%llx  r8 0x%llx  r9 0x%llx\nr10 0x%llx  r11 0x%llx  r12 0x%llx  r13 0x%llx\n"
            "r14 0x%llx  r15 0x%llx  eflags 0x%llx\n",
            regs.rip, regs.rsp, regs.rbp, regs.rax, regs.rbx, regs.rcx, regs.rdx, regs.rsi, regs.rdi, regs.r8,
            regs.r9, regs.r10, regs.r11, regs.r12, regs.r13, regs.r14, regs.r15, regs.eflags);
        return;
    }
    if (cmd_is(cmd, "continue", "c")) { if (need_alive()) report(cont()); return; }
    if (cmd_is(cmd, "next", "n")) { if (need_alive()) report(do_step(1)); return; }
    if (cmd_is(cmd, "step", "s")) { if (need_alive()) report(do_step(0)); return; }
    if (cmd_is(cmd, "finish", "fin")) { if (need_alive()) report(do_finish()); return; }
    if (cmd_is(cmd, "kill", "k")) { kill_prog(); if (mi) out("@exited\tcode=-1\n"); else out("[Program killed]\n"); return; }
    if (cmd_is(cmd, "bt", "where") || cmd_is(cmd, "backtrace", NULL)) {
        int i;
        if (!need_alive()) return;
        nf = frames(fr, 64);
        for (i = 0; i < nf; i++) {
            char d[300];
            const struct lrow *r = row_at(i ? fr[i].pc - 1 : fr[i].pc);
            const struct func *f = func_at(fr[i].pc);
            describe(i ? fr[i].pc - 1 : fr[i].pc, d, sizeof(d));
            if (mi) out("@frame\tn=%d\taddr=0x%llx\tfunc=%s\tfile=%s\tline=%d\n", i, (unsigned long long)fr[i].pc,
                        f ? f->name : "?", r ? files[r->file] : "", r ? r->line : 0);
            else out("%s#%d  %s\n", i == frame_sel ? ">" : " ", i, d);
        }
        if (mi) out("@ok\n");
        return;
    }
    if (cmd_is(cmd, "frame", "f") || cmd_is(cmd, "up", NULL) || cmd_is(cmd, "down", NULL)) {
        char d[300];
        if (!need_alive()) return;
        nf = frames(fr, 64);
        if (cmd[0] == 'u') frame_sel++;
        else if (cmd[0] == 'd') frame_sel--;
        else if (*arg) frame_sel = atoi(arg);
        if (frame_sel < 0) frame_sel = 0;
        if (frame_sel >= nf) frame_sel = nf - 1;
        describe(frame_sel ? fr[frame_sel].pc - 1 : fr[frame_sel].pc, d, sizeof(d));
        if (mi) out("@ok\tframe=%d\n", frame_sel);
        else out("#%d  %s\n", frame_sel, d);
        return;
    }
    if (cmd_is(cmd, "print", "p") || cmd_is(cmd, "locals", NULL) || cmd_is(cmd, "args", NULL) ||
        (cmd_is(cmd, "info", "i") && (!strcmp(arg, "locals") || !strcmp(arg, "args")))) {
        const struct func *fn;
        struct frame *cf;
        int ids[512], n, i, which;
        if (!need_alive()) return;
        nf = frames(fr, 64);
        if (frame_sel >= nf) frame_sel = 0;
        cf = &fr[frame_sel];
        fn = func_at(frame_sel ? cf->pc - 1 : cf->pc);
        if (cmd[0] == 'p') {
            if (!*arg) { err_msg("print WHAT - e.g. print x"); return; }
            print_expr(arg, fn, cf);
            return;
        }
        which = (cmd[0] == 'a' || !strcmp(arg, "args")) ? 1 : 0;
        if (!fn) { err_msg("No debug information here"); return; }
        n = scope_vars(fn, frame_sel ? cf->pc - 1 : cf->pc, which, ids, 512);
        if (!n && !mi) out(which ? "No arguments.\n" : "No local variables.\n");
        for (i = 0; i < n; i++) show_var(ids[i], fn, cf, dies[ids[i]].tag == T_PARAM ? "arg" : "local");
        if (mi) out("@ok\n");
        return;
    }
    if (cmd_is(cmd, "list", "l")) {
        const struct lrow *r = NULL;
        if (alive) { get_regs(); r = row_at(regs.rip); }
        if (!r) { const struct func *m = func_named("main"); if (m) r = row_at(m->low); }
        if (!r) { err_msg("No source known"); return; }
        list_src(files[r->file], *arg ? atoi(arg) : r->line);
        return;
    }
    err_msg("Unknown command \"%s\" - type help", cmd);
}

int main(int argc, char **argv)
{
    char line[1024];
    int i = 1, r;
    for (;;) {
        if (argc > i && !strcmp(argv[i], "--mi")) { mi = 1; i++; continue; }
        if (argc > i + 1 && !strcmp(argv[i], "--io")) {
            char *c;
            io_in = (int)strtol(argv[i + 1], &c, 10);
            io_out = *c == ',' ? (int)strtol(c + 1, NULL, 10) : -1;
            i += 2;
            continue;
        }
        break;
    }
    if (argc > i && (!strcmp(argv[i], "--version"))) { printf("rozdbg " RD_VERSION "\n"); return 0; }
    if (argc <= i || !strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
        printf("usage: rozdbg [--mi] [--io IN,OUT] PROGRAM [ARGS...]\n"
               "Build the program with -g first: tcc -g prog.c -o prog\n"
               "Then: break main, run, next, step, print x, bt, continue, quit (help lists all)\n");
        return argc <= i ? 2 : 0;
    }
    snprintf(prog_path, sizeof(prog_path), "%s", argv[i]);
    if (!strchr(prog_path, '/') && access(prog_path, X_OK) == 0) snprintf(prog_path, sizeof(prog_path), "./%s", argv[i]);
    prog_nargs = argc - i;
    prog_args = (char **)calloc((size_t)prog_nargs + 1, sizeof(char *));
    for (r = 0; r < prog_nargs; r++) prog_args[r] = argv[i + r];
    r = load_module(prog_path, 0);                   /* ৩৮প: module ০ = প্রোগ্রাম নিজে */
    note_prog_module();                              /* ৪০ভ-২: PIE হলে run-এ আসল bias */
    if (r == -1) { fprintf(stderr, "rozdbg: cannot read %s\n", prog_path); return 1; }
    if (r == -2) { fprintf(stderr, "rozdbg: %s is not an x86-64 program\n", prog_path); return 1; }
    signal(SIGINT, SIG_IGN);                         /* Ctrl+C প্রোগ্রামকে থামায়, rozdbg-কে নয় */
    if (mi) out("@ready\tversion=" RD_VERSION "\tfunctions=%d\tlines=%d\n", nfuncs, nrows);
    else {
        out("rozdbg " RD_VERSION " - %s: ", prog_path);
        if (!nrows) out("no debug information (build it with -g), only function names\n");
        else out("%d functions with line information. Type help (quit or Ctrl+D to leave).\n", nfuncs);
    }
    for (;;) {
        if (!mi) out("(rozdbg) ");
        if (!read_command(line, sizeof(line))) break;   /* ৩৮ধ: টার্মিনালে লেখা দেখা যায় */
        command(line);
    }
    kill_prog();
    return 0;
}
