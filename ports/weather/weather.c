/* rozWeather 1.2 — rozOS সংস্করণ (Windows 11 Weather ধাঁচের অ্যাপ)
 *
 * 1.2 (ধাপ ৩১গ): বুটের সাথে সাথে প্যানেলে — শেষ জানা আবহাওয়া (৬ ঘণ্টার মধ্যে হলে) সাথে সাথে দেখায়,
 *  প্রথম ৩ মিনিট নেট না পেলে ১০ সেকেন্ড পরপর চেষ্টা (আগে ১ মিনিট); পুরোনো pid ফাইলে নিজের বা অন্য
 *  প্রোগ্রামের নম্বর থাকলে আর ভুল করে "আগেই চলছে" ভাবে না।
 *
 * 1.1 (rozpkg প্যাকেজ, ধাপ ৩০ঘ):
 *  - ওপরের প্যানেলে ঘড়ির বাঁয়ে আবহাওয়ার ছোট ছবি + তাপমাত্রা; ক্লিক করলে এই জানালা।
 *    `weather --tray` পেছনে চলে (প্যাকেজের /usr/share/autostart/weather.app থেকে rozwm চালু করে),
 *    ১৫ মিনিট পরপর তথ্য এনে /tmp/.rozpanel/weather-এ লেখে (rozwm-এর applet নিয়ম)।
 *  - শেষ শহর আর °C/°F মনে থাকে: ~/.config/weather.conf (জানালায় শহর বদলালে প্যানেলও বদলায়)।
 *  - শুরুতে লেখার ঘরে কার্সর (সরাসরি শহর লিখে Enter)।
 *  - প্যাকেজ মুছে ফেললে পেছনের প্রোগ্রাম নিজে বন্ধ হয়, প্যানেল থেকে ছবি সরে যায়।
 *
 * librozui + librozgfx দিয়ে গ্রাফিক্স, librozhttp দিয়ে HTTPS (TLS) আবহাওয়ার তথ্য আনা।
 * তথ্যের উৎস: Open-Meteo.com (বিনামূল্যে, API key লাগে না) — Google-এর কোনো সরাসরি
 * weather API নেই, তাই এটাই ব্যবহার হয়েছে।
 *
 *   কী:  F5 = রিফ্রেশ   Enter = শহর খোঁজা   Ctrl+Q = বের হওয়া   F1 = সম্পর্কে
 *
 *   বানানো (rozOS-এর ভেতরে):
 *     tcc weather.c -lrozui -lrozgfx -lrozhttp -lbearssl -lm -o weather
 *   (https লাগে বলে -lrozhttp -lbearssl যোগ হয়েছে)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include <unistd.h>
#include <signal.h>
#include <time.h>
#include <sys/stat.h>
#include <rozos.h>
#include <rozui.h>
#include <rozhttp.h>

#define APP_NAME  "rozWeather"
#define WIN_W     600
#define WIN_H     (584 + UI_MENUBAR_H)
#define MAX_HOURS 8
#define MAX_DAYS  7
#define HRS_ALL   200
#define DEG       "\xc2\xb0"
#define PI_       3.14159265358979

enum { IC_CLEAR, IC_PARTLY, IC_CLOUD, IC_FOG, IC_RAIN, IC_SNOW, IC_STORM };

struct hour { int hh; double t; int code; int is_now; };
struct day  { int wday, mon, mday; double hi, lo, pop; int code; };
struct weather {
    int ok;
    char city[64], country[64];
    double lat, lon;
    double temp, feels, hum, wind, press;
    int code, is_day;
    char time[24];
    int nh, nd;
    struct hour h[MAX_HOURS];
    struct day  d[MAX_DAYS];
};

static struct weather g_wx;
static gfx_font *g_font, *g_small, *g_mid, *g_big;       /* NULL = UI ফন্ট */
static gfx_font *g_own[4];                                /* নিজে খোলা ফন্ট (পরে ছাড়ার জন্য) */
static int  g_fahr = 0;
static char g_input[64] = "Dhaka";
static char g_status[240] = "Type a city and press Search.";
static int  g_status_err = 0;
static int  g_pending = 0;                                /* 1 = শহর খোঁজো, 2 = রিফ্রেশ */
static long g_last_fetch = 0;

#define PANEL_DIR  "/tmp/.rozpanel"
#define PANEL_FILE PANEL_DIR "/weather"
#define PANEL_PID  PANEL_DIR "/weather.pid"
#define ICON_DIR   "/usr/share/weather/icons"
#define SELF_BIN   "/usr/bin/weather"

static const char *DAY_NAMES[7] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
static const char *MON_NAMES[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                     "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };

/* ====================================================================== */
/*  HTTP + JSON                                                           */
/* ====================================================================== */
struct buf { char *p; size_t n, cap; };

static void on_data(void *ctx, const void *data, size_t len)
{
    struct buf *b = ctx;
    if (b->n + len + 1 > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 8192;
        char *np;
        while (nc < b->n + len + 1) nc *= 2;
        if (nc > 4u * 1024 * 1024) return;
        np = realloc(b->p, nc);
        if (!np) return;
        b->p = np;
        b->cap = nc;
    }
    memcpy(b->p + b->n, data, len);
    b->n += len;
    b->p[b->n] = '\0';
}

static int http_get_text(const char *url, struct buf *b, char *err, size_t es)
{
    struct rozhttp_opts o;
    struct rozhttp_result r;
    memset(&o, 0, sizeof o);
    memset(&r, 0, sizeof r);
    memset(b, 0, sizeof *b);
    o.header_fd = -1;
    o.on_data = on_data;
    o.on_data_ctx = b;
    if (rozhttp_get(url, -1, &o, &r) < 0) {
        snprintf(err, es, "Network error: %s (HTTP %d)", r.error, r.status);
        free(b->p);
        memset(b, 0, sizeof *b);
        return -1;
    }
    if (!b->p) {
        snprintf(err, es, "The server sent an empty reply.");
        return -1;
    }
    return 0;
}

static const char *jkey(const char *p, const char *key)
{
    char pat[80];
    const char *q;
    if (!p) return NULL;
    snprintf(pat, sizeof pat, "\"%s\":", key);
    q = strstr(p, pat);
    if (!q) return NULL;
    q += strlen(pat);
    while (*q == ' ') q++;
    return q;
}

static double jnum(const char *p, const char *key, double def)
{
    const char *q = jkey(p, key);
    char *e;
    double v;
    if (!q) return def;
    v = strtod(q, &e);
    return e == q ? def : v;
}

static int jstr(const char *p, const char *key, char *out, size_t size)
{
    const char *q = jkey(p, key);
    size_t i = 0;
    out[0] = '\0';
    if (!q || *q != '"') return 0;
    q++;
    while (*q && *q != '"') {
        if (*q == '\\' && q[1]) q++;
        if (i + 1 < size) out[i++] = *q;
        q++;
    }
    out[i] = '\0';
    return 1;
}

static int jnum_array(const char *sec, const char *key, double *out, int max)
{
    const char *q = jkey(sec, key);
    int n = 0;
    if (!q || *q != '[') return 0;
    q++;
    while (*q && *q != ']' && n < max) {
        char *e;
        double v;
        while (*q == ' ' || *q == ',') q++;
        if (*q == ']' || !*q) break;
        if (strncmp(q, "null", 4) == 0) { out[n++] = 0; q += 4; continue; }
        v = strtod(q, &e);
        if (e == q) break;
        out[n++] = v;
        q = e;
    }
    return n;
}

static int jstr_array(const char *sec, const char *key, char (*out)[20], int max)
{
    const char *q = jkey(sec, key);
    int n = 0;
    if (!q || *q != '[') return 0;
    q++;
    while (*q && *q != ']' && n < max) {
        int i = 0;
        while (*q == ' ' || *q == ',') q++;
        if (*q != '"') break;
        q++;
        while (*q && *q != '"') {
            if (i < 19) out[n][i++] = *q;
            q++;
        }
        out[n][i] = '\0';
        if (*q == '"') q++;
        n++;
    }
    return n;
}

static void url_encode(const char *s, char *out, size_t size)
{
    size_t j = 0;
    for (; *s && j + 4 < size; s++) {
        unsigned char c = (unsigned char)*s;
        if (isalnum(c) || c == '-' || c == '_' || c == '.') out[j++] = (char)c;
        else j += (size_t)snprintf(out + j, size - j, "%%%02X", c);
    }
    out[j] = '\0';
}

static int weekday_of(int y, int m, int d)
{
    static const int t[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 3) y--;
    return (y + y / 4 - y / 100 + y / 400 + t[(m - 1) % 12] + d) % 7;
}

/* ====================================================================== */
/*  আবহাওয়া কোড                                                           */
/* ====================================================================== */
static int code_cat(int c)
{
    if (c == 0) return IC_CLEAR;
    if (c <= 2) return IC_PARTLY;
    if (c == 3) return IC_CLOUD;
    if (c == 45 || c == 48) return IC_FOG;
    if (c >= 51 && c <= 67) return IC_RAIN;
    if (c >= 71 && c <= 77) return IC_SNOW;
    if (c >= 80 && c <= 82) return IC_RAIN;
    if (c == 85 || c == 86) return IC_SNOW;
    if (c >= 95) return IC_STORM;
    return IC_CLOUD;
}

static const char *code_text(int c)
{
    switch (c) {
    case 0:  return "Clear sky";
    case 1:  return "Mostly clear";
    case 2:  return "Partly cloudy";
    case 3:  return "Overcast";
    case 45: return "Fog";
    case 48: return "Rime fog";
    case 51: return "Light drizzle";
    case 53: return "Drizzle";
    case 55: return "Heavy drizzle";
    case 56: case 57: return "Freezing drizzle";
    case 61: return "Light rain";
    case 63: return "Rain";
    case 65: return "Heavy rain";
    case 66: case 67: return "Freezing rain";
    case 71: return "Light snow";
    case 73: return "Snow";
    case 75: return "Heavy snow";
    case 77: return "Snow grains";
    case 80: return "Light showers";
    case 81: return "Showers";
    case 82: return "Violent showers";
    case 85: case 86: return "Snow showers";
    case 95: return "Thunderstorm";
    case 96: case 99: return "Thunderstorm, hail";
    default: return "Unknown";
    }
}

/* ====================================================================== */
/*  তথ্য আনা                                                               */
/* ====================================================================== */
static int parse_forecast(const char *js, struct weather *w, char *err, size_t es)
{
    static char htimes[HRS_ALL][20], dtimes[MAX_DAYS][20];
    static double htemp[HRS_ALL], hcode[HRS_ALL];
    static double dmax[MAX_DAYS], dmin[MAX_DAYS], dcode[MAX_DAYS], dpop[MAX_DAYS];
    const char *cur = strstr(js, "\"current\":");
    const char *hr = strstr(js, "\"hourly\":");
    const char *dl = strstr(js, "\"daily\":");
    int i, n, nt, nc, start;
    char reason[120];

    if (!cur || !hr || !dl) {
        if (jstr(js, "reason", reason, sizeof reason) && reason[0])
            snprintf(err, es, "Server: %s", reason);
        else
            snprintf(err, es, "Unexpected reply from the weather server.");
        return -1;
    }
    w->temp  = jnum(cur, "temperature_2m", 0);
    w->feels = jnum(cur, "apparent_temperature", w->temp);
    w->hum   = jnum(cur, "relative_humidity_2m", 0);
    w->wind  = jnum(cur, "wind_speed_10m", 0);
    w->press = jnum(cur, "surface_pressure", 0);
    w->code  = (int)jnum(cur, "weather_code", 0);
    w->is_day = (int)jnum(cur, "is_day", 1);
    jstr(cur, "time", w->time, sizeof w->time);

    memset(htimes, 0, sizeof htimes);
    memset(htemp, 0, sizeof htemp);
    memset(hcode, 0, sizeof hcode);
    n  = jstr_array(hr, "time", htimes, HRS_ALL);
    nt = jnum_array(hr, "temperature_2m", htemp, HRS_ALL);
    nc = jnum_array(hr, "weather_code", hcode, HRS_ALL);
    if (nt < n) n = nt;
    if (nc < n) n = nc;
    start = 0;
    for (i = 0; i < n; i++)
        if (strncmp(htimes[i], w->time, 13) >= 0) { start = i; break; }
    w->nh = 0;
    for (i = start; i < n && w->nh < MAX_HOURS; i++) {
        struct hour *h = &w->h[w->nh];
        h->hh = atoi(htimes[i] + 11);
        h->t = htemp[i];
        h->code = (int)hcode[i];
        h->is_now = (w->nh == 0);
        w->nh++;
    }

    memset(dtimes, 0, sizeof dtimes);
    memset(dmax, 0, sizeof dmax);
    memset(dmin, 0, sizeof dmin);
    memset(dcode, 0, sizeof dcode);
    memset(dpop, 0, sizeof dpop);
    n  = jstr_array(dl, "time", dtimes, MAX_DAYS);
    nt = jnum_array(dl, "temperature_2m_max", dmax, MAX_DAYS);
    if (nt < n) n = nt;
    nt = jnum_array(dl, "temperature_2m_min", dmin, MAX_DAYS);
    if (nt < n) n = nt;
    nt = jnum_array(dl, "weather_code", dcode, MAX_DAYS);
    if (nt < n) n = nt;
    jnum_array(dl, "precipitation_probability_max", dpop, MAX_DAYS);
    w->nd = 0;
    for (i = 0; i < n; i++) {
        int y = 0, m = 1, d = 1;
        struct day *dd = &w->d[w->nd];
        sscanf(dtimes[i], "%d-%d-%d", &y, &m, &d);
        if (m < 1 || m > 12) m = 1;
        dd->wday = weekday_of(y, m, d);
        dd->mon = m - 1;
        dd->mday = d;
        dd->hi = dmax[i];
        dd->lo = dmin[i];
        dd->code = (int)dcode[i];
        dd->pop = dpop[i];
        w->nd++;
    }
    if (w->nh == 0 && w->nd == 0) {
        snprintf(err, es, "The forecast reply had no data.");
        return -1;
    }
    w->ok = 1;
    return 0;
}

/* city != NULL: আগে শহর খোঁজো (geocoding); NULL: আগের স্থানাঙ্কেই রিফ্রেশ */
static int load_weather(const char *city, char *err, size_t es)
{
    struct buf b;
    struct weather nw;
    char url[700], enc[220], q[64];
    const char *res;
    size_t len;

    memset(&nw, 0, sizeof nw);
    if (city) {
        const char *a = city;
        len = strlen(a);
        while (*a == ' ') { a++; len--; }
        while (len > 0 && a[len - 1] == ' ') len--;
        if (len == 0) { snprintf(err, es, "Please type a city name."); return -1; }
        if (len >= sizeof q) len = sizeof q - 1;
        memcpy(q, a, len);
        q[len] = '\0';
        url_encode(q, enc, sizeof enc);
        snprintf(url, sizeof url,
                 "https://geocoding-api.open-meteo.com/v1/search?name=%s&count=1&language=en&format=json", enc);
        if (http_get_text(url, &b, err, es) < 0) return -1;
        res = strstr(b.p, "\"results\"");
        if (!res) {
            snprintf(err, es, "City not found: %s", q);
            free(b.p);
            return -1;
        }
        nw.lat = jnum(res, "latitude", 0);
        nw.lon = jnum(res, "longitude", 0);
        jstr(res, "name", nw.city, sizeof nw.city);
        jstr(res, "country", nw.country, sizeof nw.country);
        free(b.p);
        if (!nw.city[0]) snprintf(nw.city, sizeof nw.city, "%s", q);
    } else {
        snprintf(nw.city, sizeof nw.city, "%s", g_wx.city);
        snprintf(nw.country, sizeof nw.country, "%s", g_wx.country);
        nw.lat = g_wx.lat;
        nw.lon = g_wx.lon;
    }

    snprintf(url, sizeof url,
             "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
             "&current=temperature_2m,relative_humidity_2m,apparent_temperature,is_day,"
             "weather_code,surface_pressure,wind_speed_10m"
             "&hourly=temperature_2m,weather_code"
             "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max"
             "&timezone=auto&forecast_days=7", nw.lat, nw.lon);
    if (http_get_text(url, &b, err, es) < 0) return -1;
    if (parse_forecast(b.p, &nw, err, es) < 0) { free(b.p); return -1; }
    free(b.p);
    g_wx = nw;
    return 0;
}

/* ====================================================================== */
/*  ধাপ ৩০ঘ: সেটিং (~/.config/weather.conf) আর প্যানেলের ছোট তথ্য           */
/* ====================================================================== */
static void conf_path(char *out, size_t n)
{
    const char *home = getenv("HOME");
    snprintf(out, n, "%s/.config/weather.conf", home && *home ? home : "/home");
}

static void save_conf(void)
{
    char path[256], dir[256];
    const char *home = getenv("HOME");
    FILE *f;
    if (!g_wx.ok) return;
    snprintf(dir, sizeof dir, "%s/.config", home && *home ? home : "/home");
    mkdir(dir, 0700);
    conf_path(path, sizeof path);
    f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "city=%s\ncountry=%s\nlat=%.4f\nlon=%.4f\nfahr=%d\n", g_wx.city, g_wx.country, g_wx.lat, g_wx.lon, g_fahr);
    fclose(f);
}

/* ফেরত 1 = শহর পাওয়া গেছে (g_wx-এর city/country/lat/lon ভরা, ok নয়) */
static int load_conf(void)
{
    char path[256], line[160];
    FILE *f;
    int have = 0;
    conf_path(path, sizeof path);
    f = fopen(path, "r");
    if (!f) return 0;
    while (fgets(line, sizeof line, f)) {
        size_t l = strlen(line);
        while (l && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
        if (!strncmp(line, "city=", 5)) { snprintf(g_wx.city, sizeof g_wx.city, "%s", line + 5); have |= 1; }
        else if (!strncmp(line, "country=", 8)) snprintf(g_wx.country, sizeof g_wx.country, "%s", line + 8);
        else if (!strncmp(line, "lat=", 4)) { g_wx.lat = atof(line + 4); have |= 2; }
        else if (!strncmp(line, "lon=", 4)) { g_wx.lon = atof(line + 4); have |= 4; }
        else if (!strncmp(line, "fahr=", 5)) g_fahr = atoi(line + 5) != 0;
    }
    fclose(f);
    return have == 7;
}

static long conf_mtime(void)
{
    char path[256];
    struct stat st;
    conf_path(path, sizeof path);
    return stat(path, &st) == 0 ? (long)st.st_mtime : 0;
}

static int conv_t(double c);

/* rozwm-এর applet ফাইল: icon=, text=, click= (একবারে বদলায় — আগে .tmp, তারপর rename) */
static void write_panel(const struct weather *w)
{
    static const char *const names[] = { "clear", "partly", "cloud", "fog", "rain", "snow", "storm" };
    FILE *f;
    int cat;
    if (!w->ok) return;
    mkdir(PANEL_DIR, 0777);
    f = fopen(PANEL_FILE ".tmp", "w");
    if (!f) return;
    cat = code_cat(w->code);
    if (cat == IC_CLEAR || cat == IC_PARTLY)
        fprintf(f, "icon=" ICON_DIR "/%s-%s.png\n", names[cat], w->is_day ? "day" : "night");
    else
        fprintf(f, "icon=" ICON_DIR "/%s.png\n", names[cat]);
    fprintf(f, "text=%d" DEG "%s\n", conv_t(w->temp), g_fahr ? "F" : "C");
    fprintf(f, "tip=%s: %s\n", w->city, code_text(w->code));
    fprintf(f, "click=weather\n");
    fclose(f);
    rename(PANEL_FILE ".tmp", PANEL_FILE);
    {   /* ধাপ ৩১গ: পরের বুটে সাথে সাথে দেখানোর জন্য একটা কপি */
        char cp[300];
        FILE *in, *out;
        const char *home = getenv("HOME");
        snprintf(cp, sizeof cp, "%s/.config/weather-panel.txt", home && *home ? home : "/home");
        if ((in = fopen(PANEL_FILE, "r")) != NULL) {
            if ((out = fopen(cp, "w")) != NULL) {
                char line[300];
                while (fgets(line, sizeof line, in)) fputs(line, out);
                fclose(out);
            }
            fclose(in);
        }
    }
}

/* ধাপ ৩১গ: pid-এর প্রোগ্রামের নাম name কিনা (rozos_proc_list: "pid ppid state cpu thr mem name") */
static int pid_is(int pid, const char *name)
{
    static char buf[16384];
    long n = rozos_proc_list(buf, sizeof(buf) - 1);
    char *line;
    if (n <= 0) return 1;                       /* জানা গেল না — kill(0)-এর ফলই মানা */
    buf[n] = '\0';
    for (line = strtok(buf, "\n"); line; line = strtok(NULL, "\n")) {
        int p = atoi(line);
        if (p == pid) return strstr(line, name) != NULL;
    }
    return 0;
}

/* পেছনের প্রোগ্রাম চলছে কিনা (pid ফাইল + kill 0) */
static int tray_running(void)
{
    FILE *f = fopen(PANEL_PID, "r");
    int pid = 0;
    if (!f) return 0;
    if (fscanf(f, "%d", &pid) != 1) pid = 0;
    fclose(f);
    /* ৩১গ: নিজের নম্বর নয়, আর সত্যিই weather (বুটে pid আবার ব্যবহার হয়) */
    return pid > 0 && pid != (int)getpid() && kill(pid, 0) == 0 && pid_is(pid, "weather");
}

/* জানালা থেকে: পেছনের প্রোগ্রাম না চললে চালু (প্যাকেজ বসানোর পরে প্রথমবার) */
static void start_tray(void)
{
    pid_t pid;
    if (tray_running() || access(SELF_BIN, X_OK) != 0) return;
    pid = fork();
    if (pid == 0) {
        setsid();
        execl(SELF_BIN, "weather", "--tray", (char *)NULL);
        _exit(127);
    }
}

/* `weather --tray`: জানালা ছাড়া — ১৫ মিনিট পরপর (ব্যর্থ হলে ১ মিনিট পরে) প্যানেলের তথ্য */
static int tray_main(void)
{
    FILE *f;
    long seen_conf = -1, next = 0, started = (long)time(NULL);
    int have_city;
    char err[200];
    if (tray_running()) return 0;                       /* আরেকটা চলছে */
    mkdir(PANEL_DIR, 0777);
    f = fopen(PANEL_PID, "w");
    if (f) { fprintf(f, "%d\n", (int)getpid()); fclose(f); }
    signal(SIGPIPE, SIG_IGN);
    {   /* ৩১গ: নেট আসার আগেই শেষ জানা আবহাওয়া (৬ ঘণ্টার কম পুরোনো হলে) */
        char cp[300];
        struct stat st;
        const char *home = getenv("HOME");
        snprintf(cp, sizeof cp, "%s/.config/weather-panel.txt", home && *home ? home : "/home");
        if (stat(cp, &st) == 0 && (long)time(NULL) - (long)st.st_mtime < 6 * 3600 && access(PANEL_FILE, F_OK) != 0) {
            FILE *in = fopen(cp, "r"), *out = in ? fopen(PANEL_FILE ".tmp", "w") : NULL;
            if (in && out) {
                char line[300];
                while (fgets(line, sizeof line, in)) fputs(line, out);
            }
            if (in) fclose(in);
            if (out) { fclose(out); rename(PANEL_FILE ".tmp", PANEL_FILE); }
        }
    }
    for (;;) {
        long now = (long)time(NULL), mt = conf_mtime();
        if (access(SELF_BIN, F_OK) != 0) {              /* প্যাকেজ মোছা হয়েছে */
            unlink(PANEL_FILE);
            unlink(PANEL_PID);
            return 0;
        }
        if (mt != seen_conf) { seen_conf = mt; next = 0; }   /* জানালায় শহর/একক বদলেছে */
        if (now >= next) {
            int ok;
            memset(&g_wx, 0, sizeof g_wx);
            have_city = load_conf();
            ok = have_city ? load_weather(NULL, err, sizeof err) == 0 : load_weather("Dhaka", err, sizeof err) == 0;
            if (ok) { write_panel(&g_wx); next = now + 15 * 60; }
            else next = now + (now - started < 180 ? 10 : 60);    /* ৩১গ: বুটের পরে নেট দেরিতে আসে */
        }
        sleep(5);
    }
}

/* ====================================================================== */
/*  রং, কার্ড, লেখা                                                         */
/* ====================================================================== */
static uint32_t shade(int r, int g, int b, int pct)
{
    return GFX_RGB(r * pct / 100, g * pct / 100, b * pct / 100);
}

static void sky_colors(const struct weather *w, uint32_t *top, uint32_t *bot)
{
    int cat, pct, tr, tg, tb, br, bg_, bb;
    if (!w->ok) {
        *top = GFX_RGB(40, 62, 100);
        *bot = GFX_RGB(80, 110, 150);
        return;
    }
    cat = code_cat(w->code);
    switch (cat) {
    case IC_CLEAR:  tr = 46;  tg = 120; tb = 200; br = 110; bg_ = 180; bb = 235; break;
    case IC_PARTLY: tr = 60;  tg = 110; tb = 170; br = 120; bg_ = 160; bb = 205; break;
    case IC_CLOUD:  tr = 90;  tg = 105; tb = 125; br = 140; bg_ = 150; bb = 165; break;
    case IC_FOG:    tr = 110; tg = 120; tb = 130; br = 160; bg_ = 165; bb = 170; break;
    case IC_RAIN:   tr = 45;  tg = 65;  tb = 95;  br = 85;  bg_ = 105; bb = 130; break;
    case IC_SNOW:   tr = 95;  tg = 120; tb = 150; br = 170; bg_ = 190; bb = 210; break;
    default:        tr = 30;  tg = 35;  tb = 60;  br = 65;  bg_ = 60;  bb = 95;  break;
    }
    pct = w->is_day ? 100 : 40;
    if (!w->is_day && cat == IC_CLEAR) { tr = 14; tg = 22; tb = 60; br = 40; bg_ = 58; bb = 110; pct = 100; }
    *top = shade(tr, tg, tb, pct);
    *bot = shade(br, bg_, bb, pct);
}

/* ধাপ ৩৩গ: হালকা থিম — আকাশ ফিকে, লেখা গাঢ়, কার্ড সাদা কাচ */
static int light_theme(void)
{
    const struct ui_theme *T = ui_theme_get();
    return GFX_R(T->window_bg) + GFX_G(T->window_bg) + GFX_B(T->window_bg) > 3 * 150;
}

static uint32_t lighten(uint32_t c, int pct)
{
    return GFX_RGB(GFX_R(c) + (255 - GFX_R(c)) * pct / 100, GFX_G(c) + (255 - GFX_G(c)) * pct / 100,
                   GFX_B(c) + (255 - GFX_B(c)) * pct / 100);
}

static void card(gfx_surface *s, int x, int y, int w, int h)
{
    if (light_theme()) {
        gfx_fill_rect_alpha(s, x, y, w, h, GFX_RGBA(255, 255, 255, 150));
        gfx_fill_rect_alpha(s, x, y, w, 1, GFX_RGBA(255, 255, 255, 220));
        gfx_fill_rect_alpha(s, x, y + h - 1, w, 1, GFX_RGBA(0, 0, 0, 30));
        gfx_fill_rect_alpha(s, x, y, 1, h, GFX_RGBA(0, 0, 0, 18));
        gfx_fill_rect_alpha(s, x + w - 1, y, 1, h, GFX_RGBA(0, 0, 0, 18));
        return;
    }
    /* হালকা কাচের (frosted glass) মতো: স্বচ্ছ ছায়া + ওপরে আলোর ঝিলিক + সরু উজ্জ্বল ধার */
    gfx_fill_rect_alpha(s, x, y, w, h, GFX_RGBA(0, 0, 0, 34));
    gfx_fill_rect_alpha(s, x, y, w, h / 2, GFX_RGBA(255, 255, 255, 16));
    gfx_fill_rect_alpha(s, x, y, w, 1, GFX_RGBA(255, 255, 255, 90));
    gfx_fill_rect_alpha(s, x, y + h - 1, w, 1, GFX_RGBA(255, 255, 255, 35));
    gfx_fill_rect_alpha(s, x, y, 1, h, GFX_RGBA(255, 255, 255, 50));
    gfx_fill_rect_alpha(s, x + w - 1, y, 1, h, GFX_RGBA(255, 255, 255, 35));
}

static int text_w(gfx_font *f, const char *t) { return gfx_text_width(f, t); }

static void text_at(gfx_surface *s, gfx_font *f, int x, int y, const char *t, uint32_t c)
{
    gfx_text(s, f, x, y, t, c);
}

static void text_c(gfx_surface *s, gfx_font *f, int cx, int y, const char *t, uint32_t c)
{
    gfx_text(s, f, cx - text_w(f, t) / 2, y, t, c);
}

static int conv_t(double c)
{
    double v = g_fahr ? c * 9.0 / 5.0 + 32.0 : c;
    return (int)lround(v);
}

static void fmt_hour12(int hh, char *out, size_t size)
{
    int h12 = hh % 12;
    if (h12 == 0) h12 = 12;
    snprintf(out, size, "%d %s", h12, hh < 12 ? "AM" : "PM");
}

/* ====================================================================== */
/*  আইকন আঁকা                                                              */
/* ====================================================================== */
static void draw_cloud(gfx_surface *s, int cx, int cy, int sz, uint32_t col)
{
    gfx_fill_circle(s, cx - sz * 22 / 100, cy + sz * 4 / 100, sz * 17 / 100, col);
    gfx_fill_circle(s, cx - sz * 2 / 100, cy - sz * 10 / 100, sz * 24 / 100, col);
    gfx_fill_circle(s, cx + sz * 22 / 100, cy + sz * 3 / 100, sz * 18 / 100, col);
    gfx_fill_round_rect(s, cx - sz * 40 / 100, cy + sz * 3 / 100, sz * 80 / 100, sz * 22 / 100,
                        sz * 11 / 100, col);
}

static void draw_sun(gfx_surface *s, int cx, int cy, int r, uint32_t col)
{
    int k, th = r / 6 < 2 ? 2 : r / 6;
    gfx_fill_circle(s, cx, cy, r, col);
    for (k = 0; k < 8; k++) {
        double a = k * PI_ / 4.0;
        int x0 = cx + (int)(cos(a) * r * 1.35), y0 = cy + (int)(sin(a) * r * 1.35);
        int x1 = cx + (int)(cos(a) * r * 1.8),  y1 = cy + (int)(sin(a) * r * 1.8);
        gfx_thick_line(s, x0, y0, x1, y1, th, col);
    }
}

static void draw_moon(gfx_surface *s, int cx, int cy, int r)
{
    uint32_t m = GFX_RGB(238, 238, 214), c = GFX_RGB(205, 205, 178);
    gfx_fill_circle(s, cx, cy, r, m);
    gfx_fill_circle(s, cx - r * 35 / 100, cy - r * 25 / 100, r * 16 / 100 + 1, c);
    gfx_fill_circle(s, cx + r * 30 / 100, cy + r * 10 / 100, r * 22 / 100 + 1, c);
    gfx_fill_circle(s, cx - r * 10 / 100, cy + r * 45 / 100, r * 12 / 100 + 1, c);
}

static void draw_weather_icon(gfx_surface *s, int cx, int cy, int sz, int cat, int day)
{
    uint32_t white = GFX_RGB(240, 244, 250), grey = GFX_RGB(176, 186, 202), dark = GFX_RGB(118, 124, 146);
    uint32_t sun = GFX_RGB(255, 205, 60), blue = GFX_RGB(100, 175, 255);
    int th = sz / 20 < 2 ? 2 : sz / 20, k;

    switch (cat) {
    case IC_CLEAR:
        if (day) draw_sun(s, cx, cy, sz * 27 / 100, sun);
        else draw_moon(s, cx, cy, sz * 32 / 100);
        break;
    case IC_PARTLY:
        if (day) draw_sun(s, cx - sz * 14 / 100, cy - sz * 14 / 100, sz * 19 / 100, sun);
        else draw_moon(s, cx - sz * 14 / 100, cy - sz * 14 / 100, sz * 22 / 100);
        draw_cloud(s, cx + sz * 4 / 100, cy + sz * 10 / 100, sz * 90 / 100, white);
        break;
    case IC_CLOUD:
        draw_cloud(s, cx - sz * 10 / 100, cy - sz * 8 / 100, sz * 60 / 100, grey);
        draw_cloud(s, cx + sz * 4 / 100, cy + sz * 6 / 100, sz * 90 / 100, white);
        break;
    case IC_FOG:
        draw_cloud(s, cx, cy - sz * 12 / 100, sz * 85 / 100, grey);
        for (k = 0; k < 3; k++)
            gfx_thick_line(s, cx - sz * 34 / 100 + k * sz * 4 / 100, cy + sz * (22 + k * 11) / 100,
                           cx + sz * 34 / 100 - k * sz * 4 / 100, cy + sz * (22 + k * 11) / 100, th, grey);
        break;
    case IC_RAIN:
        draw_cloud(s, cx, cy - sz * 12 / 100, sz * 90 / 100, grey);
        for (k = 0; k < 3; k++) {
            int x0 = cx + (k - 1) * sz * 22 / 100, y0 = cy + sz * 22 / 100;
            gfx_thick_line(s, x0, y0, x0 - sz * 6 / 100, y0 + sz * 18 / 100, th, blue);
        }
        break;
    case IC_SNOW:
        draw_cloud(s, cx, cy - sz * 12 / 100, sz * 90 / 100, grey);
        for (k = 0; k < 3; k++) {
            int x0 = cx + (k - 1) * sz * 22 / 100;
            gfx_fill_circle(s, x0, cy + sz * 26 / 100, th, GFX_WHITE);
            gfx_fill_circle(s, x0 + sz * 8 / 100, cy + sz * 42 / 100, th, GFX_WHITE);
        }
        break;
    default:   /* IC_STORM */
        draw_cloud(s, cx, cy - sz * 14 / 100, sz * 90 / 100, dark);
        gfx_fill_triangle(s, cx + sz * 8 / 100, cy + sz * 12 / 100,
                          cx - sz * 8 / 100, cy + sz * 34 / 100,
                          cx + sz * 4 / 100, cy + sz * 34 / 100, sun);
        gfx_fill_triangle(s, cx + sz * 12 / 100, cy + sz * 26 / 100,
                          cx - sz * 4 / 100, cy + sz * 52 / 100,
                          cx + sz * 0 / 100, cy + sz * 30 / 100, sun);
        break;
    }
}

/* ====================================================================== */
/*  মেনু                                                                   */
/* ====================================================================== */
enum { M_REFRESH = 1, M_QUIT, M_C, M_F, M_ABOUT };

static const struct ui_menuitem file_items[] = {
    { "Refresh", "F5", M_REFRESH }, { "-", NULL, 0 }, { "Exit", "Ctrl+Q", M_QUIT }
};
static const struct ui_menuitem view_items[] = {
    { "Celsius (\xc2\xb0" "C)", NULL, M_C }, { "Fahrenheit (\xc2\xb0" "F)", NULL, M_F }
};
static const struct ui_menuitem help_items[] = { { "About", "F1", M_ABOUT } };
static const struct ui_menu menus[] = {
    { "File", file_items, 3 }, { "View", view_items, 2 }, { "Help", help_items, 1 }
};

static void show_about(void)
{
    ui_msgbox("About rozWeather",
        "rozWeather 1.2 (rozOS edition)\n\n"
        "A Windows 11 style weather app for rozOS.\n"
        "Drawn with librozgfx + librozui, data over HTTPS (librozhttp).\n\n"
        "Weather data: Open-Meteo.com (free, no API key).\n"
        "The temperature also shows in the top panel; click it to open this window.\n\n"
        "F5 refresh   |   Enter search   |   Ctrl+Q exit",
        UI_MB_OK | UI_MB_INFO);
}

/* ====================================================================== */
/*  main                                                                  */
/* ====================================================================== */
int main(int argc, char **argv)
{
    ui_ctx ui;
    ui_ctx *u = &ui;
    uint32_t white = GFX_WHITE, dim = GFX_RGB(226, 233, 245);
    int i, nown = 0, focus_once = 1;

    if (argc > 1 && !strcmp(argv[1], "--tray")) return tray_main();   /* ধাপ ৩০ঘ */
    if (argc > 1) {
        fprintf(stderr, "usage: weather          the window\n"
                        "       weather --tray   (started by the desktop) the temperature in the top panel\n");
        return 2;
    }
    if (gfx_init_window(APP_NAME, WIN_W, WIN_H) < 0) {
        fprintf(stderr, "weather: needs the rozOS desktop\n");
        return 1;
    }
    ui_init(u);
    u->tick_ms = 30000;                      /* ঘটনা না এলেও ৩০ সেকেন্ডে একবার ফ্রেম (auto-refresh) */

    g_font  = gfx_font_system(0, 15); if (g_font)  g_own[nown++] = g_font;
    g_small = gfx_font_system(0, 13); if (g_small) g_own[nown++] = g_small;
    g_mid   = gfx_font_system(0, 22); if (g_mid)   g_own[nown++] = g_mid;
    g_big   = gfx_font_system(0, 72); if (g_big)   g_own[nown++] = g_big;
    if (!g_mid) g_mid = gfx_font_default();
    if (!g_big) g_big = gfx_font_default();

    g_pending = 1;                           /* শুরুতেই ডিফল্ট শহরের আবহাওয়া */
    if (load_conf()) {                       /* ধাপ ৩০ঘ: শেষ শহর — স্থানাঙ্ক দিয়েই রিফ্রেশ */
        snprintf(g_input, sizeof g_input, "%s", g_wx.city);
        g_pending = 2;
    }
    start_tray();                            /* ধাপ ৩০ঘ: প্যানেলের তাপমাত্রা */

    while (ui_run(u)) {
        gfx_surface *s = u->s;
        int W = u->w, H = u->h, oy = UI_MENUBAR_H;
        int m = 16, act, hx, hy, hw, hh = 160;
        int tbw = 210;
        uint32_t top, bot;
        char buf[160], buf2[80];
        const struct weather *wx = &g_wx;

        sky_colors(wx, &top, &bot);
        if (light_theme()) {                     /* ধাপ ৩৩গ */
            top = lighten(top, 62); bot = lighten(bot, 72);
            white = ui_theme_get()->text; dim = ui_theme_get()->text_dim;
        } else {
            white = GFX_WHITE; dim = GFX_RGB(226, 233, 245);
        }
        gfx_gradient_v(s, 0, 0, W, H, top, bot);
        act = ui_menubar(u, 0, 0, W, menus, 3);

        /* ---------- ওপরের সারি: খোঁজা ---------- */
        if (focus_once) { ui_focus_next(u); focus_once = 0; }      /* ধাপ ৩০ঘ: সরাসরি টাইপ */
        if (ui_do_textbox(u, m, oy + 10, tbw, g_input, sizeof g_input) == 2 && !g_pending)
            g_pending = 1;
        if (ui_do_button(u, m + tbw + 8, oy + 8, 72, 28, "Search") && !g_pending) g_pending = 1;
        if (ui_do_button(u, m + tbw + 88, oy + 8, 76, 28, "Refresh") && !g_pending && wx->ok) g_pending = 2;
        if (ui_do_button(u, m + tbw + 172, oy + 8, 72, 28, DEG "C / " DEG "F")) {
            g_fahr = !g_fahr;
            save_conf();                     /* ধাপ ৩০ঘ: মনে রাখা, প্যানেলও */
            write_panel(&g_wx);
        }

        if (act == M_REFRESH && wx->ok && !g_pending) g_pending = 2;
        else if (act == M_QUIT || u->key == 17) ui_quit(u);        /* Ctrl+Q */
        else if (act == M_C) { g_fahr = 0; save_conf(); write_panel(&g_wx); }
        else if (act == M_F) { g_fahr = 1; save_conf(); write_panel(&g_wx); }
        else if (act == M_ABOUT) show_about();

        /* ১৫ মিনিট পর নিজে রিফ্রেশ */
        if (wx->ok && !g_pending && g_last_fetch && u->now - g_last_fetch > 15L * 60 * 1000)
            g_pending = 2;

        hx = m;
        hy = oy + 46;
        hw = W - 2 * m;

        if (!wx->ok) {
            card(s, m, hy, hw, 160);
            text_c(s, g_mid, W / 2, hy + 50, "No weather yet", white);
            text_c(s, g_font, W / 2, hy + 94,
                   g_pending ? "Fetching weather..." : "Type a city above and press Search.", dim);
        } else {
            int cat = code_cat(wx->code), hh_i = 0, mm_i = 0, cw, k;
            const struct day *today = wx->nd > 0 ? &wx->d[0] : NULL;
            char tbuf[16];
            int yt = hy + hh + 8, th = 60;          /* বিস্তারিত সারি */
            int yh = yt + th + 8, hh2 = 120;        /* ঘণ্টাওয়ারি */
            int yd = yh + hh2 + 8, hd = 130;        /* ৭ দিন */

            /* ---------- প্রধান কার্ড ---------- */
            card(s, hx, hy, hw, hh);
            text_at(s, g_mid, hx + 16, hy + 8, wx->city, white);
            if (strlen(wx->time) >= 16) sscanf(wx->time + 11, "%d:%d", &hh_i, &mm_i);
            snprintf(buf, sizeof buf, "%s%sLocal time %d:%02d %s",
                     wx->country, wx->country[0] ? "  \xe2\x80\xa2  " : "",
                     hh_i % 12 == 0 ? 12 : hh_i % 12, mm_i, hh_i < 12 ? "AM" : "PM");
            text_at(s, g_font, hx + 16, hy + 38, buf, dim);

            draw_weather_icon(s, hx + 66, hy + 106, 92, cat, wx->is_day);

            snprintf(buf, sizeof buf, "%d", conv_t(wx->temp));
            text_at(s, g_big, hx + 128, hy + 56, buf, white);
            text_at(s, g_mid, hx + 128 + text_w(g_big, buf) + 4, hy + 62, g_fahr ? DEG "F" : DEG "C", white);

            text_at(s, g_mid, hx + 340, hy + 68, code_text(wx->code), white);
            if (today)
                snprintf(buf, sizeof buf, "High %d" DEG "    Low %d" DEG, conv_t(today->hi), conv_t(today->lo));
            else
                buf[0] = '\0';
            text_at(s, g_font, hx + 342, hy + 100, buf, dim);
            snprintf(buf, sizeof buf, "Feels like %d" DEG, conv_t(wx->feels));
            text_at(s, g_font, hx + 342, hy + 122, buf, dim);

            /* ---------- বিস্তারিত সারি ---------- */
            card(s, m, yt, hw, th);
            {
                static const char *labels[4] = { "Feels like", "Humidity", "Wind", "Pressure" };
                int tw4 = hw / 4;
                for (k = 0; k < 4; k++) {
                    int tx = m + k * tw4 + 12;
                    switch (k) {
                    case 0: snprintf(buf, sizeof buf, "%d" DEG, conv_t(wx->feels)); break;
                    case 1: snprintf(buf, sizeof buf, "%d%%", (int)lround(wx->hum)); break;
                    case 2:
                        if (g_fahr) snprintf(buf, sizeof buf, "%d mph", (int)lround(wx->wind * 0.621371));
                        else snprintf(buf, sizeof buf, "%d km/h", (int)lround(wx->wind));
                        break;
                    default: snprintf(buf, sizeof buf, "%d hPa", (int)lround(wx->press)); break;
                    }
                    text_at(s, g_small, tx, yt + 7, labels[k], dim);
                    text_at(s, g_mid, tx, yt + 24, buf, white);
                    if (k > 0) gfx_fill_rect_alpha(s, m + k * tw4, yt + 10, 1, th - 20, GFX_RGBA(255, 255, 255, 50));
                }
            }

            /* ---------- ঘণ্টাওয়ারি ---------- */
            card(s, m, yh, hw, hh2);
            text_at(s, g_font, m + 12, yh + 7, "Hourly forecast", white);
            cw = (hw - 24) / MAX_HOURS;
            for (k = 0; k < wx->nh; k++) {
                const struct hour *h = &wx->h[k];
                int cx = m + 12 + k * cw + cw / 2;
                if (h->is_now)
                    gfx_fill_rect_alpha(s, cx - cw / 2 + 1, yh + 30, cw - 2, hh2 - 36, GFX_RGBA(255, 255, 255, 36));
                if (h->is_now) snprintf(tbuf, sizeof tbuf, "Now");
                else fmt_hour12(h->hh, tbuf, sizeof tbuf);
                text_c(s, g_small, cx, yh + 34, tbuf, dim);
                draw_weather_icon(s, cx, yh + 68, 36, code_cat(h->code), h->hh >= 6 && h->hh < 19);
                snprintf(buf2, sizeof buf2, "%d" DEG, conv_t(h->t));
                text_c(s, g_font, cx, yh + 92, buf2, white);
            }

            /* ---------- ৭ দিনের ---------- */
            card(s, m, yd, hw, hd);
            text_at(s, g_font, m + 12, yd + 6, "7-day forecast", white);
            cw = (hw - 24) / MAX_DAYS;
            for (k = 0; k < wx->nd; k++) {
                const struct day *d = &wx->d[k];
                int cx = m + 12 + k * cw + cw / 2;
                if (k == 0) snprintf(buf2, sizeof buf2, "Today");
                else if (k == 1) snprintf(buf2, sizeof buf2, "Tmrw");
                else snprintf(buf2, sizeof buf2, "%s", DAY_NAMES[d->wday % 7]);
                if (k == 0)
                    gfx_fill_rect_alpha(s, cx - cw / 2 + 1, yd + 26, cw - 2, hd - 30, GFX_RGBA(255, 255, 255, 36));
                text_c(s, g_font, cx, yd + 28, buf2, white);
                snprintf(buf2, sizeof buf2, "%s %d", MON_NAMES[d->mon % 12], d->mday);
                text_c(s, g_small, cx, yd + 46, buf2, dim);
                draw_weather_icon(s, cx, yd + 78, 34, code_cat(d->code), 1);
                snprintf(buf2, sizeof buf2, "%d" DEG "/%d" DEG, conv_t(d->hi), conv_t(d->lo));
                text_c(s, g_small, cx, yd + 96, buf2, white);
                snprintf(buf2, sizeof buf2, "%d%%", (int)lround(d->pop));
                text_c(s, g_small, cx, yd + 111, buf2, GFX_RGB(170, 215, 255));
            }
        }

        /* ---------- নিচের অবস্থা-রেখা ---------- */
        if (g_pending) snprintf(buf, sizeof buf, "Fetching weather...");
        else snprintf(buf, sizeof buf, "%s", g_status);
        text_at(s, g_small, m, H - 20, buf, g_status_err && !g_pending ? (light_theme() ? GFX_RGB(180, 40, 30) : GFX_RGB(255, 200, 180)) : dim);
        snprintf(buf, sizeof buf, "Open-Meteo.com");
        text_at(s, g_small, W - m - text_w(g_small, buf), H - 20, buf, dim);

        /* ---------- নেটওয়ার্ক কাজ (ছবি আগে পর্দায় দেখিয়ে) ---------- */
        if (g_pending) {
            char err[200] = "";
            int mode = g_pending;
            gfx_present();
            if (load_weather(mode == 1 ? g_input : NULL, err, sizeof err) == 0) {
                snprintf(g_status, sizeof g_status, "Updated  \xe2\x80\xa2  %s, %s", g_wx.city, g_wx.country);
                g_status_err = 0;
                save_conf();                 /* ধাপ ৩০ঘ: শেষ শহর মনে রাখা + প্যানেল সাথে সাথে */
                write_panel(&g_wx);
            } else {
                snprintf(g_status, sizeof g_status, "%s", err);
                g_status_err = 1;
            }
            g_pending = 0;
            g_last_fetch = u->now ? u->now : 1;
            ui_redraw(u);
        }
    }

    for (i = 0; i < nown; i++) gfx_font_free(g_own[i]);
    gfx_quit();
    return 0;
}
