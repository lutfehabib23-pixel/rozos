/*
 * rozrec — শব্দ রেকর্ডার (ধাপ ৩৩ছ)
 *
 * মাইক (বা line in) থেকে /dev/dsp পড়ে WAV ফাইলে লেখে: ~/Recordings/Recording YYYY-MM-DD HH-MM-SS.wav
 * বড় লাল বোতাম = শুরু, চৌকো = থামা (তখনই সেভ)। চলার সময় মাত্রার দাগ (বাম/ডান), সময় আর মাপ।
 * মাইকের জোর (/dev/mixer MIC)। নিচে আগের রেকর্ডগুলোর তালিকা: ডাবল-ক্লিক = শোনা (rozmusic
 * থাকলে সেটা, নইলে play), Delete = মোছা, Rename। কী: Space/R = শুরু/থামা, Q/Esc = বন্ধ।
 * whisper ধাপ খ: "Transcribe" — বাছাই করা রেকর্ড rozvoice-এ (whisper প্যাকেজ থাকলে) লেখায় বদলানো।
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <sys/soundcard.h>
#include <rozgfx.h>
#include <rozui.h>
#include <rozhome.h>                         /* ধাপ ৪২ত: নিজের home আর সেটিং */

#define DIRP "Recordings"                        /* ধাপ ৪২ত: নিজের home-এ */
#define MAXR 500

static int rec_rate = 48000, rec_ch = 2;
static volatile int recording, rec_stop, rec_err;
static volatile uint32_t rec_bytes;
static volatile int lvl_l, lvl_r;                  /* ০–৩২৭৬৭, সর্বশেষ টুকরোর চূড়া */
static char rec_path[300], last_msg[300];
static pthread_t rth;

static char *names[MAXR];
static int nnames, sel = -1, top;

static void put32(unsigned char *p, uint32_t v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24); }
static void put16(unsigned char *p, uint16_t v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }

static void wav_header(FILE *f, uint32_t data)
{
    unsigned char h[44];
    memcpy(h, "RIFF", 4); put32(h + 4, 36 + data); memcpy(h + 8, "WAVEfmt ", 8);
    put32(h + 16, 16); put16(h + 20, 1); put16(h + 22, (uint16_t)rec_ch); put32(h + 24, (uint32_t)rec_rate);
    put32(h + 28, (uint32_t)(rec_rate * rec_ch * 2)); put16(h + 32, (uint16_t)(rec_ch * 2)); put16(h + 34, 16);
    memcpy(h + 36, "data", 4); put32(h + 40, data);
    fseek(f, 0, SEEK_SET);
    fwrite(h, 1, 44, f);
}

static int cmp_desc(const void *a, const void *b) { return strcmp(*(char *const *)b, *(char *const *)a); }

static void load_list(void)
{
    DIR *d = opendir(roz_home(DIRP));
    struct dirent *e;
    int i;
    for (i = 0; i < nnames; i++) free(names[i]);
    nnames = 0;
    if (!d) return;
    while ((e = readdir(d)) != NULL && nnames < MAXR) {
        size_t l = strlen(e->d_name);
        if (l > 4 && !strcmp(e->d_name + l - 4, ".wav")) names[nnames++] = strdup(e->d_name);
    }
    closedir(d);
    qsort(names, (size_t)nnames, sizeof(names[0]), cmp_desc);         /* নতুনটা ওপরে */
    if (sel >= nnames) sel = nnames - 1;
}

static void *rec_thread(void *arg)
{
    int fd = open("/dev/dsp", O_RDONLY), fmt = AFMT_S16_LE;
    FILE *f;
    (void)arg;
    if (fd < 0) { rec_err = 1; recording = 0; return NULL; }
    ioctl(fd, SNDCTL_DSP_SETFMT, &fmt);
    ioctl(fd, SNDCTL_DSP_CHANNELS, &rec_ch);
    ioctl(fd, SNDCTL_DSP_SPEED, &rec_rate);
    f = fopen(rec_path, "wb");
    if (!f) { close(fd); rec_err = 2; recording = 0; return NULL; }
    wav_header(f, 0);
    rec_bytes = 0;
    while (!rec_stop) {
        unsigned char buf[4096];
        ssize_t n = read(fd, buf, sizeof buf), j;
        int pl = 0, pr = 0;
        if (n <= 0) { rec_err = n == 0 ? 3 : 4; break; }
        fwrite(buf, 1, (size_t)n, f);
        rec_bytes += (uint32_t)n;
        for (j = 0; j + 3 < n; j += rec_ch == 2 ? 4 : 2) {
            int l = (int16_t)(buf[j] | buf[j + 1] << 8), r = rec_ch == 2 ? (int16_t)(buf[j + 2] | buf[j + 3] << 8) : l;
            if (l < 0) l = -l;
            if (r < 0) r = -r;
            if (l > pl) pl = l;
            if (r > pr) pr = r;
        }
        lvl_l = pl; lvl_r = pr;
    }
    wav_header(f, rec_bytes);
    fclose(f);
    ioctl(fd, SNDCTL_DSP_RESET, 0);
    close(fd);
    lvl_l = lvl_r = 0;
    recording = 0;
    return NULL;
}

static void start_rec(void)
{
    time_t t = time(NULL);
    struct tm *tm = localtime(&t);
    snprintf(rec_path, sizeof rec_path, "%s/Recording %04d-%02d-%02d %02d-%02d-%02d.wav", roz_home_dir(DIRP), tm->tm_year + 1900,
             tm->tm_mon + 1, tm->tm_mday, tm->tm_hour, tm->tm_min, tm->tm_sec);
    rec_stop = 0; rec_err = 0; rec_bytes = 0;
    recording = 1;
    if (pthread_create(&rth, NULL, rec_thread, NULL) != 0) { recording = 0; rec_err = 5; }
    last_msg[0] = 0;
}

static void stop_rec(void)
{
    rec_stop = 1;
    pthread_join(rth, NULL);
    snprintf(last_msg, sizeof last_msg, "Saved: %s", strrchr(rec_path, '/') + 1);
    load_list();
    sel = 0;
}

static void play_file(const char *path)
{
    pid_t p = fork();
    if (p == 0) {
        if (access("/usr/bin/rozmusic", X_OK) == 0) execl("/usr/bin/rozmusic", "rozmusic", path, (char *)NULL);
        execl("/bin/play", "play", path, (char *)NULL);
        _exit(127);
    }
}

static int mic_get(void)
{
    int m = open("/dev/mixer", O_RDONLY), v = -1, x;
    if (m >= 0) { if (ioctl(m, MIXER_READ(SOUND_MIXER_MIC), &x) == 0) v = x & 0xFF; close(m); }
    return v;
}

static void mic_set(int v)
{
    int m = open("/dev/mixer", O_RDWR), x = v | (v << 8);
    if (m >= 0) { ioctl(m, MIXER_WRITE(SOUND_MIXER_MIC), &x); close(m); }
}

static void meter(gfx_surface *s, int x, int y, int w, int h, int v, const struct ui_theme *T)
{
    int fill = (int)((long)v * w / 32767), i;
    gfx_fill_round_rect(s, x, y, w, h, h / 2, T->field);
    gfx_round_rect(s, x, y, w, h, h / 2, T->line);
    for (i = 0; i < fill; i += 4) {                     /* সবুজ → হলুদ → লাল */
        uint32_t c = i < w * 6 / 10 ? GFX_RGB(60, 180, 90) : i < w * 85 / 100 ? GFX_RGB(230, 190, 40) : GFX_RGB(220, 60, 50);
        gfx_fill_rect(s, x + 2 + i, y + 2, 3, h - 4, c);
    }
}

int main(int argc, char **argv)
{
    ui_ctx U, *u = &U;
    int mic, can = access("/dev/dsp", R_OK) == 0;
    (void)argc; (void)argv;
    if (gfx_init_window("Sound recorder", 560, 420) < 0) { fprintf(stderr, "rozrec: needs the desktop (or use: rec FILE.wav)\n"); return 1; }
    ui_init(u);
    load_list();
    mic = mic_get();
    while (ui_run(u)) {
        const struct ui_theme *T = ui_theme_get();
        gfx_surface *s = u->s;
        int W = u->w, H = u->h, k = u->key, cx = 70, cy = 78, r = 40;
        char line[200];
        double secs = (double)rec_bytes / (rec_rate * rec_ch * 2);
        int toggle = 0;

        gfx_clear(s, T->window_bg);
        /* বড় বোতাম */
        {
            int hov = ui_hover(u, cx - r, cy - r, 2 * r, 2 * r);
            gfx_fill_circle(s, cx, cy, r, hov ? T->accent : T->face);
            gfx_circle(s, cx, cy, r, T->line);
            if (recording) gfx_fill_rect(s, cx - 13, cy - 13, 26, 26, GFX_RGB(220, 50, 45));
            else gfx_fill_circle(s, cx, cy, 16, GFX_RGB(220, 50, 45));
            if (ui_clicked(u, cx - r, cy - r, 2 * r, 2 * r)) toggle = 1;
        }
        if (k == ' ' || k == 'r' || k == 'R') { toggle = 1; u->key = 0; }
        if (toggle && can) {
            if (recording) stop_rec(); else start_rec();
        }
        /* সময় আর অবস্থা */
        snprintf(line, sizeof line, "%02d:%02d.%d", (int)secs / 60, (int)secs % 60, (int)(secs * 10) % 10);
        gfx_text(s, gfx_font_mono(), 140, 42, line, recording ? GFX_RGB(220, 50, 45) : T->text);
        if (!can) gfx_text(s, NULL, 140, 70, "No sound card - cannot record (help sound)", GFX_RGB(200, 60, 50));
        else if (rec_err == 3) gfx_text(s, NULL, 140, 70, "This card has no microphone input", GFX_RGB(200, 60, 50));
        else if (rec_err == 4) gfx_text(s, NULL, 140, 70, "The card sends no sound - plug in a microphone?", GFX_RGB(200, 60, 50));
        else if (rec_err) gfx_text(s, NULL, 140, 70, "Could not start recording", GFX_RGB(200, 60, 50));
        else if (recording) {
            snprintf(line, sizeof line, "Recording...  %d Hz, %s, %u KB", rec_rate, rec_ch == 2 ? "stereo" : "mono", rec_bytes / 1024);
            gfx_text(s, NULL, 140, 70, line, T->text_dim);
        } else gfx_text(s, NULL, 140, 70, last_msg[0] ? last_msg : "Press the red button (or Space) to record", T->text_dim);
        /* মাত্রা */
        gfx_text(s, NULL, 140, 96, "L", T->text_dim);
        meter(s, 156, 98, W - 176, 12, recording ? lvl_l : 0, T);
        gfx_text(s, NULL, 140, 114, "R", T->text_dim);
        meter(s, 156, 116, W - 176, 12, recording ? lvl_r : 0, T);
        /* মাইকের জোর */
        if (mic >= 0) {
            int om = mic;
            gfx_text(s, NULL, 20, 146, "Microphone level", T->text_dim);
            if (ui_do_slider(u, 160, 144, W - 230, &mic, 0, 100) && mic != om) mic_set(mic);
            snprintf(line, sizeof line, "%d%%", mic <= 50 ? mic * 2 : 100 + (mic - 50) * 6);   /* ৩৬স: ১০০ = ৪× */
            gfx_text(s, NULL, W - 60, 146, line, T->text_dim);
        }
        /* আগের রেকর্ড */
        snprintf(line, sizeof line, "Recordings (%s)", roz_home(DIRP));
        gfx_text(s, NULL, 20, 176, line, T->text);
        {
            int lh = H - 196 - 48, rr;
            rr = ui_do_list(u, 20, 196, W - 40, lh, (const char *const *)names, nnames, &sel, &top);
            if (rr == 2 && sel >= 0) {
                char p[400];
                snprintf(p, sizeof p, "%s/%s", roz_home(DIRP), names[sel]);
                play_file(p);
            }
        }
        {
            int by = H - 40, has = sel >= 0 && sel < nnames && !recording;
            char p[400];
            if (has) snprintf(p, sizeof p, "%s/%s", roz_home(DIRP), names[sel]);
            if (ui_do_button(u, 20, by, 80, 28, "Play") && has) play_file(p);
            if (ui_do_button(u, 108, by, 90, 28, "Rename") && has) {
                char nn[200];
                snprintf(nn, sizeof nn, "%s", names[sel]);
                if (ui_inputbox("Rename", "New name:", nn, sizeof nn) && nn[0] && !strchr(nn, '/')) {
                    char np[400];
                    size_t l = strlen(nn);
                    snprintf(np, sizeof np, "%s/%s%s", roz_home(DIRP), nn, l > 4 && !strcmp(nn + l - 4, ".wav") ? "" : ".wav");
                    if (rename(p, np) == 0) load_list();
                }
            }
            if ((ui_do_button(u, 206, by, 80, 28, "Delete") || k == GFX_KEY_DELETE) && has) {
                char m[300];
                snprintf(m, sizeof m, "Delete \"%s\"?", names[sel]);
                if (ui_msgbox("Sound recorder", m, UI_MB_YESNO | UI_MB_QUESTION) == UI_YES && unlink(p) == 0) load_list();
            }
            if (ui_do_button(u, 294, by, 100, 28, "Transcribe") && has) {   /* whisper ধাপ খ */
                if (access("/usr/bin/rozvoice", X_OK) == 0) {
                    pid_t pid = fork();
                    if (pid == 0) { execl("/usr/bin/rozvoice", "rozvoice", p, (char *)NULL); _exit(127); }
                } else {
                    ui_msgbox("Sound recorder", "Speech to text needs the whisper package:\n"
                              "rozpkg install whisper whisper-model-turbo", UI_MB_OK | UI_MB_INFO);
                }
            }
            if (ui_do_button(u, W - 120, by, 100, 28, "Open folder")) {
                pid_t pid;
                const char *dir = roz_home_dir(DIRP);
                pid = fork();
                if (pid == 0) { execl("/bin/files", "files", dir, (char *)NULL); _exit(127); }
            }
        }
        if ((k == 'q' || k == 'Q' || k == 27) && !recording) ui_quit(u);
        while (waitpid(-1, NULL, WNOHANG) > 0) { }
        u->tick_ms = recording ? 100 : 500;
    }
    if (recording) stop_rec();
    gfx_quit();
    return 0;
}
