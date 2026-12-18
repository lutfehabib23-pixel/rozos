/* rozOS — /usr/bin/rozaid (ধাপ ৩৭খ): CPU দেখে AI-র ইঞ্জিনের ঠিক সংস্করণ চালায়
 * AVX2 + FMA + F16C থাকলে /usr/libexec/rozai/rozaid-avx2 (আসল পিসি, কয়েক গুণ দ্রুত), নইলে rozaid-sse (QEMU,
 * পুরোনো CPU)। সব আর্গুমেন্ট (-f ...) ইঞ্জিন নিজে পায়। সাধারণত librozai নিজেই চালায় — help rozai। */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define LIBEXEC "/usr/libexec/rozai"

static int cpu_avx2(void)
{
    unsigned a, b, c, d, xlo, xhi;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0), "c"(0));
    if (a < 7) return 0;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
    if (!(c & (1u << 27)) || !(c & (1u << 28)) || !(c & (1u << 12)) || !(c & (1u << 29))) return 0;  /* OSXSAVE AVX FMA F16C */
    __asm__ volatile("xgetbv" : "=a"(xlo), "=d"(xhi) : "c"(0));
    if ((xlo & 6) != 6) return 0;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(7), "c"(0));
    return (b & (1u << 5)) != 0;                                                    /* AVX2 */
}

int main(int argc, char **argv)
{
    char path[128];
    (void)argc;
    snprintf(path, sizeof(path), LIBEXEC "/rozaid-%s", cpu_avx2() ? "avx2" : "sse");
    argv[0] = path;
    execv(path, argv);
    fprintf(stderr, "rozaid: cannot run %s - reinstall: rozpkg install llama\n", path);
    return 127;
}
