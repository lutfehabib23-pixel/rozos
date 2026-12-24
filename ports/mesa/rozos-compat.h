/* rozOS — Mesa বিল্ডে সব ফাইলের আগে (-include; ধাপ ৪০ক): rozlibc-তে যা নেই, শুধু Mesa-র জন্য */
#ifndef ROZOS_MESA_COMPAT_H
#define ROZOS_MESA_COMPAT_H
#if defined(__rozos__) && !defined(__ASSEMBLER__)
#include <stdint.h>
/* ELF note-এর হেডার (util/build_id.c) — rozlibc-র elf.h-এ নেই */
#ifndef NT_GNU_BUILD_ID
#define NT_GNU_BUILD_ID 3
typedef struct { uint32_t n_namesz, n_descsz, n_type; } Elf64_Nhdr;
typedef struct { uint32_t n_namesz, n_descsz, n_type; } Elf32_Nhdr;
#endif
#endif
#endif
