/* rozOS — ধাপ ৩৮ঢ: হার্ডওয়্যারের তথ্য প্রোগ্রামকে দেওয়া (শুধু পড়া; কিছুই বদলায় না)
 *
 *   /dev/smbios  ফার্মওয়্যারের SMBIOS: বাইট 0-31 = entry point ("_SM_" বা "_SM3_", বাকিটা শূন্য),
 *                বাইট 32 থেকে = structure table (মাদারবোর্ড, BIOS, RAM, প্রসেসরের সকেট, পোর্ট)।
 *                নেই (ফার্মওয়্যার দেয়নি) হলে ডিভাইসটাও নেই।
 *   /dev/edid    মনিটরের EDID (১২৮ বাইটের ব্লক, extension সহ); বুটলোডার না দিলে ডিভাইস নেই।
 * পার্স করে Hardware Information (userland/gfx/hwinfo.c); কার্নেল শুধু বাইটগুলো দেয়। */
#ifndef ROZOS_HWDATA_H
#define ROZOS_HWDATA_H

#include <stdint.h>

#define HWDATA_EDID_MAX   1024
#define HWDATA_SMBIOS_MAX (256u * 1024u)

uint32_t fb_edid(const uint8_t **data);      /* fb.c: বুটে কপি করা EDID */
void hwdata_init(void);                      /* main.c: devfs আর VMM চালুর পরে */

#endif
