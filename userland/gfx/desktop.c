/* rozOS — desktop: টেক্সট মোড থেকে ডেস্কটপ (rozwm) চালু (ধাপ ১৪)
 *   desktop          rozwm -t (একটা টার্মিনালসহ); ডেস্কটপ বন্ধ হলে এই shell-এ ফেরা
 * বুটে ডেস্কটপ না চাইলে /etc/rozos.conf-এ mode=text (help desktop)। */

#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>
#include <rozauth.h>

int main(void)
{
    if (geteuid() != 0) {                        /* ধাপ ৪২প: পর্দা root-এর; init লগইন পর্দা খোলে, এই টেক্সট সেশন শেষ হয় */
        int r = ra_task_quiet("desktop", NULL);
        if (r < 0) fprintf(stderr, "desktop: %s\n", ra_strerror(r));
        return r != 0;
    }
    execl("/bin/rozwm", "rozwm", "-t", (char *)NULL);
    fprintf(stderr, "desktop: /bin/rozwm: %s\n", strerror(errno));
    return 1;
}
