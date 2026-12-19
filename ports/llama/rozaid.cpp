// rozOS — rozaid: নিজের পিসিতে AI-র ইঞ্জিন (ধাপ ৩৭খ), llama.cpp (MIT) দিয়ে
//
// একটাই প্রসেস মডেল RAM-এ রাখে; প্রোগ্রামগুলো librozai (userland/lib/rozai.c) দিয়ে Unix socket /tmp/.rozai-তে
// কথা বলে — প্রোটোকল rozai.c-র মাথায়। প্রথম ডাকে librozai নিজে চালু করে (/usr/bin/rozaid → CPU দেখে
// rozaid-avx2 বা rozaid-sse), অনেকক্ষণ কেউ না ডাকলে (idle, ডিফল্ট ১০ মিনিট) বন্ধ হয়ে RAM ছাড়ে।
//
// পছন্দ ~/.config/rozai.conf:  model=gemma3-4b  ctx=4096  threads=0 (0 = সব core)  idle=10 (মিনিট, 0 = কখনো না)
//                             embed=embeddinggemma (ধাপ ৩৭ঘ: খোঁজার মডেল; না দিলে নামানোগুলোর প্রথমটা)
// ধাপ ৩৭ঘ: খোঁজার (embedding) মডেল আলাদা — চ্যাটের মডেলের পাশে নিজের জায়গায় (emb_model), প্রথম EMBED-এ লোড।
// ইঞ্জিন চালুর সময় ROZAI_NO_PRELOAD=1 থাকলে (rozsearch) চ্যাটের মডেল আগে থেকে লোড নয়।
// মডেল: /var/lib/rozai/models/*.gguf (rozai pull NAME), তালিকা /usr/share/rozai/models.txt
// লগ: /tmp/rozaid.log
//
// rozOS-এ ফাইল mmap নেই — মডেল পুরোটা RAM-এ পড়া হয় (LLAMA_LOAD_MODE_NONE)।
#include "llama.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#define ROZAI_SOCKET  "/tmp/.rozai"
#define MODELS_DIR    "/var/lib/rozai/models"
#define CATALOG       "/usr/share/rozai/models.txt"
#define LOG_FILE      "/tmp/rozaid.log"

static FILE *logf_;
static struct {
    std::string model, embed;
    int ctx = 4096, threads = 0, idle_min = 10;
} conf;

static llama_model   *model;
static llama_context *ctx, *ctx_emb;
static const llama_vocab *vocab;
static std::string model_path;
static std::vector<llama_token> kv_tokens;        // ctx-এর memory-তে এখন কোন টোকেনগুলো (আগের অংশ আবার কাজে লাগাতে)
static llama_model   *emb_model;                   // ধাপ ৩৭ঘ: খোঁজার মডেল (embeddinggemma)
static llama_context *emb_ctx;
static std::string emb_path;

static void logmsg(const char *fmt, ...)
{
    va_list ap;
    if (!logf_) return;
    time_t t = time(nullptr);
    char ts[32];
    strftime(ts, sizeof(ts), "%H:%M:%S", localtime(&t));
    fprintf(logf_, "[%s] ", ts);
    va_start(ap, fmt);
    vfprintf(logf_, fmt, ap);
    va_end(ap);
    fputc('\n', logf_);
    fflush(logf_);
}

static void llama_log(enum ggml_log_level level, const char *text, void *)
{
    if (logf_ && level >= GGML_LOG_LEVEL_INFO) { fputs(text, logf_); fflush(logf_); }
}

static std::string home_dir()
{
    const char *h = getenv("HOME");
    return h && *h ? h : "/home";
}

static void read_conf()
{
    std::string p = home_dir() + "/.config/rozai.conf";
    FILE *f = fopen(p.c_str(), "r");
    char line[512];
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        char *eq = strchr(line, '='), *v;
        size_t n;
        if (line[0] == '#' || !eq) continue;
        *eq = '\0';
        v = eq + 1;
        n = strlen(v);
        while (n && (v[n - 1] == '\n' || v[n - 1] == '\r' || v[n - 1] == ' ')) v[--n] = '\0';
        if (!strcmp(line, "model")) conf.model = v;
        else if (!strcmp(line, "ctx")) conf.ctx = atoi(v);
        else if (!strcmp(line, "threads")) conf.threads = atoi(v);
        else if (!strcmp(line, "idle")) conf.idle_min = atoi(v);
        else if (!strcmp(line, "embed")) conf.embed = v;
    }
    fclose(f);
    if (conf.ctx < 512) conf.ctx = 512;
    if (conf.ctx > 32768) conf.ctx = 32768;
}

static bool file_ok(const std::string &p)
{
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

// ধাপ ৩৭ঘ: খোঁজার (embedding) মডেল কিনা — ফাইলের নামে "embed" (librozai-র rozai_is_embed_model-এর মতো)
static bool is_embed(const std::string &path)
{
    size_t sl = path.rfind('/');
    std::string b = sl == std::string::npos ? path : path.substr(sl + 1);
    for (char &ch : b) ch = (char)((ch >= 'A' && ch <= 'Z') ? ch + 32 : ch);
    return b.find("embed") != std::string::npos;
}

// নাম → ফাইলের পথ: পুরো পথ, models ফোল্ডারে ফাইলের নাম (.gguf ছাড়াও), বা তালিকার নাম (gemma3-4b)
static std::string resolve_model(const std::string &name)
{
    if (name.empty()) return "";
    if (name[0] == '/') return file_ok(name) ? name : "";
    std::string d = std::string(MODELS_DIR) + "/";
    if (file_ok(d + name)) return d + name;
    if (file_ok(d + name + ".gguf")) return d + name + ".gguf";
    FILE *f = fopen(CATALOG, "r");
    char line[2048];
    std::string found;
    while (f && fgets(line, sizeof(line), f)) {
        char id[128], file[512];
        if (line[0] == '#' || sscanf(line, "%127s %511s", id, file) != 2) continue;
        if (name == id && file_ok(d + file)) { found = d + file; break; }
    }
    if (f) fclose(f);
    return found;
}

// কিছু বলা না থাকলে: তালিকার ক্রমে প্রথম নামানো মডেল, নইলে ফোল্ডারের যেকোনো .gguf
static std::string default_model()
{
    std::string d = std::string(MODELS_DIR) + "/";
    FILE *f = fopen(CATALOG, "r");
    char line[2048];
    while (f && fgets(line, sizeof(line), f)) {
        char id[128], file[512];
        if (line[0] == '#' || sscanf(line, "%127s %511s", id, file) != 2) continue;
        if (is_embed(file)) continue;                        // ধাপ ৩৭ঘ: খোঁজার মডেল চ্যাটে নয়
        if (file_ok(d + file)) { fclose(f); return d + file; }
    }
    if (f) fclose(f);
    DIR *dir = opendir(MODELS_DIR);
    struct dirent *e;
    std::string any;
    while (dir && (e = readdir(dir))) {
        size_t n = strlen(e->d_name);
        if (n > 5 && !strcmp(e->d_name + n - 5, ".gguf") && strncmp(e->d_name, "mmproj", 6) && !is_embed(e->d_name)) {
            any = d + e->d_name;
            break;
        }
    }
    if (dir) closedir(dir);
    return any;
}

// ধাপ ৩৭ঘ: খোঁজার মডেল — embed= (rozai.conf), নইলে তালিকার প্রথম নামানো embedding মডেল, নইলে ফোল্ডারের
static std::string find_embed_model()
{
    std::string p = resolve_model(conf.embed);
    if (!p.empty()) return p;
    std::string d = std::string(MODELS_DIR) + "/";
    FILE *f = fopen(CATALOG, "r");
    char line[2048];
    while (f && fgets(line, sizeof(line), f)) {
        char id[128], file[512];
        if (line[0] == '#' || sscanf(line, "%127s %511s", id, file) != 2) continue;
        if (is_embed(file) && file_ok(d + file)) { fclose(f); return d + file; }
    }
    if (f) fclose(f);
    DIR *dir = opendir(MODELS_DIR);
    struct dirent *e;
    std::string any;
    while (dir && (e = readdir(dir))) {
        size_t n = strlen(e->d_name);
        if (n > 5 && !strcmp(e->d_name + n - 5, ".gguf") && is_embed(e->d_name)) { any = d + e->d_name; break; }
    }
    if (dir) closedir(dir);
    return any;
}

static int n_threads()
{
    long n = conf.threads > 0 ? conf.threads : sysconf(_SC_NPROCESSORS_ONLN);
    if (n < 1) n = 1;
    if (n > 16) n = 16;
    return (int)n;
}

static void unload()
{
    if (ctx_emb) { llama_free(ctx_emb); ctx_emb = nullptr; }
    if (ctx) { llama_free(ctx); ctx = nullptr; }
    if (model) { llama_model_free(model); model = nullptr; }
    vocab = nullptr;
    kv_tokens.clear();
    model_path.clear();
}

static void unload_emb()                          // ধাপ ৩৭ঘ
{
    if (emb_ctx) { llama_free(emb_ctx); emb_ctx = nullptr; }
    if (emb_model) { llama_model_free(emb_model); emb_model = nullptr; }
    emb_path.clear();
}

static std::string load(const std::string &path)
{
    llama_model_params mp = llama_model_default_params();
    mp.load_mode = LLAMA_LOAD_MODE_NONE;       // rozOS-এ ফাইল mmap নেই
    mp.n_gpu_layers = 0;
    logmsg("loading %s", path.c_str());
    time_t t0 = time(nullptr);
    model = llama_model_load_from_file(path.c_str(), mp);
    if (!model) return "cannot load the model " + path + " (see " LOG_FILE ")";
    llama_context_params cp = llama_context_default_params();
    cp.n_ctx = (uint32_t)conf.ctx;
    cp.n_batch = 512;
    cp.n_ubatch = 512;
    cp.n_threads = cp.n_threads_batch = n_threads();
    ctx = llama_init_from_model(model, cp);
    if (!ctx) { unload(); return "cannot make a context for the model (not enough memory?)"; }
    vocab = llama_model_get_vocab(model);
    model_path = path;
    logmsg("loaded in %ld s, n_ctx %u, %d threads", (long)(time(nullptr) - t0), llama_n_ctx(ctx), n_threads());
    return "";
}

// ---------- সংযোগ ----------

static bool write_all(int fd, const void *buf, size_t n)
{
    const char *p = (const char *)buf;
    while (n) {
        ssize_t w = write(fd, p, n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return false;
        p += w;
        n -= (size_t)w;
    }
    return true;
}

static bool read_all(int fd, void *buf, size_t n)
{
    char *p = (char *)buf;
    while (n) {
        ssize_t r = read(fd, p, n);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return false;
        p += r;
        n -= (size_t)r;
    }
    return true;
}

static bool sendf(int fd, const char *fmt, ...)
{
    char b[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    if (n < 0) return false;
    if (n >= (int)sizeof(b)) n = sizeof(b) - 1;
    return write_all(fd, b, (size_t)n);
}

static bool send_error(int fd, const std::string &msg)
{
    logmsg("error: %s", msg.c_str());
    return sendf(fd, "X %s\n", msg.c_str());
}

static std::string need_model()
{
    if (model) return "";
    std::string p = resolve_model(conf.model);
    if (p.empty()) p = default_model();
    if (p.empty()) return "no model downloaded yet - run: rozai pull gemma3-4b   (rozai models = the list)";
    return load(p);
}

// টোকেনগুলো ctx-এ পাঠানো — আগে থেকে যতটা মেলে সেটুকু বাদ (একই কথোপকথনে শুধু নতুন অংশ)
static bool feed(const std::vector<llama_token> &toks)
{
    size_t keep = 0;
    while (keep < kv_tokens.size() && keep < toks.size() && kv_tokens[keep] == toks[keep]) keep++;
    if (keep == toks.size() && keep > 0) keep--;     // শেষ টোকেনের logits লাগে — অন্তত একটা আবার
    llama_memory_t mem = llama_get_memory(ctx);
    if (!llama_memory_seq_rm(mem, 0, (llama_pos)keep, -1)) {
        llama_memory_clear(mem, true);
        keep = 0;
    }
    kv_tokens.resize(keep);
    for (size_t i = keep; i < toks.size(); i += 512) {
        int n = (int)std::min<size_t>(512, toks.size() - i);
        if (llama_decode(ctx, llama_batch_get_one(const_cast<llama_token *>(&toks[i]), n)) != 0) {
            llama_memory_clear(mem, true);
            kv_tokens.clear();
            return false;
        }
        kv_tokens.insert(kv_tokens.end(), toks.begin() + i, toks.begin() + i + n);
    }
    return true;
}

static std::vector<llama_token> tokenize(const std::string &text, bool add_special)
{
    std::vector<llama_token> t(text.size() + 16);
    int n = llama_tokenize(vocab, text.c_str(), (int32_t)text.size(), t.data(), (int32_t)t.size(), add_special, true);
    if (n < 0) {
        t.resize((size_t)-n);
        n = llama_tokenize(vocab, text.c_str(), (int32_t)text.size(), t.data(), (int32_t)t.size(), add_special, true);
    }
    t.resize(n > 0 ? (size_t)n : 0);
    return t;
}

static std::vector<llama_token> tokenize_with(const llama_vocab *vb, const std::string &text)   // ধাপ ৩৭ঘ
{
    std::vector<llama_token> t(text.size() + 16);
    int n = llama_tokenize(vb, text.c_str(), (int32_t)text.size(), t.data(), (int32_t)t.size(), true, true);
    if (n < 0) {
        t.resize((size_t)-n);
        n = llama_tokenize(vb, text.c_str(), (int32_t)text.size(), t.data(), (int32_t)t.size(), true, true);
    }
    t.resize(n > 0 ? (size_t)n : 0);
    return t;
}

// ধাপ ৩৭ঘ: embedding-এর জন্য — সব টোকেন output চিহ্নিত (নইলে llama.cpp প্রতিবার সতর্কবার্তা লেখে)
static int decode_all(llama_context *c, const std::vector<llama_token> &t)
{
    llama_batch b = llama_batch_init((int32_t)t.size(), 0, 1);
    for (size_t i = 0; i < t.size(); i++) {
        b.token[i] = t[i];
        b.pos[i] = (llama_pos)i;
        b.n_seq_id[i] = 1;
        b.seq_id[i][0] = 0;
        b.logits[i] = 1;
    }
    b.n_tokens = (int32_t)t.size();
    int r = llama_decode(c, b);
    llama_batch_free(b);
    return r;
}

// ধাপ ৩৭ঢ: Gemma 4-এর চ্যাট ফরম্যাট — llama.cpp-এর C API (llama_chat_apply_template) এটা চেনে না
// ("<start_of_turn>" শুধু Gemma 2/3), তাই −1 আর "chat template failed"। ফরম্যাট llama.cpp-এর
// models/templates/google-gemma-4-31B-it.jinja থেকে (thinking বন্ধ, tool নেই); <bos> লেখা নয় — tokenize নিজে দেয়।
static std::string trim_ws(const std::string &x)
{
    size_t a = x.find_first_not_of(" \t\r\n"), b = x.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : x.substr(a, b - a + 1);
}

// ৩৭ণ: আগের উত্তরের "ভাবনা" বাদ (অফিশিয়াল strip_thinking-এর মতো) — শেষ <channel|>-এর পরেরটুকু, তারপর খোলা
// <|channel> থেকে বাকিটা বাদ। (৩৭ঢ-এর ভুলে জমা থাকা উত্তরে খোলার চিহ্ন ছাড়াই ভাবনা আর <channel|> আছে।)
static std::string strip_thinking(const std::string &x)
{
    std::string r = x;
    size_t c = r.rfind("<channel|>");
    if (c != std::string::npos) r = r.substr(c + 10);
    size_t o = r.find("<|channel>");
    if (o != std::string::npos) r = r.substr(0, o);
    return r;
}

// ৩৭ণ: empty_thought — শুধু মডেলের নিজের টেমপ্লেট চাইলে (31B: thinking বন্ধে খালি thought-চ্যানেল); E2B/E4B-এর
// টেমপ্লেটে উত্তর শুরু শুধু "<|turn>model\n" — ৩৭ঢ-এ সবসময় খালি চ্যানেল দেওয়ায় ছোট মডেল ভাবনা লিখে <channel|> দিত
static std::string gemma4_prompt(const std::vector<llama_chat_message> &msgs, bool empty_thought)
{
    std::string out;
    size_t i = 0;
    if (!msgs.empty() && (!strcmp(msgs[0].role, "system") || !strcmp(msgs[0].role, "developer"))) {
        out += "<|turn>system\n" + trim_ws(msgs[0].content) + "<turn|>\n";
        i = 1;
    }
    for (; i < msgs.size(); i++) {
        std::string role = !strcmp(msgs[i].role, "assistant") ? "model" : msgs[i].role;
        std::string text = role == "model" ? strip_thinking(msgs[i].content) : std::string(msgs[i].content);
        out += "<|turn>" + role + "\n" + trim_ws(text) + "<turn|>\n";
    }
    out += empty_thought ? "<|turn>model\n<|channel>thought\n<channel|>" : "<|turn>model\n";
    return out;
}

static std::string apply_template(const std::vector<llama_chat_message> &msgs)
{
    const char *tmpl = llama_model_chat_template(model, nullptr);
    if (!tmpl) tmpl = "chatml";
    size_t total = 0;
    for (auto &m : msgs) total += strlen(m.content) + 64;
    std::vector<char> buf(total * 2 + 256);
    int n = llama_chat_apply_template(tmpl, msgs.data(), msgs.size(), true, buf.data(), (int32_t)buf.size());
    if (n > (int)buf.size()) {
        buf.resize((size_t)n + 1);
        n = llama_chat_apply_template(tmpl, msgs.data(), msgs.size(), true, buf.data(), (int32_t)buf.size());
    }
    if (n < 0) {                                   // ধাপ ৩৭ঢ: llama.cpp চেনে না
        if (strstr(tmpl, "<|turn>"))                // ৩৭ণ: খালি thought-চ্যানেল শুধু টেমপ্লেটে থাকলে (জিনজায় "\n" দুই অক্ষর)
            return gemma4_prompt(msgs, strstr(tmpl, "<|channel>thought\\n<channel|>") || strstr(tmpl, "<|channel>thought\n<channel|>"));
        logmsg("unknown chat template - using chatml");
        n = llama_chat_apply_template("chatml", msgs.data(), msgs.size(), true, buf.data(), (int32_t)buf.size());
        if (n > (int)buf.size()) {
            buf.resize((size_t)n + 1);
            n = llama_chat_apply_template("chatml", msgs.data(), msgs.size(), true, buf.data(), (int32_t)buf.size());
        }
    }
    if (n < 0) return "";
    return std::string(buf.data(), (size_t)n);
}

static void do_chat(int fd, long max_tokens, long temp_milli, long seed, const std::string &body)
{
    std::vector<std::string> parts;
    size_t p = 0;
    while (p < body.size()) {
        size_t z = body.find('\0', p);
        if (z == std::string::npos) z = body.size();
        parts.push_back(body.substr(p, z - p));
        p = z + 1;
    }
    std::vector<llama_chat_message> msgs;
    for (size_t i = 0; i + 1 < parts.size(); i += 2) msgs.push_back({ parts[i].c_str(), parts[i + 1].c_str() });
    if (msgs.empty()) { send_error(fd, "no messages"); return; }
    std::string e = need_model();
    if (!e.empty()) { send_error(fd, e); return; }
    if (max_tokens <= 0) max_tokens = 512;
    int n_ctx = (int)llama_n_ctx(ctx);
    if (max_tokens > n_ctx / 2) max_tokens = n_ctx / 2;

    // context-এ না আঁটলে পুরোনো বার্তা বাদ (প্রথম system বার্তা আর শেষেরটা থাকে)
    std::vector<llama_token> toks;
    for (;;) {
        std::string prompt = apply_template(msgs);
        if (prompt.empty()) { send_error(fd, "the model's chat template failed"); return; }
        toks = tokenize(prompt, true);
        if ((long)toks.size() + max_tokens <= n_ctx) break;
        size_t first = (!msgs.empty() && !strcmp(msgs[0].role, "system")) ? 1 : 0;
        if (msgs.size() <= first + 1) { send_error(fd, "the message is too long for the model's context (ctx= in ~/.config/rozai.conf)"); return; }
        msgs.erase(msgs.begin() + (long)first);
    }

    time_t t0 = time(nullptr);
    if (!feed(toks)) { send_error(fd, "the model could not read the prompt"); return; }

    llama_sampler *smpl = llama_sampler_chain_init(llama_sampler_chain_default_params());
    if (temp_milli <= 0) {
        llama_sampler_chain_add(smpl, llama_sampler_init_greedy());
    } else {
        llama_sampler_chain_add(smpl, llama_sampler_init_top_k(40));
        llama_sampler_chain_add(smpl, llama_sampler_init_top_p(0.95f, 1));
        llama_sampler_chain_add(smpl, llama_sampler_init_min_p(0.05f, 1));
        llama_sampler_chain_add(smpl, llama_sampler_init_temp((float)temp_milli / 1000.0f));
        llama_sampler_chain_add(smpl, llama_sampler_init_dist(seed ? (uint32_t)seed : (uint32_t)time(nullptr)));
    }
    int ntok = 0, nthink = 0;
    bool client_ok = true, thinking = false;
    char piece[256];
    // ৩৭ণ: Gemma 4 তবু ভাবলে (<|channel>thought … <channel|>) ভাবনা পাঠানো নয় — একবার "S think" (জানালায় "thinking..."),
    // <channel|>-এর পরে আবার টুকরো টুকরো উত্তর। ভাবনার টোকেন উত্তরের সীমায় (max_tokens) গোনা নয়; নিজের সীমা n_ctx/2।
    const char *ct = llama_model_chat_template(model, nullptr);
    bool g4 = ct && strstr(ct, "<|turn>");
    while (ntok < max_tokens) {
        llama_token id = llama_sampler_sample(smpl, ctx, -1);
        if (llama_vocab_is_eog(vocab, id)) break;
        const char *tt = g4 ? llama_vocab_get_text(vocab, id) : nullptr;
        if (tt && !strcmp(tt, "<|channel>")) {
            if (!thinking && !sendf(fd, "S think\n")) { client_ok = false; break; }
            thinking = true;
            nthink++;
        } else if (tt && !strcmp(tt, "<channel|>")) {
            thinking = false;                              // চিহ্নটা নিজে দেখানো নয়
            nthink++;
        } else if (thinking) {
            nthink++;
        } else {
            int n = llama_token_to_piece(vocab, id, piece, sizeof(piece), 0, false);
            if (n > 0) {
                if (!sendf(fd, "T %d\n", n) || !write_all(fd, piece, (size_t)n)) { client_ok = false; break; }
            }
            ntok++;
        }
        if (nthink > n_ctx / 2) break;
        if ((int)kv_tokens.size() + 1 >= n_ctx) break;
        if (llama_decode(ctx, llama_batch_get_one(&id, 1)) != 0) break;
        kv_tokens.push_back(id);
    }
    llama_sampler_free(smpl);
    long ms = (long)(time(nullptr) - t0) * 1000;
    logmsg("chat: %zu prompt tokens, %d answer tokens%s, %ld s%s", toks.size(), ntok,
           nthink ? (" (+" + std::to_string(nthink) + " thinking)").c_str() : "", ms / 1000,
           client_ok ? "" : " (the program stopped reading)");
    if (client_ok) sendf(fd, "D %d %ld\n", ntok, ms);
}

// ধাপ ৩৭ঘ: খোঁজার মডেল দিয়ে — "" = হলো, নইলে ভুলের কারণ। need = না থাকলে ভুল (ROZAI_EMBED_SEARCH)।
static std::string embed_search(int fd, const std::string &text, bool need)
{
    if (!emb_model) {
        std::string p = find_embed_model();
        if (p.empty()) return need ? "no search model - run: rozai pull embeddinggemma" : "-";
        llama_model_params mp = llama_model_default_params();
        mp.load_mode = LLAMA_LOAD_MODE_NONE;
        mp.n_gpu_layers = 0;
        logmsg("loading the search model %s", p.c_str());
        emb_model = llama_model_load_from_file(p.c_str(), mp);
        if (!emb_model) return "cannot load the search model " + p + " (see " LOG_FILE ")";
        llama_context_params cp = llama_context_default_params();
        cp.n_ctx = 2048;
        cp.n_batch = cp.n_ubatch = 2048;
        cp.n_threads = cp.n_threads_batch = n_threads() > 1 ? (n_threads() + 1) / 2 : 1;   // অর্ধেক core — পেছনের
        cp.embeddings = true;                       // তালিকা বানানোয় পিসি ধীর না হয়; pooling: মডেলের নিজেরটা (mean + dense)
        emb_ctx = llama_init_from_model(emb_model, cp);
        if (!emb_ctx) { unload_emb(); return "cannot make a context for the search model (not enough memory?)"; }
        emb_path = p;
    }
    std::vector<llama_token> t = tokenize_with(llama_model_get_vocab(emb_model), text);
    if (t.empty()) return "empty text";
    if (t.size() > 2048) t.resize(2048);
    llama_memory_clear(llama_get_memory(emb_ctx), true);
    if (decode_all(emb_ctx, t) != 0) return "embedding failed";
    const float *v = llama_get_embeddings_seq(emb_ctx, 0);
    int dim = llama_model_n_embd_out(emb_model);
    if (dim <= 0) dim = llama_model_n_embd(emb_model);
    if (!v || dim <= 0) return "the search model gives no embeddings";
    std::vector<float> out(v, v + dim);
    double s = 0;
    for (float x : out) s += (double)x * x;
    s = s > 0 ? 1.0 / sqrt(s) : 1.0;
    for (float &x : out) x = (float)(x * s);
    if (sendf(fd, "V %d\n", dim) && write_all(fd, out.data(), out.size() * sizeof(float))) sendf(fd, "D 0 0\n");
    return "";
}

static void do_embed(int fd, const std::string &text, long flags)
{
    {                                               // ধাপ ৩৭ঘ: খোঁজার মডেল থাকলে সেটাই (flags 1 = সেটাই লাগবে)
        std::string r = embed_search(fd, text, flags & 1);
        if (r.empty()) return;
        if (r != "-") { send_error(fd, r); return; }
    }
    std::string e = need_model();
    if (!e.empty()) { send_error(fd, e); return; }
    if (!ctx_emb) {
        llama_context_params cp = llama_context_default_params();
        cp.n_ctx = 2048;
        cp.n_batch = cp.n_ubatch = 2048;
        cp.n_threads = cp.n_threads_batch = n_threads();
        cp.embeddings = true;
        cp.pooling_type = LLAMA_POOLING_TYPE_MEAN;
        ctx_emb = llama_init_from_model(model, cp);
        if (!ctx_emb) { send_error(fd, "cannot make an embedding context"); return; }
    }
    std::vector<llama_token> t = tokenize(text, true);
    if (t.empty()) { send_error(fd, "empty text"); return; }
    if (t.size() > 2048) t.resize(2048);
    llama_memory_clear(llama_get_memory(ctx_emb), true);
    if (decode_all(ctx_emb, t) != 0) { send_error(fd, "embedding failed"); return; }   /* ৩৭ঘ: সতর্কবার্তা ছাড়া */
    const float *v = llama_get_embeddings_seq(ctx_emb, 0);
    int dim = llama_model_n_embd(model);
    if (!v || dim <= 0) { send_error(fd, "this model gives no embeddings"); return; }
    std::vector<float> out(v, v + dim);
    double s = 0;
    for (float x : out) s += (double)x * x;
    s = s > 0 ? 1.0 / sqrt(s) : 1.0;
    for (float &x : out) x = (float)(x * s);
    if (sendf(fd, "V %d\n", dim) && write_all(fd, out.data(), out.size() * sizeof(float))) sendf(fd, "D 0 0\n");
}

static void do_info(int fd)
{
    std::string e = need_model();
    if (!e.empty()) { send_error(fd, e); return; }
    char desc[256] = "";
    llama_model_desc(model, desc, sizeof(desc));
    const char *base = strrchr(model_path.c_str(), '/');
    sendf(fd, "I %u %s | %s | %.1fB parameters | %d threads\n", llama_n_ctx(ctx), base ? base + 1 : model_path.c_str(),
          desc, (double)llama_model_n_params(model) / 1e9, n_threads());
    sendf(fd, "D 0 0\n");
}

static void do_load(int fd, const std::string &name)
{
    std::string p = resolve_model(name);
    if (p.empty()) { send_error(fd, "no such model: " + name + " (rozai models)"); return; }
    if (is_embed(p)) { send_error(fd, name + " is a search model (for rozsearch), not for chat"); return; }   // ৩৭ঘ
    std::string old = model_path;
    unload();
    std::string e = load(p);
    if (!e.empty()) {
        if (!old.empty()) load(old);
        send_error(fd, e);
        return;
    }
    sendf(fd, "D 0 0\n");
}

// একটা সংযোগ — ফেরত false = ইঞ্জিন বন্ধ (QUIT)
static bool serve(int fd)
{
    char head[256];
    size_t n = 0;
    while (n + 1 < sizeof(head)) {
        char c;
        if (read(fd, &c, 1) != 1) return true;
        if (c == '\n') break;
        head[n++] = c;
    }
    head[n] = '\0';
    char cmd[16];
    long a = 0, b = 0, c = 0;
    unsigned long len = 0;
    if (sscanf(head, "%15s %ld %ld %ld %lu", cmd, &a, &b, &c, &len) != 5 || len > 64u * 1024 * 1024) {
        send_error(fd, "bad request");
        return true;
    }
    std::string body(len, '\0');
    if (len && !read_all(fd, &body[0], len)) return true;
    if (!strcmp(cmd, "CHAT")) do_chat(fd, a, b, c, body);
    else if (!strcmp(cmd, "EMBED")) do_embed(fd, body, a);
    else if (!strcmp(cmd, "INFO")) do_info(fd);
    else if (!strcmp(cmd, "LOAD")) do_load(fd, body);
    else if (!strcmp(cmd, "QUIT")) { logmsg("asked to stop"); return false; }
    else send_error(fd, std::string("unknown request ") + cmd);
    return true;
}

static int listen_socket()
{
    struct sockaddr_un a;
    memset(&a, 0, sizeof(a));
    a.sun_family = AF_UNIX;
    strncpy(a.sun_path, ROZAI_SOCKET, sizeof(a.sun_path) - 1);
    int probe = socket(AF_UNIX, SOCK_STREAM, 0);
    if (probe >= 0 && connect(probe, (struct sockaddr *)&a, sizeof(a)) == 0) {   // আরেকটা ইঞ্জিন চলছে
        close(probe);
        return -2;
    }
    if (probe >= 0) close(probe);
    unlink(ROZAI_SOCKET);
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) < 0 || listen(fd, 8) < 0) { close(fd); return -1; }
    return fd;
}

int main(int argc, char **argv)
{
    bool foreground = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-f") || !strcmp(argv[i], "--foreground")) foreground = true;
        else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            printf("rozaid - the AI engine for librozai (llama.cpp). Started by itself; see `help rozai`.\n"
                   "  -f   stay in the terminal and log there\n");
            return 0;
        }
    }
    signal(SIGPIPE, SIG_IGN);
    logf_ = foreground ? stderr : fopen(LOG_FILE, "w");
    read_conf();
    llama_log_set(llama_log, nullptr);
    llama_backend_init();

    int lfd = listen_socket();
    if (lfd == -2) { logmsg("another rozaid is running"); return 0; }
    if (lfd < 0) { logmsg("cannot listen on %s: %s", ROZAI_SOCKET, strerror(errno)); return 1; }
    logmsg("rozaid (llama.cpp) listening on %s, idle stop %d min", ROZAI_SOCKET, conf.idle_min);
    // মডেল আগেই লোড (প্রথম প্রশ্নের অপেক্ষা কমে); না থাকলে প্রথম অনুরোধে ভুলের কারণ যায়
    const char *np = getenv("ROZAI_NO_PRELOAD");      // ধাপ ৩৭ঘ: rozsearch চালু করলে চ্যাটের মডেল পরে (দরকার হলে)
    if (!np || strcmp(np, "1")) {
        std::string e = need_model();
        if (!e.empty()) logmsg("%s", e.c_str());
    }

    for (;;) {
        struct pollfd pf = { lfd, POLLIN, 0 };
        int r = poll(&pf, 1, conf.idle_min > 0 ? conf.idle_min * 60 * 1000 : -1);
        if (r == 0) { logmsg("idle for %d min - stopping (frees the RAM)", conf.idle_min); break; }
        if (r < 0) { if (errno == EINTR) continue; break; }
        int cfd = accept(lfd, nullptr, nullptr);
        if (cfd < 0) continue;
        bool go_on = serve(cfd);
        close(cfd);
        if (!go_on) break;
    }
    close(lfd);
    unlink(ROZAI_SOCKET);
    unload();
    unload_emb();
    llama_backend_free();
    return 0;
}
