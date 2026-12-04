/* rozOS — Mbed TLS-এর এলোমেলো সংখ্যার উৎস (ধাপ ২৯গ)
 * MBEDTLS_ENTROPY_HARDWARE_ALT: Mbed TLS এই ফাংশন ডাকে; আমরা কার্নেলের ChaCha20 CSPRNG
 * (getrandom, syscall 318 — RDRAND/RDSEED, TSC, নেটওয়ার্কের সময় দিয়ে ভরা) থেকে দিই। */
#include <stddef.h>
#include <sys/random.h>

int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen);

int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen)
{
    size_t got = 0;
    (void)data;
    while (got < len) {
        ssize_t n = getrandom(output + got, len - got, 0);
        if (n <= 0) break;
        got += (size_t)n;
    }
    *olen = got;
    return got == len ? 0 : -1;
}
