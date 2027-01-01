/* rozOS — reboot: কম্পিউটার আবার চালু (ধাপ ১১খ)
 * কার্নেল আগে ডিস্ক sync করে। Limine-এর মেনুতে অন্য kernel বাছা যায় (help boot-menu)।
 * ধাপ ৩৪চ: আগে চলা প্রোগ্রামগুলো নিরাপদে থামে (SIGTERM → ৩ সে. → sync → SIGKILL); -f = সরাসরি */

#include <stdio.h>
#include <string.h>
#include <sys/reboot.h>
#include "stopall.h"

int main(int argc, char **argv)
{
    int force = argc > 1 && !strcmp(argv[1], "-f");
    printf("rebooting...\n");
    fflush(stdout);
    if (!force) stopall(0, "reboot");                      /* ধাপ ৩৪চ */
    reboot(RB_AUTOBOOT);
    perror("reboot");
    return 1;
}
