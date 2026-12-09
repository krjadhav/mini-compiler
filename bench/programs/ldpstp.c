#include <stdio.h>
#include <time.h>
_Alignas(16) static long buf[2];
static double now(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}
__attribute__((noinline)) static long paired(long n) {
    long acc = 0, a = 1, b = 2;
    for (long i = 0; i < n; i++)
        __asm__ volatile(
            "stp %1, %2, [%3]\n\t"
            "ldp %1, %2, [%3]\n\t"
            "add %0, %0, %1"
            : "+r"(acc), "+&r"(a), "+&r"(b) : "r"(buf) : "memory");
    return acc;
}
__attribute__((noinline)) static long split(long n) {
    long acc = 0, a = 1, b = 2;
    for (long i = 0; i < n; i++)
        __asm__ volatile(
            "str %1, [%3]\n\t"
            "str %2, [%3, #8]\n\t"
            "ldr %1, [%3]\n\t"
            "ldr %2, [%3, #8]\n\t"
            "add %0, %0, %1"
            : "+r"(acc), "+&r"(a), "+&r"(b) : "r"(buf) : "memory");
    return acc;
}
int main(void) {
    const long n = 200000000;
    for (int trial = 0; trial < 8; ++trial) {
        for (int turn = 0; turn < 2; ++turn) {
            int use_pair = (trial + turn) % 2 == 0;
            double start = now();
            long sum = use_pair ? paired(n) : split(n);
            double elapsed = now() - start;
            if (sum != n) return 1;
            printf("%d %s %.3f ns/iteration\n", trial, use_pair ? "paired" : "split",
                   elapsed * 1e9 / n);
        }
    }
    return 0;
}
