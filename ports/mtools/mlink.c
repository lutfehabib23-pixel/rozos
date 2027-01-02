/* rozOS — mtools-এর কমান্ডের নাম (ধাপ ৪২aq; help fat-tools)
 *
 * mtools একটাই প্রোগ্রাম (/bin/mtools), নাম দেখে কাজ বেছে নেয় (mcopy, mdir ...)। Linux-এ নামগুলো symlink; rozOS-এর
 * লাইভ ISO-র initrd symlink রাখে না, আর পুরো কপি হলে প্রতিটা ~1.5 MB। তাই প্রতিটা নাম এই ছোট প্রোগ্রাম: argv[0]
 * (নামটা) যেমন আছে তেমন রেখে /bin/mtools চালায়। stdio ছাড়া (ছোট থাকে)। */
#include <unistd.h>

int main(int argc, char **argv)
{
    static const char msg[] = "mtools: cannot run /bin/mtools\n";
    (void)argc;
    execv("/bin/mtools", argv);
    write(2, msg, sizeof(msg) - 1);
    return 127;
}
