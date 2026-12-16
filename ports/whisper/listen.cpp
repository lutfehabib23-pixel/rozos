// rozOS — whisper-listen: মুখে বলে লেখা (whisper ধাপ গ) — whisper প্যাকেজের ভেতরের ইঞ্জিন
//
//   (মাইক) → stdin: 16 kHz mono s16le  →  whisper-listen -m MODEL [-l bn] [-t N] [--prompt TEXT] [--translate]
//   stdout-এ লাইন (প্রতিটা সাথে সাথে flush):
//     R               মডেল লোড শেষ, শুনছে
//     V <0-100>       মাইকের জোর (প্রতি ~200 ms)
//     S               কথা শুরু হলো
//     P <লেখা>        চলতি বাক্যের আন্দাজ (কথা চলার সময়, প্রায় প্রতি 2.5 সে)
//     W               বাক্য শেষ, whisper লিখছে (১.৯.৬-৬)
//     K <লেখা>        push-to-talk-এর বাক্য (SIGUSR1 = কী চাপা, SIGUSR2 = ছাড়া) — Rozy (১.৯.৬-৭)
//   Rozy-র জন্য (১.৯.৬-৭): --gate R (কথা শুরু হতে অন্তত এই জোর — দূরের শব্দে whisper নয়),
//   --max-utt S (বাক্যের সর্বোচ্চ সেকেন্ড), --no-partial (P নয়)
//   --gate-rel K (১.৯.৬-৯): কথা শুরু হতে চারপাশের আওয়াজের K গুণ জোর (মাইক যত জোরেই হোক — দূরের শব্দ
//   আওয়াজের কাছাকাছি থাকে); V লাইনে দ্বিতীয় সংখ্যা = সেই সীমা (মিটারের লাল দাগ)
//   --fast (১.৯.৬-১০, Rozy): ছোট কথায় ছোট encoder (audio_ctx), temperature fallback বন্ধ, এক segment;
//   whisper ব্যস্ত থাকার সময় ১০ সে-র বেশি জমলে পুরোনোটা বাদ
//   SIGWINCH = পরের ১.৮ সে-র শব্দ বাদ (Rozy নিজে "Yes, I'm listening" বাজাচ্ছে — সেটা যেন কমান্ড না হয়) (১.৯.৬-৮)
//     F <লেখা>        বাক্য শেষ — চূড়ান্ত লেখা
//     E <বার্তা>      ভুল
//
// মডেল একবারই লোড হয় (প্রতিবার whisper চালালে turbo ৫ সে+ লাগত)। কথা আর চুপ থাকা চেনা হয় শব্দের
// জোর দিয়ে (চারপাশের আওয়াজের মাপ নিজে শিখে নেয়): ~0.7 সে চুপ থাকলে বা 20 সে হলে বাক্য শেষ।
// এনকোডারের মাপ (audio_ctx) বাক্যের দৈর্ঘ্য অনুযায়ী ছোট — ৩০ সে-র পুরো ঘর নয়, তাই অনেক দ্রুত।
// ১.৯.৬-৬: এনকোডারের পুরো ঘর (আগে audio_ctx ছোট ছিল — turbo প্রায়ই ফাঁকা/ভুল লেখা দিত); নিচু গলার জন্য
// বাক্যের জোর বাড়ানো (normalize); [BLANK_AUDIO]/(music) জাতীয় চিহ্ন বাদ; আন্দাজ (P) শুধু whisper যথেষ্ট
// দ্রুত হলে; প্রতিটা বাক্যের মাপ/সময়/লেখা /tmp/rozvoice-live.log-এ (সমস্যা খুঁজতে)।
// stdin আলাদা থ্রেডে পড়া হয়, যাতে whisper চলার সময়ও মাইকের শব্দ জমে (pipe ভরে না যায়)।
#include "whisper.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <unistd.h>
#include <csignal>

static std::mutex g_mu;
static std::vector<float> g_in;          // পড়া হয়েছে, এখনো প্রক্রিয়া হয়নি
static bool g_eof = false;
static size_t g_total = 0;                     // মোট কত নমুনা এল (মাইক চুপ কিনা বুঝতে)

static void reader()
{
    std::vector<unsigned char> buf(3201);  // 100 ms (+ আগের বিজোড় বাইট)
    size_t have = 0;
    for (;;) {
        ssize_t n = read(0, buf.data() + have, 3200);
        if (n <= 0) break;
        have += (size_t)n;
        size_t k = have / 2;                // pipe বিজোড় বাইট দিলেও নমুনার সীমা না সরে
        std::lock_guard<std::mutex> lk(g_mu);
        for (size_t i = 0; i < k; i++) g_in.push_back((int16_t)(buf[2 * i] | buf[2 * i + 1] << 8) / 32768.0f);
        g_total += k;
        if (have & 1) buf[0] = buf[have - 1];
        have &= 1;
    }
    std::lock_guard<std::mutex> lk(g_mu);
    g_eof = true;
}

static void out(const char *tag, const std::string &s)
{
    std::string t;
    for (char c : s) t += (c == '\n' || c == '\r') ? ' ' : c;
    size_t a = t.find_first_not_of(' ');
    printf("%s %s\n", tag, a == std::string::npos ? "" : t.c_str() + a);
    fflush(stdout);
}

static volatile sig_atomic_t g_ptt_down, g_ptt_up;   // push-to-talk (Rozy: Win+V)
static void on_usr1(int) { g_ptt_down = 1; }
static void on_usr2(int) { g_ptt_up = 1; }
static volatile sig_atomic_t g_mute;
static void on_winch(int) { g_mute = 1; }

static bool g_fast;                     // --fast (Rozy)
static FILE *g_log;                     // /tmp/rozvoice-live.log
static long g_last_ms = 0;              // শেষ whisper চালাতে কত ms লাগল

static long now_ms()
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

// [BLANK_AUDIO], (music), [Music] — whisper-এর চিহ্ন, লেখা নয়
static std::string clean(const std::string &in)
{
    std::string r;
    int depth = 0;
    for (char c : in) {
        if (c == '[' || c == '(') { depth++; continue; }
        if ((c == ']' || c == ')') && depth > 0) { depth--; continue; }
        if (!depth) r += c;
    }
    size_t a = r.find_first_not_of(' '), b = r.find_last_not_of(' ');
    return a == std::string::npos ? std::string() : r.substr(a, b - a + 1);
}

static std::string run(whisper_context *ctx, const std::vector<float> &pcm0, const char *lang, int threads,
                       const char *prompt, bool translate)
{
    std::vector<float> pcm(pcm0);
    float peak = 0;
    for (float x : pcm) peak = std::max(peak, std::fabs(x));
    float gain = peak > 0.0001f && peak < 0.5f ? std::min(0.7f / peak, 20.0f) : 1.0f;   // নিচু গলা জোরে
    if (gain != 1.0f) for (float &x : pcm) x *= gain;
    long t0 = now_ms();
    whisper_full_params wp = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
    wp.n_threads = threads;
    wp.language = lang;
    wp.translate = translate;
    wp.print_progress = false;
    wp.print_realtime = false;
    wp.print_special = false;
    wp.print_timestamps = false;
    wp.no_context = true;
    wp.single_segment = false;
    wp.suppress_blank = true;
    wp.no_timestamps = true;
    wp.initial_prompt = prompt && prompt[0] ? prompt : nullptr;
    wp.audio_ctx = 0;                    // পুরো ঘর (ছোট করলে turbo ফাঁকা লেখা দিত)
    if (g_fast) {                        // Rozy: ৩০ সে-র ঘর নয় — কথার মাপের ১.৫ গুণ + বাড়তি (অন্তত ৩৮৪ ≈ ৭.৭ সে)
        int ac = (int)(pcm.size() / 320 * 3 / 2) + 256;
        wp.audio_ctx = ac < 384 ? 384 : ac > 1500 ? 0 : ac;
        wp.temperature_inc = 0.0f;       // ভুল মনে হলে আবার আবার লেখা নয় (প্রতিবার কয়েক সেকেন্ড)
        wp.single_segment = true;
    }
    int rc = whisper_full(ctx, wp, pcm.data(), (int)pcm.size());
    std::string r;
    if (rc == 0) {
        int n = whisper_full_n_segments(ctx);
        for (int i = 0; i < n; i++) r += whisper_full_get_segment_text(ctx, i);
    }
    g_last_ms = now_ms() - t0;
    std::string c = clean(r);
    if (g_log) {
        fprintf(g_log, "%.1f s audio, peak %.3f, gain %.1f, whisper %ld ms, rc %d: %s\n",
                pcm.size() / 16000.0, peak, gain, g_last_ms, rc, r.c_str());
        fflush(g_log);
    }
    return c;
}

static void quiet_log(enum ggml_log_level, const char *, void *) {}

int main(int argc, char **argv)
{
    const char *model = nullptr, *lang = "auto", *prompt = nullptr;
    int threads = (int)sysconf(_SC_NPROCESSORS_ONLN);
    bool translate = false, partial = true;
    float gate = 0.0f, gate_rel = 0.0f;
    int max_utt = 20;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "-m" && i + 1 < argc) model = argv[++i];
        else if (a == "-l" && i + 1 < argc) lang = argv[++i];
        else if (a == "-t" && i + 1 < argc) threads = atoi(argv[++i]);
        else if (a == "--prompt" && i + 1 < argc) prompt = argv[++i];
        else if (a == "--translate") translate = true;
        else if (a == "--gate" && i + 1 < argc) gate = (float)atof(argv[++i]);
        else if (a == "--gate-rel" && i + 1 < argc) gate_rel = (float)atof(argv[++i]);
        else if (a == "--max-utt" && i + 1 < argc) max_utt = atoi(argv[++i]);
        else if (a == "--no-partial") partial = false;
        else if (a == "--fast") g_fast = true;
    }
    if (threads < 1) threads = 1;
    if (max_utt < 2 || max_utt > 30) max_utt = 20;
    {
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = on_usr1; sa.sa_flags = SA_RESTART; sigaction(SIGUSR1, &sa, nullptr);
        sa.sa_handler = on_usr2; sigaction(SIGUSR2, &sa, nullptr);
        sa.sa_handler = on_winch; sigaction(SIGWINCH, &sa, nullptr);
    }
    if (!model) { out("E", "no model (-m)"); return 2; }
    whisper_log_set(quiet_log, nullptr);
    whisper_context_params cp = whisper_context_default_params();
    whisper_context *ctx = whisper_init_from_file_with_params(model, cp);
    if (!ctx) { out("E", std::string("cannot load the model ") + model); return 1; }

    std::thread th(reader);
    th.detach();
    g_log = fopen("/tmp/rozvoice-live.log", "w");
    if (g_log) { fprintf(g_log, "model %s, lang %s, threads %d\n", model, lang, threads); fflush(g_log); }
    out("R", "");

    const size_t FRAME = 1600;                 // 100 ms
    std::vector<float> pre, utt;               // কথা শুরুর আগের 300 ms, চলতি বাক্য
    float floor_rms = 0.004f;                  // চারপাশের আওয়াজ (নিজে শেখে)
    bool speaking = false, ptt = false;
    int mute_frames = 0;
    int silent = 0, since_partial = 0, frames_v = 0;
    float vmax = 0;
    for (;;) {
        std::vector<float> fr;
        bool eof;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            eof = g_eof;
            if (g_fast && !ptt && g_in.size() > (size_t)16000 * 10)              // ব্যস্ত ছিল: পুরোনো জমা বাদ, শেষ ২ সে থাকে
                g_in.erase(g_in.begin(), g_in.end() - 16000 * 2);
            if (g_in.size() >= FRAME) {
                fr.assign(g_in.begin(), g_in.begin() + FRAME);
                g_in.erase(g_in.begin(), g_in.begin() + FRAME);
            }
        }
        if (g_ptt_down) {                       // কী চাপা: এখনই বাক্য শুরু (জোরের সীমা ছাড়া)
            g_ptt_down = 0;
            g_ptt_up = 0;
            if (!speaking) { speaking = true; utt = pre; pre.clear(); out("S", ""); }
            ptt = true;
            silent = 0;
        }
        if (fr.empty()) {
            if (eof) {
                size_t tot;
                { std::lock_guard<std::mutex> lk(g_mu); tot = g_total; }
                if (tot == 0) out("E", "No sound from the microphone (help sound)");
                break;
            }
            usleep(20000);
            continue;
        }
        if (g_mute) {                           // Rozy-র নিজের উত্তর বাজছে
            g_mute = 0;
            mute_frames = 18;
            if (!ptt) { speaking = false; utt.clear(); pre.clear(); silent = 0; }
        }
        if (mute_frames > 0) { mute_frames--; continue; }
        double e = 0;
        for (float x : fr) e += x * x;
        float rms = (float)std::sqrt(e / FRAME);
        if (rms > vmax) vmax = rms;
        float gate_eff = std::max(gate, gate_rel > 0 ? floor_rms * gate_rel : 0.0f);   // ১.৯.৬-৯
        if (++frames_v >= 2) {                  // মিটার
            int v = (int)(std::sqrt(vmax) * 160), gv = (int)(std::sqrt(std::max(gate_eff, floor_rms * 2.5f)) * 160);
            if (gate_eff > 0) printf("V %d %d\n", v > 100 ? 100 : v, gv > 100 ? 100 : gv);
            else printf("V %d\n", v > 100 ? 100 : v);
            fflush(stdout);
            vmax = 0;
            frames_v = 0;
        }
        float thr = std::max(0.006f, floor_rms * 2.5f);         // নিচু মাইকও ধরা পড়ে
        bool voice = rms > thr;
        if (!speaking) {
            voice = voice && rms > gate_eff;                          // কাছের জোরালো শব্দেই শুরু
            if (rms < floor_rms) floor_rms = floor_rms * 0.9f + rms * 0.1f;   // চুপ থাকার সময়ের আওয়াজ শেখা:
            else floor_rms = floor_rms * 0.995f + rms * 0.005f;               // নামে দ্রুত, ওঠে ধীরে (কথা/TV-তে নয়)
            if (floor_rms > 0.05f) floor_rms = 0.05f;
            if (floor_rms < 0.0015f) floor_rms = 0.0015f;
            pre.insert(pre.end(), fr.begin(), fr.end());
            if (pre.size() > FRAME * 3) pre.erase(pre.begin(), pre.end() - FRAME * 3);
            if (voice) {
                speaking = true;
                utt = pre;
                pre.clear();
                silent = 0;
                since_partial = 0;
                out("S", "");
            }
            continue;
        }
        utt.insert(utt.end(), fr.begin(), fr.end());
        silent = voice ? 0 : silent + 1;
        since_partial++;
        if (ptt) {                              // কী ছাড়া পর্যন্ত (সর্বোচ্চ ৩০ সে) — তারপর K
            if (g_ptt_up || utt.size() >= 16000 * 30) {
                g_ptt_up = 0;
                ptt = false;
                std::vector<float> pad(utt);
                if (pad.size() < 16000) pad.resize(16000, 0.0f);
                out("W", "");
                out("K", run(ctx, pad, lang, threads, prompt, translate));
                speaking = false;
                utt.clear();
            }
            continue;
        }
        bool done = silent >= 7 || utt.size() >= (size_t)16000 * max_utt;
        if (done) {
            std::vector<float> u(utt);
            if (silent >= 7 && u.size() > FRAME * 5) u.resize(u.size() - FRAME * 5);   // শেষের চুপ থাকা বাদ
            if (u.size() >= 16000 / 2) {
                std::vector<float> pad(u);
                if (pad.size() < 16000) pad.resize(16000, 0.0f);               // খুব ছোট হলে ১ সে
                out("W", "");                                                    // লেখা হচ্ছে (turbo-তে কয়েক সে)
                out("F", run(ctx, pad, lang, threads, prompt, translate));
            } else out("F", "");
            speaking = false;
            utt.clear();
        } else if (partial && since_partial >= 25 && utt.size() >= 16000 && utt.size() <= 16000 * 12 &&
                   g_last_ms < 1500) {                     // ~2.5 সে পরপর আন্দাজ — শুধু whisper দ্রুত হলে
            since_partial = 0;
            out("P", run(ctx, utt, lang, threads, prompt, translate));
        }
    }
    if (speaking && utt.size() >= 16000 / 2) out("F", run(ctx, utt, lang, threads, prompt, translate));
    whisper_free(ctx);
    if (g_log) fclose(g_log);
    return 0;
}
