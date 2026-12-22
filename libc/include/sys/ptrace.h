/* rozOS — ধাপ ৩৮ত: ptrace (Linux x86-64-এর নম্বর) — debugger (rozdbg)-এর জন্য
 * কে কাকে: শুধু মা তার নিজের সন্তানকে (সন্তান PTRACE_TRACEME, বা মা PTRACE_ATTACH)।
 * PEEK*: ফল ফেরত মান হিসেবে (ভুল হলে -1 আর errno; -1 নিজেও মান হতে পারে — আগে errno = 0)। */
#ifndef _SYS_PTRACE_H
#define _SYS_PTRACE_H

#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

enum __ptrace_request {
    PTRACE_TRACEME = 0,
    PTRACE_PEEKTEXT = 1,
    PTRACE_PEEKDATA = 2,
    PTRACE_PEEKUSER = 3,
    PTRACE_POKETEXT = 4,
    PTRACE_POKEDATA = 5,
    PTRACE_CONT = 7,
    PTRACE_KILL = 8,
    PTRACE_SINGLESTEP = 9,
    PTRACE_GETREGS = 12,
    PTRACE_SETREGS = 13,
    PTRACE_ATTACH = 16,
    PTRACE_DETACH = 17,
    PTRACE_SETOPTIONS = 0x4200,
    PTRACE_GETSIGINFO = 0x4202
};
#define PT_TRACE_ME PTRACE_TRACEME

#define PTRACE_O_EXITKILL 0x100000

/* si_code (SIGTRAP) */
#ifndef TRAP_BRKPT
#define TRAP_BRKPT 1
#define TRAP_TRACE 2
#endif

long ptrace(int request, ...);

#ifdef __cplusplus
}
#endif
#endif
