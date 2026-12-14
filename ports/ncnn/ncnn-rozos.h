/* rozOS ধাপ ৩৬জ — ncnn-এর C API-র সাথে rozOS-এর বাড়তি দুটো ফাংশন (libncnn.a-তে আছে)
 *   #include <ncnn/c_api.h>
 *   #include <ncnn/ncnn-rozos.h>
 * light mode (ডিফল্ট চালু) একটা আউটপুট বের করার পর মাঝের মান মুছে দেয়। একাধিক আউটপুট
 * (যেমন RVM: pha, fgr, r1o…r4o) নিতে হলে extractor বানানোর আগে ncnn_option_set_lightmode(opt, 0)। */
#ifndef NCNN_ROZOS_H
#define NCNN_ROZOS_H
#include "c_api.h"
#ifdef __cplusplus
extern "C" {
#endif
void ncnn_option_set_lightmode(ncnn_option_t opt, int on);
int  ncnn_option_get_lightmode(const ncnn_option_t opt);
#ifdef __cplusplus
}
#endif
#endif
