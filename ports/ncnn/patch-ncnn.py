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

# ধাপ ৩৯ঘ: simpleomp.cpp-র GOMP_parallel (gcc এটাই ডাকে) — দুটো বাগ (claude/rozos-ncnn-mt-bug.md):
#  ১) অঞ্চল শেষে বাইরের থ্রেডের নম্বর/সংখ্যা (tls_thread_num, tls_num_threads) ফেরত দিত না। সমান্তরাল লুপের
#     ভেতরে ১-থ্রেডের অঞ্চল (যেমন Winograd-এর transform_input_tile(..., 1)) থাকলে কর্মী থ্রেডের নম্বর 0 হয়ে
#     যেত, তখন সবাই B_tileX.channel(0)-এ একসাথে লিখত → বহু-থ্রেডে ভুল ফল। এখন libgomp-এর মতো ফেরত দেয়।
#  ২) শেষের অপেক্ষা `if` → `while` (cond-এর ভুয়া জাগায় কাজ শেষের আগে বেরোনো নয়)।
#  GOMP_parallel_start/end আর __kmpc_fork_call (clang) অপরিবর্তিত — libncnn.a-তে কেউ ডাকে না।
p = os.path.join(src, 'src', 'simpleomp.cpp')
s = open(p).read()
mark = '/* rozOS: GOMP_parallel keeps the outer thread number */'
if mark not in s:
    head = 'void GOMP_parallel(void (*fn)(void*), void* data, unsigned num_threads, unsigned int /*flags*/)\n{'
    wait_old = '''    int num_threads_to_wait = num_threads - 1;
    ncnn::Mutex finish_lock;
    ncnn::ConditionVariable finish_condition;

    // TODO portable stack allocation
    ncnn::KMPTask* tasks = (ncnn::KMPTask*)alloca((num_threads - 1) * sizeof(ncnn::KMPTask));
    for (unsigned i = 0; i < num_threads - 1; i++)
    {
        tasks[i].fn = fn;
        tasks[i].data = data;'''
    if s.count(head) != 1 or s.count(wait_old) != 1:
        sys.exit('patch-ncnn: simpleomp.cpp-এর GOMP_parallel পাওয়া গেল না (ncnn-এর সংস্করণ বদলেছে?)')
    i = s.index(head)
    j = s.index(wait_old, i)
    k = s.index('        if (num_threads_to_wait != 0)\n        {\n            finish_condition.wait(finish_lock);\n        }', j)
    s = (s[:k] + '        while (num_threads_to_wait != 0) /* rozOS: while, not if */\n        {\n            finish_condition.wait(finish_lock);\n        }'
         + s[k + len('        if (num_threads_to_wait != 0)\n        {\n            finish_condition.wait(finish_lock);\n        }'):])
    s = s.replace(head, '''static void GOMP_parallel_rozos(void (*fn)(void*), void* data, unsigned num_threads);

void GOMP_parallel(void (*fn)(void*), void* data, unsigned num_threads, unsigned int /*flags*/)
{
    ''' + mark + '''
    void* outer_thread_num = tls_thread_num.get();
    void* outer_num_threads = tls_num_threads.get();
    GOMP_parallel_rozos(fn, data, num_threads);
    tls_thread_num.set(outer_thread_num);
    tls_num_threads.set(outer_num_threads);
}

static void GOMP_parallel_rozos(void (*fn)(void*), void* data, unsigned num_threads)
{''', 1)
    open(p, 'w').write(s)
    print('patch-ncnn: simpleomp.cpp ঠিক করা হলো (GOMP_parallel)')
else:
    print('patch-ncnn: simpleomp.cpp আগেই করা')
