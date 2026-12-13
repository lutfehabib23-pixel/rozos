/* rozmail — মেইলের মূল অংশ: অ্যাকাউন্ট, IMAP, SMTP, MIME (ধাপ ৩১ক)
 *
 * নেটওয়ার্ক librozhttp-এর rozhttp_sock (TLS 1.3/1.2, সার্টিফিকেট যাচাই)।
 * একই থ্রেড থেকে একসাথে একটাই IMAP সংযোগ ব্যবহার করো (struct imap থ্রেড-নিরাপদ নয়)। */
#ifndef ROZMAIL_CORE_H
#define ROZMAIL_CORE_H

#include <stddef.h>
#include <rozhttp.h>

#define MC_ERR 256

/* ---------- টুকরো বাফার ---------- */
struct mbuf {
    char *p;
    size_t n, cap;
};
void mb_add(struct mbuf *b, const void *data, size_t n);
void mb_str(struct mbuf *b, const char *s);
void mb_printf(struct mbuf *b, const char *fmt, ...);
void mb_free(struct mbuf *b);
char *mb_take(struct mbuf *b);        /* '\0'-শেষ স্ট্রিং ফেরত (free করো), b খালি হয় */

/* ---------- এনকোডিং ---------- */
void   mc_base64_enc(struct mbuf *out, const void *data, size_t n, int wrap76);
size_t mc_base64_dec(const char *in, size_t n, unsigned char *out);   /* out-এ ≥ n*3/4+3 জায়গা */
size_t mc_qp_dec(const char *in, size_t n, unsigned char *out, int header_q);
/* charset → UTF-8 (utf-8, us-ascii, iso-8859-1/latin1, windows-1252; অচেনা হলে হুবহু) */
void mc_to_utf8(struct mbuf *out, const char *charset, const unsigned char *in, size_t n);
/* RFC 2047 "=?UTF-8?B?...?=" খোলা — ফলাফল malloc করা */
char *mc_decode_header(const char *in);
/* দরকার হলে RFC 2047 (B) এনকোড — শুধু ASCII হলে হুবহু */
void mc_encode_header(struct mbuf *out, const char *utf8);
/* IMAP-এর modified UTF-7 ফোল্ডারের নাম ↔ UTF-8 */
void mc_mutf7_to_utf8(const char *in, char *out, size_t size);

/* ---------- অ্যাকাউন্ট (~/.config/rozmail/account) ---------- */
struct mc_account {
    char name[128];             /* দেখানোর নাম */
    char email[256];            /* ঠিকানা আর লগইনের নাম */
    char user[256];             /* লগইন (খালি = email) */
    char pass[256];             /* App Password (মেমোরিতে খোলা; ফাইলে এনক্রিপ্ট করা) */
    char imap_host[128];
    int  imap_port;             /* 993 = TLS, 143 = STARTTLS */
    char smtp_host[128];
    int  smtp_port;             /* 465 = TLS, 587 = STARTTLS */
};
void mc_account_gmail(struct mc_account *a);           /* Gmail-এর ডিফল্ট সার্ভার */
int  mc_account_load(struct mc_account *a);            /* 1 = আছে, 0 = নেই */
int  mc_account_save(const struct mc_account *a, char *err);   /* 0 / -1 */
const char *mc_config_dir(void);                       /* ~/.config/rozmail */
const char *mc_cache_dir(void);                        /* ~/.cache/rozmail */

/* ---------- IMAP ---------- */
struct imap {
    rozhttp_sock *s;
    int tag;
    int caps_move, caps_uidplus;
    char err[MC_ERR];
    /* SELECT-এর ফল */
    long exists, uidvalidity, uidnext;
    char selected[256];         /* কাঁচা (mUTF-7) নাম */
};
struct mc_folder {
    char raw[256];              /* সার্ভারের নাম (mUTF-7) — কমান্ডে এটা */
    char name[256];             /* দেখানোর নাম (UTF-8) */
    char role[12];              /* "inbox" "sent" "drafts" "trash" "junk" "all" "flagged" "archive" "" */
    int  noselect;
};
struct mc_header {
    long uid, seq, size;
    long date;                  /* INTERNALDATE (UNIX সময়) */
    int  seen, flagged, answered, attach;
    char from[200];             /* খোলা (UTF-8) */
    char to[300];
    char subject[300];
    char msgid[200];
    int  marked;                /* ধাপ ৩১গ: জানালায় একসাথে বাছাই (mailcore ছোঁয় না) */
    int  hidden;                /* rozmail 2.0: মোছা/সরানো — Undo-র সময় পর্যন্ত লুকানো (mailcore ছোঁয় না) */
};

int  imap_open(struct imap *im, const struct mc_account *a);          /* সংযোগ + LOGIN; 0 / -1 (im->err) */
void imap_close(struct imap *im);                                    /* LOGOUT */
/* একটা কমান্ড চালানো; *resp-এ পুরো উত্তর (literal সহ, malloc) — NULL দিলে বাদ। 0 = OK */
int  imap_cmd(struct imap *im, char **resp, size_t *rlen, const char *fmt, ...);
int  imap_list(struct imap *im, struct mc_folder **out, int *n);      /* free(*out) */
int  imap_select(struct imap *im, const char *raw);
/* সাম্প্রতিক count-টা (বা seq_hi থেকে নিচে) — নতুন আগে; free(*out) */
int  imap_headers(struct imap *im, long seq_hi, int count, struct mc_header **out, int *n);
int  imap_fetch_body(struct imap *im, long uid, char **msg, size_t *len);   /* পুরো .eml, \Seen বসায় না */
int  imap_set_flag(struct imap *im, long uid, const char *flag, int on);  /* "\\Seen" ... */
int  imap_move(struct imap *im, long uid, const char *dest_raw);     /* MOVE, নইলে COPY+Deleted+EXPUNGE */
/* ধাপ ৩১গ: একসাথে কয়েকটা — uidset = "12,15,20" (IMAP sequence set) */
int  imap_set_flag_set(struct imap *im, const char *uidset, const char *flag, int on);
int  imap_move_set(struct imap *im, const char *uidset, const char *dest_raw);
int  imap_delete_set(struct imap *im, const char *uidset);          /* \Deleted + EXPUNGE (Trash-এ থাকলে) */
/* ধাপ ৩১গ: মেইলের গঠন (BODYSTRUCTURE) — বড় মেইলে আগে শুধু লেখা, অ্যাটাচমেন্ট পরে দরকার হলে */
struct mc_bpart {
    char section[32];           /* "1", "2.1" ... — BODY[section] */
    char type[96];              /* text/plain ... (ছোট হাতের) */
    char charset[32];
    char enc[24];
    char name[256];             /* ফাইলের নাম (খোলা UTF-8) */
    long size;                  /* এনকোড করা মাপ (বাইট) */
    int  attach;                /* 1 = অ্যাটাচমেন্ট হিসেবে দেখানো */
    int  alt;                   /* >0 = একই multipart/alternative দল */
    int  related_inline;        /* html-এর ভেতরের ছবি (দেখানো নয়) */
};
/* *size = পুরো মেইলের মাপ; *hdr = হেডার (malloc) */
int  imap_structure(struct imap *im, long uid, struct mc_bpart **parts, int *n, long *size, char **hdr, size_t *hlen);
int  imap_fetch_section(struct imap *im, long uid, const char *section, char **data, size_t *len);
/* বড় literal পড়ার অগ্রগতি (worker থ্রেড থেকে ডাকা হয়; NULL = নেই) */
extern void (*mc_progress)(size_t done, size_t total);
int  imap_unseen(struct imap *im, const char *raw);                   /* STATUS UNSEEN; -1 = ভুল */
/* folder-এ খোঁজা (Gmail-এ X-GM-RAW, নইলে TEXT) — uid-গুলো (বড় আগে), free(*uids) */
int  imap_search(struct imap *im, const char *text, long **uids, int *n);
int  imap_headers_uids(struct imap *im, const long *uids, int n, struct mc_header **out, int *nout);
/* rozmail 2.0: তালিকার দ্বিতীয় লাইনের জন্য মেইলের শুরুর লেখা (uidset-এর প্রতিটায় cb) */
int  imap_previews(struct imap *im, const char *uidset, void (*cb)(long uid, const char *snip, void *ctx), void *ctx);
void mc_snippet(const char *hdr, size_t hl, const char *text, size_t tl, char *out, size_t size);

/* ---------- SMTP ---------- */
struct mc_attach_in {
    const char *path;           /* ফাইল */
};
struct mc_outmsg {
    const char *to, *cc, *bcc;  /* কমা দিয়ে ঠিকানা */
    const char *subject;
    const char *body;           /* UTF-8 লেখা */
    const char *in_reply_to;    /* উত্তর হলে মূলটার Message-ID */
    const char *references;
    const char **attach;        /* ফাইলের পথ, NULL-শেষ */
};
/* বার্তা বানানো (RFC 5322 + MIME) */
int  mc_build_message(const struct mc_account *a, const struct mc_outmsg *m, struct mbuf *out, char *err);
/* পাঠানো; progress (ঐচ্ছিক) পাঠানো বাইটের হিসাব দেয় */
int  smtp_send(const struct mc_account *a, const struct mc_outmsg *m, char *err,
               void (*progress)(void *ctx, size_t done, size_t total), void *ctx);
/* শুধু লগইন পরীক্ষা (সেটআপে) */
int  smtp_check(const struct mc_account *a, char *err);

/* ---------- MIME (পড়া) ---------- */
struct mc_part {
    char section[32];           /* ধাপ ৩১গ: lazy হলে কোন অংশ নামাতে হবে */
    int  lazy;                  /* 1 = এখনো নামানো হয়নি (data NULL), 2 = নামানো (data malloc করা, নিজের) */
    char name[256];             /* ফাইলের নাম (UTF-8) */
    char type[96];              /* image/png ... */
    const char *data;           /* কাঁচা (এনকোড করা) অংশ — msg-এর ভেতরে */
    size_t len;
    char enc[24];               /* base64 / quoted-printable / 7bit ... */
    size_t size;                /* আনুমানিক খোলা মাপ */
};
struct mc_view {
    char *from, *to, *cc, *subject, *date, *msgid, *references, *reply_to;
    char *text;                 /* পড়ার লেখা (UTF-8; HTML হলে লেখায় রূপান্তর) */
    int   was_html;
    struct mc_part *parts;      /* অ্যাটাচমেন্ট */
    int   nparts;
};
int  mc_parse(const char *msg, size_t len, struct mc_view *v);    /* msg বেঁচে থাকতে হবে (parts) */
void mc_view_free(struct mc_view *v);
int  mc_part_save(const struct mc_part *p, const char *path, char *err);   /* খুলে ফাইলে */
void mc_html_to_text(struct mbuf *out, const char *html, size_t n);
/* ধাপ ৩১গ: হেডার + BODYSTRUCTURE + নামানো লেখার অংশ থেকে view (বড় মেইল) —
 * texts[i] = parts[i]-এর কাঁচা লেখা (নামানো না হলে NULL); অ্যাটাচমেন্ট lazy */
int  mc_view_from_structure(struct mc_view *v, const char *hdr, size_t hlen, const struct mc_bpart *parts, int n,
                            char *const *texts, const size_t *tlens);
/* কোন অংশগুলো লেখা হিসেবে নামাতে হবে (alternative-এ plain আগে) — 1 = নামাও */
void mc_pick_text_parts(const struct mc_bpart *parts, int n, int *want);
/* "Name <a@b>" থেকে ঠিকানা বা নাম */
void mc_addr_email(const char *in, char *out, size_t size);
void mc_addr_name(const char *in, char *out, size_t size);

/* ---------- ছোটখাটো ---------- */
long mc_parse_imap_date(const char *s);     /* "07-Dec-2026 21:38:00 +0600" → UNIX */
void mc_format_date(long t, char *out, size_t size, int full);   /* স্থানীয় সময়ে */
long mc_local_offset(void);                                      /* rozmail 2.0: স্থানীয় সময় − UTC (সেকেন্ড) */
void mc_safe_name(const char *in, char *out, size_t size);       /* ফাইল/ফোল্ডারের নিরাপদ নাম */

#endif
