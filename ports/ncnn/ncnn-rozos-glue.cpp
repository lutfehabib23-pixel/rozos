// rozOS ধাপ ৩৬জ — ncnn-কে rozOS-এ চালানোর ছোট জোড়া (build-ncnn.sh এটাকে libncnn.a-তে যোগ করে)
//  - __dso_handle: C++ global destructor-এর জন্য (rozlibc-এর crt0 এটা দেয় না)
//  - ncnn_option_set_lightmode: C API-তে নেই; RVM-এর মতো অনেক আউটপুটের মডেলে light mode
//    বন্ধ রাখতে হয় (নইলে একটা আউটপুট বের করার পর ইনপুট মুছে যায়, পরেরটায় ক্র্যাশ)
#include "option.h"
#include "c_api.h"

extern "C" {
void *__dso_handle = &__dso_handle;

void ncnn_option_set_lightmode(ncnn_option_t opt, int on)
{
    ((ncnn::Option *)opt)->lightmode = on != 0;
}

int ncnn_option_get_lightmode(const ncnn_option_t opt)
{
    return ((const ncnn::Option *)opt)->lightmode ? 1 : 0;
}
}
