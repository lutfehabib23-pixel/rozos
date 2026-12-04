/* rozOS — Mbed TLS 3.6-এর জন্য নিজস্ব বদল (ধাপ ২৯গ)।
 * mbedtls_config.h (ডিফল্ট) পড়ার পরে এটা আসে (MBEDTLS_USER_CONFIG_FILE): শুধু ক্লায়েন্ট,
 * TLS 1.3 + 1.2, X.509, PSA crypto; সার্ভার/DTLS/net/timing/threading বাদ। এলোমেলো সংখ্যা
 * rozOS-এর getrandom() থেকে (mbedtls_hardware_poll, rozhttp.c)। */
#ifndef ROZOS_MBEDTLS_USER_H
#define ROZOS_MBEDTLS_USER_H

#undef MBEDTLS_NET_C                     /* সকেট আমরা নিজে চালাই (rozhttp: send/recv callback) */
#undef MBEDTLS_TIMING_C
#undef MBEDTLS_PSA_ITS_FILE_C            /* কী ফাইলে রাখা নয় */
#undef MBEDTLS_PSA_CRYPTO_STORAGE_C
#undef MBEDTLS_SSL_SRV_C                 /* শুধু ক্লায়েন্ট */
#undef MBEDTLS_SSL_PROTO_DTLS
#undef MBEDTLS_SSL_DTLS_ANTI_REPLAY
#undef MBEDTLS_SSL_DTLS_HELLO_VERIFY
#undef MBEDTLS_SSL_DTLS_CLIENT_PORT_REUSE
#undef MBEDTLS_SSL_DTLS_CONNECTION_ID
#undef MBEDTLS_SSL_DTLS_SRTP
#undef MBEDTLS_SSL_COOKIE_C
#undef MBEDTLS_SSL_TICKET_C
#undef MBEDTLS_SELF_TEST
#undef MBEDTLS_DEBUG_C
#undef MBEDTLS_PADLOCK_C                 /* শুধু ৩২-বিট VIA */
#undef MBEDTLS_THREADING_C

#define MBEDTLS_NO_UDBL_DIVISION         /* ১২৮-বিট ভাগ নয় — TCC-র লাইব্রেরিতে __udivti3 নেই
                                          * (rozOS-এর ভেতরে tcc prog.c -lrozhttp link হয়) */
#define MBEDTLS_NO_PLATFORM_ENTROPY      /* rozOS "unix" নয় — নিজের উৎস: */
#define MBEDTLS_ENTROPY_HARDWARE_ALT     /* mbedtls_hardware_poll() → getrandom() */

#define MBEDTLS_SSL_PROTO_TLS1_3         /* নিশ্চিত করা (৩.৬-এ ডিফল্ট চালু) */
#define MBEDTLS_SSL_PROTO_TLS1_2
#define MBEDTLS_SSL_SERVER_NAME_INDICATION
#define MBEDTLS_SSL_TLS1_3_COMPATIBILITY_MODE

#endif
