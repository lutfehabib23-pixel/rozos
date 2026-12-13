/* rozmail 2.0 ভাগ ২ — Calendar (calendar.h দেখো)
 *
 * ঘটনা: g_ev[] (একটা iCalendar ফাইল থেকে), পুনরাবৃত্তি দেখানোর সময় খোলা হয় (expand)।
 * দৃশ্য: Day / Week (ঘণ্টার ঘর, টেনে সরানো/লম্বা করা) / Month (দিনের ঘর, ঘটনার চিপ); বাঁয়ে ছোট মাস আর Upcoming।
 * Appointment-এর জানালা জানালার ভেতরেই (ঝাপসা পেছনের ওপর কার্ড)। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <math.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <sys/soundcard.h>
#include "mailcore.h"
#include "rmgfx.h"
#include "calendar.h"

static gfx_font *F, *FS, *FB, *FSB, *FBIG;
static struct cal_ev *g_ev;
static int g_nev, g_evcap;
static long g_mtime = -1;

void cal_set_fonts(gfx_font *font, gfx_font *small, gfx_font *bold, gfx_font *sbold, gfx_font *big)
{
    F = font; FS = small ? small : font; FB = bold; FSB = sbold; FBIG = big ? big : font;
}

/* ====================================================================== */
/*  সময়                                                                   */
/* ====================================================================== */
static long OFF(void) { return mc_local_offset(); }
static long fdiv(long a, long b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }
static long lday(long t) { return fdiv(t + OFF(), 86400); }             /* স্থানীয় দিনের নম্বর */
static long day_utc(long dn) { return dn * 86400 - OFF(); }             /* সেই দিনের স্থানীয় মধ্যরাত (UTC) */
static int wday(long dn) { return (int)(((dn + 4) % 7 + 7) % 7); }       /* 0 = রবিবার */

static long civil_day(int y, int m, int d)                               /* ১৯৭০-০১-০১ থেকে দিন */
{
    long era, yoe, doy, doe;
    y -= m <= 2;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = y - era * 400;
    doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static void ymd(long dn, int *y, int *m, int *d)
{
    time_t t = (time_t)(dn * 86400);
    struct tm tm;
    gmtime_r(&t, &tm);
    *y = tm.tm_year + 1900; *m = tm.tm_mon + 1; *d = tm.tm_mday;
}

static int mdays(int y, int m)
{
    static const int D[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    return m == 2 && ((y % 4 == 0 && y % 100) || y % 400 == 0) ? 29 : D[m - 1];
}

static const char *const MON[] = { "January", "February", "March", "April", "May", "June", "July", "August",
                                   "September", "October", "November", "December" };
static const char *const WD[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };

static void hm(long t, char *out, size_t n)
{
    long s = ((t + OFF()) % 86400 + 86400) % 86400;
    snprintf(out, n, "%02ld:%02ld", s / 3600, s / 60 % 60);
}

void cal_format_when(const struct cal_ev *ev, long s, long e, char *out, size_t size)
{
    int y, m, d;
    long dn = lday(s);
    char a[8], b[8];
    ymd(dn, &y, &m, &d);
    if (ev->allday) {
        long de = lday(e - 1);
        if (de > dn) { int y2, m2, d2; ymd(de, &y2, &m2, &d2); snprintf(out, size, "%.3s %d %.3s - %.3s %d %.3s %d (all day)", WD[wday(dn)], d, MON[m - 1], WD[wday(de)], d2, MON[m2 - 1], y2); }
        else snprintf(out, size, "%s, %d %s %d (all day)", WD[wday(dn)], d, MON[m - 1], y);
        return;
    }
    hm(s, a, sizeof a);
    hm(e, b, sizeof b);
    if (lday(e - 1) != dn) { int y2, m2, d2; ymd(lday(e - 1), &y2, &m2, &d2); snprintf(out, size, "%.3s %d %.3s %s - %.3s %d %.3s %s", WD[wday(dn)], d, MON[m - 1], a, WD[wday(lday(e - 1))], d2, MON[m2 - 1], b); }
    else snprintf(out, size, "%s, %d %s %d, %s - %s", WD[wday(dn)], d, MON[m - 1], y, a, b);
}

/* ====================================================================== */
/*  iCalendar পড়া/লেখা                                                    */
/* ====================================================================== */
static void cal_path(char *out, size_t n) { snprintf(out, n, "%s/calendar.ics", mc_config_dir()); }

static void unesc(char *s)
{
    char *o = s;
    for (; *s; s++) {
        if (*s == '\\' && s[1]) {
            s++;
            *o++ = (*s == 'n' || *s == 'N') ? '\n' : *s;
        } else *o++ = *s;
    }
    *o = '\0';
}

/* "20261213T090000Z" / "20261213T090000" (স্থানীয়) / "20261213" (সারাদিন) */
static long parse_dt(const char *v, int *date_only)
{
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, se = 0;
    long dn;
    *date_only = 0;
    if (sscanf(v, "%4d%2d%2d", &y, &mo, &d) != 3 || mo < 1 || mo > 12) return 0;
    dn = civil_day(y, mo, d);
    if (strlen(v) < 15 || v[8] != 'T') { *date_only = 1; return day_utc(dn); }
    sscanf(v + 9, "%2d%2d%2d", &h, &mi, &se);
    if (strchr(v, 'Z')) return dn * 86400 + h * 3600 + mi * 60 + se;
    return day_utc(dn) + h * 3600 + mi * 60 + se;                     /* TZID / floating = স্থানীয় ধরা */
}

static long parse_dur(const char *v)   /* -PT15M, -P1D, PT1H30M */
{
    long sign = 1, n = 0, tot = 0;
    int in_t = 0;
    if (*v == '-') { sign = -1; v++; } else if (*v == '+') v++;
    if (*v == 'P') v++;
    for (; *v; v++) {
        if (isdigit((unsigned char)*v)) { n = n * 10 + (*v - '0'); continue; }
        if (*v == 'T') in_t = 1;
        else if (*v == 'W') tot += n * 604800;
        else if (*v == 'D') tot += n * 86400;
        else if (*v == 'H') tot += n * 3600;
        else if (*v == 'M') tot += in_t ? n * 60 : 0;
        else if (*v == 'S') tot += n;
        n = 0;
    }
    return sign * tot;
}

static char *param(const char *params, const char *key, char *out, size_t n)
{
    const char *p = params;
    size_t kl = strlen(key);
    out[0] = '\0';
    while (p && *p) {
        while (*p == ';') p++;
        if (!strncasecmp(p, key, kl) && p[kl] == '=') {
            size_t i = 0;
            p += kl + 1;
            if (*p == '"') { p++; while (*p && *p != '"' && i + 1 < n) out[i++] = *p++; }
            else while (*p && *p != ';' && *p != ':' && i + 1 < n) out[i++] = *p++;
            out[i] = '\0';
            return out;
        }
        p = strchr(p, ';');
    }
    return NULL;
}

/* buf-এর সব VEVENT পড়া; cb প্রতিটায়; method (VCALENDAR) */
static int parse_ics(const char *buf, size_t len, void (*cb)(struct cal_ev *, void *), void *ctx, char *method, size_t msize)
{
    char *u = (char *)malloc(len + 1), *line, *next;
    size_t o = 0, i;
    struct cal_ev ev;
    int in_ev = 0, in_alarm = 0, n = 0, dur_set = 0;
    long dur = 0;
    if (!u) return -1;
    for (i = 0; i < len; i++) {                         /* লাইন জোড়া (unfold) */
        if (buf[i] == '\r') continue;
        if (buf[i] == '\n' && i + 1 < len && (buf[i + 1] == ' ' || buf[i + 1] == '\t')) { i++; continue; }
        u[o++] = buf[i];
    }
    u[o] = '\0';
    if (method && msize) method[0] = '\0';
    for (line = u; line && *line; line = next) {
        char *colon, *semi, name[40], *val, *params = "";
        size_t nl;
        next = strchr(line, '\n');
        if (next) *next++ = '\0';
        colon = strchr(line, ':');
        if (!colon) continue;
        *colon = '\0';
        val = colon + 1;
        semi = strchr(line, ';');
        if (semi) { *semi = '\0'; params = semi + 1; }
        nl = strlen(line) < sizeof(name) - 1 ? strlen(line) : sizeof(name) - 1;
        for (i = 0; i < nl; i++) name[i] = (char)toupper((unsigned char)line[i]);
        name[nl] = '\0';
        if (!strcmp(name, "BEGIN") && !strcasecmp(val, "VEVENT")) {
            memset(&ev, 0, sizeof(ev));
            ev.remind = -1;
            in_ev = 1; dur_set = 0; dur = 0;
            continue;
        }
        if (!strcmp(name, "BEGIN") && !strcasecmp(val, "VALARM")) { in_alarm = 1; continue; }
        if (!strcmp(name, "END") && !strcasecmp(val, "VALARM")) { in_alarm = 0; continue; }
        if (!strcmp(name, "END") && !strcasecmp(val, "VEVENT")) {
            if (in_ev && ev.start) {
                if (dur_set && !ev.end) ev.end = ev.start + dur;
                if (!ev.end || ev.end <= ev.start) ev.end = ev.start + (ev.allday ? 86400 : 3600);
                if (!ev.uid[0]) snprintf(ev.uid, sizeof(ev.uid), "rozmail-%ld-%d@rozos", ev.start, rand());
                cb(&ev, ctx);
                n++;
            }
            in_ev = 0;
            continue;
        }
        if (!strcmp(name, "METHOD") && method) snprintf(method, msize, "%s", val);
        if (!in_ev) continue;
        if (in_alarm) {
            if (!strcmp(name, "TRIGGER")) { long t = parse_dur(val); ev.remind = t <= 0 ? (int)(-t / 60) : 0; }
            continue;
        }
        if (!strcmp(name, "UID")) snprintf(ev.uid, sizeof(ev.uid), "%s", val);
        else if (!strcmp(name, "SUMMARY")) { unesc(val); snprintf(ev.title, sizeof(ev.title), "%s", val); }
        else if (!strcmp(name, "LOCATION")) { unesc(val); snprintf(ev.loc, sizeof(ev.loc), "%s", val); }
        else if (!strcmp(name, "DESCRIPTION")) { unesc(val); snprintf(ev.notes, sizeof(ev.notes), "%s", val); }
        else if (!strcmp(name, "DTSTART")) { int dd; ev.start = parse_dt(val, &dd); ev.allday = dd; }
        else if (!strcmp(name, "DTEND")) { int dd; ev.end = parse_dt(val, &dd); }
        else if (!strcmp(name, "DURATION")) { dur = parse_dur(val); dur_set = 1; }
        else if (!strcmp(name, "STATUS")) ev.status = !strcasecmp(val, "TENTATIVE");
        else if (!strcmp(name, "X-ROZ-COLOR")) ev.color = atoi(val) % 6;
        else if (!strcmp(name, "ORGANIZER")) {
            char cn[120];
            const char *mail = !strncasecmp(val, "mailto:", 7) ? val + 7 : val;
            if (param(params, "CN", cn, sizeof cn) && cn[0]) snprintf(ev.org, sizeof(ev.org), "%s <%s>", cn, mail);
            else snprintf(ev.org, sizeof(ev.org), "%s", mail);
        } else if (!strcmp(name, "RRULE")) {
            char *f = strstr(val, "FREQ="), *un = strstr(val, "UNTIL=");
            if (f) {
                f += 5;
                ev.rrule = !strncmp(f, "DAILY", 5) ? 1 : !strncmp(f, "WEEKLY", 6) ? 2 : !strncmp(f, "MONTHLY", 7) ? 3 : !strncmp(f, "YEARLY", 6) ? 4 : 0;
            }
            if (un) { int dd; ev.until = parse_dt(un + 6, &dd); if (dd) ev.until += 86400 - 1; }
        }
    }
    free(u);
    return n;
}

static void put_ev(struct cal_ev *ev, void *ctx)
{
    (void)ctx;
    cal_add_event(ev);
}

static char *slurp(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    char *b = NULL;
    size_t cap = 0, n = 0, r;
    if (!f) return NULL;
    for (;;) {
        if (n + 4096 + 1 > cap) { char *nb = (char *)realloc(b, cap = cap ? cap * 2 : 65536); if (!nb) break; b = nb; }
        r = fread(b + n, 1, cap - n - 1, f);
        if (r == 0) break;
        n += r;
    }
    fclose(f);
    if (b) b[n] = '\0';
    *len = n;
    return b;
}

int cal_load(void)
{
    char path[600];
    struct stat st;
    char *b;
    size_t len = 0;
    cal_path(path, sizeof path);
    if (stat(path, &st) != 0) { if (g_mtime != 0) { g_nev = 0; g_mtime = 0; } return g_nev; }
    if ((long)st.st_mtime == g_mtime) return g_nev;
    g_mtime = (long)st.st_mtime;
    b = slurp(path, &len);
    g_nev = 0;
    if (b) { parse_ics(b, len, put_ev, NULL, NULL, 0); free(b); }
    return g_nev;
}

static void wr_text(FILE *f, const char *name, const char *v)     /* escape + ৭৫ বাইটে ভাঁজ */
{
    char buf[4096];
    size_t o = 0, col, i;
    o += (size_t)snprintf(buf, sizeof buf, "%s:", name);
    for (; *v && o + 4 < sizeof buf; v++) {
        if (*v == '\\' || *v == ';' || *v == ',') { buf[o++] = '\\'; buf[o++] = *v; }
        else if (*v == '\n') { buf[o++] = '\\'; buf[o++] = 'n'; }
        else if (*v != '\r') buf[o++] = *v;
    }
    buf[o] = '\0';
    for (i = 0, col = 0; i < o; i++) {
        if (col >= 73 && ((unsigned char)buf[i] & 0xC0) != 0x80) { fputs("\r\n ", f); col = 1; }
        fputc(buf[i], f);
        col++;
    }
    fputs("\r\n", f);
}

static void wr_dt(FILE *f, const char *name, long t, int allday)
{
    if (allday) {
        int y, m, d;
        ymd(lday(t), &y, &m, &d);
        fprintf(f, "%s;VALUE=DATE:%04d%02d%02d\r\n", name, y, m, d);
    } else {
        time_t tt = (time_t)t;
        struct tm tm;
        gmtime_r(&tt, &tm);
        fprintf(f, "%s:%04d%02d%02dT%02d%02d%02dZ\r\n", name, tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
    }
}

static void wr_event(FILE *f, const struct cal_ev *e, const char *partstat_me)
{
    static const char *const RR[] = { "", "DAILY", "WEEKLY", "MONTHLY", "YEARLY" };
    fputs("BEGIN:VEVENT\r\n", f);
    fprintf(f, "UID:%s\r\n", e->uid);
    wr_dt(f, "DTSTAMP", (long)time(NULL), 0);
    wr_dt(f, "DTSTART", e->start, e->allday);
    wr_dt(f, "DTEND", e->end, e->allday);
    wr_text(f, "SUMMARY", e->title);
    if (e->loc[0]) wr_text(f, "LOCATION", e->loc);
    if (e->notes[0] && !partstat_me) wr_text(f, "DESCRIPTION", e->notes);
    if (e->org[0]) {
        const char *lt = strchr(e->org, '<'), *gt = lt ? strchr(lt, '>') : NULL;
        if (lt && gt) fprintf(f, "ORGANIZER:mailto:%.*s\r\n", (int)(gt - lt - 1), lt + 1);
        else fprintf(f, "ORGANIZER:mailto:%s\r\n", e->org);
    }
    if (partstat_me) fprintf(f, "%s\r\n", partstat_me);
    if (e->rrule > 0 && e->rrule <= 4) {
        fprintf(f, "RRULE:FREQ=%s", RR[e->rrule]);
        if (e->until) { time_t tt = (time_t)e->until; struct tm tm; gmtime_r(&tt, &tm); fprintf(f, ";UNTIL=%04d%02d%02dT%02d%02d%02dZ", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec); }
        fputs("\r\n", f);
    }
    if (!partstat_me) {
        if (e->status) fputs("STATUS:TENTATIVE\r\n", f);
        fprintf(f, "X-ROZ-COLOR:%d\r\n", e->color);
        if (e->remind >= 0) fprintf(f, "BEGIN:VALARM\r\nACTION:DISPLAY\r\nDESCRIPTION:Reminder\r\nTRIGGER:-PT%dM\r\nEND:VALARM\r\n", e->remind);
    }
    fputs("END:VEVENT\r\n", f);
}

static int write_file(const char *path, int only)       /* only < 0 = সব */
{
    char tmp[700];
    FILE *f;
    int i;
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    f = fopen(tmp, "wb");
    if (!f) return -1;
    fputs("BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//rozOS//rozmail 2.0//EN\r\nCALSCALE:GREGORIAN\r\n", f);
    for (i = 0; i < g_nev; i++) if (only < 0 || only == i) wr_event(f, &g_ev[i], NULL);
    fputs("END:VCALENDAR\r\n", f);
    if (fclose(f) != 0) { unlink(tmp); return -1; }
    return rename(tmp, path);
}

int cal_save(void)
{
    char path[600];
    struct stat st;
    mkdir(mc_config_dir(), 0700);
    cal_path(path, sizeof path);
    if (write_file(path, -1) < 0) return -1;
    if (stat(path, &st) == 0) g_mtime = (long)st.st_mtime;
    return 0;
}

int cal_export(const char *path) { return write_file(path, -1); }

static int g_imported;
static void put_import(struct cal_ev *ev, void *ctx) { (void)ctx; if (!cal_has_uid(ev->uid)) g_imported++; cal_add_event(ev); }

int cal_import(const char *path, int *added)
{
    size_t len = 0;
    char *b = slurp(path, &len);
    int n;
    if (!b) return -1;
    g_imported = 0;
    n = parse_ics(b, len, put_import, NULL, NULL, 0);
    free(b);
    if (added) *added = g_imported;
    if (n > 0) cal_save();
    return n;
}

int cal_has_uid(const char *uid)
{
    int i;
    for (i = 0; i < g_nev; i++) if (!strcmp(g_ev[i].uid, uid)) return 1;
    return 0;
}

int cal_add_event(const struct cal_ev *ev)
{
    int i;
    for (i = 0; i < g_nev; i++) if (!strcmp(g_ev[i].uid, ev->uid)) { g_ev[i] = *ev; return i; }
    if (g_nev >= g_evcap) {
        int nc = g_evcap ? g_evcap * 2 : 64;
        struct cal_ev *ne = (struct cal_ev *)realloc(g_ev, sizeof(*ne) * (size_t)nc);
        if (!ne) return -1;
        g_ev = ne;
        g_evcap = nc;
    }
    g_ev[g_nev] = *ev;
    return g_nev++;
}

int cal_remove_uid(const char *uid)
{
    int i;
    for (i = 0; i < g_nev; i++)
        if (!strcmp(g_ev[i].uid, uid)) {
            memmove(g_ev + i, g_ev + i + 1, sizeof(*g_ev) * (size_t)(g_nev - i - 1));
            g_nev--;
            return 0;
        }
    return -1;
}

static struct cal_ev *g_inv_out;
static void put_first(struct cal_ev *ev, void *ctx) { int *done = (int *)ctx; if (!*done) { *g_inv_out = *ev; *done = 1; } }

int cal_parse_invite(const char *ics, size_t n, struct cal_ev *ev, char *method, size_t msize)
{
    int done = 0;
    g_inv_out = ev;
    parse_ics(ics, n, put_first, &done, method, msize);
    return done ? 0 : -1;
}

int cal_write_reply(const char *path, const struct cal_ev *ev, const char *me, const char *partstat)
{
    FILE *f = fopen(path, "wb");
    char att[400];
    if (!f) return -1;
    fputs("BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//rozOS//rozmail 2.0//EN\r\nMETHOD:REPLY\r\n", f);
    snprintf(att, sizeof att, "ATTENDEE;PARTSTAT=%s:mailto:%s", partstat, me);
    wr_event(f, ev, att);
    fputs("END:VCALENDAR\r\n", f);
    return fclose(f);
}

/* ====================================================================== */
/*  পুনরাবৃত্তি খোলা                                                        */
/* ====================================================================== */
struct occ { int ev; long s, e; };
static struct occ *g_oc;
static int g_noc, g_occap;

static void add_occ(int ev, long s, long e)
{
    if (g_noc >= g_occap) {
        int nc = g_occap ? g_occap * 2 : 256;
        struct occ *no = (struct occ *)realloc(g_oc, sizeof(*no) * (size_t)nc);
        if (!no) return;
        g_oc = no;
        g_occap = nc;
    }
    g_oc[g_noc].ev = ev; g_oc[g_noc].s = s; g_oc[g_noc].e = e;
    g_noc++;
}

static long occ_start(const struct cal_ev *e, long k)          /* k-তম পুনরাবৃত্তির শুরু (০ = আসল) */
{
    if (e->rrule == 1) return e->start + k * 86400;
    if (e->rrule == 2) return e->start + k * 604800;
    {
        long tod = ((e->start + OFF()) % 86400 + 86400) % 86400;
        int y, m, d;
        long mm;
        ymd(lday(e->start), &y, &m, &d);
        mm = (long)y * 12 + (m - 1) + (e->rrule == 3 ? k : k * 12);
        y = (int)(mm / 12); m = (int)(mm % 12) + 1;
        if (d > mdays(y, m)) return -1;                        /* ৩১ তারিখ নেই এমন মাস বাদ */
        return day_utc(civil_day(y, m, d)) + tod;
    }
}

static int cmp_occ(const void *a, const void *b)
{
    const struct occ *x = (const struct occ *)a, *y = (const struct occ *)b;
    if (x->s != y->s) return x->s < y->s ? -1 : 1;
    return (y->e - y->s) > (x->e - x->s) ? 1 : -1;
}

/* [a, b)-এর সাথে মেলে এমন সব ঘটনা, শুরু অনুযায়ী সাজানো */
static void expand(long a, long b)
{
    int i;
    g_noc = 0;
    for (i = 0; i < g_nev; i++) {
        const struct cal_ev *e = &g_ev[i];
        long dur = e->end - e->start, k, k0 = 0, step;
        if (!e->rrule) { if (e->end > a && e->start < b) add_occ(i, e->start, e->end); continue; }
        step = e->rrule == 1 ? 86400 : e->rrule == 2 ? 604800 : e->rrule == 3 ? 28 * 86400 : 365 * 86400;
        if (a - dur > e->start) k0 = (a - dur - e->start) / (e->rrule >= 3 ? step + 4 * 86400 : step) - 1;
        if (k0 < 0) k0 = 0;
        for (k = k0; k < k0 + 800; k++) {
            long s = occ_start(e, k);
            if (s < 0) continue;
            if (s >= b || (e->until && s > e->until)) break;
            if (s + dur > a) add_occ(i, s, s + dur);
        }
    }
    qsort(g_oc, (size_t)g_noc, sizeof(*g_oc), cmp_occ);
}

/* ====================================================================== */
/*  পরের appointment, reminder                                             */
/* ====================================================================== */
int cal_next_text(long now, char *out, size_t size, long *when)
{
    int i;
    cal_load();
    expand(now - 3600, now + 12 * 3600);
    for (i = 0; i < g_noc; i++) {
        const struct cal_ev *e = &g_ev[g_oc[i].ev];
        long s = g_oc[i].s;
        char t[8];
        if (e->allday || g_oc[i].e <= now) continue;
        if (s <= now) snprintf(out, size, "%s \xC2\xB7 now", e->title);
        else if (s - now < 3600) snprintf(out, size, "%s \xC2\xB7 in %ld min", e->title, (s - now + 59) / 60);
        else { hm(s, t, sizeof t); snprintf(out, size, "%s \xC2\xB7 %s", e->title, t); }
        if (when) *when = s;
        return 1;
    }
    return 0;
}

static int reminded(const char *uid, long s, int add)
{
    char path[600], line[200], key[200];
    FILE *f;
    int found = 0;
    snprintf(path, sizeof path, "%s/reminded.txt", mc_config_dir());
    snprintf(key, sizeof key, "%ld %s\n", s, uid);
    if ((f = fopen(path, "r")) != NULL) {
        while (fgets(line, sizeof line, f)) if (!strcmp(line, key)) { found = 1; break; }
        fclose(f);
    }
    if (add && !found) {
        struct stat st;
        if (stat(path, &st) == 0 && st.st_size > 32768) unlink(path);    /* ছোট রাখা */
        if ((f = fopen(path, "a")) != NULL) { fputs(key, f); fclose(f); }
    }
    return found;
}

int cal_reminder_due(long now, struct cal_ev *ev, long *occ_s)
{
    int i;
    cal_load();
    expand(now - 600, now + 8 * 86400);
    for (i = 0; i < g_noc; i++) {
        const struct cal_ev *e = &g_ev[g_oc[i].ev];
        long s = g_oc[i].s;
        if (e->remind < 0 || now < s - e->remind * 60L || now > s + 300) continue;
        if (reminded(e->uid, s, 1)) continue;
        *ev = *e;
        *occ_s = s;
        return 1;
    }
    return 0;
}

static void beep(void)        /* দুই সুরের ছোট শব্দ — শব্দ না থাকলে চুপ */
{
    int fd = open("/dev/dsp", O_WRONLY), fmt = AFMT_S16_LE, ch = 1, hz = 22050, i;
    static short buf[22050 / 2];
    if (fd < 0) return;
    ioctl(fd, SNDCTL_DSP_SETFMT, &fmt);
    ioctl(fd, SNDCTL_DSP_CHANNELS, &ch);
    ioctl(fd, SNDCTL_DSP_SPEED, &hz);
    for (i = 0; i < (int)(sizeof buf / sizeof buf[0]); i++) {
        double f = i < 22050 / 4 ? 880.0 : 1318.5, env = 1.0 - (double)(i % (22050 / 4)) / (22050 / 4);
        buf[i] = (short)(9000 * env * sin(2 * 3.14159265 * f * i / hz));
    }
    if (write(fd, buf, sizeof buf) < 0) { }
    close(fd);
}

int cal_remind_window(const char *uid, long occ_s)
{
    ui_ctx U, *u = &U;
    struct cal_ev ev;
    int i, found = 0;
    char when[200];
    long t0;
    cal_load();
    for (i = 0; i < g_nev; i++) if (!strcmp(g_ev[i].uid, uid)) { ev = g_ev[i]; found = 1; }
    if (!found) return 1;
    if (gfx_init_window("Reminder - rozmail", 420, 200) < 0) return 1;
    ui_init(u);
    cal_set_fonts(gfx_font_system(0, 15), gfx_font_system(0, 13), gfx_font_load_ttf("/usr/share/fonts/Inter-SemiBold.ttf", 15, 0),
                  NULL, gfx_font_system(0, 19));
    if (fork() == 0) { beep(); _exit(0); }
    cal_format_when(&ev, occ_s, occ_s + (ev.end - ev.start), when, sizeof when);
    t0 = gfx_ticks_ms();
    while (ui_run(u)) {
        gfx_surface *S = u->s;
        char line[300];
        long left = (occ_s - (long)time(NULL) + 59) / 60;
        rm_palette_update();
        gfx_clear(S, P.page);
        rm_fill_circle(S, 40, 44, 22, rm_mix(P.page, P.accent, 18));
        rm_icon(S, RI_CALENDAR, 28, 32, 24, P.accent);
        gfx_text(S, FBIG, 76, 20, ev.title[0] ? ev.title : "(no title)", P.text);
        gfx_text(S, FS, 76, 50, when, P.text2);
        if (ev.loc[0]) { snprintf(line, sizeof line, "Location: %s", ev.loc); gfx_text(S, FS, 76, 70, line, P.dim); }
        if (left > 0) snprintf(line, sizeof line, "Starts in %ld minute%s", left, left == 1 ? "" : "s");
        else snprintf(line, sizeof line, "Starting now");
        gfx_text(S, F, 76, 96, line, P.accent);
        if (ui_do_button(u, u->w - 250, u->h - 46, 130, 32, "Open calendar")) {
            const char *a[] = { "rozmail", "--calendar", NULL };
            ui_launch(a, NULL);
            ui_quit(u);
        }
        if (ui_do_button(u, u->w - 110, u->h - 46, 94, 32, "Dismiss") || u->key == GFX_KEY_ESC || u->key == '\n') ui_quit(u);
        if (gfx_ticks_ms() - t0 > 15 * 60 * 1000) ui_quit(u);
        u->tick_ms = 30000;
    }
    gfx_quit();
    return 0;
}

/* ====================================================================== */
/*  জানালা                                                                 */
/* ====================================================================== */
static int g_view = 1;            /* 0 Day, 1 Week, 2 Month */
static long g_day = -1;           /* বাছাই করা দিন (স্থানীয় দিনের নম্বর) */
static long g_mini = -1;          /* ছোট মাসের প্রথম দিন */
static int g_hsc = 8 * 48, g_hsc_set;
static int g_drag = -1, g_dmode, g_dy0, g_dx0;  /* টানা: occ সূচক নয়, ev সূচক; mode 1 সরানো 2 লম্বা */
static long g_ds0, g_de0, g_docc;
static long g_dshift;

static const uint32_t COL[6] = { 0, 0x1E8E3E, 0x8764B8, 0xCA5010, 0xD13438, 0x038387 };
static uint32_t ev_color(int c) { return c <= 0 || c > 5 ? P.accent : (COL[c] | 0xFF000000u); }
static const char *const COLN[6] = { "Blue", "Green", "Purple", "Orange", "Red", "Teal" };

static void tb(gfx_surface *S, gfx_font *bf, gfx_font *rf, int x, int y, const char *s, uint32_t c)
{
    if (bf) gfx_text(S, bf, x, y, s, c);
    else { gfx_text(S, rf, x, y, s, c); gfx_text(S, rf, x + 1, y, s, c); }
}

static void fit(gfx_font *f, const char *s, int w, char *out, size_t n)
{
    size_t k;
    snprintf(out, n, "%s", s);
    if (w <= 8) { out[0] = '\0'; return; }
    if (gfx_text_width(f, out) <= w) return;
    k = strlen(out);
    while (k > 0) {
        k--;
        while (k > 0 && ((unsigned char)out[k] & 0xC0) == 0x80) k--;
        out[k] = '\0';
        if (k + 4 < n) {
            char t[600];
            snprintf(t, sizeof t, "%s\xE2\x80\xA6", out);
            if (gfx_text_width(f, t) <= w) { snprintf(out, n, "%s", t); return; }
        }
    }
}

static void card2(gfx_surface *S, int x, int y, int w, int h, uint32_t c)
{
    if (P.classic) { gfx_fill_rect(S, x, y, w, h, c); gfx_rect(S, x, y, w, h, P.line); return; }
    rm_shadow(S, x, y + 1, w, h, 8, 4, P.dark ? 70 : 22);
    rm_fill_rrect(S, x, y, w, h, 8, c);
}

static long today(void) { return lday((long)time(NULL)); }

void cal_goto(long t)
{
    g_day = lday(t);
    if (g_view == 2) g_view = 1;
    g_hsc_set = 0;
}

/* ---------- appointment-এর কার্ড (জানালার ভেতরে) ---------- */
static struct {
    int open, idx;                 /* idx -1 = নতুন */
    struct cal_ev ev;
    char title[160], sdate[16], stime[8], edate[16], etime[8], loc[160], notes[1200];
    int allday, want_focus;
    char err[120];
} D;

void cal_new_event(long start)
{
    long now = (long)time(NULL);
    int y, m, d;
    if (!start) start = now - (now + OFF()) % 3600 + 3600;
    memset(&D, 0, sizeof D);
    D.open = 1;
    D.want_focus = 1;
    D.idx = -1;
    D.ev.remind = 15;
    D.ev.start = start;
    D.ev.end = start + 3600;
    snprintf(D.ev.uid, sizeof D.ev.uid, "rozmail-%ld-%d@rozos", now, rand() % 100000);
    ymd(lday(start), &y, &m, &d);
    snprintf(D.sdate, sizeof D.sdate, "%04d-%02d-%02d", y, m, d);
    snprintf(D.edate, sizeof D.edate, "%s", D.sdate);
    hm(start, D.stime, sizeof D.stime);
    hm(start + 3600, D.etime, sizeof D.etime);
}

static void open_edit(int idx)
{
    const struct cal_ev *e = &g_ev[idx];
    int y, m, d;
    memset(&D, 0, sizeof D);
    D.open = 1;
    D.want_focus = 1;
    D.idx = idx;
    D.ev = *e;
    snprintf(D.title, sizeof D.title, "%s", e->title);
    snprintf(D.loc, sizeof D.loc, "%s", e->loc);
    snprintf(D.notes, sizeof D.notes, "%s", e->notes);
    D.allday = e->allday;
    ymd(lday(e->start), &y, &m, &d);
    snprintf(D.sdate, sizeof D.sdate, "%04d-%02d-%02d", y, m, d);
    ymd(lday(e->allday ? e->end - 1 : e->end), &y, &m, &d);
    snprintf(D.edate, sizeof D.edate, "%04d-%02d-%02d", y, m, d);
    hm(e->start, D.stime, sizeof D.stime);
    hm(e->end, D.etime, sizeof D.etime);
}

int cal_dialog_open(void) { return D.open; }

static int parse_date(const char *s, long *dn)
{
    int y, m, d;
    if (sscanf(s, "%d-%d-%d", &y, &m, &d) == 3 && y > 1900) { }
    else if (sscanf(s, "%d/%d/%d", &d, &m, &y) == 3 && y > 1900) { }
    else return -1;
    if (m < 1 || m > 12 || d < 1 || d > mdays(y, m)) return -1;
    *dn = civil_day(y, m, d);
    return 0;
}

static int parse_time(const char *s, long *sec)
{
    int h = 0, mi = 0;
    char ap[4] = "";
    if (sscanf(s, "%d:%d %3s", &h, &mi, ap) < 1 && sscanf(s, "%d.%d", &h, &mi) < 1) return -1;
    if (ap[0] == 'p' || ap[0] == 'P') { if (h < 12) h += 12; }
    else if ((ap[0] == 'a' || ap[0] == 'A') && h == 12) h = 0;
    if (h < 0 || h > 24 || mi < 0 || mi > 59) return -1;
    *sec = h * 3600L + mi * 60L;
    return 0;
}

static int dialog_apply(void)
{
    long sd, ed, st = 0, et = 0;
    if (parse_date(D.sdate, &sd) < 0) { snprintf(D.err, sizeof D.err, "Start date: write it like 2026-12-13"); return -1; }
    if (parse_date(D.edate, &ed) < 0) ed = sd;
    if (!D.allday && (parse_time(D.stime, &st) < 0 || parse_time(D.etime, &et) < 0)) {
        snprintf(D.err, sizeof D.err, "Time: write it like 09:30 or 2:15 pm");
        return -1;
    }
    snprintf(D.ev.title, sizeof D.ev.title, "%s", D.title[0] ? D.title : "(no title)");
    snprintf(D.ev.loc, sizeof D.ev.loc, "%s", D.loc);
    snprintf(D.ev.notes, sizeof D.ev.notes, "%s", D.notes);
    D.ev.allday = D.allday;
    if (D.allday) {
        if (ed < sd) ed = sd;
        D.ev.start = day_utc(sd);
        D.ev.end = day_utc(ed + 1);
    } else {
        D.ev.start = day_utc(sd) + st;
        D.ev.end = day_utc(ed) + et;
        if (D.ev.end <= D.ev.start) {
            if (ed == sd && et <= st) D.ev.end = D.ev.start + 3600;
            else { snprintf(D.err, sizeof D.err, "The end is before the start."); return -1; }
        }
    }
    cal_add_event(&D.ev);
    if (cal_save() < 0) { snprintf(D.err, sizeof D.err, "Could not save the calendar file."); return -1; }
    g_day = lday(D.ev.start);
    return 0;
}

static int choice_button(ui_ctx *u, int x, int y, int w, const char *label, const char **hint, const char *tip)
{
    gfx_surface *S = u->s;
    int hov = ui_hover(u, x, y, w, 28);
    rm_fill_rrect(S, x, y, w, 28, P.radius ? 4 : 0, hov ? P.hover : P.field);
    rm_stroke_rrect(S, x, y, w, 28, P.radius ? 4 : 0, rm_mix(P.page, P.line, 90));
    gfx_text(S, FS, x + 10, y + 6, label, P.field_text);
    rm_icon(S, RI_CHEV_DOWN, x + w - 22, y + 6, 16, P.dim);
    if (hov && hint) *hint = tip;
    return ui_clicked(u, x, y, w, 28);
}

void cal_dialog(ui_ctx *u, const char **hint)
{
    gfx_surface *S = u->s;
    static const char *const RP[5] = { "Does not repeat", "Every day", "Every week", "Every month", "Every year" };
    static const char *const RMN[8] = { "No reminder", "At the start", "5 minutes before", "15 minutes before", "30 minutes before",
                                        "1 hour before", "1 day before", "1 week before" };
    static const int RMV[8] = { -1, 0, 5, 15, 30, 60, 1440, 10080 };
    int w = 600, h = 560, x, y, lx, fx, yy, i, save = 0, ri = 0;
    char lbl[80];
    if (!D.open) return;
    if (w > u->w - 20) w = u->w - 20;
    if (h > u->h - 20) h = u->h - 20;
    x = (u->w - w) / 2; y = (u->h - h) / 2;
    gfx_fill_rect_alpha(S, 0, 0, u->w, u->h, GFX_RGBA(0, 0, 0, P.dark ? 110 : 70));
    if (!P.classic) rm_shadow(S, x, y + 4, w, h, 10, 18, P.dark ? 160 : 80);
    if (P.classic) { gfx_fill_rect(S, x, y, w, h, P.page); gfx_rect(S, x, y, w, h, P.line); }
    else rm_fill_rrect(S, x, y, w, h, 10, P.page);
    rm_fill_rrect(S, x, y, w, 6, P.radius ? 3 : 0, ev_color(D.ev.color));
    tb(S, FB, F, x + 24, y + 20, D.idx < 0 ? "New event" : "Edit event", P.text);
    if (rm_icon_button(u, RI_CLOSE, x + w - 46, y + 14, 32, 30, 0, "Close (Esc)", hint)) { D.open = 0; return; }
    lx = x + 24; fx = x + 130; yy = y + 64;
    gfx_text(S, FS, lx, yy + 4, "Title", P.text2);
    if (D.want_focus && !u->pressed) { u->focus = 0; u->want_focus = 1; D.want_focus = 0; }   /* শিরোনামে লেখা শুরু (খোলার ক্লিকের পরের ফ্রেমে) */
    else if (D.want_focus) u->need_frame = 1;          /* পরের ফ্রেম এখনই — প্রথম অক্ষর না হারায় */
    if (ui_do_textbox(u, fx, yy, x + w - 24 - fx, D.title, sizeof D.title) == 2) save = 1;
    yy += 40;
    gfx_text(S, FS, lx, yy + 4, "Starts", P.text2);
    if (ui_do_textbox(u, fx, yy, 120, D.sdate, sizeof D.sdate) == 2) save = 1;
    if (!D.allday && ui_do_textbox(u, fx + 130, yy, 70, D.stime, sizeof D.stime) == 2) save = 1;
    ui_do_check(u, fx + 220, yy + 3, "All day", &D.allday);
    yy += 36;
    gfx_text(S, FS, lx, yy + 4, "Ends", P.text2);
    if (ui_do_textbox(u, fx, yy, 120, D.edate, sizeof D.edate) == 2) save = 1;
    if (!D.allday && ui_do_textbox(u, fx + 130, yy, 70, D.etime, sizeof D.etime) == 2) save = 1;
    gfx_text(S, FS, fx + 220, yy + 4, "2026-12-13, 09:30 or 2:15 pm", P.dim);
    yy += 40;
    gfx_text(S, FS, lx, yy + 6, "Repeat", P.text2);
    if (choice_button(u, fx, yy, 200, RP[D.ev.rrule % 5], hint, "How often")) {
        struct ui_menuitem M[5];
        int c;
        for (i = 0; i < 5; i++) { M[i].label = RP[i]; M[i].shortcut = NULL; M[i].id = i + 1; }
        c = ui_popup_menu(M, 5, fx, yy + 30);
        if (c > 0) D.ev.rrule = c - 1;
    }
    for (i = 0; i < 8; i++) if (RMV[i] == D.ev.remind) ri = i;
    gfx_text(S, FS, fx + 220, yy + 6, "Reminder", P.text2);
    if (choice_button(u, fx + 290, yy, x + w - 24 - (fx + 290), RMN[ri], hint, "A small window and a sound before it starts")) {
        struct ui_menuitem M[8];
        int c;
        for (i = 0; i < 8; i++) { M[i].label = RMN[i]; M[i].shortcut = NULL; M[i].id = i + 1; }
        c = ui_popup_menu(M, 8, fx + 290, yy + 30);
        if (c > 0) D.ev.remind = RMV[c - 1];
    }
    yy += 40;
    gfx_text(S, FS, lx, yy + 4, "Location", P.text2);
    if (ui_do_textbox(u, fx, yy, x + w - 24 - fx, D.loc, sizeof D.loc) == 2) save = 1;
    yy += 40;
    gfx_text(S, FS, lx, yy + 6, "Colour", P.text2);
    for (i = 0; i < 6; i++) {
        int cx = fx + i * 36, hov = ui_hover(u, cx, yy, 30, 30);
        if (D.ev.color == i) rm_stroke_rrect(S, cx - 2, yy - 2, 34, 34, 17, P.text);
        rm_fill_circle(S, cx + 15.0f, yy + 15.0f, hov ? 13.0f : 12.0f, ev_color(i));
        if (hov && hint) *hint = COLN[i];
        if (ui_clicked(u, cx, yy, 30, 30)) D.ev.color = i;
    }
    yy += 42;
    gfx_text(S, FS, lx, yy + 4, "Notes", P.text2);
    ui_do_textarea(u, fx, yy, x + w - 24 - fx, y + h - 70 - yy, D.notes, sizeof D.notes);
    if (D.ev.rrule) gfx_text(S, FS, lx, y + h - 92, "Repeats:", P.dim), gfx_text(S, FS, lx, y + h - 76, "changes apply", P.dim);
    if (D.ev.org[0]) { snprintf(lbl, sizeof lbl, "From an invitation"); gfx_text(S, FS, lx, y + h - 112, lbl, P.dim); }
    if (D.err[0]) gfx_text(S, FS, lx, y + h - 46, D.err, P.flag);
    if (D.idx >= 0 && ui_do_button(u, x + w - 342, y + h - 52, 96, 34, "Delete")) {
        if (ui_msgbox("Delete event", D.ev.rrule ? "Delete this event and every repeat of it?" : "Delete this event?",
                      UI_MB_YESNO | UI_MB_QUESTION) == UI_YES) {
            cal_remove_uid(D.ev.uid);
            cal_save();
            D.open = 0;
            return;
        }
    }
    if (ui_do_button(u, x + w - 234, y + h - 52, 96, 34, "Cancel") || u->key == GFX_KEY_ESC) { D.open = 0; return; }
    {
        int bx = x + w - 128, by = y + h - 52, hov = ui_hover(u, bx, by, 104, 34);
        if (P.classic) ui_panel(S, bx, by, 104, 34, P.accent, 1);
        else rm_fill_rrect(S, bx, by, 104, 34, 5, hov ? rm_mix(P.accent, P.dark ? GFX_RGB(255, 255, 255) : GFX_RGB(0, 0, 0), 12) : P.accent);
        tb(S, FB, F, bx + 52 - gfx_text_width(FB ? FB : F, "Save") / 2, by + 8, "Save", P.on_accent);
        if (ui_clicked(u, bx, by, 104, 34)) save = 1;
    }
    if (u->key == '\n' && (u->mods & GFX_MOD_CTRL)) save = 1;
    if (save && dialog_apply() == 0) D.open = 0;
}

/* ---------- ribbon ---------- */
static int seg_btn(ui_ctx *u, int x, int y, const char *label, int on, int *wout)
{
    gfx_surface *S = u->s;
    int w = gfx_text_width(FS, label) + 24, hov = ui_hover(u, x, y, w, 30);
    if (on) rm_fill_rrect(S, x, y, w, 30, P.radius ? 4 : 0, P.sel);
    else if (hov) rm_fill_rrect(S, x, y, w, 30, P.radius ? 4 : 0, P.hover);
    if (on) tb(S, FSB, FS, x + 12, y + 7, label, P.accent);
    else gfx_text(S, FS, x + 12, y + 7, label, P.text);
    *wout = w;
    return ui_clicked(u, x, y, w, 30);
}

int cal_ribbon(ui_ctx *u, int x, int y, int w, const char **hint)
{
    gfx_surface *S = u->s;
    int tx = x + 8, ty = y + 6, nw, hov, bw;
    static const char *const VN[3] = { "Day", "Week", "Month" };
    (void)w;
    if (g_day < 0) g_day = today();
    nw = gfx_text_width(F, "New event") + 50;
    hov = ui_hover(u, tx, ty, nw, 34);
    if (P.classic) ui_panel(S, tx, ty, nw, 34, P.accent, !(hov && (u->buttons & GFX_BUTTON_LEFT)));
    else rm_fill_rrect(S, tx, ty, nw, 34, 5, hov ? rm_mix(P.accent, P.dark ? GFX_RGB(255, 255, 255) : GFX_RGB(0, 0, 0), 12) : P.accent);
    rm_icon(S, RI_ADD, tx + 10, ty + 7, 20, P.on_accent);
    tb(S, FB, F, tx + 38, ty + 8, "New event", P.on_accent);
    if (hov && hint) *hint = "New appointment (Ctrl+N)";
    if (ui_clicked(u, tx, ty, nw, 34)) cal_new_event(0);
    tx += nw + 10;
    gfx_vline(S, tx, ty + 7, 20, rm_mix(P.card, P.line, 90));
    tx += 8;
    if (rm_icon_button(u, RI_CALENDAR, tx, ty, 34, 34, 0, "Today (T)", hint)) { g_day = today(); g_hsc_set = 0; }
    tx += 36;
    {   /* ‹ › — ঘোরানো chevron */
        int hv = ui_hover(u, tx, ty, 32, 34);
        if (hv) { rm_fill_rrect(S, tx, ty, 32, 34, P.radius ? 4 : 0, P.hover); if (hint) *hint = "Back (Page Up)"; }
        gfx_text(S, FBIG, tx + 9, ty + 3, "\xE2\x80\xB9", P.text);
        if (ui_clicked(u, tx, ty, 32, 34)) g_day -= g_view == 0 ? 1 : g_view == 1 ? 7 : 30;
        tx += 34;
        hv = ui_hover(u, tx, ty, 32, 34);
        if (hv) { rm_fill_rrect(S, tx, ty, 32, 34, P.radius ? 4 : 0, P.hover); if (hint) *hint = "Forward (Page Down)"; }
        gfx_text(S, FBIG, tx + 11, ty + 3, "\xE2\x80\xBA", P.text);
        if (ui_clicked(u, tx, ty, 32, 34)) g_day += g_view == 0 ? 1 : g_view == 1 ? 7 : 30;
        tx += 40;
    }
    gfx_vline(S, tx, ty + 7, 20, rm_mix(P.card, P.line, 90));
    tx += 8;
    for (bw = 0, hov = 0; hov < 3; hov++) {
        if (seg_btn(u, tx, ty + 2, VN[hov], g_view == hov, &bw)) { g_view = hov; g_hsc_set = 0; }
        tx += bw + 2;
    }
    tx += 6;
    gfx_vline(S, tx, ty + 7, 20, rm_mix(P.card, P.line, 90));
    tx += 8;
    if (rm_icon_button(u, RI_MOVE, tx, ty, 34, 34, 0, "Import a .ics file (other calendars, invitations)", hint)) {
        char path[512] = "";
        int added = 0, n;
        snprintf(path, sizeof path, "%s/", getenv("HOME") ? getenv("HOME") : "/home");
        if (ui_filedlg("Import calendar (.ics)", path, sizeof path, 0)) {
            char msg[200];
            n = cal_import(path, &added);
            if (n < 0) snprintf(msg, sizeof msg, "Could not read %s", path);
            else snprintf(msg, sizeof msg, "%d event%s read, %d new.", n, n == 1 ? "" : "s", added);
            ui_msgbox("Import calendar", msg, UI_MB_OK | UI_MB_INFO);
        }
    }
    tx += 36;
    if (rm_icon_button(u, RI_SAVE, tx, ty, 34, 34, 0, "Export the calendar as a .ics file", hint)) {
        char path[512];
        snprintf(path, sizeof path, "%s/calendar.ics", getenv("HOME") ? getenv("HOME") : "/home");
        if (ui_filedlg("Export calendar (.ics)", path, sizeof path, 1))
            ui_msgbox("Export calendar", cal_export(path) == 0 ? "Saved." : "Could not save the file.", UI_MB_OK | (cal_export(path) == 0 ? UI_MB_INFO : UI_MB_ERROR));
    }
    return 0;
}

/* ---------- বাঁয়ে ছোট মাস + Upcoming ---------- */
static void draw_mini(ui_ctx *u, int x, int y, int w, int h, const char **hint)
{
    gfx_surface *S = u->s;
    int y0, m0, d0, r, c, cw = (w - 24) / 7, i, yy;
    long first, start, td = today();
    char t[60];
    card2(S, x, y, w, h, P.pane);
    if (g_mini < 0) { ymd(g_day, &y0, &m0, &d0); g_mini = civil_day(y0, m0, 1); }
    ymd(g_mini, &y0, &m0, &d0);
    snprintf(t, sizeof t, "%s %d", MON[m0 - 1], y0);
    tb(S, FSB, FS, x + 16, y + 14, t, P.text);
    if (rm_icon_button(u, RI_CHEV_UP, x + w - 74, y + 8, 28, 28, 0, "Previous month", hint)) { m0 -= 1; if (m0 < 1) { m0 = 12; y0--; } g_mini = civil_day(y0, m0, 1); }
    if (rm_icon_button(u, RI_CHEV_DOWN, x + w - 42, y + 8, 28, 28, 0, "Next month", hint)) { m0 += 1; if (m0 > 12) { m0 = 1; y0++; } g_mini = civil_day(y0, m0, 1); }
    ymd(g_mini, &y0, &m0, &d0);
    first = g_mini;
    start = first - wday(first);
    for (c = 0; c < 7; c++) { char s[4]; snprintf(s, sizeof s, "%.1s", WD[c]); gfx_text(S, FS, x + 12 + c * cw + cw / 2 - 4, y + 44, s, P.dim); }
    expand(day_utc(start), day_utc(start + 42));
    for (r = 0; r < 6; r++)
        for (c = 0; c < 7; c++) {
            long dn = start + r * 7 + c;
            int yy2, mm, dd, cx = x + 12 + c * cw, cy = y + 66 + r * 28, has = 0, k, hov = ui_hover(u, cx, cy, cw, 28);
            char s[4];
            ymd(dn, &yy2, &mm, &dd);
            for (k = 0; k < g_noc && !has; k++) if (lday(g_oc[k].s) <= dn && lday(g_oc[k].e - 1) >= dn) has = 1;
            if (dn == td) rm_fill_circle(S, cx + cw / 2.0f, cy + 12.0f, 12.0f, P.accent);
            else if (dn == g_day) rm_fill_circle(S, cx + cw / 2.0f, cy + 12.0f, 12.0f, P.sel);
            else if (hov) rm_fill_circle(S, cx + cw / 2.0f, cy + 12.0f, 12.0f, P.hover);
            snprintf(s, sizeof s, "%d", dd);
            gfx_text(S, FS, cx + cw / 2 - gfx_text_width(FS, s) / 2, cy + 3, s,
                     dn == td ? P.on_accent : mm != m0 ? rm_mix(P.dim, P.pane, 40) : P.text);
            if (has) rm_fill_circle(S, cx + cw / 2.0f, cy + 25.0f, 1.6f, dn == td ? P.accent : P.text2);
            if (ui_clicked(u, cx, cy, cw, 28)) { g_day = dn; g_hsc_set = 0; }
        }
    /* Upcoming */
    yy = y + 66 + 6 * 28 + 18;
    gfx_hline(S, x + 12, yy - 8, w - 24, rm_mix(P.pane, P.line, 70));
    tb(S, FSB, FS, x + 16, yy, "Upcoming", P.text);
    yy += 26;
    expand((long)time(NULL), (long)time(NULL) + 14 * 86400);
    for (i = 0; i < g_noc && yy + 40 < y + h; i++) {
        const struct cal_ev *e = &g_ev[g_oc[i].ev];
        char a[200], b[200], when[60];
        int ey, em, ed, hov = ui_hover(u, x + 8, yy - 2, w - 16, 40);
        long dn = lday(g_oc[i].s);
        if (hov) rm_fill_rrect(S, x + 8, yy - 2, w - 16, 40, P.radius ? 5 : 0, P.hover);
        rm_fill_rrect(S, x + 14, yy + 2, 4, 32, 2, ev_color(e->color));
        ymd(dn, &ey, &em, &ed);
        if (e->allday) snprintf(when, sizeof when, "%s%.3s %d %.3s", dn == td ? "Today, " : dn == td + 1 ? "Tomorrow, " : "", WD[wday(dn)], ed, MON[em - 1]);
        else { char hh[8]; hm(g_oc[i].s, hh, sizeof hh); snprintf(when, sizeof when, "%s %s", dn == td ? "Today" : dn == td + 1 ? "Tomorrow" : "", hh);
               if (dn > td + 1) snprintf(when, sizeof when, "%.3s %d %.3s, %s", WD[wday(dn)], ed, MON[em - 1], hh); }
        fit(FS, e->title, w - 40, a, sizeof a);
        fit(FS, when, w - 40, b, sizeof b);
        gfx_text(S, FS, x + 26, yy, a, P.text);
        gfx_text(S, FS, x + 26, yy + 18, b, P.dim);
        if (ui_clicked(u, x + 8, yy - 2, w - 16, 40)) open_edit(g_oc[i].ev);
        yy += 44;
    }
    if (!g_noc) gfx_text(S, FS, x + 16, yy, "Nothing in the next two weeks", P.dim);
}

/* ---------- Month ---------- */
static void chip(ui_ctx *u, int x, int y, int w, const struct cal_ev *e, long s, int idx)
{
    gfx_surface *S = u->s;
    char t[200], line[260];
    uint32_t c = ev_color(e->color);
    int hov = ui_hover(u, x, y, w, 20);
    if (e->allday) rm_fill_rrect(S, x, y, w, 20, P.radius ? 4 : 0, hov ? rm_mix(c, GFX_RGB(255, 255, 255), 12) : c);
    else {
        rm_fill_rrect(S, x, y, w, 20, P.radius ? 4 : 0, rm_mix(P.page, c, hov ? 32 : 18));
        rm_fill_rrect(S, x + 1, y + 3, 3, 14, 1, c);
    }
    if (e->allday) snprintf(line, sizeof line, "%s", e->title);
    else { hm(s, t, 8); snprintf(line, sizeof line, "%s %s", t, e->title); }
    fit(FS, line, w - 10, t, sizeof t);
    gfx_text(S, FS, x + 7, y + 2, t, e->allday ? GFX_RGB(255, 255, 255) : P.text);
    if (ui_clicked(u, x, y, w, 20)) { u->pressed = 0; open_edit(idx); }
}

static void draw_month(ui_ctx *u, int x, int y, int w, int h)
{
    gfx_surface *S = u->s;
    int y0, m0, d0, r, c, cw = w / 7, hh = 28, ch = (h - hh) / 6, k;
    long first, start, td = today();
    ymd(g_day, &y0, &m0, &d0);
    first = civil_day(y0, m0, 1);
    start = first - wday(first);
    for (c = 0; c < 7; c++) gfx_text(S, FS, x + c * cw + 10, y + 6, WD[c], P.text2);
    expand(day_utc(start), day_utc(start + 42));
    for (r = 0; r < 6; r++)
        for (c = 0; c < 7; c++) {
            long dn = start + r * 7 + c;
            int cx = x + c * cw, cy = y + hh + r * ch, yy2, mm, dd, n = 0, more = 0, maxc = (ch - 28) / 22;
            char s[8];
            ymd(dn, &yy2, &mm, &dd);
            if (dn == g_day) gfx_fill_rect(S, cx + 1, cy + 1, cw - 1, ch - 1, rm_mix(P.page, P.accent, 7));
            gfx_hline(S, cx, cy, cw, rm_mix(P.page, P.line, 70));
            gfx_vline(S, cx, cy, ch, rm_mix(P.page, P.line, 70));
            snprintf(s, sizeof s, dd == 1 ? "%d %.3s" : "%d", dd, MON[mm - 1]);
            if (dn == td) {
                int tw = gfx_text_width(FS, s) + 12;
                rm_fill_rrect(S, cx + 5, cy + 4, tw < 24 ? 24 : tw, 22, 11, P.accent);
                gfx_text(S, FS, cx + 11, cy + 6, s, P.on_accent);
            } else gfx_text(S, FS, cx + 10, cy + 6, s, mm != m0 ? rm_mix(P.dim, P.page, 40) : P.text);
            {   /* সব না আঁটলে শেষ ঘরে "+N more" */
                int tot = 0;
                for (k = 0; k < g_noc; k++) if (lday(g_oc[k].s) <= dn && lday(g_oc[k].e - 1) >= dn) tot++;
                if (tot > maxc) maxc--;
            }
            for (k = 0; k < g_noc; k++)
                if (lday(g_oc[k].s) <= dn && lday(g_oc[k].e - 1) >= dn) {
                    if (n < maxc) chip(u, cx + 4, cy + 28 + n * 22, cw - 8, &g_ev[g_oc[k].ev], g_oc[k].s, g_oc[k].ev);
                    else more++;
                    n++;
                }
            if (more) {
                char m[24];
                snprintf(m, sizeof m, "+%d more", more);
                gfx_text(S, FS, cx + 8, cy + ch - 18, m, P.accent);
            }
            if (u->dclick && ui_hover(u, cx, cy, cw, ch) && u->pressed) { u->pressed = 0; g_day = dn; cal_new_event(day_utc(dn) + 9 * 3600); }
            else if (ui_clicked(u, cx, cy, cw, ch)) { if (more && u->my > cy + ch - 22) g_view = 0; g_day = dn; }
        }
}

/* ---------- Day / Week ---------- */
#define HH 48                       /* এক ঘণ্টার উচ্চতা */
static void draw_days(ui_ctx *u, int x, int y, int w, int h, int ndays, const char **hint)
{
    gfx_surface *S = u->s;
    int gut = 58, cw = (w - gut) / ndays, c, k, hr, alld = 0, ah, gy, gh, maxs;
    long first = ndays == 7 ? g_day - wday(g_day) : g_day, td = today(), now = (long)time(NULL);
    /* মাথা: দিনের নাম আর তারিখ */
    for (c = 0; c < ndays; c++) {
        long dn = first + c;
        int yy, mm, dd, cx = x + gut + c * cw;
        char s[40];
        ymd(dn, &yy, &mm, &dd);
        snprintf(s, sizeof s, "%.3s", WD[wday(dn)]);
        gfx_text(S, FS, cx + 10, y + 4, s, dn == td ? P.accent : P.text2);
        snprintf(s, sizeof s, "%d", dd);
        if (dn == td) { rm_fill_circle(S, cx + 22.0f, y + 38.0f, 14.0f, P.accent); gfx_text(S, F, cx + 22 - gfx_text_width(F, s) / 2, y + 28, s, P.on_accent); }
        else gfx_text(S, FBIG, cx + 10, y + 24, s, P.text);
        if (ui_clicked(u, cx, y, cw, 52) && ndays == 7) { g_day = dn; g_view = 0; }
    }
    /* সারাদিনের ঘটনা */
    expand(day_utc(first), day_utc(first + ndays));
    for (k = 0; k < g_noc; k++) if (g_ev[g_oc[k].ev].allday || g_oc[k].e - g_oc[k].s >= 86400) alld++;
    ah = alld ? (alld > 3 ? 3 : alld) * 22 + 8 : 8;
    gy = y + 56;
    gfx_text(S, FS, x + 6, gy + 2, alld ? "all day" : "", P.dim);
    {
        int row = 0;
        for (k = 0; k < g_noc && row < 3; k++) {
            const struct cal_ev *e = &g_ev[g_oc[k].ev];
            long a, b;
            int x0, x1;
            if (!(e->allday || g_oc[k].e - g_oc[k].s >= 86400)) continue;
            a = lday(g_oc[k].s); b = lday(g_oc[k].e - 1);
            if (a < first) a = first;
            if (b > first + ndays - 1) b = first + ndays - 1;
            x0 = x + gut + (int)(a - first) * cw + 2;
            x1 = x + gut + (int)(b - first + 1) * cw - 2;
            chip(u, x0, gy + 2 + row * 22, x1 - x0, e, g_oc[k].s, g_oc[k].ev);
            row++;
        }
    }
    gy += ah;
    gfx_hline(S, x, gy - 1, w, rm_mix(P.page, P.line, 80));
    gh = y + h - gy;
    /* স্ক্রল */
    maxs = 24 * HH - gh;
    if (maxs < 0) maxs = 0;
    if (!g_hsc_set) {
        long t = (now + OFF()) % 86400;
        g_hsc = first <= td && td < first + ndays ? (int)(t / 3600 - 2) * HH : 8 * HH;
        g_hsc_set = 1;
    }
    if (ui_hover(u, x, gy, w, gh) && u->wheel) { g_hsc += u->wheel * HH; u->wheel = 0; }
    if (g_hsc > maxs) g_hsc = maxs;
    if (g_hsc < 0) g_hsc = 0;
    gfx_set_clip(S, x, gy, w, gh);
    for (hr = 0; hr < 24; hr++) {
        int ly = gy + hr * HH - g_hsc;
        char s[8];
        if (ly + HH < gy || ly > gy + gh) continue;
        snprintf(s, sizeof s, "%02d:00", hr);
        if (hr) gfx_text(S, FS, x + 8, ly - 8, s, P.dim);
        gfx_hline(S, x + gut, ly, w - gut, rm_mix(P.page, P.line, 55));
        gfx_hline(S, x + gut, ly + HH / 2, w - gut, rm_mix(P.page, P.line, 22));
    }
    for (c = 0; c <= ndays; c++) gfx_vline(S, x + gut + c * cw, gy, gh, rm_mix(P.page, P.line, 55));
    /* ঘটনা: একসাথে পড়লে পাশাপাশি কলামে */
    for (c = 0; c < ndays; c++) {
        long dn = first + c, d0 = day_utc(dn), d1 = day_utc(dn + 1);
        int idx[64], col[64], ncl[64], ncols = 0, n = 0, j, cx = x + gut + c * cw;
        long colend[8] = { 0 };
        for (k = 0; k < g_noc && n < 64; k++) {
            const struct cal_ev *e = &g_ev[g_oc[k].ev];
            if (e->allday || g_oc[k].e - g_oc[k].s >= 86400 || g_oc[k].e <= d0 || g_oc[k].s >= d1) continue;
            idx[n++] = k;
        }
        {   /* একসাথে পড়া দলে (cluster) কলাম — দলের বাইরে পুরো চওড়া */
            int c0 = 0;
            long cend = 0;
            for (j = 0; j <= n; j++) {
                int cc, q;
                if (j == n || (j > 0 && g_oc[idx[j]].s >= cend)) {           /* দল শেষ */
                    for (q = c0; q < j; q++) ncl[q] = ncols ? ncols : 1;
                    if (j == n) break;
                    c0 = j; ncols = 0; cend = 0;
                    memset(colend, 0, sizeof colend);
                }
                for (cc = 0; cc < ncols && colend[cc] > g_oc[idx[j]].s; cc++) { }
                if (cc >= 8) cc = 7;
                col[j] = cc;
                colend[cc] = g_oc[idx[j]].e;
                if (cc >= ncols) ncols = cc + 1;
                if (g_oc[idx[j]].e > cend) cend = g_oc[idx[j]].e;
            }
        }
        for (j = 0; j < n; j++) {
            const struct occ *o = &g_oc[idx[j]];
            const struct cal_ev *e = &g_ev[o->ev];
            long s = o->s < d0 ? d0 : o->s, en = o->e > d1 ? d1 : o->e;
            int ew = (cw - 6) / ncl[j], ex = cx + 3 + col[j] * ew;
            int ey = gy + (int)((s - d0) * HH / 3600) - g_hsc, eh = (int)((en - s) * HH / 3600), hov;
            uint32_t cl = ev_color(e->color);
            char t[220], tm1[8], tm2[8];
            if (o->ev == g_drag && g_dmode > 0) {              /* টানা চলছে: নতুন জায়গায় */
                if (g_dmode == 1) ey += (int)(g_dshift * HH / 3600);
                else eh += (int)(g_dshift * HH / 3600);
            }
            if (eh < 20) eh = 20;
            hov = ui_hover(u, ex, ey, ew - 2, eh);
            rm_fill_rrect(S, ex, ey + 1, ew - 2, eh - 2, P.radius ? 5 : 0, rm_mix(P.page, cl, hov ? 34 : 22));
            rm_fill_rrect(S, ex, ey + 1, 4, eh - 2, 2, cl);
            if (e->status) rm_stroke_rrect(S, ex, ey + 1, ew - 2, eh - 2, P.radius ? 5 : 0, cl);
            fit(FSB ? FSB : FS, e->title, ew - 14, t, sizeof t);
            tb(S, FSB, FS, ex + 9, ey + 4, t, P.text);
            if (eh >= 40) {
                hm(o->s, tm1, 8); hm(o->e, tm2, 8);
                snprintf(t, sizeof t, "%s - %s%s%s", tm1, tm2, e->loc[0] ? "  " : "", e->loc);
                { char t2[220]; fit(FS, t, ew - 14, t2, sizeof t2); gfx_text(S, FS, ex + 9, ey + 22, t2, P.text2); }
            }
            if (hov && hint) *hint = "Click to open, drag to move, drag the bottom edge to change the length";
            if (u->pressed && hov && g_drag < 0) {
                g_drag = o->ev; g_dmode = 0; g_dx0 = u->mx; g_dy0 = u->my; g_dshift = 0;
                g_ds0 = e->start; g_de0 = e->end; g_docc = o->s;
                g_dmode = u->my > ey + eh - 8 ? -2 : -1;      /* ঋণাত্মক = এখনো ক্লিক, নড়লে টানা */
                u->pressed = 0;
            }
        }
    }
    /* টানা চলছে */
    if (g_drag >= 0 && g_drag < g_nev) {
        if (u->buttons & GFX_BUTTON_LEFT) {            /* আঁকায় শুধু ওপর-নিচ; দিন বদল ছাড়ার সময় */
            int dy = u->my - g_dy0;
            if (g_dmode < 0 && (abs(dy) > 4 || abs(u->mx - g_dx0) > 4)) g_dmode = -g_dmode;
            if (g_dmode > 0) g_dshift = ((long)dy * 3600 / HH) / 900 * 900;
        } else {
            struct cal_ev *e = &g_ev[g_drag];
            if (g_dmode > 0) {
                int dy = u->my - g_dy0, dcol = ndays > 1 ? (int)lround((double)(u->mx - g_dx0) / cw) : 0;
                long d = ((long)dy * 3600 / HH) / 900 * 900;
                if (g_dmode == 1) { e->start = g_ds0 + d + dcol * 86400L; e->end = g_de0 + d + dcol * 86400L; }
                else if (g_de0 + d > g_ds0 + 900) e->end = g_de0 + d;
                cal_save();
            } else open_edit(g_drag);                           /* নড়েনি = খোলা */
            g_drag = -1; g_dmode = 0; g_dshift = 0;
        }
    }
    /* এখনকার সময়ের লাল দাগ */
    if (td >= first && td < first + ndays) {
        int ny = gy + (int)(((now + OFF()) % 86400) * HH / 3600) - g_hsc, nx = x + gut + (int)(td - first) * cw;
        gfx_hline(S, nx, ny, cw, P.flag);
        gfx_hline(S, nx, ny + 1, cw, P.flag);
        rm_fill_circle(S, nx + 0.0f, ny + 1.0f, 5.0f, P.flag);
    }
    /* খালি ঘরে ডাবল-ক্লিক = নতুন (আধা ঘণ্টায়) */
    if (u->dclick && u->pressed && g_drag < 0 && ui_hover(u, x + gut, gy, w - gut, gh)) {
        int c2 = (u->mx - x - gut) / cw;
        long t = (long)(u->my - gy + g_hsc) * 3600 / HH / 1800 * 1800;
        u->pressed = 0;
        cal_new_event(day_utc(first + c2) + t);
    }
    gfx_reset_clip(S);
}

void cal_draw(ui_ctx *u, int x, int y, int w, int h, const char **hint)
{
    gfx_surface *S = u->s;
    int G = P.classic ? 0 : 6, mw = w > 900 ? 250 : 0, mx = x, y0, m0, d0;
    char t[120];
    long first;
    cal_load();
    if (g_day < 0) g_day = today();
    if (mw) { draw_mini(u, x, y, mw, h, hint); mx += mw + (G ? G : 2); w -= mw + (G ? G : 2); }
    card2(S, mx, y, w, h, P.page);
    /* শিরোনাম: মাস / সপ্তাহ / দিন */
    ymd(g_day, &y0, &m0, &d0);
    if (g_view == 2) snprintf(t, sizeof t, "%s %d", MON[m0 - 1], y0);
    else if (g_view == 1) {
        int y1, m1, d1, y2, m2, d2;
        first = g_day - wday(g_day);
        ymd(first, &y1, &m1, &d1); ymd(first + 6, &y2, &m2, &d2);
        if (m1 == m2) snprintf(t, sizeof t, "%d - %d %s %d", d1, d2, MON[m1 - 1], y2);
        else snprintf(t, sizeof t, "%d %.3s - %d %.3s %d", d1, MON[m1 - 1], d2, MON[m2 - 1], y2);
    } else snprintf(t, sizeof t, "%s, %d %s %d", WD[wday(g_day)], d0, MON[m0 - 1], y0);
    gfx_text(S, FBIG, mx + 20, y + 12, t, P.text);
    if (!g_nev) gfx_text(S, FS, mx + w - 20 - gfx_text_width(FS, "Double-click a time to add an event"), y + 18, "Double-click a time to add an event", P.dim);
    gfx_hline(S, mx + 12, y + 48, w - 24, rm_mix(P.page, P.line, 70));
    if (g_view == 2) draw_month(u, mx + 10, y + 54, w - 20, h - 62);
    else draw_days(u, mx + 6, y + 54, w - 12, h - 58, g_view == 1 ? 7 : 1, hint);
    /* কী */
    if (u->key && !D.open && u->focus == 0) {
        int k = u->key;
        if (k == GFX_KEY_PAGE_UP || k == GFX_KEY_LEFT) g_day -= g_view == 0 ? 1 : g_view == 1 ? 7 : 30;
        else if (k == GFX_KEY_PAGE_DOWN || k == GFX_KEY_RIGHT) g_day += g_view == 0 ? 1 : g_view == 1 ? 7 : 30;
        else if (k == 't' || k == 'T') { g_day = today(); g_hsc_set = 0; }
        else if (k == 'd' || k == 'D') g_view = 0;
        else if (k == 'w' || k == 'W') g_view = 1;
        else if (k == 'm' || k == 'M') g_view = 2;
        else if (k == GFX_KEY_UP) g_hsc -= HH;
        else if (k == GFX_KEY_DOWN) g_hsc += HH;
        else k = 0;
        if (k) u->key = 0;
    }
    {   /* দিন বদলালে ছোট মাসও সেই মাসে */
        static long last = -999;
        int yy, mm, dd;
        if (last != g_day) { ymd(g_day, &yy, &mm, &dd); g_mini = civil_day(yy, mm, 1); last = g_day; }
    }
}
