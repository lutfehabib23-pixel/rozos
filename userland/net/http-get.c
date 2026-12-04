/* rozOS — http-get: http বা https দিয়ে একটা পাতা আনা (ধাপ ৯; ধাপ ১০-এ librozhttp + TLS)
 *
 *   http-get [-h] [-q] [-v] [-n] [-o file] http[s]://host[:port]/path
 *   -h        শুধু হেডার দেখানো (stdout-এ)     -o file   শরীরটা ফাইলে লেখা
 *   -q        চুপচাপ (হেডার/সারাংশ নয়)         -v        সংযোগ/redirect-এর ধাপ (ডিফল্টই চালু; -q-এর সাথে দিলে আবার চালু)
 *   -n        redirect (301/302...) অনুসরণ না করা
 *
 * ধাপ ২৯গ (TLS 1.3 — Mbed TLS):
 *   -X METHOD   GET ছাড়া (POST PUT DELETE HEAD ...)     -d DATA     শরীর পাঠানো (-d @file = ফাইল থেকে)
 *   -t TYPE     Content-Type (ডিফল্ট form)               -H "Name: value"  বাড়তি হেডার (কয়েকবার)
 *   -c FILE     cookie: আগে পড়া, শেষে সেভ (cookies.txt)    -z          gzip/deflate চাওয়া আর খোলা
 *   -V          TLS লাইব্রেরি দেখানো */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <rozos.h>
#include "rozhttp.h"

int main(int argc, char **argv)
{
    const char *outfile = NULL;
    struct rozhttp_opts o;
    struct rozhttp_result r;
    int out = 1, opt, headers_only = 0, quiet = 0, rc;
    long t0;
    struct rozhttp_req q;                        /* ধাপ ২৯গ */
    struct rozhttp_jar jar;
    const char *cookie_file = NULL;
    char hdrs[4096] = "";

    memset(&o, 0, sizeof(o));
    memset(&q, 0, sizeof(q));
    rozhttp_jar_init(&jar);
    o.header_fd = 2;
    o.max_redirects = 5;
    while ((opt = getopt(argc, argv, "ho:qvnX:d:t:H:c:zV")) != -1) {
        if (opt == 'h') headers_only = 1;
        else if (opt == 'o') outfile = optarg;
        else if (opt == 'q') quiet = 1;
        else if (opt == 'v') o.verbose = 1;
        else if (opt == 'n') o.no_follow = 1;
        else if (opt == 'X') q.method = optarg;
        else if (opt == 'd') {
            if (optarg[0] == '@') q.body_file = optarg + 1;
            else { q.body = optarg; q.body_len = strlen(optarg); }
        }
        else if (opt == 't') q.content_type = optarg;
        else if (opt == 'H') {
            size_t l = strlen(hdrs);
            snprintf(hdrs + l, sizeof(hdrs) - l, "%s\r\n", optarg);
            q.headers = hdrs;
        }
        else if (opt == 'c') cookie_file = optarg;
        else if (opt == 'z') q.compressed = 1;
        else if (opt == 'V') { printf("TLS: %s\n", rozhttp_tls_library()); return 0; }
        else return 2;
    }
    if (optind >= argc) {
        fprintf(stderr, "usage: http-get [-h] [-q] [-v] [-n] [-o file] [-X METHOD] [-d DATA|@file] [-t TYPE]\n"
                        "                [-H 'Name: value'] [-c cookies.txt] [-z] [-V] http[s]://host[:port]/path\n");
        return 2;
    }
    if (cookie_file) {
        if (rozhttp_jar_load(&jar, cookie_file) < 0) fprintf(stderr, "http-get: cannot read %s\n", cookie_file);
        q.jar = &jar;
    }
    if (!strncmp(argv[optind], "https://", 8) && !rozhttp_tls_available()) {
        fprintf(stderr, "http-get: this build has no TLS (BearSSL) — https is unavailable\n");
        return 2;
    }
    if (headers_only) {
        o.header_fd = 1;
        o.no_body = 1;
    } else if (quiet) {
        o.header_fd = -1;
    }
    /* ধাপ ৯-এর মতো "connecting to ..." সবসময় দেখানো (-q ছাড়া); -v আগে থেকেই চালু রাখে */
    if (!quiet) o.verbose = 1;
    if (outfile) {
        out = open(outfile, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (out < 0) { fprintf(stderr, "http-get: %s: %s\n", outfile, strerror(errno)); return 1; }
        o.progress = !quiet;
    }
    t0 = rozos_now_ms();
    rc = rozhttp_request(argv[optind], &q, out, &o, &r);
    if (outfile) close(out);
    if (cookie_file) {                           /* ব্যর্থ হলেও পাওয়া cookie রাখা */
        if (rozhttp_jar_save(&jar, cookie_file) < 0) fprintf(stderr, "http-get: cannot write %s\n", cookie_file);
        rozhttp_jar_free(&jar);
    }
    if (rc < 0) {
        fprintf(stderr, "http-get: %s\n", r.error);
        return 1;
    }
    if (!quiet) {
        long ms = rozos_now_ms() - t0;
        if (headers_only) {
            fprintf(stderr, "HTTP %d%s, headers only, %ld ms\n", r.status, r.tls ? " (TLS)" : "", ms);
        } else {
            fprintf(stderr, "\n%ld bytes in %ld ms%s%s%s%s%s\n", r.bytes, ms, r.tls ? ", " : "",
                    r.tls ? (r.tls_version[0] ? r.tls_version : "TLS") : "",
                    r.redirects ? ", after redirect" : "", r.decoded ? ", unpacked from " : "",
                    r.decoded ? r.content_encoding : "");
        }
        if (r.redirects) fprintf(stderr, "final URL: %s\n", r.final_url);
    }
    return 0;
}
