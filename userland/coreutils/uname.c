/* rozOS — uname [-asnrvm]: সিস্টেমের নাম
 * ধাপ ৩৪ঙ-৩খ: -s (নাম), -n (hostname), -r (সংস্করণ), -v (বিল্ড), -m (machine), একসাথে লেখা যায় (-sr);
 * কিছু না দিলে -s (আগের মতো), -a = সব (আগের মতো) */

#include <stdio.h>
#include <string.h>
#include <sys/utsname.h>

#define F_S 1
#define F_N 2
#define F_R 4
#define F_V 8
#define F_M 16

int main(int argc, char **argv)
{
    struct utsname u;
    int i, want = 0, first = 1;
    if (uname(&u) < 0) { perror("uname"); return 1; }
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) {
            fprintf(stderr, "usage: uname [-asnrvm]\n");
            return 1;
        }
        for (a++; *a; a++) {
            switch (*a) {
            case 'a': want |= F_S | F_N | F_R | F_V | F_M; break;
            case 's': want |= F_S; break;
            case 'n': want |= F_N; break;
            case 'r': want |= F_R; break;
            case 'v': want |= F_V; break;
            case 'm': want |= F_M; break;
            default:
                fprintf(stderr, "uname: unknown option -%c (use -a, -s, -n, -r, -v, -m)\n", *a);
                return 1;
            }
        }
    }
    if (!want) want = F_S;
    if (want & F_S) { printf("%s%s", first ? "" : " ", u.sysname);  first = 0; }
    if (want & F_N) { printf("%s%s", first ? "" : " ", u.nodename); first = 0; }
    if (want & F_R) { printf("%s%s", first ? "" : " ", u.release);  first = 0; }
    if (want & F_V) { printf("%s%s", first ? "" : " ", u.version);  first = 0; }
    if (want & F_M) { printf("%s%s", first ? "" : " ", u.machine);  first = 0; }
    printf("\n");
    return 0;
}
