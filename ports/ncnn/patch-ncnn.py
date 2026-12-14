#!/usr/bin/env python3
# rozOS — ncnn-এর উৎসে ছোট বদল (build-ncnn.sh চালায়; একাধিকবার চালালেও ক্ষতি নেই)
#  cpu.cpp: অচেনা প্ল্যাটফর্মে কোরের সংখ্যা omp_get_max_threads() থেকে নেয় — simpleomp আবার
#  get_cpu_count() ডাকে, ফলে অসীম চক্র (স্ট্যাক শেষ)। rozOS-এ sysconf(_SC_NPROCESSORS_ONLN) (ধাপ ২০খ)।
import sys, os
src = sys.argv[1]
p = os.path.join(src, 'src', 'cpu.cpp')
s = open(p).read()
mark = '/* rozOS: sysconf */'
if mark not in s:
    old = '''#elif __APPLE__
    size_t len = sizeof(count);
    sysctlbyname("hw.ncpu", &count, &len, NULL, 0);
#else
#ifdef _OPENMP
    count = omp_get_max_threads();'''
    new = '''#elif __APPLE__
    size_t len = sizeof(count);
    sysctlbyname("hw.ncpu", &count, &len, NULL, 0);
#elif defined __rozos__
    count = (int)sysconf(_SC_NPROCESSORS_ONLN); ''' + mark + '''
#else
#ifdef _OPENMP
    count = omp_get_max_threads();'''
    if s.count(old) != 1:
        sys.exit('patch-ncnn: cpu.cpp-এর জায়গা পাওয়া গেল না (ncnn-এর সংস্করণ বদলেছে?)')
    s = s.replace(old, new)
    s = s.replace('#include "cpu.h"', '#include "cpu.h"\n#if defined __rozos__\n#include <unistd.h> /* rozOS */\n#endif', 1)
    open(p, 'w').write(s)
    print('patch-ncnn: cpu.cpp ঠিক করা হলো')
else:
    print('patch-ncnn: আগেই করা')
