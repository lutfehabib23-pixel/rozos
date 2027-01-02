/* rozOS — FAT-এর সরঞ্জামের ডিস্ক-নিরাপত্তা (ধাপ ৪২aq; help fat-tools)
 * dosfstools (mkfs.fat, fsck.fat, fatlabel) আর mtools (mformat, mcopy ...) দুটোই এটা ডাকে, লেখার জন্য খোলার আগে:
 *   - ছবি-ফাইল (.img) সবসময় চলে
 *   - ডিস্ক (/dev/sdX, sdX1 ...) যদি নিজে বা তার কোনো partition mount করা থাকে, বা rozOS সেখান থেকে চলছে → না
 * fatsafe_busy: 0 = লেখা যায়; নইলে 1, আর কারণ why-তে (ইংরেজিতে, প্রোগ্রামের বার্তার মতো)। */
#ifndef ROZOS_FATSAFE_H
#define ROZOS_FATSAFE_H
#include <stddef.h>
struct rozos_diskinfo;
int fatsafe_busy(const char *path, char *why, size_t n);
/* fd কোন ডিস্ক বা partition (rozos_diskctl-এর তালিকা থেকে; help disks)? ছবি-ফাইল বা অজানা হলে NULL।
 * rozOS-এর devfs-এ ডিস্ক "character device", মাপও দেয় না — তাই মাপ, sector, partition-এর শুরু এখান থেকে। */
const struct rozos_diskinfo *fatsafe_disk(int fd);
#endif
