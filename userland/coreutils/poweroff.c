/* rozOS — poweroff [-h] [-f]: বিদ্যুৎ বন্ধ (ACPI), -h = শুধু থামা (ধাপ ১১খ)
 * QEMU-তে poweroff দিলে QEMU নিজেও বন্ধ হয়।
 * ধাপ ৩৪চ: আগে চলা প্রোগ্রামগুলো নিরাপদে থামে (SIGTERM → ৩ সে. → sync → SIGKILL); -f = সরাসরি */

#include <stdio.h>
#include <string.h>
#include <sys/reboot.h>
#include "stopall.h"

int main(int argc, char **argv)
{
    int halt = 0, force = 0, i;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-h")) halt = 1;
        else if (!strcmp(argv[i], "-f")) force = 1;
    }
    printf("%s...\n", halt ? "halting" : "powering off");
    fflush(stdout);
    if (!force) stopall(0, halt ? "halt" : "poweroff");                      /* ধাপ ৩৪চ */
    reboot(halt ? RB_HALT_SYSTEM : RB_POWER_OFF);
    perror("poweroff");
    return 1;
}
