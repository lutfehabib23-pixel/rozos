/* hwinfo - Hardware Information for rozOS
 * Author: Abu Hurairah
 * rozOS integration (built-in from rozOS 0.38.12, kernel data: SMBIOS, EDID,
 * PCI subsystem IDs, drive rotation, USB root ports): rozOS project
 *
 * Shows which hardware is in this computer: processor, motherboard, memory,
 * graphics, storage, displays, peripherals, ports, network, Bluetooth, audio.
 * It identifies hardware; it does not monitor it (no usage, temperatures, fans).
 *
 * Part of rozOS: /usr/bin/hwinfo, Start > System > Hardware Information.
 * This source is in /usr/src/gfx/hwinfo.c, as an example for programs that read
 * the hardware; it can be built again inside rozOS:
 *   build   tcc hwinfo.c -lrozui -lrozgfx -lm -o hwinfo
 *   run     hwinfo              the window
 *           hwinfo --text       the same information as text in the terminal
 *           hwinfo -T           self-test of the parsers (made-up data)
 *
 * The names of PCI and USB devices come from two public lists, pci.ids and
 * usb.ids, in /usr/share/hwinfo (their licence: /usr/share/hwinfo/LICENSES.txt).
 * Copies in the folder you start hwinfo from are used first. Without them
 * hwinfo still works and shows ID numbers.
 *
 * Where the values come from (all read-only):
 *   CPUID                     the processor
 *   /dev/smbios               the firmware's SMBIOS table: motherboard, BIOS,
 *                             memory modules, processor socket, ports
 *   /dev/edid                 the monitor's EDID: maker, model, size, native mode
 *   rozos_kcmd("lspci")       PCI devices with their subsystem (card brand)
 *   rozos_kcmd("usbports")    every USB root port, in use or free
 *   rozos_diskctl             drives, with SSD or hard disk when the drive says
 *   rozos_usb_list, rozos_netinfo, /dev/fb0, the start-up log, `bt`
 *
 * Rules this program follows:
 *   - It only reads. It changes no setting, disk, driver or file.
 *   - A value is shown only when rozOS or the hardware reported it. Otherwise
 *     it says "Unknown" (we asked, no usable answer) or "Not available"
 *     (rozOS gives programs no way to ask), with the reason.
 *   - Serial numbers are never read into the window (the SMBIOS and EDID
 *     serial fields are skipped); hardware addresses are shown but left out
 *     of the copied report.
 *
 * Needs rozOS 0.38.12 or newer (older ones lack the kernel data above; the
 * values then show as Unknown).
 *
 * Parts of this file: text helpers / the model / ID lists / reading the
 * system / one scanner per category / text report / self-test / the window. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <fcntl.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/ioctl.h>
#include <sys/sysinfo.h>
#include <sys/fb.h>
#include <rozos.h>
#include <rozgfx.h>
#include <rozui.h>
#include <rozglyph.h>
#include <math.h>

#define HW_VERSION "1.1.1"
#define HW_AUTHOR  "Abu Hurairah"

/* ====================================================================
 * Text helpers
 * ==================================================================== */

/* Copy, keeping only printable text: control characters become spaces, bytes
 * that are not valid UTF-8 become '?', spaces at both ends go. */
static void clean_copy(char *out, size_t n, const char *in)
{
    size_t k = 0;
    const unsigned char *p = (const unsigned char *)in;
    if (!n) return;
    while (*p == ' ' || *p == '\t') p++;
    while (*p) {
        int len = *p < 0x80 ? 1 : (*p >= 0xC2 && *p < 0xE0) ? 2 : (*p >= 0xE0 && *p < 0xF0) ? 3 :
                  (*p >= 0xF0 && *p < 0xF5) ? 4 : 0, i;
        for (i = 1; i < len; i++) if ((p[i] & 0xC0) != 0x80) { len = 0; break; }
        if (k + (len ? len : 1) >= n) break;
        if (len == 0) { out[k++] = '?'; p++; }
        else if (len == 1) { out[k++] = (*p < 32 || *p == 127) ? ' ' : (char)*p; p++; }
        else { for (i = 0; i < len; i++) out[k++] = (char)*p++; }
    }
    while (k && out[k - 1] == ' ') k--;
    out[k] = '\0';
}

/* Next line of a text block (without the newline); returns 0 at the end. */
static int next_line(const char **p, char *line, size_t n)
{
    size_t k = 0;
    if (!*p || !**p) return 0;
    while (**p && **p != '\n') {
        if (k + 1 < n && **p != '\r') line[k++] = **p;
        (*p)++;
    }
    if (**p == '\n') (*p)++;
    line[k] = '\0';
    return 1;
}

static int has(const char *s, const char *word) { return strcasestr(s, word) != NULL; }

static int starts(const char *s, const char *prefix) { return strncasecmp(s, prefix, strlen(prefix)) == 0; }

static int hex_n(const char *s, int digits, unsigned *out)
{
    unsigned v = 0;
    int i;
    for (i = 0; i < digits; i++) {
        int c = (unsigned char)s[i];
        if (!isxdigit(c)) return 0;
        v = v * 16 + (unsigned)(isdigit(c) ? c - '0' : tolower(c) - 'a' + 10);
    }
    *out = v;
    return 1;
}

/* Drive sizes: decimal as printed on the box, and binary as programs show it. */
static unsigned w16(const unsigned char *p) { return (unsigned)p[0] | (unsigned)p[1] << 8; }
static unsigned long w32(const unsigned char *p) { return (unsigned long)w16(p) | (unsigned long)w16(p + 2) << 16; }

static void size_text(char *out, size_t n, unsigned long long bytes)
{
    double gb = (double)bytes / 1e9, gib = (double)bytes / (double)(1ULL << 30);
    if (gb >= 1000) snprintf(out, n, "%.2f TB (%.1f GiB)", gb / 1000, gib);
    else if (gb >= 10) snprintf(out, n, "%.0f GB (%.1f GiB)", gb, gib);
    else if (gb >= 1) snprintf(out, n, "%.1f GB (%.1f GiB)", gb, gib);
    else snprintf(out, n, "%.0f MB (%.0f MiB)", (double)bytes / 1e6, (double)bytes / (double)(1 << 20));
}

/* ====================================================================
 * The model: categories -> devices -> fields
 * ==================================================================== */

enum { C_CPU, C_BOARD, C_RAM, C_GPU, C_STORAGE, C_DISPLAY, C_PERIPH, C_PORTS, C_NET, C_BT, C_AUDIO, C_COUNT };

static const char *const cat_name[C_COUNT] = {
    "Processor", "Motherboard", "Memory", "Graphics", "Storage", "Displays",
    "Peripherals", "Ports", "Network", "Bluetooth", "Audio"
};
static const char *const cat_none[C_COUNT] = {
    "No processor information", "No motherboard information", "No memory information",
    "No graphics adapter found", "No drive found", "No display found", "No peripheral found",
    "No port information", "No network adapter found", "No Bluetooth adapter found", "No audio device found"
};

enum { V_OK, V_UNKNOWN, V_NA };
#define MAX_FIELDS 22

struct field {
    char label[32];
    char value[200];
    char note[200];           /* where the value came from, or why it is missing */
    unsigned char state;      /* V_OK, V_UNKNOWN, V_NA */
    unsigned char priv;       /* a hardware address: not in the copied report */
};
struct device {
    int cat;
    char title[128], sub[160];
    int nf;
    struct field f[MAX_FIELDS];
};
struct model {
    struct device *d;
    int n, cap;
    int have_pci_ids, have_usb_ids;
    int failed;               /* out of memory: the list may be incomplete */
};

static void model_free(struct model *m)
{
    if (!m) return;
    free(m->d);
    free(m);
}

static int dev_limit = 4096;            /* the self-test lowers it to act out a lack of memory */

#define LOW_MEMORY "Memory ran out during the scan, so some devices may be missing. Close other programs and scan again."

/* The pointer is valid until the next add_dev. */
static struct device *add_dev(struct model *m, int cat, const char *title)
{
    static struct device spare;         /* used only when memory runs out */
    struct device *d;
    if (m->n == m->cap || m->n >= dev_limit) {
        int cap = m->cap ? m->cap * 2 : 32;
        struct device *nd = m->n >= dev_limit ? NULL : (struct device *)realloc(m->d, (size_t)cap * sizeof(*nd));
        if (!nd) {
            m->failed = 1;
            memset(&spare, 0, sizeof(spare));
            return &spare;
        }
        m->d = nd;
        m->cap = cap;
    }
    d = &m->d[m->n++];
    memset(d, 0, sizeof(*d));
    d->cat = cat;
    clean_copy(d->title, sizeof(d->title), title);
    return d;
}

static struct field *put(struct device *d, const char *label, const char *value, int state, const char *note)
{
    static struct field spare;
    struct field *f = d->nf < MAX_FIELDS ? &d->f[d->nf++] : &spare;
    memset(f, 0, sizeof(*f));
    clean_copy(f->label, sizeof(f->label), label);
    clean_copy(f->value, sizeof(f->value), value);
    clean_copy(f->note, sizeof(f->note), note ? note : "");
    f->state = (unsigned char)state;
    return f;
}

/* A reported value; an empty one becomes "Unknown". */
static struct field *add_val(struct device *d, const char *label, const char *value, const char *source)
{
    char t[200];
    clean_copy(t, sizeof(t), value ? value : "");
    if (!t[0] || !strcmp(t, "?")) return put(d, label, "Unknown", V_UNKNOWN, "The device did not report it");
    return put(d, label, t, V_OK, source);
}
static struct field *add_unknown(struct device *d, const char *label, const char *why)
{
    return put(d, label, "Unknown", V_UNKNOWN, why);
}
static struct field *add_na(struct device *d, const char *label, const char *why)
{
    return put(d, label, "Not available", V_NA, why);
}

static int cat_count(const struct model *m, int cat)
{
    int i, n = 0;
    for (i = 0; i < m->n; i++) if (m->d[i].cat == cat) n++;
    return n;
}

static const struct field *find_field(const struct device *d, const char *label)
{
    int i;
    for (i = 0; i < d->nf; i++) if (!strcmp(d->f[i].label, label)) return &d->f[i];
    return NULL;
}

/* ====================================================================
 * ID lists (pci.ids, usb.ids)
 * ==================================================================== */

struct ids {
    char *text;
    long len;
    unsigned *vend;           /* offset + 1 of the line of each vendor; 0 = none */
};

static void ids_free(struct ids *db)
{
    free(db->text);
    free(db->vend);
    memset(db, 0, sizeof(*db));
}

/* Index a list already in memory (takes over text). */
static int ids_index(struct ids *db, char *text, long len)
{
    long i = 0;
    memset(db, 0, sizeof(*db));
    db->vend = (unsigned *)calloc(65536, sizeof(unsigned));
    if (!db->vend) { free(text); return 0; }
    db->text = text;
    db->len = len;
    while (i < len) {
        unsigned v;
        if (len - i > 6 && hex_n(text + i, 4, &v) && text[i + 4] == ' ' && text[i + 5] == ' ' && !db->vend[v])
            db->vend[v] = (unsigned)i + 1;
        while (i < len && text[i] != '\n') i++;
        i++;
    }
    return 1;
}

static int ids_load(struct ids *db, const char *name)
{
    static const char *const dirs[] = { "", "/usr/share/hwinfo/" };
    size_t i;
    memset(db, 0, sizeof(*db));
    for (i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        char path[128], *text;
        long len;
        FILE *f;
        snprintf(path, sizeof(path), "%s%s", dirs[i], name);
        f = fopen(path, "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END);
        len = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (len <= 0 || len > 16L * 1024 * 1024 || !(text = (char *)malloc((size_t)len + 1))) { fclose(f); continue; }
        len = (long)fread(text, 1, (size_t)len, f);
        fclose(f);
        text[len] = '\0';
        if (ids_index(db, text, len)) return 1;
    }
    return 0;
}

static void ids_copy_name(const char *p, char *out, size_t n)
{
    char t[256];
    size_t k = 0;
    while (*p == ' ') p++;
    while (*p && *p != '\n' && *p != '\r' && k + 1 < sizeof(t)) t[k++] = *p++;
    t[k] = '\0';
    clean_copy(out, n, t);
}

/* Names of a vendor and a device; "" when not in the list. */
static void ids_find(const struct ids *db, unsigned ven, unsigned dev, char *vname, size_t vn, char *dname, size_t dn)
{
    const char *p;
    vname[0] = dname[0] = '\0';
    if (!db->vend || ven > 0xFFFF || !db->vend[ven]) return;
    p = db->text + db->vend[ven] - 1;
    ids_copy_name(p + 4, vname, vn);
    for (;;) {
        unsigned v;
        while (*p && *p != '\n') p++;
        if (!*p) return;
        p++;
        if (*p == '#' || *p == '\n' || *p == '\r') continue;
        if (*p != '\t') return;                         /* the next vendor */
        if (p[1] == '\t') continue;                     /* a subsystem line */
        if (hex_n(p + 1, 4, &v) && v == dev) { ids_copy_name(p + 5, dname, dn); return; }
    }
}

/* Name of a subsystem ("\t\tSSSS DDDD  name" under the device); "" when not in the list. */
static void ids_find_sub(const struct ids *db, unsigned ven, unsigned dev, unsigned sv, unsigned sd, char *out, size_t n)
{
    const char *p;
    int in_dev = 0;
    out[0] = '\0';
    if (!db->vend || ven > 0xFFFF || !db->vend[ven]) return;
    p = db->text + db->vend[ven] - 1;
    for (;;) {
        unsigned a, b;
        while (*p && *p != '\n') p++;
        if (!*p) return;
        p++;
        if (*p == '#' || *p == '\n' || *p == '\r') continue;
        if (*p != '\t') return;
        if (p[1] != '\t') {                             /* a device line */
            if (in_dev) return;
            in_dev = hex_n(p + 1, 4, &a) && a == dev;
            continue;
        }
        if (in_dev && hex_n(p + 2, 4, &a) && p[6] == ' ' && hex_n(p + 7, 4, &b) && a == sv && b == sd) {
            ids_copy_name(p + 11, out, n);
            return;
        }
    }
}

/* Used only when pci.ids is missing. */
static const char *builtin_vendor(unsigned v)
{
    switch (v) {
    case 0x10DE: return "NVIDIA Corporation";
    case 0x1002: return "Advanced Micro Devices, Inc. [AMD/ATI]";
    case 0x1022: return "Advanced Micro Devices, Inc. [AMD]";
    case 0x8086: return "Intel Corporation";
    case 0x10EC: return "Realtek Semiconductor Co., Ltd.";
    default: return "";
    }
}

/* Everyday name of a chip maker, for headings. */
static void short_vendor(unsigned v, const char *full, char *out, size_t n)
{
    const char *s = v == 0x10DE ? "NVIDIA" : v == 0x1002 || v == 0x1022 ? "AMD" : v == 0x8086 ? "Intel" :
                    v == 0x10EC ? "Realtek" : full;
    snprintf(out, n, "%s", s);
}

/* ====================================================================
 * Reading the system. Everything the scanners use is collected here first,
 * so the self-test can run the same scanners on made-up data.
 * ==================================================================== */

typedef void (*cpuid_fn)(unsigned leaf, unsigned sub, unsigned r[4]);

struct raw {
    cpuid_fn cpuid;
    char *lspci;              /* rozos_kcmd("lspci"), NULL = refused */
    char *boot;               /* rozos_kcmd("bootlog") */
    char *usb;                /* rozos_usb_list */
    char *bt;                 /* `bt status` + `bt devices`, NULL = service not running */
    struct rozos_diskinfo *disks;
    int ndisks;               /* -1 = refused */
    struct rozos_netinfo net[8];
    int nnet;
    struct rozos_fb_info fb;
    int have_fb;
    unsigned long long ram_usable;
    unsigned ncpu;
    unsigned char *smbios;    /* /dev/smbios: 32 bytes entry point, then the table */
    long smbios_len;
    unsigned char edid[1024]; /* /dev/edid */
    int edid_len;
    char gpuinfo[1024];       /* /dev/gpuinfo (42aw): the NVIDIA card, read by the kernel */
    char *usbports;           /* rozos_kcmd("usbports") */
};

static void real_cpuid(unsigned leaf, unsigned sub, unsigned r[4])
{
    unsigned a, b, c, d;
    __asm__ __volatile__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(leaf), "c"(sub));
    r[0] = a; r[1] = b; r[2] = c; r[3] = d;
}

static char *read_kcmd(const char *cmd)
{
    size_t size = 128 * 1024;
    char *b = (char *)malloc(size);
    long n;
    if (!b) return NULL;
    n = rozos_kcmd(cmd, b, size - 1);
    if (n < 0) { free(b); return NULL; }
    b[n] = '\0';
    return b;
}

static int process_running(const char *name)
{
    size_t size = 64 * 1024;
    char *b = (char *)malloc(size), line[256];
    const char *p = b;
    int found = 0;
    long n;
    if (!b) return 0;
    n = rozos_proc_list(b, size - 1);
    b[n > 0 ? n : 0] = '\0';
    while (!found && next_line(&p, line, sizeof(line))) {
        const char *q = strrchr(line, ' ');
        q = q ? q + 1 : line;
        if (strrchr(q, '/')) q = strrchr(q, '/') + 1;
        found = !strcmp(q, name);
    }
    free(b);
    return found;
}

/* `bt` would start the Bluetooth service by itself, and this program must not
 * start or change anything, so it asks only when the service already runs.
 *
 * Call this only while the program has a single thread. popen() forks, and if
 * another thread holds a lock at that moment (the window's thread does, while
 * it allocates memory), the new process waits for that lock forever, and the
 * scan with it. */
static char *read_bluetooth(void)
{
    static const char *const cmds[] = { "bt status 2>/dev/null", "bt devices 2>/dev/null" };
    size_t size = 16384, k = 0;
    char *b;
    int i;
    if (!process_running("rozbtd")) return NULL;
    b = (char *)malloc(size);
    if (!b) return NULL;
    for (i = 0; i < 2; i++) {
        FILE *f = popen(cmds[i], "r");
        if (!f) continue;
        k += fread(b + k, 1, size - 1 - k, f);
        pclose(f);
    }
    b[k] = '\0';
    return b;
}

/* Everything except r->bt, see read_bluetooth. */
static void gather(struct raw *r)
{
    struct sysinfo si;
    static struct rozos_sysstat st;
    int fd, i;
    memset(r, 0, sizeof(*r));
    r->cpuid = real_cpuid;
    r->lspci = read_kcmd("lspci");
    r->boot = read_kcmd("bootlog");
    r->usb = (char *)malloc(32768);
    if (r->usb) {
        long n = rozos_usb_list(r->usb, 32767);
        if (n < 0) { free(r->usb); r->usb = NULL; }
        else r->usb[n] = '\0';
    }
    r->ndisks = -1;
    r->disks = (struct rozos_diskinfo *)calloc(128, sizeof(*r->disks));
    if (r->disks) {
        long n = rozos_diskctl(ROZOS_DISK_LIST, NULL, r->disks, 128 * sizeof(*r->disks));
        r->ndisks = n < 0 ? -1 : n > 128 ? 128 : (int)n;
    }
    for (i = 0; i < 8; i++) {
        if (rozos_netinfo(i, &r->net[r->nnet]) < 0) break;
        r->nnet++;
    }
    /* Asking for the size does not touch the screen (only mmap would). */
    fd = open("/dev/fb0", O_RDONLY);
    if (fd >= 0) {
        r->have_fb = ioctl(fd, FBIO_ROZ_GETINFO, &r->fb) == 0;
        close(fd);
    }
    /* the firmware's SMBIOS table and the monitor's EDID (1.1) */
    fd = open("/dev/smbios", O_RDONLY);
    if (fd >= 0) {
        long cap = 256 * 1024, n;
        r->smbios = (unsigned char *)malloc((size_t)cap);
        while (r->smbios && r->smbios_len < cap && (n = read(fd, r->smbios + r->smbios_len, (size_t)(cap - r->smbios_len))) > 0)
            r->smbios_len += n;
        close(fd);
    }
    fd = open("/dev/gpuinfo", O_RDONLY);
    if (fd >= 0) {
        long n = read(fd, r->gpuinfo, sizeof(r->gpuinfo) - 1);
        r->gpuinfo[n > 0 ? n : 0] = '\0';
        close(fd);
    }
    fd = open("/dev/edid", O_RDONLY);
    if (fd >= 0) {
        long n;
        while (r->edid_len < (int)sizeof(r->edid) && (n = read(fd, r->edid + r->edid_len, sizeof(r->edid) - (size_t)r->edid_len)) > 0)
            r->edid_len += (int)n;
        close(fd);
    }
    r->usbports = read_kcmd("usbports");
    if (sysinfo(&si) == 0) r->ram_usable = (unsigned long long)si.totalram * (si.mem_unit ? si.mem_unit : 1);
    memset(&st, 0, sizeof(st));
    if (rozos_sysstat(&st) > 0) r->ncpu = st.ncpu;
}

static void raw_free(struct raw *r)
{
    free(r->lspci);
    free(r->boot);
    free(r->usb);
    free(r->bt);
    free(r->disks);
    free(r->smbios);
    free(r->usbports);
    memset(r, 0, sizeof(*r));
}

/* --------------------------------------------------------------------
 * PCI and USB lists, parsed once for all scanners
 * -------------------------------------------------------------------- */

struct pci {
    unsigned bus, slot, func, ven, dev, cls, sub, prog;
    unsigned sv, sd;          /* subsystem: who made the card or board (0 = not given) */
    char drv[32];             /* rozOS driver; "-" = none, "" = the kernel did not say */
    char vname[96], dname[160];
    char svname[96], subname[160];
};
struct usb {
    int ctl, port;
    unsigned ven, dev;
    char speed[16], kind[16], disk[16], hubpath[16], name[96];
    char vname[96], dname[128];
};

#define MAX_PCI 256
#define MAX_USB 64

struct bus {
    struct pci pci[MAX_PCI];
    int npci;
    struct usb usb[MAX_USB];
    int nusb;
};

/* "  00:02.0  1b36:0010  010802  NVMe controller" */
static int parse_pci_line(const char *s, struct pci *p)
{
    const char *line = s, *d;
    unsigned c;
    memset(p, 0, sizeof(*p));
    while (*s == ' ' || *s == '\t') s++;
    if (strlen(s) < 27) return 0;
    if (!hex_n(s, 2, &p->bus) || s[2] != ':' || !hex_n(s + 3, 2, &p->slot) || s[5] != '.' || !hex_n(s + 6, 1, &p->func))
        return 0;
    s += 7;
    while (*s == ' ') s++;
    if (!hex_n(s, 4, &p->ven) || s[4] != ':' || !hex_n(s + 5, 4, &p->dev)) return 0;
    s += 9;
    while (*s == ' ') s++;
    if (!hex_n(s, 6, &c)) return 0;
    p->cls = c >> 16;
    p->sub = c >> 8 & 0xFF;
    p->prog = c & 0xFF;
    /* rozOS 0.38.12 adds the subsystem at the end: "  [sub 1043:8877]" */
    s = strstr(s, "[sub ");
    if (s && hex_n(s + 5, 4, &p->sv) && s[9] == ':' && hex_n(s + 10, 4, &p->sd) && s[14] == ']') {
        if (p->sv == 0 || p->sv == 0xFFFF) p->sv = p->sd = 0;
    } else p->sv = p->sd = 0;
    /* rozOS 0.41.21 adds the driver: "  [driver ahci]", "  [driver nvme: failed]" or "  [no driver]" */
    if ((d = strstr(line, "[driver ")) != NULL) {
        size_t k = strcspn(d + 8, "]");
        if (d[8 + k] == ']' && k < sizeof(p->drv)) snprintf(p->drv, sizeof(p->drv), "%.*s", (int)k, d + 8);
    } else if (strstr(line, "[no driver]")) strcpy(p->drv, "-");
    return 1;
}

static const char *take_word(const char *s, char *out, size_t n)
{
    size_t k = 0;
    while (*s == ' ') s++;
    while (*s && *s != ' ') { if (k + 1 < n) out[k++] = *s; s++; }
    out[k] = '\0';
    while (*s == ' ') s++;
    return s;
}

/* "0 8 0627:0001 12 Mb/s mouse - [8.1] QEMU USB Mouse" */
static int parse_usb_line(const char *s, struct usb *u)
{
    char a[16], b[16], id[16], w[16];
    const char *t;
    memset(u, 0, sizeof(*u));
    s = take_word(s, a, sizeof(a));
    s = take_word(s, b, sizeof(b));
    s = take_word(s, id, sizeof(id));
    if (!isdigit((unsigned char)a[0]) || !isdigit((unsigned char)b[0]) || strlen(id) != 9 || id[4] != ':' ||
        !hex_n(id, 4, &u->ven) || !hex_n(id + 5, 4, &u->dev)) return 0;
    u->ctl = atoi(a);
    u->port = atoi(b);
    s = take_word(s, u->speed, sizeof(u->speed));
    t = take_word(s, w, sizeof(w));
    if (strstr(w, "b/s")) {                             /* the speed is two words */
        size_t k = strlen(u->speed);
        snprintf(u->speed + k, sizeof(u->speed) - k, " %s", w);
        s = t;
    }
    s = take_word(s, u->kind, sizeof(u->kind));
    s = take_word(s, u->disk, sizeof(u->disk));
    if (!u->kind[0] || !u->disk[0]) return 0;
    if (!strcmp(u->disk, "-")) u->disk[0] = '\0';
    if (*s == '[') {                                    /* behind a hub: [port.port] */
        const char *e = strchr(s, ']');
        if (e && (size_t)(e - s) < sizeof(u->hubpath)) {
            memcpy(u->hubpath, s + 1, (size_t)(e - s - 1));
            u->hubpath[e - s - 1] = '\0';
            s = e + 1;
        }
    }
    clean_copy(u->name, sizeof(u->name), s);
    if (!strcmp(u->name, "?")) u->name[0] = '\0';
    return 1;
}

static void parse_buses(struct bus *b, const struct raw *r, const struct ids *pci, const struct ids *usb)
{
    char line[300];
    const char *p = r->lspci;
    memset(b, 0, sizeof(*b));
    while (b->npci < MAX_PCI && next_line(&p, line, sizeof(line))) {
        struct pci *d = &b->pci[b->npci];
        if (!parse_pci_line(line, d)) continue;
        ids_find(pci, d->ven, d->dev, d->vname, sizeof(d->vname), d->dname, sizeof(d->dname));
        if (!d->vname[0]) snprintf(d->vname, sizeof(d->vname), "%s", builtin_vendor(d->ven));
        if (d->sv) {
            char dn[8];
            ids_find(pci, d->sv, 0x10000, d->svname, sizeof(d->svname), dn, sizeof(dn));
            if (!d->svname[0]) snprintf(d->svname, sizeof(d->svname), "%s", builtin_vendor(d->sv));
            ids_find_sub(pci, d->ven, d->dev, d->sv, d->sd, d->subname, sizeof(d->subname));
        }
        b->npci++;
    }
    p = r->usb;
    while (b->nusb < MAX_USB && next_line(&p, line, sizeof(line))) {
        struct usb *d = &b->usb[b->nusb];
        if (!parse_usb_line(line, d)) continue;
        ids_find(usb, d->ven, d->dev, d->vname, sizeof(d->vname), d->dname, sizeof(d->dname));
        b->nusb++;
    }
}

#define SRC_PCI  "PCI device list, name from pci.ids"
#define SRC_ID   "PCI device list"
#define SRC_USB  "Reported by the USB device"
#define SRC_USBI "USB device list, name from usb.ids"
#define WHY_LIST_PCI "This ID is not in the pci.ids list, or the list is missing"
#define WHY_LIST_USB "This ID is not in the usb.ids list, or the list is missing"

/* Fields every PCI device ends with. */
static void add_pci_ids(struct device *d, const struct pci *p)
{
    char t[64];
    snprintf(t, sizeof(t), "%04x:%04x", p->ven, p->dev);
    add_val(d, "Hardware ID", t, SRC_ID);
    snprintf(t, sizeof(t), "Bus %02x, device %02x, function %x", p->bus, p->slot, p->func);
    add_val(d, "PCI position", t, SRC_ID);
    if (!strcmp(p->drv, "-")) add_val(d, "rozOS driver", p->cls == 0x03 ? "None (the picture comes through the start-up framebuffer)" : "None", "rozOS PCI driver table");
    else if (strstr(p->drv, ": failed")) {
        snprintf(t, sizeof(t), "%.*s, but the device did not start", (int)strcspn(p->drv, ":"), p->drv);
        add_val(d, "rozOS driver", t, "rozOS PCI driver table");
    } else if (p->drv[0]) add_val(d, "rozOS driver", p->drv, "rozOS PCI driver table");
}

static void add_pci_names(struct device *d, const struct pci *p)
{
    if (p->vname[0]) add_val(d, "Manufacturer", p->vname, SRC_PCI);
    else add_unknown(d, "Manufacturer", WHY_LIST_PCI);
    if (p->dname[0]) add_val(d, "Model", p->dname, SRC_PCI);
    else add_unknown(d, "Model", WHY_LIST_PCI);
}

/* "Realtek RTL8111/8168/8411 ..." or "Unknown device (10ec:8168)" */
static void pci_title(const struct pci *p, const char *what, char *out, size_t n)
{
    char v[96];
    short_vendor(p->ven, p->vname, v, sizeof(v));
    if (p->dname[0]) snprintf(out, n, "%s %s", v, p->dname);
    else if (v[0]) snprintf(out, n, "%s %s (%04x:%04x)", v, what, p->ven, p->dev);
    else snprintf(out, n, "Unknown %s (%04x:%04x)", what, p->ven, p->dev);
}

static void usb_title(const struct usb *u, const char *what, char *out, size_t n)
{
    if (u->name[0]) snprintf(out, n, "%s", u->name);
    else if (u->dname[0]) snprintf(out, n, "%s", u->dname);
    else if (u->vname[0]) snprintf(out, n, "%s %s", u->vname, what);
    else snprintf(out, n, "Unknown %s (%04x:%04x)", what, u->ven, u->dev);
}

static void usb_place(const struct usb *u, char *out, size_t n)
{
    if (u->hubpath[0]) snprintf(out, n, "USB controller %d, port %s (through a hub)", u->ctl, u->hubpath);
    else snprintf(out, n, "USB controller %d, port %d", u->ctl, u->port);
}

static void add_usb_names(struct device *d, const struct usb *u)
{
    if (u->vname[0]) add_val(d, "Manufacturer", u->vname, SRC_USBI);
    else add_unknown(d, "Manufacturer", WHY_LIST_USB);
    if (u->name[0]) add_val(d, "Model", u->name, SRC_USB);
    else if (u->dname[0]) add_val(d, "Model", u->dname, SRC_USBI);
    else add_unknown(d, "Model", "The device did not report a name");
    if (u->name[0] && u->dname[0] && strcasecmp(u->name, u->dname)) add_val(d, "Name in usb.ids", u->dname, SRC_USBI);
}

static void add_usb_ids(struct device *d, const struct usb *u)
{
    char t[96];
    add_val(d, "Connection", "USB", "USB device list");
    if (strcmp(u->speed, "?")) add_val(d, "Link speed", u->speed, "USB device list");
    else add_unknown(d, "Link speed", "The USB controller did not report it");
    usb_place(u, t, sizeof(t));
    add_val(d, "Connected at", t, "USB device list");
    snprintf(t, sizeof(t), "%04x:%04x", u->ven, u->dev);
    add_val(d, "Hardware ID", t, "USB device list");
}

/* --------------------------------------------------------------------
 * The firmware's SMBIOS table (1.1). /dev/smbios gives the entry point in
 * bytes 0-31 and the table from byte 32. Each structure: type, length,
 * handle, a formatted part, then its strings, ending with two zero bytes.
 * Serial numbers and asset tags live in these strings too; no function here
 * ever reads those fields.
 * -------------------------------------------------------------------- */

struct smb { const unsigned char *t; long len; int major, minor; };
struct smbent { const unsigned char *h; int len; const unsigned char *end; };

#define SRC_SMB  "Stored by the firmware (SMBIOS table)"
#define WHY_SMB  "The firmware did not give an SMBIOS table to rozOS"

static int smb_open(const struct raw *r, struct smb *s)
{
    memset(s, 0, sizeof(*s));
    if (!r->smbios || r->smbios_len < 36) return 0;
    if (!memcmp(r->smbios, "_SM3_", 5)) { s->major = r->smbios[7]; s->minor = r->smbios[8]; }
    else if (!memcmp(r->smbios, "_SM_", 4)) { s->major = r->smbios[6]; s->minor = r->smbios[7]; }
    else return 0;
    s->t = r->smbios + 32;
    s->len = r->smbios_len - 32;
    return 1;
}

/* The next structure of this type from *pos on; 0 at the end of the table. */
static int smb_next(const struct smb *s, long *pos, int type, struct smbent *e)
{
    while (s->t && *pos + 4 <= s->len) {
        const unsigned char *h = s->t + *pos;
        long k;
        int ty = h[0], ln = h[1];
        if (ln < 4 || *pos + ln + 2 > s->len) return 0;
        k = *pos + ln;
        while (k + 1 < s->len && (s->t[k] || s->t[k + 1])) k++;
        if (k + 1 >= s->len) return 0;
        *pos = k + 2;
        if (ty == type) { e->h = h; e->len = ln; e->end = s->t + k + 1; return 1; }
        if (ty == 127) return 0;                        /* end of table */
    }
    return 0;
}

static int smb_byte(const struct smbent *e, int off) { return off < e->len ? e->h[off] : -1; }
static unsigned smb_word(const struct smbent *e, int off) { return off + 1 < e->len ? w16(e->h + off) : 0; }
static unsigned long smb_dword(const struct smbent *e, int off) { return off + 3 < e->len ? w32(e->h + off) : 0; }

/* String number e->h[off]; "" when none. */
static void smb_str(const struct smbent *e, int off, char *out, size_t n)
{
    const unsigned char *p;
    int idx = smb_byte(e, off), i;
    out[0] = '\0';
    if (idx <= 0) return;
    p = e->h + e->len;
    for (i = 1; i < idx && p < e->end; i++) {
        while (p < e->end && *p) p++;
        p++;
    }
    if (p < e->end && *p) {
        char t[256];
        size_t k = 0;
        while (p < e->end && *p && k + 1 < sizeof(t)) t[k++] = (char)*p++;
        t[k] = '\0';
        clean_copy(out, n, t);
    }
}

/* Text firmware makers leave when they did not fill a field in. */
static int smb_placeholder(const char *s)
{
    static const char *const bad[] = {
        "To be filled by O.E.M.", "To Be Filled By O.E.M", "Default string", "System Product Name",
        "System manufacturer", "System Manufacturer", "System Version", "Not Specified", "Not Applicable",
        "None", "OEM", "O.E.M.", "Unknown", "Undefined", "Not Available", "Base Board Product Name",
        "Base Board Manufacturer", "Type2 - Board Product Name", "Type2 - Board Vendor Name",
        "Type1 - System Product Name", "x.x", "Default", "N/A", "NA", "Empty", "NO DIMM"
    };
    size_t i, k = strlen(s);
    while (k && s[k - 1] == '.') k--;
    for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        size_t b = strlen(bad[i]);
        while (b && bad[i][b - 1] == '.') b--;
        if (k == b && !strncasecmp(s, bad[i], k)) return 1;
    }
    return 0;
}

/* A value from an SMBIOS string; an empty or placeholder text becomes Unknown. */
static struct field *add_smb(struct device *d, const char *label, const char *v)
{
    char why[200];
    if (!v[0]) return add_unknown(d, label, "The firmware left this field empty");
    if (smb_placeholder(v)) {
        snprintf(why, sizeof(why), "The firmware has only a placeholder here (\"%.120s\")", v);
        return add_unknown(d, label, why);
    }
    return add_val(d, label, v, SRC_SMB);
}

static int smb_good(const char *v) { return v[0] && !smb_placeholder(v); }

/* Memory maker from JEDEC codes such as "80CE" (when the firmware gives the code). */
static const char *jedec_maker(const char *v)
{
    static const struct { const char *code, *name; } t[] = {
        { "80CE", "Samsung" }, { "80AD", "SK hynix" }, { "802C", "Micron" }, { "04CD", "G.Skill" },
        { "0198", "Kingston" }, { "029E", "Corsair" }, { "859B", "Crucial" }
    };
    size_t i;
    const char *p = v;
    if (!strncasecmp(p, "0x", 2)) p += 2;
    for (i = 0; i < sizeof(t) / sizeof(t[0]); i++)
        if (!strncasecmp(p, t[i].code, 4) && (!p[4] || p[4] == '0' || p[4] == ' ')) return t[i].name;
    return NULL;
}

static const char *mem_type_name(int t)
{
    switch (t) {
    case 0x03: return "DRAM";
    case 0x07: return "RAM";
    case 0x0F: return "SDRAM";
    case 0x12: return "DDR";
    case 0x13: return "DDR2";
    case 0x14: return "DDR2 FB-DIMM";
    case 0x18: return "DDR3";
    case 0x1A: return "DDR4";
    case 0x1B: return "LPDDR";
    case 0x1C: return "LPDDR2";
    case 0x1D: return "LPDDR3";
    case 0x1E: return "LPDDR4";
    case 0x20: return "HBM";
    case 0x21: return "HBM2";
    case 0x22: return "DDR5";
    case 0x23: return "LPDDR5";
    case 0x24: return "HBM3";
    default: return NULL;
    }
}

static const char *mem_form_name(int f)
{
    switch (f) {
    case 0x09: return "DIMM (desktop module)";
    case 0x0D: return "SO-DIMM (laptop module)";
    case 0x0B: return "Soldered to the board";
    case 0x0F: return "FB-DIMM";
    case 0x10: return "Die";
    default: return NULL;
    }
}

static const char *chassis_name(int c)
{
    switch (c & 0x7F) {
    case 3: return "Desktop";
    case 4: return "Low-profile desktop";
    case 5: return "Pizza box";
    case 6: return "Mini tower";
    case 7: return "Tower";
    case 8: return "Portable";
    case 9: return "Laptop";
    case 10: return "Notebook";
    case 11: return "Handheld";
    case 13: return "All-in-one";
    case 14: return "Sub-notebook";
    case 15: return "Space-saving";
    case 16: return "Lunch box";
    case 17: return "Server";
    case 23: return "Rack mount";
    case 24: return "Sealed-case PC";
    case 30: return "Tablet";
    case 31: return "Convertible";
    case 32: return "Detachable";
    case 33: return "IoT gateway";
    case 34: return "Embedded PC";
    case 35: return "Mini PC";
    case 36: return "Stick PC";
    default: return NULL;
    }
}

/* Size of one memory module in MB; 0 = empty slot, -1 = unknown. */
static long dimm_mb(const struct smbent *e)
{
    unsigned s = smb_word(e, 0x0C);
    if (e->len < 0x0E || s == 0xFFFF) return -1;
    if (s == 0) return 0;
    if (s == 0x7FFF && e->len >= 0x20) return (long)(smb_dword(e, 0x1C) & 0x7FFFFFFFul);
    if (s & 0x8000) return (long)((s & 0x7FFF) / 1024);
    return (long)s;
}

static void mb_text(char *out, size_t n, unsigned long long mb)
{
    if (mb >= 1024 && mb % 1024 == 0) snprintf(out, n, "%llu GB", mb / 1024);
    else if (mb >= 1024) snprintf(out, n, "%.1f GB", (double)mb / 1024);
    else snprintf(out, n, "%llu MB", mb);
}

/* The memory arrays that hold the system's RAM (type 16, use 3); a module
 * (type 17) belongs to the RAM when its array is one of them. */
static int smb_ram_arrays(const struct smb *s, unsigned *handles, int max, unsigned *slots, unsigned long long *max_kb)
{
    struct smbent e;
    long pos = 0;
    int n = 0;
    *slots = 0;
    *max_kb = 0;
    while (smb_next(s, &pos, 16, &e)) {
        unsigned long cap;
        if (smb_byte(&e, 6) != 3 || n >= max) continue;
        handles[n++] = w16(e.h + 2);
        *slots += smb_word(&e, 0x0D);
        cap = smb_dword(&e, 7);
        if (cap == 0x80000000ul && e.len >= 0x17) {
            unsigned long long b = (unsigned long long)smb_dword(&e, 0x0F) | (unsigned long long)smb_dword(&e, 0x13) << 32;
            *max_kb += b / 1024;
        } else if (cap && cap != 0x80000000ul) *max_kb += cap;
    }
    return n;
}

static int dimm_in_ram(const struct smbent *e, const unsigned *handles, int n)
{
    int i;
    if (!n) return 1;                                   /* no array listed: count every module */
    for (i = 0; i < n; i++) if (smb_word(e, 4) == handles[i]) return 1;
    return 0;
}

/* --------------------------------------------------------------------
 * The monitor's EDID (1.1)
 * -------------------------------------------------------------------- */

static int edid_ok(const struct raw *r)
{
    static const unsigned char head[8] = { 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0 };
    unsigned char s = 0;
    int i;
    if (r->edid_len < 128 || memcmp(r->edid, head, 8)) return 0;
    for (i = 0; i < 128; i++) s = (unsigned char)(s + r->edid[i]);
    return s == 0;
}

/* Three-letter maker code from bytes 8-9 */
static void edid_code(const unsigned char *e, char out[4])
{
    unsigned v = (unsigned)e[8] << 8 | e[9];
    out[0] = (char)('A' - 1 + (v >> 10 & 31));
    out[1] = (char)('A' - 1 + (v >> 5 & 31));
    out[2] = (char)('A' - 1 + (v & 31));
    out[3] = '\0';
}

static const char *edid_maker(const char *code)
{
    static const struct { const char *code, *name; } t[] = {
        { "SAM", "Samsung" }, { "SEC", "Samsung" }, { "DEL", "Dell" }, { "GSM", "LG" }, { "LGD", "LG Display" },
        { "ACR", "Acer" }, { "AUS", "ASUS" }, { "BNQ", "BenQ" }, { "HWP", "HP" }, { "HPN", "HP" },
        { "LEN", "Lenovo" }, { "PHL", "Philips" }, { "VSC", "ViewSonic" }, { "AOC", "AOC" }, { "MSI", "MSI" },
        { "SNY", "Sony" }, { "IVM", "iiyama" }, { "SHP", "Sharp" }, { "BOE", "BOE" }, { "AUO", "AU Optronics" },
        { "CMN", "Innolux" }, { "HSD", "HannStar" }, { "GBT", "Gigabyte" }, { "XMI", "Xiaomi" }, { "HKC", "HKC" },
        { "NEC", "NEC" }, { "EIZ", "EIZO" }, { "ENC", "EIZO" }, { "APP", "Apple" }, { "MEI", "Panasonic" },
        { "TSB", "Toshiba" }, { "RHT", "Red Hat (QEMU)" }, { "VBX", "VirtualBox" }, { "WAM", "Walton" }
    };
    size_t i;
    for (i = 0; i < sizeof(t) / sizeof(t[0]); i++) if (!strcmp(code, t[i].code)) return t[i].name;
    return NULL;
}

/* Text of a display descriptor with this tag (0xFC = name, 0xFE = text);
 * 0xFF is the serial number and is never asked for. */
static int edid_text(const unsigned char *e, int tag, char *out, size_t n)
{
    int i;
    out[0] = '\0';
    for (i = 54; i <= 108; i += 18) {
        const unsigned char *b = e + i;
        char t[16];
        int k;
        if (b[0] || b[1] || b[3] != tag || tag == 0xFF) continue;
        for (k = 0; k < 13 && b[5 + k] != '\n' && b[5 + k]; k++) t[k] = (char)b[5 + k];
        t[k] = '\0';
        clean_copy(out, n, t);
        return out[0] != '\0';
    }
    return 0;
}

/* The monitor's preferred mode: the first detailed timing. */
static int edid_mode(const unsigned char *e, unsigned *w, unsigned *h, double *hz)
{
    const unsigned char *b = e + 54;
    unsigned clk = w16(b), hb, vb;
    if (!clk) return 0;
    *w = b[2] | (b[4] & 0xF0u) << 4;
    hb = b[3] | (b[4] & 0x0Fu) << 8;
    *h = b[5] | (b[7] & 0xF0u) << 4;
    vb = b[6] | (b[7] & 0x0Fu) << 8;
    if (!*w || !*h || !(*w + hb) || !(*h + vb)) return 0;
    *hz = clk * 10000.0 / ((double)(*w + hb) * (double)(*h + vb));
    return 1;
}

/* An HDMI monitor says so in its CEA extension (vendor block 00-0C-03). */
static int edid_hdmi(const struct raw *r)
{
    int x, n = r->edid[126];
    for (x = 1; x <= n && (x + 1) * 128 <= r->edid_len; x++) {
        const unsigned char *b = r->edid + x * 128;
        int i, end = b[2];
        if (b[0] != 0x02 || end < 4 || end > 127) continue;
        for (i = 4; i < end; i += 1 + (b[i] & 31)) {
            if ((b[i] >> 5) == 3 && (b[i] & 31) >= 3 && i + 3 < 128 && b[i + 1] == 0x03 && b[i + 2] == 0x0C && b[i + 3] == 0x00)
                return 1;
        }
    }
    return 0;
}

/* --------------------------------------------------------------------
 * USB root ports (1.1): rozos_kcmd("usbports"), one line each:
 * "<controller> <port> usb<2|3> <in-use|free> <removable|built-in>"
 * -------------------------------------------------------------------- */

struct uport { int ctl, port, ver, used, builtin; };

static int parse_uports(const char *text, struct uport *out, int max)
{
    char line[128], a[16], b[16], v[16], u[16], k[16];
    int n = 0;
    while (text && n < max && next_line(&text, line, sizeof(line))) {
        const char *s = line;
        s = take_word(s, a, sizeof(a));
        s = take_word(s, b, sizeof(b));
        s = take_word(s, v, sizeof(v));
        s = take_word(s, u, sizeof(u));
        take_word(s, k, sizeof(k));
        if (!isdigit((unsigned char)a[0]) || !isdigit((unsigned char)b[0]) || strncmp(v, "usb", 3) || !k[0]) continue;
        out[n].ctl = atoi(a);
        out[n].port = atoi(b);
        out[n].ver = atoi(v + 3);
        out[n].used = !strcmp(u, "in-use");
        out[n].builtin = !strcmp(k, "built-in");
        n++;
    }
    return n;
}

/* ====================================================================
 * Scanners, one per category
 * ==================================================================== */

/* ---------- Processor ---------- */

/* Threads per core and threads in the package from leaf 0xB (or 0x1F). */
static int cpu_topology(cpuid_fn id, unsigned max, unsigned *per_core, unsigned *total)
{
    unsigned r[4], leaf = 0xB, i;
    *per_core = *total = 0;
    if (max >= 0x1F) {
        id(0x1F, 0, r);
        if (r[1] & 0xFFFF) leaf = 0x1F;
    }
    if (max < leaf) return 0;
    for (i = 0; i < 8; i++) {
        unsigned type;
        id(leaf, i, r);
        type = r[2] >> 8 & 0xFF;
        if (!type || !(r[1] & 0xFFFF)) break;
        if (type == 1) *per_core = r[1] & 0xFFFF;
        if ((r[1] & 0xFFFF) > *total) *total = r[1] & 0xFFFF;     /* the widest level = the whole package */
    }
    return *per_core > 0 && *total >= *per_core;
}

static void cache_text(char *out, size_t n, unsigned long kib, unsigned count)
{
    char one[32];
    if (kib >= 1024 && kib % 1024 == 0) snprintf(one, sizeof(one), "%lu MB", kib / 1024);
    else snprintf(one, sizeof(one), "%lu KB", kib);
    if (count > 1) snprintf(out, n, "%u x %s", count, one);
    else snprintf(out, n, "%s", one);
}

static void scan_cpu(struct model *m, const struct raw *r)
{
    static const char *const src = "Reported by the processor (CPUID)";
    unsigned a[4], max, xmax, sig, fam, mod, per_core = 0, total = 0, cores = 0, threads = 0, ext_d = 0, i;
    unsigned f1c = 0, f7b = 0, hybrid = 0;
    char ven[13], brand[52], t[200];
    const char *maker;
    struct device *d;
    unsigned cache_leaf = 0, smb_cores = 0;
    struct smb sm;
    struct smbent pe;
    long pos = 0;
    int have_p = 0;

    /* The firmware's entry for the processor that sits in its socket (1.1) */
    if (smb_open(r, &sm))
        while (smb_next(&sm, &pos, 4, &pe))
            if (smb_byte(&pe, 0x18) < 0 || (smb_byte(&pe, 0x18) & 0x40)) { have_p = 1; break; }
    if (have_p) {
        smb_cores = smb_byte(&pe, 0x23) > 0 ? (unsigned)smb_byte(&pe, 0x23) : 0;
        if (smb_cores == 0xFF && pe.len >= 0x2C) smb_cores = smb_word(&pe, 0x2A);
        if (smb_cores >= 0xFF && smb_cores != smb_word(&pe, 0x2A)) smb_cores = 0;
    }

    r->cpuid(0, 0, a);
    max = a[0];
    memcpy(ven, &a[1], 4);
    memcpy(ven + 4, &a[3], 4);
    memcpy(ven + 8, &a[2], 4);
    ven[12] = '\0';
    maker = !strcmp(ven, "AuthenticAMD") ? "AMD" : !strcmp(ven, "GenuineIntel") ? "Intel" :
            !strcmp(ven, "HygonGenuine") ? "Hygon" : !strcmp(ven, "CentaurHauls") ? "VIA / Centaur" :
            !strcmp(ven, "  Shanghai  ") ? "Zhaoxin" : ven;

    r->cpuid(0x80000000u, 0, a);
    xmax = a[0] >= 0x80000000u && a[0] < 0x80010000u ? a[0] : 0;
    brand[0] = '\0';
    if (xmax >= 0x80000004u) {
        unsigned w[12];
        for (i = 0; i < 3; i++) r->cpuid(0x80000002u + i, 0, w + i * 4);
        memcpy(t, w, 48);
        t[48] = '\0';
        clean_copy(brand, sizeof(brand), t);
    }
    if (xmax >= 0x80000001u) { r->cpuid(0x80000001u, 0, a); ext_d = a[3]; }

    d = add_dev(m, C_CPU, brand[0] ? brand : "Processor");
    add_val(d, "Manufacturer", maker, src);
    add_val(d, "Model", brand, src);
    if (ext_d & (1u << 29)) add_val(d, "Architecture", "x86-64 (64-bit)", src);
    else add_unknown(d, "Architecture", "The processor did not report 64-bit support");

    if (max >= 7) { r->cpuid(7, 0, a); f7b = a[1]; hybrid = a[3] >> 15 & 1; }
    if (cpu_topology(r->cpuid, max, &per_core, &total)) {
        threads = total;
        if (!hybrid && total % per_core == 0) cores = total / per_core;
    } else if (!strcmp(maker, "AMD") && xmax >= 0x80000008u) {
        r->cpuid(0x80000008u, 0, a);
        threads = (a[2] & 0xFF) + 1;
        if (xmax >= 0x8000001Eu) {
            unsigned e[4];
            r->cpuid(0x80000001u, 0, e);
            if (e[2] >> 22 & 1) {                           /* topology extensions */
                r->cpuid(0x8000001Eu, 0, e);
                per_core = (e[1] >> 8 & 0xFF) + 1;
                if (threads % per_core == 0) cores = threads / per_core;
            }
        }
    }
    if (cores) { snprintf(t, sizeof(t), "%u", cores); add_val(d, "Cores", t, src); }
    else if (smb_cores) {
        cores = smb_cores;
        snprintf(t, sizeof(t), "%u", cores);
        add_val(d, "Cores", t, hybrid ? "Stored by the firmware (SMBIOS table); this processor mixes two kinds of cores" : SRC_SMB);
    } else add_unknown(d, "Cores", hybrid ? "This processor mixes two kinds of cores; rozOS does not say how many of each"
                                        : "The processor did not report its core layout");
    if (threads) { snprintf(t, sizeof(t), "%u", threads); add_val(d, "Threads", t, src); }
    else add_unknown(d, "Threads", "The processor did not report its core layout");
    if (r->ncpu) { snprintf(t, sizeof(t), "%u", r->ncpu); add_val(d, "Threads in rozOS", t, "rozOS system information"); }

    /* Caches: leaf 4 (Intel) or 0x8000001D (AMD), same layout. */
    if (!strcmp(maker, "AMD")) {
        if (xmax >= 0x8000001Du) { r->cpuid(0x80000001u, 0, a); if (a[2] >> 22 & 1) cache_leaf = 0x8000001Du; }
    } else if (max >= 4) cache_leaf = 4;
    if (cache_leaf && !hybrid) {
        for (i = 0; i < 8; i++) {
            unsigned type, level, share, count = 1;
            unsigned long kib;
            char label[32];
            r->cpuid(cache_leaf, i, a);
            type = a[0] & 31;
            level = a[0] >> 5 & 7;
            if (!type) break;
            if (level < 2 || type == 2) continue;           /* L2 and L3 are what spec sheets list */
            kib = (unsigned long)((a[1] >> 22) + 1) * ((a[1] >> 12 & 0x3FF) + 1) * ((a[1] & 0xFFF) + 1) * (a[2] + 1ul) / 1024;
            share = (a[0] >> 14 & 0xFFF) + 1;
            /* Intel gives a rounded-up ID space here, so count copies only for L2. */
            if (level == 2 && cores && per_core && share <= per_core) count = cores;
            snprintf(label, sizeof(label), "L%u cache", level);
            cache_text(t, sizeof(t), kib, count);
            if (kib) add_val(d, label, t, level == 3 && !strcmp(maker, "AMD") ? "Reported by the processor (CPUID), for one group of cores" : src);
        }
    }

    if (max >= 0x16) {
        r->cpuid(0x16, 0, a);
        if (a[0] & 0xFFFF) { snprintf(t, sizeof(t), "%.2f GHz", (a[0] & 0xFFFF) / 1000.0); add_val(d, "Base clock", t, src); }
        if (a[1] & 0xFFFF) { snprintf(t, sizeof(t), "%.2f GHz", (a[1] & 0xFFFF) / 1000.0); add_val(d, "Maximum clock", t, src); }
    }
    if (have_p) {
        unsigned mx = smb_word(&pe, 0x14), cur = smb_word(&pe, 0x16);
        char sock[96];
        if (!find_field(d, "Maximum clock") && mx >= 100 && mx < 20000) {
            snprintf(t, sizeof(t), "%.2f GHz", mx / 1000.0);
            add_val(d, "Maximum clock", t, "Stored by the firmware (SMBIOS table); some firmware stores a round figure");
        }
        if (cur >= 100 && cur < 20000) {
            snprintf(t, sizeof(t), "%.2f GHz", cur / 1000.0);
            add_val(d, "Clock at start-up", t, "Stored by the firmware (SMBIOS table)");
        }
        smb_str(&pe, 4, sock, sizeof(sock));
        if (smb_good(sock)) add_val(d, "Socket", sock, SRC_SMB);
    }
    if (max >= 1) {
        r->cpuid(1, 0, a);
        sig = a[0];
        f1c = a[2];
        fam = sig >> 8 & 15;
        mod = sig >> 4 & 15;
        if (fam == 6 || fam == 15) mod |= sig >> 12 & 0xF0;
        if (fam == 15) fam += sig >> 20 & 0xFF;
        snprintf(t, sizeof(t), "Family %u, model %u, stepping %u", fam, mod, sig & 15);
        add_val(d, "Identification", t, src);
        t[0] = '\0';
        if (f1c >> 20 & 1) strcat(t, "SSE4.2, ");
        if (f1c >> 25 & 1) strcat(t, "AES, ");
        if (f1c >> 28 & 1) strcat(t, "AVX, ");
        if (f7b >> 5 & 1) strcat(t, "AVX2, ");
        if (f7b >> 16 & 1) strcat(t, "AVX-512, ");
        if (f7b >> 29 & 1) strcat(t, "SHA, ");
        if (t[0]) { t[strlen(t) - 2] = '\0'; add_val(d, "Instruction sets", t, src); }
        if (f1c >> 31) add_val(d, "Environment", "Virtual machine", "Reported by the processor (CPUID)");
    }
    if (cores && threads) snprintf(d->sub, sizeof(d->sub), "%s, %u cores, %u threads, x86-64", maker, cores, threads);
    else if (threads) snprintf(d->sub, sizeof(d->sub), "%s, %u threads, x86-64", maker, threads);
    else snprintf(d->sub, sizeof(d->sub), "%s, x86-64", maker);
}

/* ---------- Motherboard ---------- */

/* A PCI name such as "500 Series Chipset USB 3.1 XHCI Controller" names the
 * chipset: keep the text up to the word "Chipset". */
static int chipset_from_name(const char *name, char *out, size_t n)
{
    const char *p = strcasestr(name, "chipset");
    size_t k;
    if (!p || p == name) return 0;
    k = (size_t)(p - name) + 7;
    if (k >= n) return 0;
    memcpy(out, name, k);
    out[k] = '\0';
    return 1;
}

static void scan_board(struct model *m, const struct raw *r, const struct bus *b)
{
    struct device *d = add_dev(m, C_BOARD, "Motherboard");
    char chip[160] = "", t[200], v[96], bmaker[96] = "", bmodel[96] = "", smaker[96] = "", smodel[96] = "", s1[96];
    const struct pci *isa = NULL, *from = NULL;
    int i, pass, have = 0;
    struct smb sm;
    struct smbent e;
    long pos;
    /* The bridge to the slow buses (ISA/LPC) is the best witness, then the
     * chipset's own storage and USB controllers. */
    for (pass = 0; pass < 2 && !from; pass++) {
        for (i = 0; i < b->npci && !from; i++) {
            const struct pci *p = &b->pci[i];
            if (p->ven != 0x8086 && p->ven != 0x1022) continue;
            if (p->cls == 0x06 && p->sub == 0x01 && !isa) isa = p;
            if (pass == 0 ? !(p->cls == 0x06 && p->sub == 0x01) : !(p->cls == 0x06 || p->cls == 0x0C || p->cls == 0x01)) continue;
            if (chipset_from_name(p->dname, chip, sizeof(chip))) from = p;
        }
    }
    /* The board (type 2) and the computer (type 1) from the firmware; serial
     * numbers (offset 7 in both) are never read. */
    if (smb_open(r, &sm)) {
        have = 1;
        pos = 0;
        if (smb_next(&sm, &pos, 2, &e)) {
            smb_str(&e, 4, bmaker, sizeof(bmaker));
            smb_str(&e, 5, bmodel, sizeof(bmodel));
            add_smb(d, "Manufacturer", bmaker);
            add_smb(d, "Model", bmodel);
            smb_str(&e, 6, s1, sizeof(s1));
            if (smb_good(s1)) add_val(d, "Board version", s1, SRC_SMB);
        } else {
            add_unknown(d, "Manufacturer", "The firmware's SMBIOS table has no motherboard entry; see the computer below");
            add_unknown(d, "Model", "The firmware's SMBIOS table has no motherboard entry; see the computer below");
        }
        pos = 0;
        if (smb_next(&sm, &pos, 1, &e)) {
            smb_str(&e, 4, smaker, sizeof(smaker));
            smb_str(&e, 5, smodel, sizeof(smodel));
            if (smb_good(smaker)) add_val(d, "Computer maker", smaker, SRC_SMB);
            if (smb_good(smodel)) add_val(d, "Computer model", smodel, SRC_SMB);
            smb_str(&e, 0x1A, s1, sizeof(s1));
            if (e.len >= 0x1B && smb_good(s1)) add_val(d, "Computer family", s1, SRC_SMB);
        }
        pos = 0;
        if (smb_next(&sm, &pos, 3, &e) && chassis_name(smb_byte(&e, 5)))
            add_val(d, "Form factor", chassis_name(smb_byte(&e, 5)), SRC_SMB);
        pos = 0;
        if (smb_next(&sm, &pos, 0, &e)) {
            smb_str(&e, 4, s1, sizeof(s1));
            add_smb(d, "BIOS maker", s1);
            smb_str(&e, 5, s1, sizeof(s1));
            add_smb(d, "BIOS version", s1);
            smb_str(&e, 8, s1, sizeof(s1));
            add_smb(d, "BIOS date", s1);
            if (e.len >= 0x14 && (smb_byte(&e, 0x13) & 8)) add_val(d, "UEFI support", "Yes", SRC_SMB);
        }
        {                                               /* expansion slots (type 9) */
            char list[200] = "";
            int n = 0, used = 0;
            pos = 0;
            while (smb_next(&sm, &pos, 9, &e)) {
                size_t k = strlen(list);
                int u = smb_byte(&e, 7) == 4;
                smb_str(&e, 4, s1, sizeof(s1));
                n++;
                used += u;
                if (s1[0] && k + strlen(s1) + 12 < sizeof(list))
                    snprintf(list + k, sizeof(list) - k, "%s%s (%s)", k ? ", " : "", s1, u ? "in use" : smb_byte(&e, 7) == 3 ? "free" : "?");
            }
            if (n) {
                snprintf(t, sizeof(t), "%d (%d in use)", n, used);
                add_val(d, "Expansion slots", t, "Stored by the firmware (SMBIOS table); its list can be incomplete");
                if (list[0]) add_val(d, "Slot names", list, SRC_SMB);
            }
        }
        snprintf(t, sizeof(t), "%d.%d", sm.major, sm.minor);
        add_val(d, "SMBIOS version", t, "The firmware's SMBIOS table");
    } else {
        add_unknown(d, "Manufacturer", WHY_SMB);
        add_unknown(d, "Model", WHY_SMB);
    }
    if (from) {
        short_vendor(from->ven, from->vname, v, sizeof(v));
        snprintf(t, sizeof(t), "%s %s", v, chip);
        add_val(d, "Chipset", t, "From the names of the chipset's PCI devices; several models can share this name");
        snprintf(d->sub, sizeof(d->sub), "Chipset: %s", t);
    } else if (isa && isa->dname[0]) {
        short_vendor(isa->ven, isa->vname, v, sizeof(v));
        snprintf(t, sizeof(t), "%s %s", v, isa->dname);
        add_unknown(d, "Chipset", "No PCI device names it directly; see the system bridge below");
        add_val(d, "System bridge", t, SRC_PCI);
        snprintf(d->sub, sizeof(d->sub), "System bridge: %s", t);
    } else {
        add_unknown(d, "Chipset", "No PCI device in this computer names it");
        snprintf(d->sub, sizeof(d->sub), "Chipset: Unknown");
    }
    if (isa) { snprintf(t, sizeof(t), "%04x:%04x", isa->ven, isa->dev); add_val(d, "System bridge ID", t, SRC_ID); }
    if (smb_good(bmaker) && smb_good(bmodel)) snprintf(d->title, sizeof(d->title), "%s %s", bmaker, bmodel);
    else if (smb_good(bmodel)) snprintf(d->title, sizeof(d->title), "%s", bmodel);
    else if (smb_good(smaker) && smb_good(smodel)) snprintf(d->title, sizeof(d->title), "%s %s", smaker, smodel);
    else snprintf(d->title, sizeof(d->title), have ? "Maker and model unknown" : "Maker and model not available");
}

/* ---------- Memory ---------- */

static void scan_ram(struct model *m, const struct raw *r)
{
    struct device *d = add_dev(m, C_RAM, "Memory");
    char t[64], t2[160];
    struct smb sm;
    struct smbent e;
    unsigned handles[8], slots = 0;
    unsigned long long max_kb = 0, total_mb = 0;
    int narr = 0, used = 0, listed = 0, unknown_size = 0, mtype = -1, mixed = 0;
    long idx = m->d && d >= m->d && d < m->d + m->n ? (long)(d - m->d) : -1;   /* -1: out of memory, d is the spare */
    unsigned speed = 0, cspeed = 0;
    long pos;
    if (r->ram_usable) {
        snprintf(t, sizeof(t), "%.1f GB", (double)r->ram_usable / (double)(1ULL << 30));
        snprintf(d->title, sizeof(d->title), "%s usable", t);
        add_val(d, "Usable memory", t, "rozOS system information; a little less than what is installed, because the firmware keeps some");
    } else {
        snprintf(d->title, sizeof(d->title), "Size unknown");
        add_unknown(d, "Usable memory", "rozOS did not report it");
    }
    if (!smb_open(r, &sm)) {
        add_unknown(d, "Installed memory", WHY_SMB);
        add_unknown(d, "Modules", WHY_SMB);
        add_unknown(d, "Type", WHY_SMB);
        add_unknown(d, "Speed", WHY_SMB);
        snprintf(d->sub, sizeof(d->sub), "Modules, type and speed unknown");
        return;
    }
    narr = smb_ram_arrays(&sm, handles, 8, &slots, &max_kb);
    /* One device per slot (type 17). Its serial number (offset 0x18) and
     * asset tag (0x19) are never read. */
    pos = 0;
    while (smb_next(&sm, &pos, 17, &e)) {
        struct device *k;
        long mb = dimm_mb(&e);
        int ty = smb_byte(&e, 0x12);
        unsigned sp = smb_word(&e, 0x15), cs = e.len >= 0x22 ? smb_word(&e, 0x20) : 0;
        char loc[64], bank[64], mk[96], part[96];
        const char *tn = mem_type_name(ty), *jm;
        if (!dimm_in_ram(&e, handles, narr)) continue;
        if (sp == 0xFFFF && e.len >= 0x58) sp = (unsigned)smb_dword(&e, 0x54);
        if (cs == 0xFFFF && e.len >= 0x5C) cs = (unsigned)smb_dword(&e, 0x58);
        smb_str(&e, 0x10, loc, sizeof(loc));
        smb_str(&e, 0x11, bank, sizeof(bank));
        listed++;
        if (mb == 0) {
            snprintf(t2, sizeof(t2), "%s: empty", loc[0] ? loc : "Memory slot");
            k = add_dev(m, C_RAM, t2);
            add_val(k, "Slot", loc[0] ? loc : "Not named", SRC_SMB);
            if (smb_good(bank)) add_val(k, "Bank", bank, SRC_SMB);
            add_val(k, "Module", "None (empty slot)", SRC_SMB);
            snprintf(k->sub, sizeof(k->sub), "Empty slot");
            continue;
        }
        used++;
        if (mb > 0) total_mb += (unsigned long long)mb; else unknown_size = 1;
        if (tn) { if (mtype >= 0 && mtype != ty) mixed = 1; mtype = ty; }
        if (sp && sp < 100000 && (!speed || sp < speed)) speed = sp;
        if (cs && cs < 100000 && (!cspeed || cs < cspeed)) cspeed = cs;
        if (mb > 0) mb_text(t, sizeof(t), (unsigned long long)mb); else snprintf(t, sizeof(t), "Size unknown");
        snprintf(t2, sizeof(t2), "%s: %s%s%s", loc[0] ? loc : "Memory module", t, tn ? " " : "", tn ? tn : "");
        k = add_dev(m, C_RAM, t2);
        if (loc[0]) add_val(k, "Slot", loc, SRC_SMB);
        if (smb_good(bank)) add_val(k, "Bank", bank, SRC_SMB);
        if (mb > 0) add_val(k, "Size", t, SRC_SMB); else add_unknown(k, "Size", "The firmware did not store it");
        if (tn) add_val(k, "Type", tn, SRC_SMB); else add_unknown(k, "Type", "The firmware did not store a known memory type");
        if (mem_form_name(smb_byte(&e, 0x0E))) add_val(k, "Form factor", mem_form_name(smb_byte(&e, 0x0E)), SRC_SMB);
        if (sp && sp < 100000) { snprintf(t, sizeof(t), "%u MT/s", sp); add_val(k, "Rated speed", t, SRC_SMB); }
        else add_unknown(k, "Rated speed", "The firmware did not store it");
        if (cs && cs < 100000) { snprintf(t, sizeof(t), "%u MT/s", cs); add_val(k, "Running at", t, "Stored by the firmware (SMBIOS table), as set at start-up"); }
        smb_str(&e, 0x17, mk, sizeof(mk));
        jm = smb_good(mk) ? jedec_maker(mk) : NULL;
        if (jm) { snprintf(t2, sizeof(t2), "JEDEC maker code %s in the firmware's SMBIOS table", mk); add_val(k, "Manufacturer", jm, t2); }
        else add_smb(k, "Manufacturer", mk);
        part[0] = '\0';
        if (e.len >= 0x1B) smb_str(&e, 0x1A, part, sizeof(part));
        add_smb(k, "Part number", part);
        if (sp && sp < 100000) snprintf(k->sub, sizeof(k->sub), "%s, %u MT/s", jm ? jm : smb_good(mk) ? mk : "Maker unknown", sp);
        else snprintf(k->sub, sizeof(k->sub), "%s", jm ? jm : smb_good(mk) ? mk : "Maker unknown");
    }
    if (idx >= 0) d = &m->d[idx];                       /* add_dev may have moved the list */
    if (used && !unknown_size) {
        mb_text(t, sizeof(t), total_mb);
        add_val(d, "Installed memory", t, "Sum of the modules stored by the firmware (SMBIOS table)");
        snprintf(d->title, sizeof(d->title), "%s installed", t);
    } else if (used) add_unknown(d, "Installed memory", "The firmware did not store the size of every module");
    else add_unknown(d, "Installed memory", "The firmware's SMBIOS table lists no memory modules");
    if (listed) {
        snprintf(t, sizeof(t), slots && (unsigned)listed <= slots ? "%d of %u slots used" : "%d of %d slots used", used, slots && (unsigned)listed <= slots ? slots : (unsigned)listed);
        add_val(d, "Modules", t, SRC_SMB);
    } else add_unknown(d, "Modules", "The firmware's SMBIOS table lists no memory modules");
    if (mtype >= 0 && !mixed) add_val(d, "Type", mem_type_name(mtype), SRC_SMB);
    else add_unknown(d, "Type", mixed ? "The modules report different types" : "The firmware did not store a known memory type");
    if (speed && cspeed && cspeed != speed) {
        snprintf(t2, sizeof(t2), "%u MT/s (running at %u MT/s)", speed, cspeed);
        add_val(d, "Speed", t2, "Stored by the firmware (SMBIOS table); the slowest module counts");
    } else if (speed) {
        snprintf(t, sizeof(t), "%u MT/s", speed);
        add_val(d, "Speed", t, "Stored by the firmware (SMBIOS table); the slowest module counts");
    } else add_unknown(d, "Speed", "The firmware did not store it");
    if (max_kb) {
        mb_text(t, sizeof(t), max_kb / 1024);
        add_val(d, "Maximum supported", t, "Stored by the firmware (SMBIOS table)");
    }
    t[0] = '\0';
    if (speed) snprintf(t, sizeof(t), ", %u MT/s", speed);
    snprintf(d->sub, sizeof(d->sub), "%s%s, %d of %d slots used", mtype >= 0 && !mixed ? mem_type_name(mtype) : "Type unknown",
             t, used, slots && (unsigned)listed <= slots ? (int)slots : listed);
}

/* ---------- Graphics ---------- */

enum { G_UNKNOWN, G_INTEGRATED, G_DEDICATED, G_VIRTUAL };

/* From where the adapter sits, not from its model name. An AMD processor puts
 * its own functions (vendor 1022) in the same PCI device as its graphics. */
static int gpu_kind(const struct bus *b, const struct pci *g)
{
    int i;
    switch (g->ven) {
    case 0x1234: case 0x1AF4: case 0x1B36: case 0x15AD: case 0x80EE: case 0x1414: return G_VIRTUAL;
    case 0x8086: return g->bus == 0 ? G_INTEGRATED : G_DEDICATED;
    case 0x10DE: return g->bus == 0 ? G_UNKNOWN : G_DEDICATED;
    case 0x1002:
        if (g->bus == 0) return G_INTEGRATED;
        for (i = 0; i < b->npci; i++)
            if (b->pci[i].bus == g->bus && b->pci[i].slot == g->slot && b->pci[i].ven == 0x1022) return G_INTEGRATED;
        return G_DEDICATED;
    default: return G_UNKNOWN;
    }
}

/* One "key=value" line of /dev/gpuinfo; 0 = not there */
static int gpuinfo_get(const struct raw *r, const char *key, char *out, size_t n)
{
    const char *p = r->gpuinfo;
    size_t k = strlen(key);
    while (*p) {
        size_t len = strcspn(p, "\n");
        if (len > k && !strncmp(p, key, k) && p[k] == '=') { snprintf(out, n, "%.*s", (int)(len - k - 1), p + k + 1); return 1; }
        p += len + (p[len] == '\n');
    }
    return 0;
}

static void scan_gpu(struct model *m, const struct raw *r, const struct bus *b)
{
    int i;
    for (i = 0; i < b->npci; i++) {
        const struct pci *p = &b->pci[i];
        char model[160] = "", chip[96] = "", v[96], t[300], where[40] = "", gi[96], vram[48] = "";
        const char *lb, *rb;
        struct device *d;
        int kind;
        if (p->cls != 0x03) continue;
        /* "GB207 [GeForce RTX 5050]": chip, then the product in brackets */
        lb = strchr(p->dname, '[');
        rb = strrchr(p->dname, ']');
        if (lb && rb && rb > lb + 1) {
            snprintf(model, sizeof(model), "%.*s", (int)(rb - lb - 1), lb + 1);
            snprintf(chip, sizeof(chip), "%.*s", (int)(lb - p->dname), p->dname);
        } else snprintf(model, sizeof(model), "%s", p->dname);
        short_vendor(p->ven, p->vname, v, sizeof(v));
        if (model[0]) snprintf(t, sizeof(t), "%s %s", v, model);
        else pci_title(p, "graphics adapter", t, sizeof(t));
        d = add_dev(m, C_GPU, t);
        if (p->vname[0]) add_val(d, "Manufacturer", p->vname, "PCI device list, name from pci.ids; this is the chip's maker, not the card's brand");
        else add_unknown(d, "Manufacturer", WHY_LIST_PCI);
        if (model[0]) add_val(d, "Model", model, strchr(model, '/') ? "PCI device list, name from pci.ids; these models share one ID" : SRC_PCI);
        else add_unknown(d, "Model", WHY_LIST_PCI);
        if (chip[0]) add_val(d, "Graphics chip", chip, SRC_PCI);
        kind = gpu_kind(b, p);
        if (kind == G_UNKNOWN) add_unknown(d, "Kind", "Its place on the PCI bus does not tell");
        else add_val(d, "Kind", kind == G_INTEGRATED ? "Integrated" : kind == G_DEDICATED ? "Dedicated" : "Virtual",
                     kind == G_VIRTUAL ? "Its maker ID belongs to virtual machine software" : "From its place on the PCI bus");
        /* 42aw: the kernel reads the size from an NVIDIA card (the first one) */
        snprintf(t, sizeof(t), "%02x:%02x.%x ", p->bus, p->slot, p->func);
        if (p->ven == 0x10DE && gpuinfo_get(r, "pci", where, sizeof(where)) && !strncmp(where, t, strlen(t))) {
            if (gpuinfo_get(r, "vram_mb", gi, sizeof(gi)) && atoi(gi) > 0) snprintf(vram, sizeof(vram), "%.1f GB", atoi(gi) / 1024.0);
            if (gpuinfo_get(r, "pcie", gi, sizeof(gi))) add_val(d, "PCI Express link", gi, "From the card's PCI Express registers; the card slows the link down when it is idle");
        }
        if (vram[0]) add_val(d, "Video memory (VRAM)", vram, "Read from the card by the rozOS kernel (/dev/gpuinfo)");
        else add_na(d, "Video memory (VRAM)", "Only the graphics driver can measure it, and rozOS does not report it. It is never guessed from the model");
        /* Who made the card (or the computer, for built-in graphics): the PCI subsystem (1.1) */
        if (p->sv) {
            const char *lab = kind == G_INTEGRATED ? "Computer or board maker" : "Card brand";
            if (p->svname[0]) add_val(d, lab, p->svname, p->sv == p->ven ? "PCI subsystem ID, name from pci.ids; the chip maker made this card itself" : "PCI subsystem ID, name from pci.ids");
            else add_unknown(d, lab, "This subsystem ID is not in the pci.ids list, or the list is missing");
            if (p->subname[0]) add_val(d, kind == G_INTEGRATED ? "Built for" : "Card model", p->subname, "PCI subsystem ID, name from pci.ids");
            snprintf(t, sizeof(t), "%04x:%04x", p->sv, p->sd);
            add_val(d, "Subsystem ID", t, SRC_ID);
        } else add_unknown(d, kind == G_INTEGRATED ? "Computer or board maker" : "Card brand", "The card does not give a subsystem ID");
        add_pci_ids(d, p);
        snprintf(d->sub, sizeof(d->sub), "%s, %s%s",
                 kind == G_INTEGRATED ? "Integrated" : kind == G_DEDICATED ? "Dedicated" : kind == G_VIRTUAL ? "Virtual" : "Kind unknown",
                 vram[0] ? vram : "video memory not available", vram[0] ? " video memory" : "");
    }
}

/* ---------- Storage ---------- */

/* The maker, when the model text itself names it. A digit is required after
 * the short codes so that other names do not match by accident. */
static const char *drive_maker(const char *model)
{
    static const struct { const char *prefix, *maker; int digit; } t[] = {
        { "Samsung", "Samsung", 0 }, { "WDC", "Western Digital", 0 }, { "WD_", "Western Digital", 0 },
        { "WD ", "Western Digital", 0 }, { "Western Digital", "Western Digital", 0 }, { "WDS", "Western Digital", 1 },
        { "WD", "Western Digital", 1 }, { "Seagate", "Seagate", 0 }, { "ST", "Seagate", 1 },
        { "Kingston", "Kingston", 0 }, { "Crucial", "Crucial", 0 }, { "CT", "Crucial", 1 },
        { "Toshiba", "Toshiba", 0 }, { "KIOXIA", "Kioxia", 0 }, { "HGST", "HGST", 0 }, { "Hitachi", "Hitachi", 0 },
        { "INTEL", "Intel", 0 }, { "SanDisk", "SanDisk", 0 }, { "SK hynix", "SK hynix", 0 }, { "SKHynix", "SK hynix", 0 },
        { "Micron", "Micron", 0 }, { "ADATA", "ADATA", 0 }, { "XPG", "ADATA", 0 }, { "Lexar", "Lexar", 0 },
        { "PNY", "PNY", 0 }, { "Corsair", "Corsair", 0 }, { "Patriot", "Patriot", 0 }, { "TEAM", "Team Group", 0 },
        { "Transcend", "Transcend", 0 }, { "GIGABYTE", "Gigabyte", 0 }, { "SPCC", "Silicon Power", 0 },
        { "Netac", "Netac", 0 }, { "Sabrent", "Sabrent", 0 }, { "Apacer", "Apacer", 0 }, { "HIKSEMI", "Hiksemi", 0 },
        { "PLEXTOR", "Plextor", 0 }, { "LITEON", "Lite-On", 0 }, { "OCZ", "OCZ", 0 }, { "QEMU", "QEMU", 0 },
        { "VBOX", "VirtualBox", 0 }, { "VMware", "VMware", 0 }
    };
    size_t i;
    for (i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        size_t n = strlen(t[i].prefix);
        if (starts(model, t[i].prefix) && (!t[i].digit || isdigit((unsigned char)model[n]))) return t[i].maker;
    }
    return NULL;
}

static void scan_storage(struct model *m, const struct raw *r, const struct bus *b)
{
    int i, j, nvme_disks = 0, nvme_ctl = 0;
    const struct pci *nvme = NULL;
    for (i = 0; i < b->npci; i++) if (b->pci[i].cls == 1 && b->pci[i].sub == 8) { nvme_ctl++; nvme = &b->pci[i]; }
    for (i = 0; i < r->ndisks; i++) if (!r->disks[i].part_number && !strncmp(r->disks[i].name, "nvme", 4)) nvme_disks++;
    for (i = 0; i < r->ndisks; i++) {
        const struct rozos_diskinfo *k = &r->disks[i];
        const struct usb *u = NULL;
        char model[64], name[24], t[200], size[64];
        const char *maker, *iface = NULL;
        struct device *d;
        int is_nvme;
        if (k->part_number) continue;
        snprintf(t, sizeof(t), "%.*s", (int)sizeof(k->model), k->model);
        clean_copy(model, sizeof(model), t);
        snprintf(t, sizeof(t), "%.*s", (int)sizeof(k->name), k->name);
        clean_copy(name, sizeof(name), t);
        for (j = 0; j < b->nusb; j++) if (b->usb[j].disk[0] && !strcmp(b->usb[j].disk, name)) u = &b->usb[j];
        is_nvme = !strncmp(name, "nvme", 4);
        if (u) iface = "USB";
        else if (is_nvme) iface = "NVMe (PCI Express)";
        else if (!strncmp(name, "sd", 2) && !k->removable) iface = "SATA";
        else if (!strncmp(name, "vd", 2)) iface = "virtio (virtual machine)";   /* ধাপ ৪২ট */
        d = add_dev(m, C_STORAGE, model[0] ? model : is_nvme ? "NVMe drive" : "Drive");
        maker = drive_maker(model);
        if (maker) add_val(d, "Manufacturer", maker, "Named by the drive's model text");
        else if (u && u->vname[0]) add_val(d, "Manufacturer", u->vname, SRC_USBI);
        else if (is_nvme && nvme_ctl == 1 && nvme_disks == 1 && nvme->vname[0])
            add_val(d, "Manufacturer", nvme->vname, "Maker of the drive's NVMe controller, from pci.ids");
        else add_unknown(d, "Manufacturer", "The drive reports only a model, and it does not name a known maker");
        if (model[0]) add_val(d, "Model", model, "Reported by the drive");
        else add_unknown(d, "Model", "The drive did not report it");
        if (k->offline) add_unknown(d, "Capacity", "The drive is not answering");
        else if (k->sector_count && k->sector_size) {
            size_text(size, sizeof(size), k->sector_count * k->sector_size);
            add_val(d, "Capacity", size, "Reported by the drive");
        } else add_unknown(d, "Capacity", "The drive did not report it");
        if (iface) add_val(d, "Interface", iface, "rozOS disk list");
        else add_unknown(d, "Interface", "rozOS did not say how the drive is connected");
        if (is_nvme) add_val(d, "Kind", "Solid-state drive (SSD)", "NVMe drives are solid-state");
        else if (k->rotation == 1) add_val(d, "Kind", "Solid-state drive (SSD)", "Reported by the drive (it does not spin)");
        else if (k->rotation > 1) {
            snprintf(t, sizeof(t), "Hard disk, %d rpm", k->rotation);
            add_val(d, "Kind", t, "Reported by the drive");
        } else if (u) add_na(d, "Kind", "USB drive boxes do not pass on whether the drive inside is an SSD or a hard disk");
        else add_unknown(d, "Kind", "The drive did not say whether it is an SSD or a hard disk");
        add_val(d, "Removable", k->removable ? "Yes" : "No", "rozOS disk list");
        snprintf(t, sizeof(t), "/dev/%s", name);
        add_val(d, "Name in rozOS", t, "rozOS disk list");
        if (k->is_boot) add_val(d, "rozOS starts from it", "Yes", "rozOS disk list");
        snprintf(d->sub, sizeof(d->sub), "%s, %s", d->f[2].state == V_OK ? size : "Size unknown", iface ? iface : "interface unknown");
    }
}

/* ---------- Displays ---------- */

static void scan_display(struct model *m, const struct raw *r)
{
    static const char *const src = "Reported by the monitor (EDID)";
    struct device *d;
    char t[64], name[64] = "", code[4], t2[160];
    const unsigned char *e = r->edid;
    const char *mk = NULL;
    int ok = edid_ok(r);
    unsigned pw = 0, ph = 0;
    double hz = 0;
    if (!r->have_fb || !r->fb.width || !r->fb.height) return;
    snprintf(t, sizeof(t), "%u x %u", r->fb.width, r->fb.height);
    d = add_dev(m, C_DISPLAY, "Main display");
    if (ok) {                                           /* the EDID serial number is never read */
        edid_code(e, code);
        mk = edid_maker(code);
        snprintf(t2, sizeof(t2), "Reported by the monitor (EDID maker code %s)", code);
        if (mk) add_val(d, "Manufacturer", mk, t2);
        else { snprintf(t2, sizeof(t2), "Code %s", code); add_val(d, "Manufacturer", t2, "Reported by the monitor (EDID); this maker code is not in hwinfo's short list"); }
        if (edid_text(e, 0xFC, name, sizeof(name))) add_val(d, "Model", name, src);
        else add_unknown(d, "Model", "The monitor did not report a name");
        snprintf(t2, sizeof(t2), "%04X", w16(e + 10));
        add_val(d, "Product code", t2, src);
    } else {
        const char *why = r->edid_len ? "The monitor's EDID data is damaged (checksum)" : "The boot loader got no EDID data from the monitor or the firmware";
        add_unknown(d, "Manufacturer", why);
        add_unknown(d, "Model", why);
    }
    add_val(d, "Current resolution", t, "rozOS screen information; the monitor may support more");
    add_na(d, "Refresh rate", "The firmware does not tell rozOS the refresh rate of the mode in use; see the monitor's preferred mode");
    if (ok) {
        if (edid_mode(e, &pw, &ph, &hz)) {
            snprintf(t2, sizeof(t2), "%u x %u at %.0f Hz", pw, ph, hz);
            add_val(d, "Preferred mode", t2, "Reported by the monitor (EDID): its native mode");
        }
        if (e[21] && e[22]) {
            double in = sqrt((double)e[21] * e[21] + (double)e[22] * e[22]) / 2.54;
            snprintf(t2, sizeof(t2), "%.1f inch (%u x %u cm)", in, e[21], e[22]);
            add_val(d, "Screen size", t2, "Reported by the monitor (EDID), rounded to whole centimetres");
        }
        if (e[20] & 0x80) {
            static const char *const ifc[] = { NULL, "DVI", "HDMI", "HDMI", "MDDI", "DisplayPort" };
            int k = e[20] & 15;
            const char *c = edid_hdmi(r) ? "HDMI" : e[18] == 1 && e[19] >= 4 && k >= 1 && k <= 5 ? ifc[k] : NULL;
            snprintf(t2, sizeof(t2), "Digital%s%s", c ? ", " : "", c ? c : "");
            add_val(d, "Input", t2, c ? "Reported by the monitor (EDID); a cable adapter can change what is in use" : src);
        } else add_val(d, "Input", "Analogue (VGA)", src);
        if (e[17] && e[16] != 0xFF) {
            if (e[16] >= 1 && e[16] <= 54) snprintf(t2, sizeof(t2), "Week %u, %u", e[16], 1990u + e[17]);
            else snprintf(t2, sizeof(t2), "%u", 1990u + e[17]);
            add_val(d, "Made", t2, src);
        } else if (e[16] == 0xFF) { snprintf(t2, sizeof(t2), "%u (model year)", 1990u + e[17]); add_val(d, "Made", t2, src); }
        snprintf(t2, sizeof(t2), "%u.%u", e[18], e[19]);
        add_val(d, "EDID version", t2, src);
        if (name[0]) snprintf(d->title, sizeof(d->title), "%s%s%s", mk && !has(name, mk) ? mk : "", mk && !has(name, mk) ? " " : "", name);
        else if (mk) snprintf(d->title, sizeof(d->title), "%s monitor", mk);
    }
    if (ok && pw) snprintf(d->sub, sizeof(d->sub), "%s, native %u x %u at %.0f Hz", t, pw, ph, hz);
    else snprintf(d->sub, sizeof(d->sub), "%s, %s", t, ok ? "native mode not reported" : "maker and model unknown");
    snprintf(t, sizeof(t), "%u bits per pixel", r->fb.bpp);
    if (r->fb.bpp) add_val(d, "Colour depth", t, "rozOS screen information");
    add_na(d, "Other monitors", "rozOS uses one screen and does not detect others");
}

/* ---------- Peripherals ---------- */

/* What a USB device is. rozOS knows the first group; for the rest its own
 * name or usb.ids may say. */
static const char *usb_what(const struct usb *u, const char **source)
{
    char s[240];
    *source = "rozOS USB device list";
    if (!strcmp(u->kind, "keyboard")) return "Keyboard";
    if (!strcmp(u->kind, "mouse")) return "Mouse";
    if (!strcmp(u->kind, "storage")) return "USB drive";
    if (!strcmp(u->kind, "hub")) return "USB hub";
    if (!strcmp(u->kind, "bluetooth")) return "Bluetooth adapter";
    if (!strcmp(u->kind, "wifi")) return "Wi-Fi adapter";
    if (!strcmp(u->kind, "network")) return "USB network (phone or adapter)";   /* ধাপ ৪১ষ */
    if (!strcmp(u->kind, "phone")) return has(u->name, "camera") || has(u->name, "dji") ? "Camera" : "Phone (files with MTP)";
    if (!strcmp(u->kind, "camera")) return "Webcam";                    /* ধাপ ৪২ছ */
    snprintf(s, sizeof(s), "%s %s", u->name, u->dname);
    *source = "From the device's name";
    if (!strcmp(u->kind, "audio")) {
        if (has(s, "webcam") || has(s, "camera")) return "Webcam with microphone";   /* ধাপ ৪২ছ */
        if (has(s, "headset")) return "Headset";
        if (has(s, "headphone") || has(s, "earphone")) return "Headphones";
        if (has(s, "speaker")) return "Speakers";
        if (has(s, "microphone") || has(s, " mic ")) return "Microphone";
        *source = "rozOS USB device list";
        return "Audio device";
    }
    if (has(s, "webcam") || has(s, "camera") || has(s, "facetime")) return "Webcam";
    if (has(s, "printer") || has(s, "laserjet") || has(s, "deskjet") || has(s, "officejet") || has(s, "pixma") || has(s, "ecotank")) return "Printer";
    if (has(s, "gamepad") || has(s, "joystick") || has(s, "xbox") || has(s, "dualshock") || has(s, "dualsense") ||
        has(s, "wireless controller") || has(s, "game controller") || has(s, "racing wheel")) return "Game controller";
    if (has(s, "tablet")) return "Tablet";
    if (has(s, "scanner")) return "Scanner";
    if (has(s, "bluetooth")) return "Bluetooth adapter";
    if (has(s, "keyboard")) return "Keyboard";
    if (has(s, "mouse")) return "Mouse";
    return NULL;
}

/* One device row of `bt devices`:
 * "AA:BB:CC:DD:EE:FF  classic   -60  headphones      connected  JBL TUNE" */
struct btdev { char addr[20], type[16], kind[32], state[16], name[96]; };

static int parse_bt_row(const char *s, struct btdev *b)
{
    char rssi[12];
    unsigned v;
    memset(b, 0, sizeof(*b));
    s = take_word(s, b->addr, sizeof(b->addr));
    if (strlen(b->addr) != 17 || b->addr[2] != ':' || b->addr[14] != ':' || !hex_n(b->addr, 2, &v)) return 0;
    s = take_word(s, b->type, sizeof(b->type));
    s = take_word(s, rssi, sizeof(rssi));
    s = take_word(s, b->kind, sizeof(b->kind));
    s = take_word(s, b->state, sizeof(b->state));
    if (!b->state[0]) return 0;
    clean_copy(b->name, sizeof(b->name), s);
    if (!strcmp(b->name, "(no name)")) b->name[0] = '\0';
    return 1;
}

static int bt_connected(const struct btdev *b) { return !strcmp(b->state, "connected") || !strcmp(b->state, "audio"); }

static void add_bt_device(struct model *m, int cat, const struct btdev *b)
{
    char t[160], kind[32];
    struct device *d;
    snprintf(kind, sizeof(kind), "%s", b->kind);
    kind[0] = (char)toupper((unsigned char)kind[0]);
    if (b->name[0]) snprintf(t, sizeof(t), "%s", b->name);
    else snprintf(t, sizeof(t), "Bluetooth %s without a name", b->kind);
    d = add_dev(m, cat, t);
    add_val(d, "Type", kind, "Reported by the device over Bluetooth");
    add_na(d, "Manufacturer", "rozOS does not report the maker of Bluetooth devices");
    if (b->name[0]) add_val(d, "Model", b->name, "The name the device gives itself; its owner can change it");
    else add_unknown(d, "Model", "The device did not report a name");
    add_val(d, "Connection", !strcmp(b->type, "BLE") ? "Bluetooth Low Energy" : "Bluetooth", "rozOS Bluetooth service");
    add_val(d, "State", bt_connected(b) ? "Connected" : "Paired, not connected", "rozOS Bluetooth service");
    snprintf(d->sub, sizeof(d->sub), "%s, %s", kind, bt_connected(b) ? "connected by Bluetooth" : "paired, not connected");
}

/* A device can be in both outputs (status and devices): keep the first. */
static int each_bt(const char *text, struct btdev *out, int max)
{
    char line[300];
    int n = 0, i;
    while (n < max && next_line(&text, line, sizeof(line))) {
        if (!parse_bt_row(line, &out[n])) continue;
        for (i = 0; i < n; i++) if (!strcmp(out[i].addr, out[n].addr)) break;
        if (i == n) n++;
    }
    return n;
}

static void scan_peripherals(struct model *m, const struct raw *r, const struct bus *b)
{
    struct btdev bt[32];
    int i, n;
    for (i = 0; i < b->nusb; i++) {
        const struct usb *u = &b->usb[i];
        const char *src, *what = usb_what(u, &src);
        char t[160];
        struct device *d;
        usb_title(u, what ? what : "USB device", t, sizeof(t));
        d = add_dev(m, C_PERIPH, t);
        if (what) add_val(d, "Type", what, src);
        else add_unknown(d, "Type", "rozOS has no driver for it, and its name does not say");
        add_usb_names(d, u);
        add_usb_ids(d, u);
        snprintf(d->sub, sizeof(d->sub), "%s, USB", what ? what : "Type unknown");
    }
    for (i = 0; r->boot && i < 2; i++) {
        struct device *d;
        const char *what = i ? "Mouse" : "Keyboard";
        if (!strstr(r->boot, i ? "[ OK ] PS/2 mouse" : "[ OK ] PS/2 keyboard")) continue;
        d = add_dev(m, C_PERIPH, i ? "PS/2 mouse" : "PS/2 keyboard");
        add_val(d, "Type", what, "rozOS start-up log");
        add_na(d, "Manufacturer", "PS/2 devices do not report it");
        add_na(d, "Model", "PS/2 devices do not report it");
        add_val(d, "Connection", "PS/2", "rozOS start-up log; some firmware shows a USB device or a laptop's own as PS/2");
        snprintf(d->sub, sizeof(d->sub), "%s, PS/2", what);
    }
    n = r->bt ? each_bt(r->bt, bt, 32) : 0;
    for (i = 0; i < n; i++) if (bt_connected(&bt[i])) add_bt_device(m, C_PERIPH, &bt[i]);
}

/* ---------- Ports ---------- */

static const char *port_type_name(int t)
{
    switch (t) {
    case 0x10: return "USB";
    case 0x1F: return "Network";
    case 0x1D: return "Audio";
    case 0x1C: return "Video";
    case 0x0D: return "Keyboard (PS/2)";
    case 0x0E: return "Mouse (PS/2)";
    case 0x09: case 0x0A: case 0x0B: case 0x0C: return "Serial";
    case 0x01: case 0x02: case 0x03: case 0x04: case 0x05: return "Parallel (printer)";
    case 0x11: return "FireWire";
    case 0x20: return "SATA";
    case 0x23: return "Thunderbolt";
    case 0x1E: return "Modem";
    default: return NULL;
    }
}

static const char *connector_name(int c)
{
    switch (c) {
    case 0x23: return "USB-C";
    case 0x12: return "USB (shape not stated)";
    case 0x0B: return "RJ-45 (network)";
    case 0x1F: return "Mini-jack (3.5 mm)";
    case 0x0F: return "PS/2";
    case 0x07: return "DB-15 (VGA)";
    case 0x08: case 0x09: return "DB-9";
    case 0x22: return "SATA";
    case 0x21: return "IEEE 1394";
    default: return NULL;
    }
}

static void scan_ports(struct model *m, const struct raw *r, const struct bus *b)
{
    int i, nup, nxhci = 0;
    char t[200], line[300];
    const char *p;
    struct device *d = add_dev(m, C_PORTS, "Ports on the case");
    long sum_idx = m->d && d >= m->d && d < m->d + m->n ? (long)(d - m->d) : -1;
    struct uport up[256];
    struct smb sm;
    struct smbent e;
    long pos = 0;
    int kinds[9] = { 0 }, nfw = 0;
    static const char *const kname[9] = { "USB", "network", "audio", "video", "PS/2", "serial", "other", "USB-C", "SATA" };

    nup = parse_uports(r->usbports, up, 256);
    /* The firmware's list of connectors (type 8) */
    if (smb_open(r, &sm))
        while (smb_next(&sm, &pos, 8, &e)) {
            char iref[64], eref[64], title[160];
            int ext = smb_byte(&e, 7), pt = smb_byte(&e, 8), k;
            const char *tn = port_type_name(pt), *cn = connector_name(ext);
            smb_str(&e, 4, iref, sizeof(iref));
            smb_str(&e, 6, eref, sizeof(eref));
            if (ext <= 0 && !smb_good(eref)) continue;          /* only connectors on the outside */
            nfw++;
            k = pt == 0x10 ? (ext == 0x23 ? 7 : 0) : pt == 0x1F ? 1 : pt == 0x1D ? 2 : pt == 0x1C ? 3 :
                pt == 0x0D || pt == 0x0E ? 4 : pt >= 0x09 && pt <= 0x0C ? 5 : pt == 0x20 ? 8 : 6;
            kinds[k]++;
            snprintf(title, sizeof(title), "%s port%s%s%s", tn ? tn : "Other", smb_good(eref) || smb_good(iref) ? " (" : "",
                     smb_good(eref) ? eref : smb_good(iref) ? iref : "", smb_good(eref) || smb_good(iref) ? ")" : "");
            d = add_dev(m, C_PORTS, title);
            add_val(d, "Kind", tn ? tn : "Other port", "Listed by the firmware (SMBIOS table); the list can be incomplete or old");
            if (cn) add_val(d, "Connector shape", cn, SRC_SMB);
            else add_unknown(d, "Connector shape", "The firmware did not store it");
            if (smb_good(eref)) add_val(d, "Label outside", eref, SRC_SMB);
            if (smb_good(iref)) add_val(d, "Label on the board", iref, SRC_SMB);
            add_na(d, "Connected device", "The firmware's list does not say which USB port of the controller this is");
            snprintf(d->sub, sizeof(d->sub), "%s, listed by the firmware", cn ? cn : tn ? tn : "Port");
        }
    d = sum_idx >= 0 ? &m->d[sum_idx] : d;
    if (nfw) {
        size_t q;
        int first = 1;
        snprintf(t, sizeof(t), "%d:", nfw);
        for (i = 0; i < 9; i++) {
            if (!kinds[i]) continue;
            q = strlen(t);
            snprintf(t + q, sizeof(t) - q, "%s %d %s", first ? "" : ",", kinds[i], kname[i]);
            first = 0;
        }
        add_val(d, "Number of ports", t, "Listed by the firmware (SMBIOS table); the list can be incomplete or old");
    } else add_unknown(d, "Number of ports", smb_open(r, &sm) ? "The firmware's SMBIOS table lists no connectors" : WHY_SMB);
    if (nup) {
        int f3 = 0, n3 = 0, f2 = 0, n2 = 0, inner = 0;
        for (i = 0; i < nup; i++) {
            if (up[i].builtin) { inner++; continue; }
            if (up[i].ver == 3) { n3++; f3 += !up[i].used; }
            else { n2++; f2 += !up[i].used; }
        }
        snprintf(t, sizeof(t), "USB 3: %d of %d free, USB 2: %d of %d free", f3, n3, f2, n2);
        add_val(d, "Unused ports", t, "Counted by the USB controllers. A USB 3 socket counts once as USB 3 and once as USB 2; some ports are inside the case");
        if (inner) { snprintf(t, sizeof(t), "%d", inner); add_val(d, "Built-in USB ports", t, "Marked as not removable by the USB controller (a webcam, card reader or Bluetooth inside)"); }
        snprintf(d->sub, sizeof(d->sub), "USB 3: %d of %d free, USB 2: %d of %d free", f3, n3, f2, n2);
    } else {
        add_unknown(d, "Unused ports", "The USB controllers did not report their ports");
        snprintf(d->sub, sizeof(d->sub), nfw ? "%d ports listed by the firmware" : "The full list and unused ports are unknown", nfw);
    }

    /* Physical ports known to exist because something is plugged in. */
    for (i = 0; i < b->nusb; i++) {
        const struct usb *u = &b->usb[i];
        if (u->hubpath[0]) continue;                    /* that port belongs to the hub */
        snprintf(t, sizeof(t), "USB port %d on controller %d", u->port, u->ctl);
        d = add_dev(m, C_PORTS, t);
        add_val(d, "Kind", "USB port, in use", "USB device list; it can also be a connector inside the case");
        usb_title(u, "USB device", t, sizeof(t));
        add_val(d, "Connected device", t, u->name[0] ? SRC_USB : SRC_USBI);
        for (nxhci = 0; nxhci < nup; nxhci++)
            if (up[nxhci].ctl == u->ctl && up[nxhci].port == u->port && up[nxhci].ver) {
                add_val(d, "Port kind", up[nxhci].ver == 3 ? "USB 3 port" : "USB 2 port", "Reported by the USB controller");
                break;
            }
        nxhci = 0;
        if (strcmp(u->speed, "?")) add_val(d, "Link speed", u->speed, "Speed of the connected device; the port may be faster");
        else add_unknown(d, "Link speed", "The USB controller did not report it");
        add_na(d, "Connector shape", "rozOS does not say whether it is USB-A or USB-C");
        snprintf(d->sub, sizeof(d->sub), "In use: %.140s", t);
    }
    /* Audio jacks: "hda: codec 0 pin 0x3 (line out, jack) -> DAC ..." */
    p = r->boot;
    while (p && next_line(&p, line, sizeof(line))) {
        const char *pin = strstr(line, " pin 0x"), *lp, *e;
        char what[32];
        int rec = strstr(line, "hda: record from pin") != NULL;
        if (!strstr(line, "hda: ") || !pin || !(lp = strchr(pin, '('))) continue;
        if (rec) {
            e = strchr(lp, ')');
            if (!e || strstr(lp, "built-in")) continue;
        } else {
            e = strstr(lp, ", jack)");
            if (!e) continue;
        }
        snprintf(what, sizeof(what), "%.*s", (int)(e - lp - 1), lp + 1);
        if (!what[0]) continue;
        what[0] = (char)toupper((unsigned char)what[0]);
        snprintf(t, sizeof(t), "%s%s", what, strstr(what, "jack") ? "" : " jack");
        d = add_dev(m, C_PORTS, t);
        add_val(d, "Kind", "Audio jack", "Reported by the audio chip");
        add_na(d, "Connected device", "rozOS does not say whether something is plugged in");
        snprintf(d->sub, sizeof(d->sub), "Audio jack, use not available");
    }
    if (r->have_fb && r->fb.width) {
        d = add_dev(m, C_PORTS, "Display output");
        add_val(d, "Kind", "Display output, in use", "rozOS has a screen");
        add_na(d, "Connector", "rozOS does not say whether it is HDMI, DisplayPort or another kind");
        snprintf(d->sub, sizeof(d->sub), "In use, connector kind not available");
    }
    /* Controllers: the chips behind the ports. */
    for (i = 0; i < b->npci; i++) {
        const struct pci *q = &b->pci[i];
        const char *what = NULL;
        if (q->cls == 0x0C && q->sub == 0x03)
            what = q->prog == 0x30 ? "USB 3 controller (xHCI)" : q->prog == 0x20 ? "USB 2 controller (EHCI)" :
                   q->prog == 0x40 ? "USB4 controller" : q->prog == 0xFE ? NULL : "USB 1 controller";
        else if (q->cls == 0x01 && q->sub == 0x06) what = "SATA controller";
        else if (q->cls == 0x0C && q->sub == 0x00) what = "FireWire controller";
        if (!what) continue;
        pci_title(q, what, t, sizeof(t));
        d = add_dev(m, C_PORTS, t);
        add_val(d, "Kind", what, "PCI device list; the chip that runs the ports, not a port");
        add_pci_names(d, q);
        if (q->cls == 0x0C && q->sub == 0x03 && q->prog == 0x30) {
            /* rozOS numbers its xHCI controllers in PCI order */
            int k, c3 = 0, c2 = 0, used = 0;
            for (k = 0; k < nup; k++) {
                if (up[k].ctl != nxhci) continue;
                if (up[k].ver == 3) c3++; else c2++;
                used += up[k].used;
            }
            if (c3 + c2) {
                snprintf(t, sizeof(t), "%d USB 3 + %d USB 2 (%d in use)", c3, c2, used);
                add_val(d, "Number of ports", t, "Reported by the controller; a USB 3 socket counts as one of each");
                snprintf(t, sizeof(t), "%d", nxhci);
                add_val(d, "Number in rozOS", t, "rozOS USB controller number");
            } else add_unknown(d, "Number of ports", "The controller did not report them");
            nxhci++;
        } else add_na(d, "Number of ports", "rozOS does not report it");
        add_pci_ids(d, q);
        snprintf(d->sub, sizeof(d->sub), "%s", what);
    }
}

/* ---------- Network ---------- */

static unsigned driver_vendor(const char *drv)
{
    if (starts(drv, "rtl") || starts(drv, "r8")) return 0x10EC;
    if (starts(drv, "e1000") || starts(drv, "igb") || starts(drv, "igc")) return 0x8086;
    if (starts(drv, "virtio")) return 0x1AF4;
    return 0;
}

static void add_netinfo(struct device *d, const struct rozos_netinfo *n)
{
    char t[64];
    snprintf(t, sizeof(t), "%.*s", (int)sizeof(n->name), n->name);
    add_val(d, "Name in rozOS", t, "rozOS network information");
    snprintf(t, sizeof(t), "%.*s", (int)sizeof(n->driver), n->driver);
    add_val(d, "Driver", t, "rozOS network information");
    add_val(d, "Link", n->link_up ? "Connected" : "Not connected", "rozOS network information");
    snprintf(t, sizeof(t), "%02X:%02X:%02X:%02X:%02X:%02X", n->mac[0], n->mac[1], n->mac[2], n->mac[3], n->mac[4], n->mac[5]);
    add_val(d, "Hardware address", t, "rozOS network information; left out of the copied report")->priv = 1;
}

static void scan_network(struct model *m, const struct raw *r, const struct bus *b)
{
    int used[8] = { 0 }, i, j;
    char t[300];
    for (i = 0; i < b->npci; i++) {
        const struct pci *p = &b->pci[i];
        const struct rozos_netinfo *ni = NULL;
        const char *what;
        struct device *d;
        if (p->cls != 0x02 && !(p->cls == 0x0D && p->sub != 0x11)) continue;
        what = p->cls == 0x02 && p->sub == 0x00 ? "Ethernet adapter" :
               p->cls == 0x02 && p->sub != 0x80 ? "Network adapter" :
               has(p->dname, "wi-fi") || has(p->dname, "wireless") || has(p->dname, "802.11") || has(p->dname, "wifi") ? "Wi-Fi adapter" : "Network adapter";
        pci_title(p, what, t, sizeof(t));
        d = add_dev(m, C_NET, t);
        add_val(d, "Type", what, SRC_ID);
        add_pci_names(d, p);
        add_val(d, "Connection", "PCI Express / PCI", SRC_ID);
        if (p->cls == 0x02 && p->sub == 0x00) {
            for (j = 0; j < r->nnet && !ni; j++)
                if (!used[j] && driver_vendor(r->net[j].driver) == p->ven) { ni = &r->net[j]; used[j] = 1; }
        }
        if (ni) add_netinfo(d, ni);
        else add_unknown(d, "Link", "No rozOS driver is using this adapter");
        add_pci_ids(d, p);
        snprintf(d->sub, sizeof(d->sub), "%s, %s", what, ni ? (ni->link_up ? "connected" : "not connected") : "no rozOS driver");
    }
    for (i = 0; i < b->nusb; i++) {
        const struct usb *u = &b->usb[i];
        const struct rozos_netinfo *ni = NULL;
        struct device *d;
        int un = !strcmp(u->kind, "network");            /* ধাপ ৪১ষ: ফোনের USB tethering, USB LAN */
        const char *what = un ? "USB network (phone or adapter)" : "Wi-Fi adapter", *drv = un ? "usb-net" : "wifi";
        if (strcmp(u->kind, "wifi") && !un) continue;
        usb_title(u, what, t, sizeof(t));
        d = add_dev(m, C_NET, t);
        add_val(d, "Type", what, "rozOS USB device list");
        add_usb_names(d, u);
        add_usb_ids(d, u);
        for (j = 0; j < r->nnet && !ni; j++) if (!used[j] && !strcmp(r->net[j].driver, drv)) { ni = &r->net[j]; used[j] = 1; }
        if (ni) add_netinfo(d, ni);
        snprintf(d->sub, sizeof(d->sub), un ? "USB network, %s" : "Wi-Fi adapter, USB", ni && ni->link_up ? "connected" : "not connected");
    }
    /* What is left has a driver but no adapter we could match. rozOS always
     * lists "wifi", "bt-pan" and "usb-net" connections, also without any such hardware. */
    for (j = 0; j < r->nnet; j++) {
        struct device *d;
        char drv[20];
        if (used[j] || !strcmp(r->net[j].driver, "wifi") || !strcmp(r->net[j].driver, "bt-pan") ||
            !strcmp(r->net[j].driver, "usb-net") ||      /* ধাপ ৪১ষ */
            !strcmp(r->net[j].driver, "loopback") || !strcmp(r->net[j].name, "lo")) continue;
        snprintf(drv, sizeof(drv), "%.*s", (int)sizeof(r->net[j].driver), r->net[j].driver);
        snprintf(t, sizeof(t), "Network connection %.*s", (int)sizeof(r->net[j].name), r->net[j].name);
        d = add_dev(m, C_NET, t);
        add_unknown(d, "Model", "rozOS does not say which device this connection uses");
        add_netinfo(d, &r->net[j]);
        snprintf(d->sub, sizeof(d->sub), "Driver %s", drv);
    }
}

/* ---------- Bluetooth ---------- */

static void scan_bluetooth(struct model *m, const struct raw *r, const struct bus *b)
{
    struct btdev bt[32];
    char ver[32] = "", maker[96] = "", line[300], t[200];
    const char *p = r->bt, *src;
    int i, n, adapters = 0;
    /* "Adapter: AA:BB:.. "name", Bluetooth 5.0, Realtek" */
    while (p && next_line(&p, line, sizeof(line))) {
        const char *q = strstr(line, "\", Bluetooth ");
        if (strncmp(line, "Adapter: ", 9) || !q) continue;
        q += 13;
        i = (int)strcspn(q, ",");
        snprintf(ver, sizeof(ver), "%.*s", i, q);
        if (q[i] == ',') clean_copy(maker, sizeof(maker), q + i + 1);
        break;
    }
    for (i = 0; i < b->nusb; i++) {
        const struct usb *u = &b->usb[i];
        const char *what = usb_what(u, &src);
        struct device *d;
        if (!what || strcmp(what, "Bluetooth adapter")) continue;
        usb_title(u, "Bluetooth adapter", t, sizeof(t));
        d = add_dev(m, C_BT, t);
        add_val(d, "Type", "Bluetooth adapter", src);
        add_usb_names(d, u);
        if (!strcmp(u->kind, "bluetooth") && !adapters) {
            if (ver[0]) add_val(d, "Bluetooth version", ver, "Reported by the adapter");
            else add_unknown(d, "Bluetooth version", "The Bluetooth service is not running or has no answer yet");
            /* 1.1: "other" or "unknown" is not a maker name */
            if (maker[0] && strcasecmp(maker, "other") && strcasecmp(maker, "unknown") && strcmp(maker, "?"))
                add_val(d, "Chip maker", maker, "Reported by the adapter");
        }
        adapters++;
        add_usb_ids(d, u);
        snprintf(d->sub, sizeof(d->sub), ver[0] ? "Adapter, Bluetooth %s, USB" : "Adapter, USB", ver);
    }
    for (i = 0; i < b->npci; i++) {
        const struct pci *q = &b->pci[i];
        struct device *d;
        if (q->cls != 0x0D || q->sub != 0x11) continue;
        pci_title(q, "Bluetooth adapter", t, sizeof(t));
        d = add_dev(m, C_BT, t);
        add_val(d, "Type", "Bluetooth adapter", SRC_ID);
        add_pci_names(d, q);
        add_pci_ids(d, q);
        snprintf(d->sub, sizeof(d->sub), "Adapter, PCI Express");
    }
    n = r->bt ? each_bt(r->bt, bt, 32) : 0;
    for (i = 0; i < n; i++) if (bt_connected(&bt[i])) add_bt_device(m, C_BT, &bt[i]);
    for (i = 0; i < n; i++) if (!strcmp(bt[i].state, "paired")) add_bt_device(m, C_BT, &bt[i]);
}

/* ---------- Audio ---------- */

static int hda_codec_name(unsigned id, char *out, size_t n)
{
    unsigned v = id >> 16, c = id & 0xFFFF;
    const char *maker = v == 0x10EC ? "Realtek" : v == 0x1002 ? "AMD" : v == 0x10DE ? "NVIDIA" : v == 0x8086 ? "Intel" :
                        v == 0x1013 ? "Cirrus Logic" : v == 0x11D4 ? "Analog Devices" : v == 0x14F1 ? "Conexant" :
                        v == 0x1106 ? "VIA" : v == 0x1102 ? "Creative" : v == 0x111D ? "IDT" : v == 0x1AF4 ? "QEMU" : NULL;
    if (!maker) return 0;
    if (v == 0x10EC) {
        /* Realtek's number is the chip's name, except for these */
        if (c == 0x0899) { snprintf(out, n, "Realtek ALC898"); return 1; }
        if (c == 0x0900) { snprintf(out, n, "Realtek ALC1150"); return 1; }
        if (c == 0x0B00) { snprintf(out, n, "Realtek ALC1200"); return 1; }
        if (c == 0x1168 || c == 0x1220) { snprintf(out, n, "Realtek ALC1220"); return 1; }
        if (c >= 0x0200 && c < 0x0899) { snprintf(out, n, "Realtek ALC%x", c); return 1; }
    }
    snprintf(out, n, "%s audio chip (%08x)", maker, id);
    return 1;
}

static void scan_audio(struct model *m, const struct raw *r, const struct bus *b)
{
    int n, i, j;
    char t[300];
    for (n = 0; n < b->npci * 2; n++) {                     /* twice: graphics cards' audio comes last */
        const struct pci *p = &b->pci[i = n % b->npci];
        const char *what = "Audio controller";
        struct device *d;
        char ids[32], line[300], jacks[160] = "", codec[96] = "";
        const char *q = r->boot;
        int mine = 0;
        if (p->cls != 0x04 || p->sub == 0x00) continue;
        for (j = 0; j < b->npci; j++)
            if (b->pci[j].cls == 0x03 && b->pci[j].bus == p->bus && b->pci[j].slot == p->slot) what = "Graphics card audio (HDMI / DisplayPort)";
        if ((what[0] == 'G') != (n >= b->npci)) continue;
        pci_title(p, "audio device", t, sizeof(t));
        d = add_dev(m, C_AUDIO, t);
        add_val(d, "Type", what, SRC_ID);
        add_pci_names(d, p);
        /* The log lines after "hda: VVVV:DDDD gcap" belong to this controller. */
        snprintf(ids, sizeof(ids), "hda: %04x:%04x ", p->ven, p->dev);
        while (q && next_line(&q, line, sizeof(line))) {
            const char *h = strstr(line, "hda: "), *c;
            unsigned v;
            if (!h) continue;
            if (hex_n(h + 5, 4, &v) && h[9] == ':') { mine = strstr(line, ids) != NULL; continue; }
            if (!mine) continue;
            c = strstr(h, " id ");
            if (strstr(h, "hda: codec ") && c && hex_n(c + 4, 8, &v)) { if (!codec[0]) hda_codec_name(v, codec, sizeof(codec)); continue; }
            c = strstr(h, " pin 0x") ? strchr(h, '(') : NULL;
            if (c) {
                size_t k = strlen(jacks), w = strcspn(c + 1, ",)");
                if (w && k + w + 3 < sizeof(jacks)) snprintf(jacks + k, sizeof(jacks) - k, "%s%.*s", k ? ", " : "", (int)w, c + 1);
            }
        }
        if (codec[0]) add_val(d, "Audio chip", codec, "Reported by the audio controller, from the rozOS start-up log");
        if (jacks[0]) { jacks[0] = (char)toupper((unsigned char)jacks[0]); add_val(d, "Inputs and outputs", jacks, "Reported by the audio chip"); }
        add_val(d, "Connection", "PCI Express / PCI", SRC_ID);
        add_pci_ids(d, p);
        snprintf(d->sub, sizeof(d->sub), codec[0] ? "%s, %s" : "%s", what, codec);
    }
    for (i = 0; i < b->nusb; i++) {
        const struct usb *u = &b->usb[i];
        const char *src, *what = usb_what(u, &src);
        struct device *d;
        if (strcmp(u->kind, "audio")) continue;
        usb_title(u, "audio device", t, sizeof(t));
        d = add_dev(m, C_AUDIO, t);
        add_val(d, "Type", what ? what : "Audio device", src);
        add_usb_names(d, u);
        add_usb_ids(d, u);
        snprintf(d->sub, sizeof(d->sub), "%s, USB", what ? what : "Audio device");
    }
    if (r->bt) {
        struct btdev bt[32];
        n = each_bt(r->bt, bt, 32);
        for (i = 0; i < n; i++)
            if (bt_connected(&bt[i]) && (has(bt[i].kind, "head") || has(bt[i].kind, "speaker") || has(bt[i].kind, "audio") || has(bt[i].kind, "hands-free")))
                add_bt_device(m, C_AUDIO, &bt[i]);
    }
}

/* ---------- All of them ---------- */

static struct model *build_model(const struct raw *r, const struct ids *pci, const struct ids *usb)
{
    struct model *m = (struct model *)calloc(1, sizeof(*m));
    struct bus *b = (struct bus *)malloc(sizeof(*b));
    if (!m || !b) { free(m); free(b); return NULL; }
    m->have_pci_ids = pci->vend != NULL;
    m->have_usb_ids = usb->vend != NULL;
    parse_buses(b, r, pci, usb);
    scan_cpu(m, r);
    scan_board(m, r, b);
    scan_ram(m, r);
    scan_gpu(m, r, b);
    scan_storage(m, r, b);
    scan_display(m, r);
    scan_peripherals(m, r, b);
    scan_ports(m, r, b);
    scan_network(m, r, b);
    scan_bluetooth(m, r, b);
    scan_audio(m, r, b);
    free(b);
    return m;
}

static void (*gather_from)(struct raw *) = gather;

/* bt: what read_bluetooth returned; freed here. */
static struct model *scan_all(char *bt)
{
    struct raw r;
    struct ids pci, usb;
    struct model *m;
    gather_from(&r);
    if (!r.bt) r.bt = bt;
    else free(bt);
    ids_load(&pci, "pci.ids");
    ids_load(&usb, "usb.ids");
    m = build_model(&r, &pci, &usb);
    ids_free(&pci);
    ids_free(&usb);
    raw_free(&r);
    return m;
}

/* ====================================================================
 * Text report
 * ==================================================================== */

struct buf { char *p; size_t n, cap; };

static void buf_add(struct buf *b, const char *s)
{
    size_t k = strlen(s);
    if (b->n + k + 1 > b->cap) {
        size_t cap = (b->cap ? b->cap * 2 : 8192) + k;
        char *q = (char *)realloc(b->p, cap);
        if (!q) return;
        b->p = q;
        b->cap = cap;
    }
    memcpy(b->p + b->n, s, k + 1);
    b->n += k;
}

/* malloc'ed text; hardware addresses are left out */
static char *report(const struct model *m)
{
    struct buf b = { NULL, 0, 0 };
    char line[600];
    int c, i, j;
    buf_add(&b, "Hardware Information " HW_VERSION " (rozOS)\n");
    if (m->failed) buf_add(&b, LOW_MEMORY "\n");
    if (!m->have_pci_ids) buf_add(&b, "pci.ids was not found: PCI devices are shown by ID number.\n");
    if (!m->have_usb_ids) buf_add(&b, "usb.ids was not found: some USB makers are unknown.\n");
    for (c = 0; c < C_COUNT; c++) {
        snprintf(line, sizeof(line), "\n== %s ==\n", cat_name[c]);
        buf_add(&b, line);
        if (!cat_count(m, c)) { snprintf(line, sizeof(line), "%s\n", cat_none[c]); buf_add(&b, line); }
        for (i = 0; i < m->n; i++) {
            const struct device *d = &m->d[i];
            if (d->cat != c) continue;
            snprintf(line, sizeof(line), "%s\n", d->title);
            buf_add(&b, line);
            for (j = 0; j < d->nf; j++) {
                if (d->f[j].priv) continue;
                snprintf(line, sizeof(line), "    %-22s %s\n", d->f[j].label, d->f[j].value);
                buf_add(&b, line);
            }
        }
    }
    return b.p;
}

/* ====================================================================
 * Self-test: the scanners on made-up data, including damaged data
 * ==================================================================== */

static int t_ok, t_bad;

static void check(int ok, const char *what)
{
    if (ok) t_ok++;
    else { t_bad++; printf("FAILED: %s\n", what); }
}

static const char *fval(const struct model *m, int cat, int nth, const char *label)
{
    int i;
    for (i = 0; i < m->n; i++)
        if (m->d[i].cat == cat && nth-- == 0) {
            const struct field *f = find_field(&m->d[i], label);
            return f ? f->value : "(no field)";
        }
    return "(no device)";
}

static void check_val(const struct model *m, int cat, int nth, const char *label, const char *want)
{
    const char *got = fval(m, cat, nth, label);
    if (strcmp(got, want)) printf("  %s %d %s: \"%s\", expected \"%s\"\n", cat_name[cat], nth, label, got, want);
    check(!strcmp(got, want), label);
}

/* An 8-core, 16-thread AMD processor */
static void test_cpuid_amd(unsigned leaf, unsigned sub, unsigned r[4])
{
    static const char brand[49] = "AMD Ryzen 7 5700X 8-Core Processor             ";
    memset(r, 0, 4 * sizeof(unsigned));
    if (leaf == 0) { r[0] = 0x10; memcpy(&r[1], "Auth", 4); memcpy(&r[3], "enti", 4); memcpy(&r[2], "cAMD", 4); }
    else if (leaf == 1) { r[0] = 0x00A20F12; r[2] = 1u << 20 | 1u << 25 | 1u << 28; }
    else if (leaf == 7) r[1] = 1u << 5 | 1u << 29;
    else if (leaf == 0xB) { if (sub == 0) { r[1] = 2; r[2] = 1 << 8; } else if (sub == 1) { r[1] = 16; r[2] = 2 << 8 | 1; } }
    else if (leaf == 0x80000000u) r[0] = 0x80000023u;
    else if (leaf == 0x80000001u) { r[2] = 1u << 22; r[3] = 1u << 29; }
    else if (leaf >= 0x80000002u && leaf <= 0x80000004u) memcpy(r, brand + (leaf - 0x80000002u) * 16, 16);
    else if (leaf == 0x80000008u) r[2] = 15;
    else if (leaf == 0x8000001Du) {
        if (sub == 2) { r[0] = 3 | 2 << 5 | 1 << 14; r[1] = 7u << 22 | 63; r[2] = 1023; }
        else if (sub == 3) { r[0] = 3 | 3 << 5 | 15 << 14; r[1] = 15u << 22 | 63; r[2] = 32767; }
        else if (sub < 2) r[0] = (1 + sub) | 1 << 5;
    }
}

/* A hybrid Intel processor: the core count must stay unknown */
static void test_cpuid_hybrid(unsigned leaf, unsigned sub, unsigned r[4])
{
    memset(r, 0, 4 * sizeof(unsigned));
    if (leaf == 0) { r[0] = 0x20; memcpy(&r[1], "Genu", 4); memcpy(&r[3], "ineI", 4); memcpy(&r[2], "ntel", 4); }
    else if (leaf == 7) r[3] = 1u << 15;
    else if (leaf == 0xB || leaf == 0x1F) { if (sub == 0) { r[1] = 2; r[2] = 1 << 8; } else if (sub == 1) { r[1] = 20; r[2] = 2 << 8 | 1; } }
    else if (leaf == 0x80000000u) r[0] = 0x80000008u;
    else if (leaf == 0x80000001u) r[3] = 1u << 29;
}

/* A processor that answers nothing */
static void test_cpuid_zero(unsigned leaf, unsigned sub, unsigned r[4])
{
    (void)leaf; (void)sub;
    memset(r, 0, 4 * sizeof(unsigned));
}

static const char test_pci_ids[] =
    "# comment\n"
    "1002  Advanced Micro Devices, Inc. [AMD/ATI]\n"
    "\t1638  Cezanne [Radeon Vega Series / Radeon Vega Mobile Series]\n"
    "\t67df  Ellesmere [Radeon RX 470/480/570/570X/580/580X/590]\n"
    "1022  Advanced Micro Devices, Inc. [AMD]\n"
    "\t43ee  500 Series Chipset USB 3.1 XHCI Controller\n"
    "\t790e  FCH LPC Bridge\n"
    "\t15df  Family 17h (Models 10h-1fh) Platform Security Processor\n"
    "10de  NVIDIA Corporation\n"
    "\t2d83  GB207 [GeForce RTX 5050]\n"
    "\t\t1043 0001  A subsystem line\n"
    "\t\t1043 8877  TUF Gaming GeForce RTX 5050\n"
    "1043  ASUSTeK Computer Inc.\n"
    "10ec  Realtek Semiconductor Co., Ltd.\n"
    "\t8168  RTL8111/8168/8211/8411 PCI Express Gigabit Ethernet Controller\n"
    "144d  Samsung Electronics Co Ltd\n"
    "\ta80a  NVMe SSD Controller PM9A1/PM9A3/980PRO\n"
    "8086  Intel Corporation\n"
    "\t46a6  Alder Lake-P GT2 [Iris Xe Graphics]\n"
    "C 03  Display controller\n"
    "\t00  VGA compatible controller\n";

static const char test_usb_ids[] =
    "046d  Logitech, Inc.\n"
    "\t082d  HD Pro Webcam C920\n"
    "\tc52b  Unifying Receiver\n"
    "0a12  Cambridge Silicon Radio, Ltd\n"
    "\t0001  Bluetooth Dongle (HCI mode)\n"
    "045e  Microsoft Corp.\n"
    "\t028e  Xbox360 Controller\n";

/* Made-up SMBIOS, EDID and USB port data for the 1.1 tests; NULL = none */
static unsigned char *t_smb;
static long t_smb_len;
static unsigned char *t_edid;
static int t_edid_len;
static const char *t_uports;

static struct model *test_model(const char *lspci, const char *usb, const char *boot, const char *bt,
                                struct rozos_diskinfo *disks, int nd, cpuid_fn cpu)
{
    struct raw r;
    struct ids p, u;
    struct model *m;
    memset(&r, 0, sizeof(r));
    r.cpuid = cpu;
    r.lspci = (char *)lspci;
    r.usb = (char *)usb;
    r.boot = (char *)boot;
    r.bt = (char *)bt;
    r.disks = disks;
    r.ndisks = nd;
    r.ram_usable = 16ULL << 30;
    r.ncpu = 16;
    r.smbios = t_smb;
    r.smbios_len = t_smb_len;
    if (t_edid) { memcpy(r.edid, t_edid, (size_t)t_edid_len); r.edid_len = t_edid_len; }
    r.usbports = (char *)t_uports;
    r.have_fb = 1;
    r.fb.width = 1920;
    r.fb.height = 1080;
    r.fb.bpp = 32;
    r.nnet = 3;
    strcpy(r.net[1].name, "wlan0");
    strcpy(r.net[1].driver, "wifi");
    strcpy(r.net[2].name, "bnep0");
    strcpy(r.net[2].driver, "bt-pan");
    strcpy(r.net[0].name, "eth0");
    strcpy(r.net[0].driver, "rtl8168 (8168H)");
    r.net[0].link_up = 1;
    ids_index(&p, strdup(test_pci_ids), (long)strlen(test_pci_ids));
    ids_index(&u, strdup(test_usb_ids), (long)strlen(test_usb_ids));
    m = build_model(&r, &p, &u);
    ids_free(&p);
    ids_free(&u);
    return m;
}

static void set_disk(struct rozos_diskinfo *k, const char *name, const char *model, unsigned long long sectors, int removable)
{
    memset(k, 0, sizeof(*k));
    strncpy(k->name, name, sizeof(k->name) - 1);
    strncpy(k->model, model, sizeof(k->model) - 1);
    k->sector_count = sectors;
    k->sector_size = 512;
    k->removable = removable;
}

static int self_test(void)
{
    struct rozos_diskinfo dk[5];
    struct model *m;
    struct pci p;
    struct usb u;
    char t[256], *rep;
    int i;
    unsigned seed = 12345;

    /* text */
    clean_copy(t, sizeof(t), "  a\tb\x01" "c  ");
    check(!strcmp(t, "a b c"), "control characters");
    clean_copy(t, sizeof(t), "x\xff\xfey");
    check(!strcmp(t, "x??y"), "bad UTF-8");
    clean_copy(t, 5, "abcdefgh");
    check(!strcmp(t, "abcd"), "long text is cut");
    clean_copy(t, 4, "ab\xc3\xa9");
    check(!strcmp(t, "ab"), "no half character at the cut");
    size_text(t, sizeof(t), 1000204886016ULL);
    check(!strcmp(t, "1.00 TB (931.5 GiB)"), "size in TB");
    size_text(t, sizeof(t), 500107862016ULL);
    check(!strcmp(t, "500 GB (465.8 GiB)"), "size in GB");

    /* single lines */
    check(parse_pci_line("  00:1f.3  8086:2930  0c0500  SMBus controller", &p) && p.slot == 0x1f && p.func == 3 && p.cls == 0x0c && p.sub == 5, "PCI line");
    check(!p.drv[0], "PCI line of an older kernel: no driver word");
    check(parse_pci_line("  00:1f.2  8086:2922  010601  SATA controller  [sub 1af4:1100]  [driver ahci]", &p) && p.sv == 0x1af4 && !strcmp(p.drv, "ahci"), "PCI line with a driver");
    check(parse_pci_line("  01:00.0  1b36:0010  010802  NVMe controller  [driver nvme: failed]", &p) && !strcmp(p.drv, "nvme: failed"), "PCI line, driver failed");
    check(parse_pci_line("  00:1f.3  8086:2930  0c0500  SMBus controller  [no driver]", &p) && !strcmp(p.drv, "-"), "PCI line without a driver");
    check(!parse_pci_line("  10 device(s)", &p), "PCI total line");
    check(!parse_pci_line("", &p) && !parse_pci_line("  zz:00.0  8086:2930  0c0500  x", &p) && !parse_pci_line("  00:1f.3  8086:29", &p), "bad PCI lines");
    check(parse_usb_line("0 8 0627:0001 12 Mb/s mouse - [8.1] QEMU USB Mouse", &u) && !strcmp(u.speed, "12 Mb/s") && !strcmp(u.kind, "mouse") &&
          !strcmp(u.hubpath, "8.1") && !strcmp(u.name, "QEMU USB Mouse") && !u.disk[0], "USB line behind a hub");
    check(parse_usb_line("1 2 046d:c52b ? other - ?", &u) && !strcmp(u.speed, "?") && !strcmp(u.kind, "other") && !u.name[0], "USB line without speed and name");
    check(!parse_usb_line("", &u) && !parse_usb_line("0 1 46f4", &u) && !parse_usb_line("a b 1234:5678 5 Gb/s hub - x", &u) && !parse_usb_line("0 1 1234:5678 5", &u), "bad USB lines");

    /* a desktop computer */
    set_disk(&dk[0], "nvmea", "Samsung SSD 980 PRO 1TB", 1953525168ULL, 0);
    set_disk(&dk[1], "sda", "ST2000DM008-2FR102", 3907029168ULL, 0);
    set_disk(&dk[2], "sdb", "SanDisk Ultra", 60062500ULL, 1);
    set_disk(&dk[3], "sda1", "ST2000DM008-2FR102", 2048, 0);
    dk[3].part_number = 1;
    set_disk(&dk[4], "sdc", "STRANGE", 0, 0);
    m = test_model("  00:14.3  1022:790e  060100  ISA bridge\n"
                   "  01:00.0  144d:a80a  010802  NVMe controller\n"
                   "  02:00.0  1022:43ee  0c0330  USB controller\n"
                   "  04:00.0  10ec:8168  020000  Ethernet controller\n"
                   "  05:00.0  10de:2d83  030000  display controller\n"
                   "  05:00.1  10de:22eb  040300  multimedia controller\n"
                   "  07:00.0  1002:1638  030000  display controller\n"
                   "  07:00.2  1022:15df  108000  device\n"
                   "  08:00.0  1002:67df  030000  display controller\n"
                   "  8 device(s)\n",
                   "0 1 0781:5581 5 Gb/s storage sdb SanDisk Ultra\n"
                   "0 2 046d:c52b 12 Mb/s keyboard - USB Receiver\n"
                   "0 3 046d:082d 480 Mb/s other - ?\n"
                   "0 4 0a12:0001 12 Mb/s bluetooth - CSR8510 A10\n"
                   "0 5 045e:028e 12 Mb/s other - Controller\n"
                   "0 6 1234:9999 12 Mb/s audio - Gaming Headset\n",
                   "[ OK ] PS/2 keyboard (US QWERTY, IRQ1)\n[warn] no PS/2 mouse\n"
                   "hda: 10de:22eb gcap 0x4401 codecs 0x1\nhda: codec 0 id 10ec0887\n"
                   "hda: codec 0 pin 0x14 (line out, jack) -> DAC 0x2 via 2 node(s)\n"
                   "hda: codec 0 pin 0x17 (speaker, built in) -> DAC 0x3 via 2 node(s)\n"
                   "hda: record from pin 0x18 (microphone jack) <- ADC 0x8 via 2 node(s)\n",
                   "Adapter: 00:11:22:33:44:55 \"my pc, home\", Bluetooth 4.0, Cambridge Silicon Radio\n"
                   "ADDRESS            TYPE     RSSI  KIND            STATE      NAME\n"
                   "AA:BB:CC:DD:EE:01  classic   -60  headphones      audio      JBL TUNE 500\n"
                   "AA:BB:CC:DD:EE:02  BLE         -  mouse           paired     (no name)\n"
                   "AA:BB:CC:DD:EE:03  classic   -80  phone           found      Neighbour\n"
                   "AA:BB:CC:DD:EE:01  classic   -60  headphones      audio      JBL TUNE 500\n",
                   dk, 5, test_cpuid_amd);
    check(m != NULL, "model");
    if (!m) return 1;
    check_val(m, C_CPU, 0, "Manufacturer", "AMD");
    check_val(m, C_CPU, 0, "Model", "AMD Ryzen 7 5700X 8-Core Processor");
    check_val(m, C_CPU, 0, "Architecture", "x86-64 (64-bit)");
    check_val(m, C_CPU, 0, "Cores", "8");
    check_val(m, C_CPU, 0, "Threads", "16");
    check_val(m, C_CPU, 0, "L2 cache", "8 x 512 KB");
    check_val(m, C_CPU, 0, "L3 cache", "32 MB");
    check_val(m, C_CPU, 0, "Identification", "Family 25, model 33, stepping 2");
    check_val(m, C_CPU, 0, "Instruction sets", "SSE4.2, AES, AVX, AVX2, SHA");
    check_val(m, C_BOARD, 0, "Manufacturer", "Unknown");      /* no SMBIOS table in this test */
    check_val(m, C_BOARD, 0, "Chipset", "AMD 500 Series Chipset");
    check_val(m, C_RAM, 0, "Usable memory", "16.0 GB");
    check_val(m, C_RAM, 0, "Installed memory", "Unknown");
    check(cat_count(m, C_GPU) == 3, "three graphics adapters");
    check_val(m, C_GPU, 0, "Model", "GeForce RTX 5050");
    check_val(m, C_GPU, 0, "Graphics chip", "GB207");
    check_val(m, C_GPU, 0, "Kind", "Dedicated");
    check_val(m, C_GPU, 0, "Video memory (VRAM)", "Not available");
    check_val(m, C_GPU, 1, "Kind", "Integrated");
    check_val(m, C_GPU, 2, "Kind", "Dedicated");
    check(cat_count(m, C_STORAGE) == 4, "partitions are not drives");
    check_val(m, C_STORAGE, 0, "Manufacturer", "Samsung");
    check_val(m, C_STORAGE, 0, "Interface", "NVMe (PCI Express)");
    check_val(m, C_STORAGE, 0, "Capacity", "1.00 TB (931.5 GiB)");
    check_val(m, C_STORAGE, 1, "Manufacturer", "Seagate");
    check_val(m, C_STORAGE, 1, "Interface", "SATA");
    check_val(m, C_STORAGE, 1, "Kind", "Unknown");            /* the drive did not say */
    check_val(m, C_STORAGE, 2, "Interface", "USB");
    check_val(m, C_STORAGE, 3, "Manufacturer", "Unknown");
    check_val(m, C_STORAGE, 3, "Capacity", "Unknown");
    check_val(m, C_DISPLAY, 0, "Current resolution", "1920 x 1080");
    check_val(m, C_DISPLAY, 0, "Refresh rate", "Not available");
    check(cat_count(m, C_PERIPH) == 8, "six USB, one PS/2, one connected Bluetooth");
    check_val(m, C_PERIPH, 1, "Manufacturer", "Logitech, Inc.");
    check_val(m, C_PERIPH, 2, "Type", "Webcam");
    check_val(m, C_PERIPH, 2, "Model", "HD Pro Webcam C920");
    check_val(m, C_PERIPH, 4, "Type", "Game controller");
    check_val(m, C_PERIPH, 5, "Type", "Headset");
    check_val(m, C_PERIPH, 5, "Manufacturer", "Unknown");
    check_val(m, C_PERIPH, 6, "Connection", "PS/2");
    check_val(m, C_PERIPH, 7, "Model", "JBL TUNE 500");
    check_val(m, C_PORTS, 0, "Unused ports", "Unknown");       /* no USB port list in this test */
    check(cat_count(m, C_PORTS) == 1 + 6 + 2 + 1 + 1, "ports, jacks, screen, controller");
    check_val(m, C_NET, 0, "Link", "Connected");
    check(cat_count(m, C_NET) == 1, "one network adapter");
    check(cat_count(m, C_BT) == 3, "adapter, connected and paired, not found ones");
    check_val(m, C_BT, 0, "Bluetooth version", "4.0");
    check_val(m, C_BT, 0, "Chip maker", "Cambridge Silicon Radio");
    check_val(m, C_BT, 2, "Model", "Unknown");
    check_val(m, C_AUDIO, 0, "Audio chip", "Realtek ALC887");
    check(cat_count(m, C_AUDIO) == 3, "PCI, USB and Bluetooth audio");
    rep = report(m);
    check(rep && !strstr(rep, LOW_MEMORY), "no memory warning in a complete report");
    check(rep && strstr(rep, "GeForce RTX 5050") && !strstr(rep, "Hardware address") && !strstr(rep, "AA:BB"), "report without addresses");
    free(rep);
    model_free(m);

    /* 1.1: firmware table, monitor, card brand, drive kind, USB ports */
    {
        static unsigned char smb[2048], edid[128];
        long n = 32;
        int k;
        unsigned char s;
        memset(smb, 0, sizeof(smb));
        memcpy(smb, "_SM3_", 5);
        smb[6] = 0x18; smb[7] = 3; smb[8] = 3;
#define TS(...) do { static const unsigned char x_[] = { __VA_ARGS__ }; memcpy(smb + n, x_, sizeof(x_)); n += (long)sizeof(x_); } while (0)
#define TSTR(str) do { memcpy(smb + n, str, sizeof(str)); n += (long)sizeof(str); } while (0)
        /* type 0 BIOS */
        TS(0, 0x18, 0, 0, 1, 2, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x08, 0, 0, 0, 0);
        TSTR("American Megatrends Inc.\0" "1.20\0" "05/10/2023\0");
        /* type 1 computer: placeholders, and a serial number that must never show */
        TS(1, 0x1B, 1, 0, 1, 2, 3, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        TSTR("System manufacturer\0" "System Product Name\0" "System Version\0" "SECRET-SERIAL-1\0");
        /* type 2 board */
        TS(2, 0x0F, 2, 0, 1, 2, 3, 4, 0, 0, 0, 0, 0, 0, 0);
        TSTR("ASUSTeK COMPUTER INC.\0" "PRIME B550M-A\0" "Rev X.0x\0" "SECRET-SERIAL-2\0");
        /* type 3 chassis: desktop */
        TS(3, 0x09, 3, 0, 0, 3, 0, 0, 0);
        TS(0, 0);
        /* type 4 processor: socket AM4, 4650 / 3400 MHz, populated, 8 cores */
        TS(4, 0x30, 4, 0, 1, 3, 0x6B, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x52, 0x12, 0x48, 0x0D, 0x41, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 8, 8, 16,
           0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        TSTR("AM4\0");
        /* type 9 slots */
        TS(9, 0x11, 5, 0, 1, 0xA5, 0, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        TSTR("PCIEX16\0");
        TS(9, 0x11, 6, 0, 1, 0xA5, 0, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        TSTR("PCIEX1_1\0");
        /* type 8 connectors: USB, USB-C, network; one inside only (skipped) */
        TS(8, 9, 7, 0, 1, 0, 2, 0x12, 0x10);
        TSTR("USB12\0" "USB1\0");
        TS(8, 9, 8, 0, 0, 0, 1, 0x23, 0x10);
        TSTR("USB_C1\0");
        TS(8, 9, 9, 0, 0, 0, 1, 0x0B, 0x1F);
        TSTR("LAN\0");
        TS(8, 9, 10, 0, 1, 0x12, 0, 0, 0x10);
        TSTR("F_USB1\0");
        TS(8, 9, 11, 0, 1, 0, 2, 0, 0x20);              /* 1.1.1: a SATA connector counts as SATA */
        TSTR("J1700\0" "iSATA\0");
        /* type 16 system memory: 64 GB, 4 slots, handle 0x20 */
        TS(16, 0x17, 0x20, 0, 3, 3, 3, 0, 0, 0, 4, 0xFE, 0xFF, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        TS(0, 0);
        /* type 17 modules: two of 8 GB DDR4 (G.Skill code), two empty */
        for (k = 0; k < 4; k++) {
            static const unsigned char full[0x28] = { 17, 0x28, 0x30, 0, 0x20, 0, 0xFE, 0xFF, 64, 0, 64, 0, 0x00, 0x20, 0x09, 0, 1, 2, 0x1A, 0x80, 0,
                                                       0x80, 0x0C, 3, 4, 0, 5, 2, 0, 0, 0, 0, 0x6A, 0x0A, 0, 0, 0, 0, 0, 0 };
            memcpy(smb + n, full, sizeof(full));
            smb[n + 2] = (unsigned char)(0x30 + k);
            if (k & 1) { smb[n + 12] = 0; smb[n + 13] = 0; }
            n += (long)sizeof(full);
            if (k == 0) TSTR("DIMM_A1\0" "BANK 0\0" "04CD\0" "SECRET-SERIAL-3\0" "F4-3200C16-8GVKB\0");
            else if (k == 1) TSTR("DIMM_A2\0" "BANK 1\0");
            else if (k == 2) TSTR("DIMM_B1\0" "BANK 2\0" "04CD\0" "SECRET-SERIAL-4\0" "F4-3200C16-8GVKB\0");
            else TSTR("DIMM_B2\0" "BANK 3\0");
        }
        TS(127, 4, 0xFF, 0xFF, 0, 0);
#undef TS
#undef TSTR
        t_smb = smb;
        t_smb_len = n;
        /* EDID: Dell U2421E, 1920 x 1080 at 60 Hz, DisplayPort, 53 x 30 cm */
        memset(edid, 0, sizeof(edid));
        memcpy(edid, "\0\xff\xff\xff\xff\xff\xff\0", 8);
        edid[8] = 0x10; edid[9] = 0xAC; edid[10] = 0xC4; edid[11] = 0xA0;
        edid[16] = 12; edid[17] = 31; edid[18] = 1; edid[19] = 4; edid[20] = 0xA5; edid[21] = 53; edid[22] = 30;
        memcpy(edid + 54, "\x02\x3a\x80\x18\x71\x38\x2d\x40", 8);
        memcpy(edid + 72, "\0\0\0\xfc\0" "DELL U2421E\n ", 18);
        memcpy(edid + 90, "\0\0\0\xff\0" "SECRETSERIAL\n", 18);
        for (k = 0, s = 0; k < 127; k++) s = (unsigned char)(s + edid[k]);
        edid[127] = (unsigned char)(256 - s);
        t_edid = edid;
        t_edid_len = 128;
        t_uports = "0 1 usb2 in-use removable\n0 2 usb2 free removable\n0 3 usb3 free removable\n"
                   "0 4 usb3 in-use removable\n0 5 usb2 in-use built-in\njunk line\n";
        set_disk(&dk[0], "sda", "ST2000DM008-2FR102", 3907029168ULL, 0);
        dk[0].rotation = 7200;
        set_disk(&dk[1], "sdb", "Samsung SSD 870 EVO 1TB", 1953525168ULL, 0);
        dk[1].rotation = 1;
        m = test_model("  00:14.3  1022:790e  060100  ISA bridge\n"
                       "  02:00.0  1022:43ee  0c0330  USB controller\n"
                       "  05:00.0  10de:2d83  030000  display controller  [sub 1043:8877]\n",
                       "0 1 046d:c52b 12 Mb/s keyboard - USB Receiver\n0 4 0781:5581 5 Gb/s storage - SanDisk\n",
                       "", NULL, dk, 2, test_cpuid_amd);
        check(m != NULL, "model 1.1");
        if (m) {
            check(!strcmp(m->d[1].title, "ASUSTeK COMPUTER INC. PRIME B550M-A"), "board title");
            check_val(m, C_BOARD, 0, "Manufacturer", "ASUSTeK COMPUTER INC.");
            check_val(m, C_BOARD, 0, "Model", "PRIME B550M-A");
            check_val(m, C_BOARD, 0, "Computer maker", "(no field)");          /* a placeholder */
            check_val(m, C_BOARD, 0, "BIOS version", "1.20");
            check_val(m, C_BOARD, 0, "BIOS date", "05/10/2023");
            check_val(m, C_BOARD, 0, "UEFI support", "Yes");
            check_val(m, C_BOARD, 0, "Form factor", "Desktop");
            check_val(m, C_BOARD, 0, "Expansion slots", "2 (1 in use)");
            check_val(m, C_BOARD, 0, "Chipset", "AMD 500 Series Chipset");
            check_val(m, C_CPU, 0, "Socket", "AM4");
            check_val(m, C_CPU, 0, "Maximum clock", "4.69 GHz");
            check_val(m, C_RAM, 0, "Installed memory", "16 GB");
            check_val(m, C_RAM, 0, "Modules", "2 of 4 slots used");
            check_val(m, C_RAM, 0, "Type", "DDR4");
            check_val(m, C_RAM, 0, "Speed", "3200 MT/s (running at 2666 MT/s)");
            check_val(m, C_RAM, 0, "Maximum supported", "64 GB");
            check(cat_count(m, C_RAM) == 5, "memory: summary and four slots");
            check_val(m, C_RAM, 1, "Manufacturer", "G.Skill");
            check_val(m, C_RAM, 1, "Part number", "F4-3200C16-8GVKB");
            check_val(m, C_RAM, 2, "Module", "None (empty slot)");
            check_val(m, C_DISPLAY, 0, "Manufacturer", "Dell");
            check_val(m, C_DISPLAY, 0, "Model", "DELL U2421E");
            check_val(m, C_DISPLAY, 0, "Preferred mode", "1920 x 1080 at 60 Hz");
            check_val(m, C_DISPLAY, 0, "Input", "Digital, DisplayPort");
            check_val(m, C_DISPLAY, 0, "Screen size", "24.0 inch (53 x 30 cm)");
            check_val(m, C_DISPLAY, 0, "Made", "Week 12, 2021");
            check_val(m, C_GPU, 0, "Card brand", "ASUSTeK Computer Inc.");
            check_val(m, C_GPU, 0, "Card model", "TUF Gaming GeForce RTX 5050");
            check_val(m, C_STORAGE, 0, "Kind", "Hard disk, 7200 rpm");
            check_val(m, C_STORAGE, 1, "Kind", "Solid-state drive (SSD)");
            check_val(m, C_PORTS, 0, "Number of ports", "4: 1 USB, 1 network, 1 USB-C, 1 SATA");
            check_val(m, C_PORTS, 0, "Unused ports", "USB 3: 1 of 2 free, USB 2: 1 of 2 free");
            check_val(m, C_PORTS, 0, "Built-in USB ports", "1");
            check_val(m, C_PORTS, 2, "Connector shape", "USB-C");
            rep = report(m);
            check(rep && !strstr(rep, "SECRET"), "no serial numbers anywhere");
            free(rep);
            for (i = 0; i < m->n; i++) {
                int j;
                for (j = 0; j < m->d[i].nf; j++) if (strstr(m->d[i].f[j].value, "SECRET") || strstr(m->d[i].f[j].note, "SECRET")) break;
                if (j < m->d[i].nf) break;
            }
            check(i == m->n, "no serial numbers in the window");
        }
        model_free(m);
        /* damaged tables must not crash or loop */
        for (k = 0; k < 300; k++) {
            int a;
            for (a = 0; a < 40; a++) { seed = seed * 1103515245u + 12345u; smb[32 + (seed >> 8) % (unsigned)(n - 32)] = (unsigned char)(seed >> 16); }
            seed = seed * 1103515245u + 12345u;
            edid[(seed >> 8) % 128] = (unsigned char)(seed >> 16);
            m = test_model("", "", "", NULL, dk, 2, test_cpuid_amd);
            if (!m) break;
            model_free(m);
        }
        check(k == 300, "damaged firmware data");
        t_smb = NULL;
        t_smb_len = 0;
        t_edid = NULL;
        t_edid_len = 0;
        t_uports = NULL;
    }

    /* everything missing or refused */
    m = test_model(NULL, NULL, NULL, NULL, NULL, -1, test_cpuid_zero);
    check(m && cat_count(m, C_CPU) == 1 && !cat_count(m, C_GPU) && !cat_count(m, C_STORAGE), "nothing reported");
    if (m) { check_val(m, C_CPU, 0, "Model", "Unknown"); check_val(m, C_CPU, 0, "Cores", "Unknown"); }
    model_free(m);
    m = test_model("", "", "", "", dk, 0, test_cpuid_hybrid);
    if (m) { check_val(m, C_CPU, 0, "Cores", "Unknown"); check_val(m, C_CPU, 0, "Threads", "20"); }
    model_free(m);

    /* memory runs out during the scan: shorter list, and the report says so */
    dev_limit = 3;
    m = test_model("", "", "", "", dk, 5, test_cpuid_amd);
    dev_limit = 4096;
    rep = m ? report(m) : NULL;
    check(m && m->failed && m->n == 3 && rep && strstr(rep, LOW_MEMORY), "low memory warning");
    free(rep);
    model_free(m);

    /* damaged data: random bytes must not crash or loop */
    for (i = 0; i < 200; i++) {
        static const char pick[] = "0123456789abcdef:. -[]()\n\n\t\"hdapinjackMb/s,\xff\xc3";
        char junk[4][600];
        int a, k;
        for (a = 0; a < 4; a++) {
            for (k = 0; k < 599; k++) { seed = seed * 1103515245u + 12345u; junk[a][k] = pick[(seed >> 16) % (sizeof(pick) - 1)]; }
            junk[a][599] = '\0';
        }
        m = test_model(junk[0], junk[1], junk[2], junk[3], dk, 5, test_cpuid_amd);
        if (!m) break;
        model_free(m);
    }
    check(i == 200, "damaged data");
    printf("hwinfo self-test: %d passed, %d failed\n", t_ok, t_bad);
    return t_bad ? 1 : 0;
}

/* ====================================================================
 * The window
 * ==================================================================== */

#define NAV_W    176
#define HEAD_H   64
#define PAD      16
#define NAV_N    (C_COUNT + 2)        /* Overview, All hardware, categories */
#define VIEW_ALL 1
#define VIEW_CAT 2

struct app {
    ui_ctx ui;
    const struct ui_theme *T;
    struct model *m;
    pthread_t th;
    int scanning;
    char *bt;                         /* Bluetooth answer for the scan thread */
    struct model *fresh;              /* written by the scan thread, read after join */
    volatile int done;
    int view, detail;                 /* detail: index of a device, or -1 */
    int scroll, height;               /* of the page, in pixels */
    int vx, vy, vw, vh;               /* where the page is drawn */
    int last_focus;
    unsigned char *open;              /* which devices are unfolded */
    unsigned char closed[C_COUNT];    /* folded categories in All hardware */
    gfx_font *big, *mid, *small;
    char msg[64];
    long msg_until;
};

static void *scan_thread(void *arg)
{
    struct app *a = (struct app *)arg;
    a->fresh = scan_all(a->bt);
    a->done = 1;
    return NULL;
}

static void start_scan(struct app *a)
{
    if (a->scanning) return;
    a->done = 0;
    a->fresh = NULL;
    a->scanning = 1;
    a->bt = read_bluetooth();                                   /* before the thread exists */
    if (pthread_create(&a->th, NULL, scan_thread, a) != 0) {    /* no thread: scan here */
        scan_thread(a);
        a->scanning = 2;
    }
}

/* The only device of a category shows its facts at once. */
static void unfold_single(struct app *a)
{
    int i;
    if (!a->m || !a->open || a->view < VIEW_CAT || cat_count(a->m, a->view - VIEW_CAT) != 1) return;
    for (i = 0; i < a->m->n; i++) if (a->m->d[i].cat == a->view - VIEW_CAT) a->open[i] = 1;
}

static void finish_scan(struct app *a)
{
    unsigned char *open;
    int i, j, detail = -1;
    if (!a->scanning || !a->done) return;
    if (a->scanning == 1) pthread_join(a->th, NULL);
    a->scanning = 0;
    if (!a->fresh) {
        snprintf(a->msg, sizeof(a->msg), "The scan failed: not enough memory");
        a->msg_until = a->ui.now + 5000;
        return;
    }
    open = (unsigned char *)calloc((size_t)a->fresh->n + 1, 1);
    /* After Refresh, what was unfolded or open stays so, if it is still there. */
    for (i = 0; a->m && a->open && open && i < a->m->n; i++) {
        if (!a->open[i] && i != a->detail) continue;
        for (j = 0; j < a->fresh->n; j++) {
            if (a->fresh->d[j].cat != a->m->d[i].cat || strcmp(a->fresh->d[j].title, a->m->d[i].title)) continue;
            if (a->open[i]) open[j] = 1;
            if (i == a->detail) detail = j;
            break;
        }
    }
    model_free(a->m);
    free(a->open);
    a->m = a->fresh;
    a->fresh = NULL;
    a->open = open;
    a->detail = detail;
    if (detail < 0) unfold_single(a);
}

/* ---------- drawing helpers ---------- */

static uint32_t card_color(const struct app *a)  { return ug_mix(a->T->window_bg, a->T->face, 60); }
static uint32_t card_hover(const struct app *a)  { return a->T->face_hover; }

static int font_h(gfx_font *f) { return f ? gfx_font_height(f) : 16; }

/* One line, cut with "..." when it is too long. */
static void text_fit(gfx_surface *s, gfx_font *f, int x, int y, int w, const char *text, uint32_t c)
{
    char t[260];
    int n;
    if (gfx_text_width(f, text) <= w) { gfx_text(s, f, x, y, text, c); return; }
    snprintf(t, sizeof(t) - 4, "%s", text);
    n = (int)strlen(t);
    while (n > 0) {
        n--;
        while (n > 0 && ((unsigned char)t[n] & 0xC0) == 0x80) n--;
        strcpy(t + n, "...");
        if (gfx_text_width(f, t) <= w) break;
        t[n] = '\0';
    }
    gfx_text(s, f, x, y, t, c);
}

/* Text over several lines, at most max (0 = as many as it needs; the last one is
 * cut to fit); returns the height. draw = 0 only measures. */
static int text_lines(gfx_surface *s, gfx_font *f, int x, int y, int w, const char *text, uint32_t c, int draw, int max)
{
    char line[260];
    int lh = font_h(f) + 2, y0 = y;
    while (*text) {
        int n = 0, best = 0;
        while (*text == ' ') text++;
        if (!*text) break;
        if (max && (y - y0) / lh == max - 1) {
            if (draw) text_fit(s, f, x, y, w, text, c);
            y += lh;
            break;
        }
        while (text[n] && n < (int)sizeof(line) - 5) {
            int k = n + 1;
            while (((unsigned char)text[k] & 0xC0) == 0x80) k++;
            memcpy(line, text, (size_t)k);
            line[k] = '\0';
            if (gfx_text_width(f, line) > w && n > 0) break;
            n = k;
            if (!text[n] || text[n] == ' ') best = n;
        }
        if (text[n] && best) n = best;
        memcpy(line, text, (size_t)n);
        line[n] = '\0';
        if (draw) gfx_text(s, f, x, y, line, c);
        text += n;
        y += lh;
    }
    return y > y0 ? y - y0 : lh;
}

static int text_wrap(gfx_surface *s, gfx_font *f, int x, int y, int w, const char *text, uint32_t c, int draw)
{
    return text_lines(s, f, x, y, w, text, c, draw, 0);
}

static void box(gfx_surface *s, int x, int y, int w, int h, uint32_t c)
{
    gfx_fill_rect(s, x, y, w > 0 ? w : 1, h > 0 ? h : 1, c);
}

/* Category pictures on a 20 x 20 grid, in line style like the rozglyph ones. */
static void hw_icon(gfx_surface *s, int cat, int x, int y, int size, uint32_t c)
{
#define P(v) ((v) * size / 20)
    int t = size >= 28 ? 2 : 1, i;
    switch (cat) {
    case C_CPU:
        ug_stroke_rrect(s, x + P(4), y + P(4), P(12), P(12), P(2), c);
        ug_stroke_rrect(s, x + P(7), y + P(7), P(6), P(6), P(1), c);
        for (i = 0; i < 3; i++) {
            box(s, x + P(6 + i * 4), y + P(1), t, P(3), c);
            box(s, x + P(6 + i * 4), y + P(16), t, P(3), c);
            box(s, x + P(1), y + P(6 + i * 4), P(3), t, c);
            box(s, x + P(16), y + P(6 + i * 4), P(3), t, c);
        }
        break;
    case C_BOARD:
        ug_stroke_rrect(s, x + P(2), y + P(2), P(16), P(16), P(2), c);
        ug_stroke_rrect(s, x + P(5), y + P(5), P(6), P(6), P(1), c);
        box(s, x + P(13), y + P(5), t, P(6), c);
        box(s, x + P(15), y + P(5), t, P(6), c);
        box(s, x + P(5), y + P(14), P(10), t, c);
        break;
    case C_RAM:
        ug_stroke_rrect(s, x + P(1), y + P(5), P(18), P(8), P(1), c);
        for (i = 0; i < 3; i++) box(s, x + P(4 + i * 5), y + P(7), P(2), P(4), c);
        for (i = 0; i < 5; i++) box(s, x + P(3 + i * 3), y + P(13), t, P(3), c);
        break;
    case C_GPU:
        ug_stroke_rrect(s, x + P(3), y + P(5), P(16), P(9), P(1), c);
        box(s, x + P(1), y + P(3), t, P(14), c);
        ug_stroke_rrect(s, x + P(8), y + P(7), P(6), P(6), P(3), c);
        box(s, x + P(5), y + P(14), P(8), P(2), c);
        break;
    case C_STORAGE:
        ug_stroke_rrect(s, x + P(2), y + P(3), P(16), P(6), P(2), c);
        ug_stroke_rrect(s, x + P(2), y + P(11), P(16), P(6), P(2), c);
        box(s, x + P(14), y + P(6), P(2), t, c);
        box(s, x + P(14), y + P(14), P(2), t, c);
        break;
    case C_DISPLAY:
        ug_stroke_rrect(s, x + P(2), y + P(3), P(16), P(11), P(2), c);
        box(s, x + P(9), y + P(14), P(2), P(3), c);
        box(s, x + P(6), y + P(17), P(8), t, c);
        break;
    case C_PERIPH:
        ug_stroke_rrect(s, x + P(1), y + P(5), P(18), P(10), P(2), c);
        for (i = 0; i < 4; i++) box(s, x + P(4 + i * 4), y + P(8), P(1), P(1), c);
        box(s, x + P(6), y + P(12), P(8), t, c);
        break;
    case C_PORTS: ug_glyph(s, UG_USB, x, y, size, c); break;
    case C_NET: ug_glyph(s, UG_LAN, x, y, size, c); break;
    case C_BT: ug_glyph(s, UG_BLUETOOTH, x, y, size, c); break;
    case C_AUDIO: ug_speaker(s, x, y, size, 2, c, c); break;
    default: break;
    }
#undef P
}

/* A part of the page that can be clicked, or reached with Tab and pressed with
 * Enter. ui_do_button gives the behaviour; the caller draws over it. Parts
 * outside the view keep their place in the Tab order. */
static int page_item(struct app *a, int x, int y, int w, int h, int *hover, int *focus)
{
    ui_ctx *u = &a->ui;
    int y0 = y > a->vy ? y : a->vy, y1 = y + h < a->vy + a->vh ? y + h : a->vy + a->vh, hit;
    if (y1 > y0) hit = ui_do_button(u, x, y0, w, y1 - y0, "");
    else hit = ui_do_button(u, -100, -100, 1, 1, "");
    *focus = u->focus == u->id;
    *hover = y1 > y0 && ui_hover(u, x, y0, w, y1 - y0);
    if (*focus && a->last_focus != u->id) {             /* bring it into view */
        a->last_focus = u->id;
        if (y < a->vy + 8) { a->scroll -= a->vy + 8 - y; ui_redraw(u); }
        else if (y + h > a->vy + a->vh - 8 && h < a->vh) { a->scroll += y + h - (a->vy + a->vh - 8); ui_redraw(u); }
    }
    return hit;
}

static void card(struct app *a, int x, int y, int w, int h, int hover, int focus)
{
    gfx_surface *s = a->ui.s;
    gfx_fill_rect(s, x - 2, y - 2, w + 4, h + 4, a->T->window_bg);
    ug_fill_rrect(s, x, y, w, h, a->T->radius ? 8 : 0, hover ? card_hover(a) : card_color(a));
    ug_stroke_rrect(s, x, y, w, h, a->T->radius ? 8 : 0, focus ? a->T->accent : a->T->line);
    if (focus) ug_stroke_rrect(s, x + 1, y + 1, w - 2, h - 2, a->T->radius ? 7 : 0, a->T->accent);
}

static void go(struct app *a, int view, int detail)
{
    a->view = view;
    a->detail = detail;
    a->scroll = 0;
    a->last_focus = 0;
    if (detail < 0) unfold_single(a);
    ui_redraw(&a->ui);
}

/* ---------- pages; each returns its height ---------- */

static int page_overview(struct app *a, int x, int y, int w)
{
    gfx_surface *s = a->ui.s;
    int cols = w / 240, gap = 10, ch = 118, cw, c, y0 = y;
    if (cols < 1) cols = 1;
    if (cols > 4) cols = 4;
    cw = (w - gap * (cols - 1)) / cols;
    for (c = 0; c < C_COUNT; c++) {
        int cx = x + c % cols * (cw + gap), cy = y + c / cols * (ch + gap), hov, foc, i, n = 0, ty;
        const struct device *first = NULL, *second = NULL;
        char head[200], sub[300], more[160] = "";
        for (i = 0; i < a->m->n; i++)
            if (a->m->d[i].cat == c) { if (n == 0) first = &a->m->d[i]; else if (n == 1) second = &a->m->d[i]; n++; }
        if (page_item(a, cx, cy, cw, ch, &hov, &foc)) go(a, VIEW_CAT + c, -1);
        card(a, cx, cy, cw, ch, hov, foc);
        ug_fill_rrect(s, cx + 14, cy + 12, 28, 28, a->T->radius, ug_mix(card_color(a), a->T->accent, 18));
        hw_icon(s, c, cx + 18, cy + 16, 20, a->T->accent);
        gfx_text(s, a->small, cx + 52, cy + 18, cat_name[c], a->T->text_dim);
        if (!first) {
            snprintf(head, sizeof(head), "None found");
            snprintf(sub, sizeof(sub), "%s", cat_none[c]);
        } else if (c == C_PORTS) {                      /* counts say more here than the first entry */
            int used = 0, jacks = 0;
            const struct field *f;
            for (i = 0; i < a->m->n; i++) {
                const struct field *f = a->m->d[i].cat == c ? find_field(&a->m->d[i], "Kind") : NULL;
                if (f && !strcmp(f->value, "USB port, in use")) used++;
                if (f && !strcmp(f->value, "Audio jack")) jacks++;
            }
            snprintf(head, sizeof(head), "%d USB in use, %d audio jack%s", used, jacks, jacks == 1 ? "" : "s");
            /* 1.1: the free USB ports, when the controllers reported them */
            f = find_field(first, "Unused ports");
            if (f && f->state == V_OK) snprintf(sub, sizeof(sub), "Free: %s", f->value);
            else snprintf(sub, sizeof(sub), "Unused ports unknown");
        } else if (c == C_PERIPH) {
            snprintf(head, sizeof(head), "%d device%s", n, n == 1 ? "" : "s");
            snprintf(sub, sizeof(sub), "%s%s%s%s", first->title, second ? ", " : "", second ? second->title : "", n > 2 ? ", ..." : "");
        } else {
            snprintf(head, sizeof(head), "%s", first->title);
            snprintf(sub, sizeof(sub), "%s", first->sub);
            if (n == 2) snprintf(more, sizeof(more), "Also: %s", second->title);
            else if (n > 2) snprintf(more, sizeof(more), "and %d more", n - 1);
        }
        /* Three lines: one or two for the heading, the rest for the detail and
         * for "and 2 more", which always keeps the last line. */
        ty = cy + 47;
        i = text_lines(s, a->mid, cx + 14, ty, cw - 28, head, first ? a->T->text : a->T->text_dim, 1, 2);
        ty += i + 1;
        i = i > font_h(a->mid) + 2 ? 1 : 2;
        if (more[0]) i--;
        if (i > 0) ty += text_lines(s, a->small, cx + 14, ty, cw - 28, sub, a->T->text_dim, 1, i);
        if (more[0]) text_fit(s, a->small, cx + 14, ty, cw - 28, more, a->T->text_dim);
    }
    y += (C_COUNT + cols - 1) / cols * (ch + gap) + 4;
    if (a->m->failed) y += text_wrap(s, a->small, x, y, w, LOW_MEMORY, a->T->accent, 1) + 6;
    if (!a->m->have_pci_ids || !a->m->have_usb_ids) {
        y += text_wrap(s, a->small, x, y, w, "The name lists pci.ids and usb.ids were not both found, so some devices are shown by ID number. "
                       "Put them in the folder you start hwinfo from, or in /usr/share/hwinfo.", a->T->accent, 1) + 6;
    }
    y += text_wrap(s, a->small, x, y, w, "\"Not available\" means rozOS gives programs no way to read the value. \"Unknown\" means the hardware "
                   "or its firmware gave no usable answer. Open a device to see the reason.", a->T->text_dim, 1);
    return y - y0;
}

/* A device as a card that unfolds. */
static int device_card(struct app *a, int idx, int x, int y, int w)
{
    gfx_surface *s = a->ui.s;
    const struct device *d = &a->m->d[idx];
    int open = a->open && a->open[idx], h = 58, two = w >= 560, i, hov, foc, colw, rows;
    rows = two ? (d->nf + 1) / 2 : d->nf;
    if (open) h += rows * 22 + 48;
    if (page_item(a, x, y, w, 58, &hov, &foc) && a->open) { a->open[idx] = !open; ui_redraw(&a->ui); }
    card(a, x, y, w, h, hov && !open, foc);
    hw_icon(s, d->cat, x + 16, y + 19, 20, a->T->accent);
    text_fit(s, a->mid, x + 50, y + 11, w - 92, d->title, a->T->text);
    text_fit(s, a->small, x + 50, y + 33, w - 92, d->sub, a->T->text_dim);
    if (open) {                                         /* v when open, > when closed */
        gfx_line(s, x + w - 28, y + 26, x + w - 23, y + 31, a->T->text_dim);
        gfx_line(s, x + w - 23, y + 31, x + w - 18, y + 26, a->T->text_dim);
    } else {
        gfx_line(s, x + w - 25, y + 24, x + w - 20, y + 29, a->T->text_dim);
        gfx_line(s, x + w - 20, y + 29, x + w - 25, y + 34, a->T->text_dim);
    }
    if (!open) return h;
    gfx_hline(s, x + 1, y + 57, w - 2, a->T->line);
    colw = two ? (w - 48) / 2 : w - 32;
    for (i = 0; i < d->nf; i++) {
        const struct field *f = &d->f[i];
        int fx = x + 16 + (two ? i / rows * (colw + 16) : 0), fy = y + 66 + (two ? i % rows : i) * 22;
        text_fit(s, a->small, fx, fy, 146, f->label, a->T->text_dim);
        text_fit(s, a->small, fx + 152, fy, colw - 152, f->value, f->state == V_OK ? a->T->text : a->T->text_dim);
    }
    {
        int bw = 88, bx = x + w - bw - 14, by = y + h - 38, y0 = by > a->vy ? by : a->vy, y1 = by + 26 < a->vy + a->vh ? by + 26 : a->vy + a->vh;
        /* a real button; only while it is completely in view, so its picture is never cut */
        if (y1 - y0 == 26 ? ui_do_button(&a->ui, bx, by, bw, 26, "Details") : ui_do_button(&a->ui, -100, -100, 1, 1, "")) go(a, a->view, idx);
    }
    return h;
}

static int page_category(struct app *a, int cat, int x, int y, int w)
{
    int i, y0 = y;
    for (i = 0; i < a->m->n; i++)
        if (a->m->d[i].cat == cat) y += device_card(a, i, x, y, w) + 8;
    if (y == y0) {
        card(a, x, y, w, 58, 0, 0);
        gfx_text(a->ui.s, a->small, x + 16, y + 20, cat_none[cat], a->T->text_dim);
        y += 66;
    }
    return y - y0;
}

static int page_all(struct app *a, int x, int y, int w)
{
    gfx_surface *s = a->ui.s;
    int c, y0 = y;
    for (c = 0; c < C_COUNT; c++) {
        int hov, foc, n = cat_count(a->m, c);
        char t[64];
        if (page_item(a, x, y, w, 34, &hov, &foc)) { a->closed[c] = !a->closed[c]; ui_redraw(&a->ui); }
        gfx_fill_rect(s, x - 2, y - 2, w + 4, 38, a->T->window_bg);
        if (hov) ug_fill_rrect(s, x, y, w, 34, a->T->radius, card_hover(a));
        if (foc) ug_stroke_rrect(s, x, y, w, 34, a->T->radius, a->T->accent);
        if (a->closed[c]) {
            gfx_line(s, x + 8, y + 12, x + 13, y + 17, a->T->text);
            gfx_line(s, x + 13, y + 17, x + 8, y + 22, a->T->text);
        } else {
            gfx_line(s, x + 6, y + 15, x + 11, y + 20, a->T->text);
            gfx_line(s, x + 11, y + 20, x + 16, y + 15, a->T->text);
        }
        snprintf(t, sizeof(t), "%s (%d)", cat_name[c], n);
        gfx_text(s, a->mid, x + 26, y + 8, t, a->T->text);
        y += 38;
        if (!a->closed[c]) y += page_category(a, c, x, y, w) + 6;
    }
    return y - y0;
}

static int page_detail(struct app *a, int x, int y, int w)
{
    gfx_surface *s = a->ui.s;
    const struct device *d = &a->m->d[a->detail];
    int y0 = y, i, lw = w > 520 ? 180 : 130, vw = w - lw - 48, h = 16;
    for (i = 0; i < d->nf; i++)
        h += text_wrap(s, a->mid, 0, 0, vw, d->f[i].value, 0, 0) + (d->f[i].note[0] ? text_wrap(s, a->small, 0, 0, vw, d->f[i].note, 0, 0) : 0) + 14;
    card(a, x, y, w, h, 0, 0);
    y += 12;
    for (i = 0; i < d->nf; i++) {
        const struct field *f = &d->f[i];
        if (i) gfx_hline(s, x + 16, y - 6, w - 32, a->T->line);
        text_fit(s, a->small, x + 16, y + 1, lw - 8, f->label, a->T->text_dim);
        y += text_wrap(s, a->mid, x + 16 + lw, y, vw, f->value, f->state == V_OK ? a->T->text : a->T->text_dim, 1);
        if (f->note[0]) y += text_wrap(s, a->small, x + 16 + lw, y, vw, f->note, a->T->text_dim, 1);
        y += 14;
    }
    return y - y0 + PAD;
}

static void copy_report(struct app *a)
{
    char *r = a->m ? report(a->m) : NULL;
    int ok = r && ui_clip_set(r, (int)strlen(r)) == 0;
    free(r);
    snprintf(a->msg, sizeof(a->msg), ok ? "Report copied" : "The report could not be copied");
    a->msg_until = a->ui.now + 3000;
}

static void draw_nav(struct app *a)
{
    static const char *items[NAV_N];
    static char text[NAV_N][40];
    gfx_surface *s = a->ui.s;
    int i, sel = a->view, step = 32;
    if (NAV_N * step + 16 > a->ui.h) step = (a->ui.h - 16) / NAV_N;
    if (step < 20) step = 20;
    if (!items[0])
        for (i = 0; i < NAV_N; i++) {
            /* room on the left for the picture */
            snprintf(text[i], sizeof(text[i]), "       %s", i == 0 ? "Overview" : i == VIEW_ALL ? "All hardware" : cat_name[i - VIEW_CAT]);
            items[i] = text[i];
        }
    gfx_fill_rect(s, 0, 0, NAV_W, a->ui.h, a->T->face);
    gfx_vline(s, NAV_W, 0, a->ui.h, a->T->line);
    if (ui_do_nav(&a->ui, 6, 8, NAV_W - 12, step, step - 2, items, NAV_N, &sel) || (sel == a->view && a->detail >= 0 && ui_clicked(&a->ui, 6, 8 + sel * step, NAV_W - 12, step - 2)))
        go(a, sel, -1);
    for (i = 0; i < NAV_N; i++) {
        int ix = 13, iy = 8 + i * step + (step - 2 - 16) / 2;
        uint32_t c = a->T->text;
        if (i == sel) {                                 /* white on the selection colour, readable in the light theme too */
            c = GFX_WHITE;
            gfx_fill_rect(s, 6, 8 + i * step, NAV_W - 12, step - 2, a->T->select);
            ui_label(s, 16, 8 + i * step + 7, items[i], c);
        }
        if (i == 0) ug_glyph(s, UG_HOME, ix, iy, 16, c);
        else if (i == VIEW_ALL) ug_glyph(s, UG_DETAILS, ix, iy, 16, c);
        else hw_icon(s, i - VIEW_CAT, ix, iy, 16, c);
    }
    if (a->ui.h >= 8 + NAV_N * step + 71) {             /* only where it does not touch the list */
        text_fit(s, a->small, 16, a->ui.h - 63, NAV_W - 24, "Version " HW_VERSION, a->T->text_dim);
        text_fit(s, a->small, 16, a->ui.h - 44, NAV_W - 24, "by " HW_AUTHOR, a->T->text_dim);
        text_fit(s, a->small, 16, a->ui.h - 25, NAV_W - 24, "rozOS integration", a->T->text_dim);
    } else if (a->ui.h >= 8 + NAV_N * step + 52) {
        text_fit(s, a->small, 16, a->ui.h - 44, NAV_W - 24, "Version " HW_VERSION, a->T->text_dim);
        text_fit(s, a->small, 16, a->ui.h - 25, NAV_W - 24, "by " HW_AUTHOR, a->T->text_dim);
    }
}

static void draw_head(struct app *a)
{
    gfx_surface *s = a->ui.s;
    int x = NAV_W + PAD, right = a->ui.w - PAD, tx = x;
    const char *title, *sub;
    char t[96];
    if (ui_do_button(&a->ui, right - 100, 18, 100, 28, "Copy report")) copy_report(a);
    if (ui_do_button(&a->ui, right - 190, 18, 82, 28, a->scanning ? "Scanning" : "Refresh")) start_scan(a);
    if (a->detail >= 0 && a->m) {
        if (ui_do_button(&a->ui, x, 18, 60, 28, "Back")) go(a, a->view, -1);
        tx = x + 72;
    }
    if (a->detail >= 0 && a->m) { title = a->m->d[a->detail].title; sub = cat_name[a->m->d[a->detail].cat]; }
    else {
        title = a->view == 0 ? "Hardware Information" : a->view == VIEW_ALL ? "All hardware" : cat_name[a->view - VIEW_CAT];
        if (!a->m) sub = "Looking at the hardware...";
        else if (a->view < VIEW_CAT) sub = a->view == 0 ? "What is in this computer" : "Every category and device";
        else {
            int n = cat_count(a->m, a->view - VIEW_CAT);
            snprintf(t, sizeof(t), a->view - VIEW_CAT == C_PORTS ? "%d ports and controllers" : n == 1 ? "%d device" : "%d devices", n);
            sub = t;
        }
    }
    if (a->ui.now < a->msg_until) sub = a->msg;
    text_fit(s, a->big, tx, 12, right - 202 - tx, title, a->T->text);
    text_fit(s, a->small, tx, 40, right - 202 - tx, sub, a->ui.now < a->msg_until ? a->T->accent : a->T->text_dim);
}

static void draw_page(struct app *a)
{
    ui_ctx *u = &a->ui;
    int x, y, w, max, pos, old;
    a->vx = NAV_W + 1;
    a->vy = HEAD_H;
    a->vw = u->w - a->vx;
    a->vh = u->h - HEAD_H;
    if (!a->m) return;
    /* keys that no widget took */
    if (u->key == GFX_KEY_PAGE_DOWN) a->scroll += a->vh - 40;
    else if (u->key == GFX_KEY_PAGE_UP) a->scroll -= a->vh - 40;
    else if (u->key == GFX_KEY_DOWN) a->scroll += 40;
    else if (u->key == GFX_KEY_UP) a->scroll -= 40;
    else if (u->key == GFX_KEY_HOME) a->scroll = 0;
    else if (u->key == GFX_KEY_END) a->scroll = a->height;
    if (u->wheel && u->mx >= a->vx) a->scroll += u->wheel * 60;
    max = a->height - a->vh;
    if (max < 0) max = 0;
    if (max > 0) {
        pos = old = a->scroll > max ? max : a->scroll < 0 ? 0 : a->scroll;
        if (ui_do_vscroll(u, u->w - 16, a->vy, 16, a->vh, &pos, a->height, a->vh)) {
            if (pos == old + 1) pos += 39;              /* the arrow buttons move one unit */
            else if (pos == old - 1) pos -= 39;
            a->scroll = pos;
        }
    }
    if (a->scroll > max) a->scroll = max;
    if (a->scroll < 0) a->scroll = 0;
    x = NAV_W + PAD;
    y = a->vy + 4 - a->scroll;
    w = u->w - x - PAD - (max > 0 ? 8 : 0);
    gfx_set_clip(u->s, a->vx, a->vy, a->vw - (max > 0 ? 16 : 0), a->vh);
    if (a->detail >= 0) pos = page_detail(a, x, y, w);
    else if (a->view == 0) pos = page_overview(a, x, y, w);
    else if (a->view == VIEW_ALL) pos = page_all(a, x, y, w);
    else pos = page_category(a, a->view - VIEW_CAT, x, y, w);
    gfx_reset_clip(u->s);
    pos += 12;
    if (pos != a->height) { a->height = pos; ui_redraw(u); }
}

static int window(void)
{
    static struct app a;
    if (gfx_init_window("Hardware Information", 960, 640) < 0) {
        fprintf(stderr, "hwinfo: cannot open a window. For text: hwinfo --text\n");
        return 1;
    }
    a.detail = -1;
    a.big = gfx_font_system(0, 20);
    a.mid = gfx_font_system(0, 15);
    a.small = gfx_font_system(0, 13);
    ui_init(&a.ui);
    start_scan(&a);
    while (ui_run(&a.ui)) {
        a.T = ui_theme_get();
        finish_scan(&a);
        a.ui.tick_ms = a.scanning ? 60 : a.ui.now < a.msg_until ? 500 : 0;
        gfx_clear(a.ui.s, a.T->window_bg);
        if (a.ui.key == GFX_KEY_F5) { a.ui.key = 0; start_scan(&a); }
        else if (a.ui.key == 3) { a.ui.key = 0; copy_report(&a); }              /* Ctrl+C */
        else if ((a.ui.key == GFX_KEY_ESC || a.ui.key == GFX_KEY_BACKSPACE) && a.detail >= 0) { a.ui.key = 0; go(&a, a.view, -1); }
        draw_nav(&a);
        draw_head(&a);
        draw_page(&a);
    }
    if (a.scanning == 1) pthread_join(a.th, NULL);
    model_free(a.fresh);
    model_free(a.m);
    free(a.open);
    gfx_quit();
    return 0;
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "--text")) {
        struct model *m = scan_all(read_bluetooth());
        char *r = m ? report(m) : NULL;
        if (!r) { fprintf(stderr, "hwinfo: not enough memory\n"); return 1; }
        fputs(r, stdout);
        free(r);
        model_free(m);
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "-T")) return self_test();
    if (argc > 1 && !strcmp(argv[1], "--version")) { printf("hwinfo %s\n", HW_VERSION); return 0; }
    if (argc > 1) {
        printf("Hardware Information " HW_VERSION " by " HW_AUTHOR "\n"
               "rozOS integration (built in, kernel data: SMBIOS, EDID, ...): rozOS project\n"
               "usage: hwinfo           the window\n       hwinfo --text    the information as text\n       hwinfo -T        self-test\n");
        return !strcmp(argv[1], "--help") || !strcmp(argv[1], "-h") ? 0 : 2;
    }
    return window();
}
