/* rozOS — PCI ড্রাইভারের নিবন্ধন আর probe table (ধাপ ৪১ব); rozos/driver.h দেখুন */

#include <stdint.h>
#include <stddef.h>
#include <rozos/driver.h>
#include <rozos/errno.h>
#include <rozos/printf.h>
#include <rozos/sched.h>
#include <rozos/string.h>

static struct pci_driver *drivers;
static struct kmutex lock;                       /* বুটে একা, পরে insmod/rmmod */

static int matches(const struct pci_match *m, const struct pci_device *d)
{
    return (m->vendor == PCI_ANY_ID || m->vendor == d->vendor_id) &&
           (m->device == PCI_ANY_ID || m->device == d->device_id) &&
           (m->class_code == PCI_ANY_CLASS || m->class_code == d->class_code) &&
           (m->subclass == PCI_ANY_CLASS || m->subclass == d->subclass) &&
           (m->prog_if == PCI_ANY_CLASS || m->prog_if == d->prog_if);
}

/* নামটা যন্ত্রে কপি হয় — মডিউল চলে গেলেও lspci ভুল জায়গা পড়ে না */
static void set_state(struct pci_device *d, struct pci_driver *drv, int state)
{
    d->drv_state = PCI_DRV_NONE;
    d->drv = state == PCI_DRV_BOUND ? drv : NULL;
    if (state == PCI_DRV_NONE) return;
    strncpy(d->drv_name, drv->name, sizeof(d->drv_name) - 1);
    d->drv_name[sizeof(d->drv_name) - 1] = '\0';
    d->drv_state = (uint8_t)state;
}

int pci_driver_register(struct pci_driver *drv)
{
    struct pci_driver *p, **tail;
    size_t i, k;
    int found = 0;
    if (!drv || !drv->name || !drv->probe || !drv->ids) return -EINVAL;
    kmutex_lock(&lock);
    for (tail = &drivers; (p = *tail) != NULL; tail = &p->next) {
        if (p == drv || !strcmp(p->name, drv->name)) {
            kmutex_unlock(&lock);
            return -EEXIST;
        }
    }
    drv->next = NULL;
    *tail = drv;
    for (i = 0; i < drv->nids; i++) {
        for (k = 0; k < pci_device_count(); k++) {
            struct pci_device *d = pci_device_at(k);
            int r;
            if (d->drv || !matches(&drv->ids[i], d)) continue;
            r = drv->probe(d);
            if (r == 0) {
                set_state(d, drv, PCI_DRV_BOUND);
                found++;
            } else if (r != -ENODEV) {
                set_state(d, drv, PCI_DRV_FAILED);
            }
        }
    }
    kmutex_unlock(&lock);
    return found;
}

static void unlink_driver(struct pci_driver *drv)    /* lock হাতে */
{
    struct pci_driver **at;
    size_t k;
    for (k = 0; k < pci_device_count(); k++) {
        struct pci_device *d = pci_device_at(k);
        if (d->drv == drv) {
            if (drv->remove) drv->remove(d);
            set_state(d, drv, PCI_DRV_NONE);
        } else if (d->drv_state == PCI_DRV_FAILED && !strncmp(d->drv_name, drv->name, sizeof(d->drv_name) - 1)) {
            set_state(d, drv, PCI_DRV_NONE);
        }
    }
    for (at = &drivers; *at; at = &(*at)->next) {
        if (*at == drv) {
            *at = drv->next;
            break;
        }
    }
    drv->next = NULL;
}

int pci_driver_unregister(struct pci_driver *drv)
{
    struct pci_driver *p;
    int r = -ENOENT;
    kmutex_lock(&lock);
    for (p = drivers; p; p = p->next) {
        if (p == drv) {
            unlink_driver(drv);
            r = 0;
            break;
        }
    }
    kmutex_unlock(&lock);
    return r;
}

void pci_driver_forget(uint64_t va, uint64_t size)
{
    struct pci_driver *p, *next;
    kmutex_lock(&lock);
    for (p = drivers; p; p = next) {
        uint64_t a = (uint64_t)(uintptr_t)p;
        next = p->next;
        if (a >= va && a < va + size) {
            kprintf("[driver] %s was not unregistered by its module - removed\n", p->name);
            unlink_driver(p);
        }
    }
    kmutex_unlock(&lock);
}
