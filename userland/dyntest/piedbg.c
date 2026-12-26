/* rozOS — systest-এর জন্য static-pie প্রোগ্রাম (ধাপ ৪০ভ-২): rozdbg প্রতি চালুতে আলাদা ঠিকানা মিলিয়ে breakpoint,
 * argument, global (DW_OP_addr) আর call stack দেখাতে পারে কিনা। বিল্ড: Makefile-এর piedbg নিয়ম (-g -O0 -static-pie)। */
#include <stdio.h>

int counter = 5;
static const char *names[] = { "zero", "one", "two" };

int add(int a, int b)
{
    int s = a + b;
    counter += s;
    return s;
}

int main(void)
{
    int x = add(40, 2);
    printf("piedbg %d %s %d\n", x, names[1], counter);
    return x - 40;
}
