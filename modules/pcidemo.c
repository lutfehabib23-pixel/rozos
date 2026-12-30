/* rozOS — উদাহরণ PCI ড্রাইভার মডিউল (ধাপ ৪১ব)
 *
 *   insmod pcidemo   → host bridge (প্রতিটা PC-তে আছে) "ধরে"; kmon-এর lspci-তে [driver pcidemo]
 *   rmmod pcidemo    → ছেড়ে দেয়
 *
 * যন্ত্রে কিছু লেখে না, শুধু তার ID পড়ে — তাই যেকোনো মেশিনে নিরাপদ। আসল ড্রাইভারে ids-এ
 * নিজের কার্ড, আর probe-এ pci_enable_device(), vmm_map_mmio() ইত্যাদি (rozos/driver.h)। */

#include <rozos/module.h>
#include <rozos/driver.h>
#include <rozos/errno.h>
#include <rozos/printf.h>

ROZMOD_INFO("pcidemo", "example PCI driver: claims the host bridge");

static int demo_probe(struct pci_device *d)
{
    kprintf("[pcidemo] found %04x:%04x at %02x:%02x.%u\n", (unsigned)pci_read16(d, PCI_VENDOR_ID),
            (unsigned)pci_read16(d, PCI_DEVICE_ID), (unsigned)d->bus, (unsigned)d->slot, (unsigned)d->func);
    return 0;
}

static void demo_remove(struct pci_device *d)
{
    kprintf("[pcidemo] released %02x:%02x.%u\n", (unsigned)d->bus, (unsigned)d->slot, (unsigned)d->func);
}

static const struct pci_match demo_ids[] = { PCI_MATCH_CLASS(0x06, 0x00, PCI_ANY_CLASS) };
static struct pci_driver demo = {
    .name = "pcidemo", .ids = demo_ids, .nids = 1, .probe = demo_probe, .remove = demo_remove
};

int rozmod_init(void)
{
    int n = pci_driver_register(&demo);
    if (n == 0) pci_driver_unregister(&demo);
    return n > 0 ? 0 : -ENODEV;
}

void rozmod_exit(void)
{
    pci_driver_unregister(&demo);
}
