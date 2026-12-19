/* rozOS — nslookup <name>: DNS দিয়ে নামের ঠিকানা (ধাপ ৯)
 * ধাপ ৩৭থ: IPv6-ও — আগে IPv4 (A), তারপর IPv6 (AAAA); যেকোনো একটা পেলেই সফল।
 *   nslookup [-4|-6] <name>     শুধু এক ধরন */

#include <stdio.h>
#include <string.h>
#include <arpa/inet.h>
#include <netdb.h>

static int look(const char *name, int family, int quiet_none)
{
    struct addrinfo hints = { 0 }, *ai;
    char a[INET6_ADDRSTRLEN];
    int r;
    hints.ai_family = family;
    r = getaddrinfo(name, NULL, &hints, &ai);
    if (r) {
        if (!quiet_none || r != EAI_NONAME) fprintf(stderr, "nslookup: %s: %s%s\n", name, gai_strerror(r),
                                                    family == AF_INET6 ? " (IPv6)" : "");
        return r;
    }
    if (family == AF_INET6)
        printf("%s has IPv6 address %s\n", name,
               inet_ntop(AF_INET6, &((struct sockaddr_in6 *)ai->ai_addr)->sin6_addr, a, sizeof(a)));
    else
        printf("%s has address %s\n", name, inet_ntoa(((struct sockaddr_in *)ai->ai_addr)->sin_addr));
    freeaddrinfo(ai);
    return 0;
}

int main(int argc, char **argv)
{
    int only = 0, r4 = -1, r6 = -1;
    const char *name;
    if (argc >= 2 && (!strcmp(argv[1], "-4") || !strcmp(argv[1], "-6"))) {
        only = argv[1][1] - '0';
        argv++;
        argc--;
    }
    if (argc < 2) {
        fprintf(stderr, "usage: nslookup [-4|-6] <name>\n");
        return 2;
    }
    name = argv[1];
    if (only != 6) r4 = look(name, AF_INET, only == 0);
    if (only == 6 || (only == 0 && r4 != EAI_AGAIN)) r6 = look(name, AF_INET6, only == 0);
    if (only == 0 && r4 == EAI_NONAME && r6 == EAI_NONAME) fprintf(stderr, "nslookup: %s: %s\n", name, gai_strerror(r4));
    return (r4 == 0 || r6 == 0) ? 0 : 1;
}
