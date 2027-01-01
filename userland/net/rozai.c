/* rozOS — rozai: নিজের পিসিতে AI — মডেল নামানো, বাছাই, টার্মিনালে কথা (ধাপ ৩৭খ)
 *
 *   rozai                       টার্মিনালে কথা বলা (/new = নতুন কথোপকথন, /quit)
 *   rozai "QUESTION"            এক প্রশ্ন, উত্তর লিখে শেষ     (echo text | rozai -  = stdin থেকে)
 *   rozai models                তালিকা: কোনগুলো নামানো, কোনটা চলছে
 *   rozai pull NAME             মডেল নামানো (gemma3-4b ...), বা  rozai pull URL / hf:REPO/FILE.gguf
 *   rozai use NAME|FILE         কোন মডেল (~/.config/rozai.conf-এ থাকে; ইঞ্জিন সাথে সাথে বদলায়)
 *   rozai rm NAME               নামানো মডেল মোছা
 *   rozai info | stop | embed "TEXT"
 *
 * ইঞ্জিন (rozaid, llama.cpp) আলাদা প্যাকেজে: rozpkg install llama। মডেল root নামালে সবার জন্য
 * /var/lib/rozai/models-এ, অন্য ইউজার নামালে তার ~/.local/share/rozai/models-এ (ধাপ ৪২al)।
 * Hugging Face-এর যে মডেলে লগইন লাগে: ~/.config/rozai.conf-এ hf_token=hf_... (বা ROZAI_HF_TOKEN)। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <dirent.h>
#include <sys/stat.h>
#include "rozai.h"
#include "rozhttp.h"
#include "rozhome.h"

#define APP        "rozai"                       /* ধাপ ৪২al: মডেল নিজের ফোল্ডারে বা সবার ফোল্ডারে (rozhome.h) */
#define CATALOG    "/usr/share/rozai/models.txt"

struct entry { char id[64], file[256], size[16], url[1024], desc[256]; };

static int catalog(struct entry *e, int max)
{
    FILE *f = fopen(CATALOG, "r");
    char line[2048];
    int n = 0;
    if (!f) return 0;
    while (n < max && fgets(line, sizeof(line), f)) {
        int pos = 0;
        if (line[0] == '#' || line[0] == '\n') continue;
        if (sscanf(line, "%63s %255s %15s %1023s %n", e[n].id, e[n].file, e[n].size, e[n].url, &pos) < 4) continue;
        snprintf(e[n].desc, sizeof(e[n].desc), "%s", line + pos);
        e[n].desc[strcspn(e[n].desc, "\n")] = '\0';
        n++;
    }
    fclose(f);
    return n;
}

static const char *home(void)
{
    const char *h = getenv("HOME");
    return h && *h ? h : "/home";
}

/* ~/.config/rozai.conf-এর একটা মান (নেই = "") */
static void conf_get(const char *key, char *out, size_t size)
{
    char p[512], line[1024];
    size_t kl = strlen(key);
    FILE *f;
    out[0] = '\0';
    snprintf(p, sizeof(p), "%s/.config/rozai.conf", home());
    f = fopen(p, "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        if (!strncmp(line, key, kl) && line[kl] == '=') {
            snprintf(out, size, "%s", line + kl + 1);
            out[strcspn(out, "\r\n")] = '\0';
        }
    }
    fclose(f);
}

/* একটা মান বসানো (অন্য লাইন যেমন আছে থাকে) */
static int conf_set(const char *key, const char *val)
{
    char p[512], tmp[520], line[1024];
    size_t kl = strlen(key);
    FILE *in, *out;
    int done = 0;
    snprintf(p, sizeof(p), "%s/.config", home());
    mkdir(p, 0755);
    snprintf(p, sizeof(p), "%s/.config/rozai.conf", home());
    snprintf(tmp, sizeof(tmp), "%s.new", p);
    out = fopen(tmp, "w");
    if (!out) return -1;
    in = fopen(p, "r");
    while (in && fgets(line, sizeof(line), in)) {
        if (!strncmp(line, key, kl) && line[kl] == '=') {
            if (!done) fprintf(out, "%s=%s\n", key, val);
            done = 1;
        } else {
            fputs(line, out);
        }
    }
    if (in) fclose(in);
    if (!done) fprintf(out, "%s=%s\n", key, val);
    fclose(out);
    return rename(tmp, p);
}

static int downloaded(const char *file)
{
    char p[700];
    return roz_models_find(APP, file, p, sizeof(p)) != NULL;
}

/* ধাপ ৪২al: নিজের ফোল্ডারেরটা হলে পুরো পথ (ইঞ্জিন নাম দিয়ে শুধু সবার ফোল্ডারে খোঁজে), নইলে "" */
static const char *own_path(const char *file, char *p, size_t n)
{
    const char *d = roz_models_dir(APP, 0);
    if (!d || !roz_models_find(APP, file, p, n) || strncmp(p, d, strlen(d))) p[0] = 0;
    return p;
}

/* চ্যাটের কোনো মডেল নামানো আছে কিনা */
static int any_chat_model(void)
{
    struct dirent *de;
    int i, found = 0;
    for (i = 0; i < 2; i++) {
        DIR *d = roz_models_dir(APP, i) ? opendir(roz_models_dir(APP, i)) : NULL;
        while (d && (de = readdir(d))) {
            size_t l = strlen(de->d_name);
            if (l > 5 && !strcmp(de->d_name + l - 5, ".gguf") && !rozai_is_embed_model(de->d_name)) found = 1;
        }
        if (d) closedir(d);
    }
    return found;
}

static int cmd_models(void)
{
    struct entry e[32];
    int n = catalog(e, 32), i, k;
    char cur[256];
    DIR *d;
    struct dirent *de;
    conf_get("model", cur, sizeof(cur));
    if (cur[0] == '/' && strrchr(cur, '/')[1]) memmove(cur, strrchr(cur, '/') + 1, strlen(strrchr(cur, '/') + 1) + 1);   /* ৪২al */
    printf("models (rozai pull NAME, rozai use NAME):\n");
    for (i = 0; i < n; i++) {
        int dl = downloaded(e[i].file), use = cur[0] && (!strcmp(cur, e[i].id) || !strcmp(cur, e[i].file));
        printf(" %c %-14s %-6s %s %s\n", use ? '*' : ' ', e[i].id, e[i].size, dl ? "[downloaded]" : "            ", e[i].desc);
        if (rozai_is_embed_model(e[i].file) && dl) printf("                  (search model: used by rozsearch, not for chat)\n");   /* ৩৭ঘ */
    }
    for (k = 0; k < 2; k++) {                    /* তালিকার বাইরের নামানো ফাইল: নিজের, তারপর সবার */
        d = roz_models_dir(APP, k) ? opendir(roz_models_dir(APP, k)) : NULL;
        while (d && (de = readdir(d))) {
            size_t l = strlen(de->d_name);
            int known = 0;
            if (l < 6 || strcmp(de->d_name + l - 5, ".gguf")) continue;
            for (i = 0; i < n; i++) if (!strcmp(e[i].file, de->d_name)) known = 1;
            if (!known) printf(" %c %s [downloaded]\n", cur[0] && !strcmp(cur, de->d_name) ? '*' : ' ', de->d_name);
        }
        if (d) closedir(d);
    }
    if (!cur[0]) printf("(* = in use; none chosen: the first downloaded one in this list is used)\n");
    return 0;
}

static int cmd_pull(const char *what)
{
    struct entry e[32];
    int n = catalog(e, 32), i, fd, first;
    char url[1100], file[300], path[700], part[720], tok[256], hdr[320];
    const char *base;
    struct rozhttp_opts o;
    struct rozhttp_req rq;
    struct rozhttp_result r;
    url[0] = file[0] = '\0';
    for (i = 0; i < n; i++)
        if (!strcmp(what, e[i].id)) {
            snprintf(url, sizeof(url), "%s", e[i].url);
            snprintf(file, sizeof(file), "%s", e[i].file);
        }
    if (!url[0]) {
        if (!strncmp(what, "hf:", 3)) {                     /* hf:REPO/OWNER/FILE.gguf */
            const char *slash = strrchr(what + 3, '/');
            if (!slash) { fprintf(stderr, "rozai: use hf:OWNER/REPO/FILE.gguf\n"); return 1; }
            snprintf(url, sizeof(url), "https://huggingface.co/%.*s/resolve/main/%s", (int)(slash - what - 3), what + 3, slash + 1);
        } else if (!strncmp(what, "https://", 8) || !strncmp(what, "http://", 7)) {
            snprintf(url, sizeof(url), "%s", what);
        } else {
            fprintf(stderr, "rozai: no model called %s - see rozai models\n", what);
            return 1;
        }
        base = strrchr(url, '/');
        snprintf(file, sizeof(file), "%s", base ? base + 1 : "model.gguf");
        file[strcspn(file, "?#")] = '\0';
        if (strlen(file) < 6 || strcmp(file + strlen(file) - 5, ".gguf")) {
            fprintf(stderr, "rozai: %s does not look like a .gguf model file\n", file);
            return 1;
        }
    }
    if (downloaded(file)) { printf("%s is already downloaded\n", file); return 0; }
    first = !any_chat_model();
    snprintf(path, sizeof(path), "%s/%s", roz_models_put(APP), file);
    snprintf(part, sizeof(part), "%s.part", path);
    fd = open(part, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) { fprintf(stderr, "rozai: cannot write %s: %s\n", part, strerror(errno)); return 1; }
    printf("downloading %s\n  from %s\n", file, url);
    if (strstr(url, "gemma")) printf("  (Gemma is under Google's Gemma Terms of Use: ai.google.dev/gemma/terms)\n");
    memset(&o, 0, sizeof(o));
    memset(&rq, 0, sizeof(rq));
    o.header_fd = -1;
    o.progress = 1;
    o.max_redirects = 10;
    conf_get("hf_token", tok, sizeof(tok));
    if (getenv("ROZAI_HF_TOKEN")) snprintf(tok, sizeof(tok), "%s", getenv("ROZAI_HF_TOKEN"));
    if (tok[0] && strstr(url, "huggingface.co/")) {
        snprintf(hdr, sizeof(hdr), "Authorization: Bearer %s\r\n", tok);
        rq.headers = hdr;
    }
    if (rozhttp_request(url, &rq, fd, &o, &r) < 0 || r.status / 100 != 2) {
        close(fd);
        unlink(part);
        fprintf(stderr, "\nrozai: download failed: %s (HTTP %d)\n", r.error[0] ? r.error : "error", r.status);
        if (r.status == 401 || r.status == 403)
            fprintf(stderr, "rozai: this model needs a Hugging Face login - accept its license on huggingface.co, make a\n"
                            "       token (Settings > Access Tokens) and put hf_token=hf_... in ~/.config/rozai.conf\n");
        return 1;
    }
    close(fd);
    if (r.content_length > 0 && r.bytes != r.content_length) {
        unlink(part);
        fprintf(stderr, "\nrozai: the download was cut short (%ld of %ld bytes) - try again\n", r.bytes, r.content_length);
        return 1;
    }
    if (rename(part, path) < 0) { fprintf(stderr, "rozai: cannot rename %s\n", part); return 1; }
    printf("\nsaved %s (%ld MB)\n", path, r.bytes / (1024 * 1024));
    if (own_path(file, path, sizeof(path))[0]) {     /* ধাপ ৪২al: ইঞ্জিন নিজে থেকে শুধু সবার ফোল্ডার দেখে, তাই পথটা rozai.conf-এ */
        char c[256];
        conf_get("model", c, sizeof(c));
        if (rozai_is_embed_model(file)) { conf_set("embed", path); if (rozai_running()) rozai_stop(); }
        else if (first && !c[0]) { conf_set("model", path); if (rozai_running()) rozai_stop(); }
    }
    if (rozai_is_embed_model(file))              /* ধাপ ৩৭ঘ: খোঁজার মডেল — চ্যাটে নয় */
        printf("this is the search model - search by meaning can use it now: rozsearch index, rozsearch \"QUERY\"\n");
    else
        printf("use it: rozai use %s     then: rozai \"Hello!\"\n", file);
    return 0;
}

static int cmd_use(const char *what)
{
    struct entry e[32];
    int n = catalog(e, 32), i, known = what[0] == '/' ? access(what, R_OK) == 0 : 0;
    char f[300], own[300], path[700];
    for (i = 0; i < n && !known; i++) if (!strcmp(what, e[i].id)) known = downloaded(e[i].file) ? 1 : -1;
    if (!known) {
        snprintf(f, sizeof(f), "%s", what);
        known = downloaded(f) ? 1 : 0;
        if (!known) { snprintf(f, sizeof(f), "%s.gguf", what); known = downloaded(f); }
    }
    if (known < 0) { fprintf(stderr, "rozai: %s is not downloaded yet - rozai pull %s\n", what, what); return 1; }
    if (!known) { fprintf(stderr, "rozai: no model %s (rozai models)\n", what); return 1; }
    {                                            /* ধাপ ৩৭ঘ: খোঁজার মডেল চ্যাটের জন্য নয় */
        int emb = rozai_is_embed_model(what);
        for (i = 0; i < n; i++) if (!strcmp(what, e[i].id) && rozai_is_embed_model(e[i].file)) emb = 1;
        if (emb) { fprintf(stderr, "rozai: %s is the search model (rozsearch uses it by itself), not a chat model\n", what); return 1; }
    }
    if (what[0] != '/') {                        /* ধাপ ৪২al: নিজের ফোল্ডারের মডেল: ইঞ্জিনকে আর conf-এ পুরো পথ */
        snprintf(own, sizeof(own), "%s", what);
        for (i = 0; i < n; i++) if (!strcmp(what, e[i].id)) snprintf(own, sizeof(own), "%s", e[i].file);
        if (!downloaded(own)) snprintf(own, sizeof(own), "%s.gguf", what);
        if (own_path(own, path, sizeof(path))[0]) what = path;
    }
    {   /* ধাপ ৩৭ঢ: ইঞ্জিন চলছে — আগে লোড; ব্যর্থ হলে (ইঞ্জিন আগেরটা ফিরিয়ে আনে) conf বদলায় না আর ফল 1।
         * আগে conf আগে লেখা হতো আর ব্যর্থতাতেও 0 — জানালা ভাবত বদলেছে, অথচ ইঞ্জিনে পুরোনো মডেল */
        int fd_running = rozai_running();         /* ৩৭ঢ: access()-এ socket দেখা যায় না */
        if (fd_running && rozai_load(what) < 0) { fprintf(stderr, "rozai: %s\n", rozai_error()); return 1; }
    }
    if (conf_set("model", what) < 0) { fprintf(stderr, "rozai: cannot write ~/.config/rozai.conf\n"); return 1; }
    printf("model: %s\n", what);
    return 0;
}

static int cmd_rm(const char *what)
{
    struct entry e[32];
    int n = catalog(e, 32), i;
    char p[700], c[700];
    roz_models_find(APP, what, p, sizeof(p));
    for (i = 0; i < n; i++) if (!strcmp(what, e[i].id)) roz_models_find(APP, e[i].file, p, sizeof(p));
    if (unlink(p) < 0) {
        int er = errno;
        fprintf(stderr, "rozai: cannot delete %s: %s\n", p, strerror(er));
        if (geteuid() && (er == EACCES || er == EPERM)) fprintf(stderr, "rozai: this model is for everybody on this PC - runas rozai rm %s\n", what);
        return 1;
    }
    conf_get("model", c, sizeof(c));             /* ধাপ ৪২al: conf-এ মোছা ফাইলের পথ না থাকে */
    if (!strcmp(c, p)) conf_set("model", "");
    conf_get("embed", c, sizeof(c));
    if (!strcmp(c, p)) conf_set("embed", "");
    printf("deleted %s\n", p);
    rozai_stop();                                /* ইঞ্জিন সেটা ধরে থাকতে পারে */
    return 0;
}

static int print_piece(const char *piece, int len, void *ud)
{
    (void)ud;
    fwrite(piece, 1, (size_t)len, stdout);
    fflush(stdout);
    return 0;
}

static int cmd_ask(const char *q)
{
    rozai_msg m;
    m.role = "user";
    m.content = q;
    if (rozai_chat(&m, 1, NULL, print_piece, NULL) < 0) {
        fprintf(stderr, "rozai: %s\n", rozai_error());
        return 1;
    }
    printf("\n");
    return 0;
}

struct grow { char *p; size_t n, cap; };
static int grow_piece(const char *piece, int len, void *ud)
{
    struct grow *g = (struct grow *)ud;
    print_piece(piece, len, NULL);
    if (g->n + (size_t)len + 1 > g->cap) {
        g->cap = g->cap * 2 + (size_t)len + 256;
        g->p = (char *)realloc(g->p, g->cap);
        if (!g->p) return 1;
    }
    memcpy(g->p + g->n, piece, (size_t)len);
    g->n += (size_t)len;
    g->p[g->n] = '\0';
    return 0;
}

static int cmd_chat(void)
{
    rozai_msg *m = NULL;
    int n = 0, cap = 0, i;
    char line[4096], model[300];
    if (rozai_info(model, sizeof(model), NULL) < 0) {
        fprintf(stderr, "rozai: %s\n", rozai_error());
        return 1;
    }
    printf("rozai - %s\ntype a message and Enter; /new = new chat, /quit = end\n", model);
    for (;;) {
        struct grow g = { NULL, 0, 0 };
        printf("\nyou> ");
        fflush(stdout);
        if (!fgets(line, sizeof(line), stdin)) break;
        line[strcspn(line, "\r\n")] = '\0';
        if (!line[0]) continue;
        if (!strcmp(line, "/quit") || !strcmp(line, "/exit")) break;
        if (!strcmp(line, "/new")) {
            for (i = 0; i < n; i++) free((char *)m[i].content);
            n = 0;
            printf("(new chat)\n");
            continue;
        }
        if (n + 2 > cap) {
            cap = cap * 2 + 8;
            m = (rozai_msg *)realloc(m, sizeof(*m) * (size_t)cap);
            if (!m) return 1;
        }
        m[n].role = "user";
        m[n].content = strdup(line);
        n++;
        printf("ai> ");
        fflush(stdout);
        if (rozai_chat(m, n, NULL, grow_piece, &g) < 0) {
            fprintf(stderr, "\nrozai: %s\n", rozai_error());
            free((char *)m[--n].content);
            free(g.p);
            continue;
        }
        printf("\n");
        m[n].role = "assistant";
        m[n].content = g.p ? g.p : strdup("");
        n++;
    }
    for (i = 0; i < n; i++) free((char *)m[i].content);
    free(m);
    return 0;
}

static void usage(void)
{
    printf("usage: rozai                     chat in the terminal\n"
           "       rozai \"QUESTION\"          one answer   (rozai - = read the question from stdin)\n"
           "       rozai models              the models; which are downloaded and in use\n"
           "       rozai pull NAME|URL|hf:OWNER/REPO/FILE.gguf   download a model\n"
           "       rozai use NAME|FILE       choose the model    rozai rm NAME   delete one\n"
           "       rozai info | stop | embed \"TEXT\"\n"
           "The engine is a package: rozpkg install llama.   help rozai\n");
}

int main(int argc, char **argv)
{
    const char *c = argc > 1 ? argv[1] : NULL;
    if (!c) return cmd_chat();
    if (!strcmp(c, "-h") || !strcmp(c, "--help") || !strcmp(c, "help")) { usage(); return 0; }
    if (!strcmp(c, "models") || !strcmp(c, "list")) return cmd_models();
    if (!strcmp(c, "pull") && argc > 2) return cmd_pull(argv[2]);
    if (!strcmp(c, "use") && argc > 2) return cmd_use(argv[2]);
    if (!strcmp(c, "rm") && argc > 2) return cmd_rm(argv[2]);
    if (!strcmp(c, "stop")) { rozai_stop(); printf("the AI engine is stopped (RAM freed)\n"); return 0; }
    if (!strcmp(c, "info")) {
        char m[600];
        int nc = 0;
        if (rozai_info(m, sizeof(m), &nc) < 0) { fprintf(stderr, "rozai: %s\n", rozai_error()); return 1; }
        printf("model: %s\ncontext: %d tokens\n", m, nc);
        return 0;
    }
    if (!strcmp(c, "embed") && argc > 2) {
        static float v[16384];
        int d = rozai_embed(argv[2], v, 16384), i;
        if (d < 0) { fprintf(stderr, "rozai: %s\n", rozai_error()); return 1; }
        printf("dimension %d:", d);
        for (i = 0; i < d && i < 8; i++) printf(" %.4f", v[i]);
        printf(" ...\n");
        return 0;
    }
    if (!strcmp(c, "-")) {                       /* stdin থেকে প্রশ্ন */
        static char buf[65536];
        size_t n = fread(buf, 1, sizeof(buf) - 1, stdin);
        buf[n] = '\0';
        return cmd_ask(buf);
    }
    if (c[0] == '-') { usage(); return 2; }
    {                                            /* সব আর্গুমেন্ট জুড়ে এক প্রশ্ন */
        static char q[16384];
        int i;
        size_t l = 0;
        for (i = 1; i < argc && l + 2 < sizeof(q); i++) {
            l += (size_t)snprintf(q + l, sizeof(q) - l, "%s%s", i > 1 ? " " : "", argv[i]);
            if (l >= sizeof(q)) l = sizeof(q) - 1;
        }
        return cmd_ask(q);
    }
}
