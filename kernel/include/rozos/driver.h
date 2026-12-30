/* rozOS — PCI ড্রাইভারের নিবন্ধন আর probe table (ধাপ ৪১ব)
 *
 * প্রতিটা ড্রাইভার একটা তালিকা দেয় (কোন vendor/device বা class তার) আর একটা probe ফাংশন।
 * pci_driver_register() তালিকার ক্রমে প্রতিটা মেলা যন্ত্রের জন্য probe ডাকে:
 *
 *   static const struct pci_match ids[] = { PCI_MATCH_ID(0x8086, 0x100E), PCI_MATCH_CLASS(0x01, 0x08, 0x02) };
 *   static struct pci_driver drv = { .name = "mycard", .ids = ids, .nids = 2, .probe = my_probe };
 *   pci_driver_register(&drv);
 *
 * তালিকার আগের ঘর আগে; একই ঘরে যন্ত্রগুলো বাসের ক্রমে — তাই eth0/sda-র নাম আগের মতোই থাকে।
 * ক্রম ঠিক করে ডাকার জায়গা (main.c, net.c), যেমন আগে ছিল।
 *
 * .ko মডিউল: rozmod_init-এ register, rozmod_exit-এ unregister (modules/pcidemo.c)। ভুলে গেলেও
 * rmmod-এর সময় কার্নেল নিজে সরায়। probe/remove-এর ভেতর থেকে register/unregister ডাকা যাবে না। */
#ifndef ROZOS_DRIVER_H
#define ROZOS_DRIVER_H

#include <stdint.h>
#include <stddef.h>
#include <rozos/pci.h>

#define PCI_ANY_ID    0xFFFF                     /* vendor/device: যেকোনো */
#define PCI_ANY_CLASS 0xFF                       /* class/subclass/prog_if: যেকোনো */

struct pci_match {
    uint16_t vendor, device;
    uint8_t  class_code, subclass, prog_if;
};
#define PCI_MATCH_ID(v, d)       { (v), (d), PCI_ANY_CLASS, PCI_ANY_CLASS, PCI_ANY_CLASS }
#define PCI_MATCH_CLASS(c, s, p) { PCI_ANY_ID, PCI_ANY_ID, (c), (s), (p) }

struct pci_driver {
    const char *name;                            /* lspci-তে দেখায় (১৫ অক্ষর পর্যন্ত) */
    const struct pci_match *ids;
    size_t nids;
    /* 0 = যন্ত্রটা এই ড্রাইভারের; -ENODEV = আমার নয় (বা লাগবে না); অন্য <0 = আমার, কিন্তু চালু হয়নি */
    int  (*probe)(struct pci_device *d);
    void (*remove)(struct pci_device *d);        /* unregister-এর সময় (NULL হতে পারে) */
    struct pci_driver *next;                     /* নিচেরটা নিবন্ধন স্তরের নিজের */
};

int  pci_driver_register(struct pci_driver *drv);    /* কয়টা যন্ত্র পেল; <0 = ভুল (-EEXIST: একই নাম) */
int  pci_driver_unregister(struct pci_driver *drv);
void pci_driver_forget(uint64_t va, uint64_t size);  /* module.c: এই জায়গার (মডিউলের) সব ড্রাইভার সরানো */

#endif
