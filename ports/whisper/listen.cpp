// rozOS — whisper-listen: মুখে বলে লেখা (whisper ধাপ গ) — whisper প্যাকেজের ভেতরের ইঞ্জিন
//
//   (মাইক) → stdin: 16 kHz mono s16le  →  whisper-listen -m MODEL [-l bn] [-t N] [--prompt TEXT] [--translate]
//   stdout-এ লাইন (প্রতিটা সাথে সাথে flush):
//     R               মডেল লোড শেষ, শুনছে
//     V <0-100>       মাইকের জোর (প্রতি ~200 ms)
//     S               কথা শুরু হলো
//     P <লেখা>        চলতি বাক্যের আন্দাজ (কথা চলার সময়, প্রায় প্রতি 2.5 সে)
//     F <লেখা>        বাক্য শেষ — চূড়ান্ত লেখা
//     E <বার্তা>      ভুল
//
// মডেল একবারই লোড হয় (প্রতিবার whisper চালালে turbo ৫ সে+ লাগত)। কথা আর চুপ থাকা চেনা হয় শব্দের
// জোর দিয়ে (চারপাশের আওয়াজের মাপ নিজে শিখে নেয়): ~0.7 সে চুপ থাকলে বা 20 সে হলে বাক্য শেষ।
// এনকোডারের মাপ (audio_ctx) বাক্যের দৈর্ঘ্য অনুযায়ী ছোট — ৩০ সে-র পুরো ঘর নয়, তাই অনেক দ্রুত।
// stdin আলাদা থ্রেডে পড়া হয়, যাতে whisper চলার সময়ও মাইকের শব্দ জমে (pipe ভরে না যায়)।
#include "whisper.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <unistd.h>

static std::mutex g_mu;
static std::vector<float> g_in;          // পড়া হয়েছে, এখনো প্রক্রিয়া হয়নি
static bool g_eof = false;
static size_t g_total = 0;                     // মোট কত নমুনা এল (মাইক চুপ কিনা বুঝতে)

static void reader()
{
    std::vector<int16_t> buf(1600);       // 100 ms
    for (;;) {
        ssize_t n = read(0, buf.data(), buf.size() * 2);
        if (n <= 0) break;
        size_t k = (size_t)n / 2;
        std::lock_guard<std::mutex> lk(g_mu);
        for (size_t i = 0; i < k; i++) g_in.push_back(buf[i] / 32768.0f);
        g_total += k;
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

static std::string run(whisper_context *ctx, const std::vector<float> &pcm, const char *lang, int threads,
                       const char *prompt, bool translate)
{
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
    // বাক্যের মাপ অনুযায়ী এনকোডার (৩০ সে = 1500); একটু বাড়তি জায়গা
    int ac = (int)(pcm.size() / 320) + 128;
    wp.audio_ctx = ac > 1500 ? 0 : ac;
    if (whisper_full(ctx, wp, pcm.data(), (int)pcm.size()) != 0) return std::string();
    std::string r;
    int n = whisper_full_n_segments(ctx);
    for (int i = 0; i < n; i++) r += whisper_full_get_segment_text(ctx, i);
    return r;
}

static void quiet_log(enum ggml_log_level, const char *, void *) {}

int main(int argc, char **argv)
{
    const char *model = nullptr, *lang = "auto", *prompt = nullptr;
    int threads = (int)sysconf(_SC_NPROCESSORS_ONLN);
    bool translate = false;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "-m" && i + 1 < argc) model = argv[++i];
        else if (a == "-l" && i + 1 < argc) lang = argv[++i];
        else if (a == "-t" && i + 1 < argc) threads = atoi(argv[++i]);
        else if (a == "--prompt" && i + 1 < argc) prompt = argv[++i];
        else if (a == "--translate") translate = true;
    }
    if (threads < 1) threads = 1;
    if (!model) { out("E", "no model (-m)"); return 2; }
    whisper_log_set(quiet_log, nullptr);
    whisper_context_params cp = whisper_context_default_params();
    whisper_context *ctx = whisper_init_from_file_with_params(model, cp);
    if (!ctx) { out("E", std::string("cannot load the model ") + model); return 1; }

    std::thread th(reader);
    th.detach();
    out("R", "");

    const size_t FRAME = 1600;                 // 100 ms
    std::vector<float> pre, utt;               // কথা শুরুর আগের 300 ms, চলতি বাক্য
    float floor_rms = 0.004f;                  // চারপাশের আওয়াজ (নিজে শেখে)
    bool speaking = false;
    int silent = 0, since_partial = 0, frames_v = 0;
    float vmax = 0;
    for (;;) {
        std::vector<float> fr;
        bool eof;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            eof = g_eof;
            if (g_in.size() >= FRAME) {
                fr.assign(g_in.begin(), g_in.begin() + FRAME);
                g_in.erase(g_in.begin(), g_in.begin() + FRAME);
            }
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
        double e = 0;
        for (float x : fr) e += x * x;
        float rms = (float)std::sqrt(e / FRAME);
        if (rms > vmax) vmax = rms;
        if (++frames_v >= 2) {                  // মিটার
            int v = (int)(std::sqrt(vmax) * 160);
            printf("V %d\n", v > 100 ? 100 : v);
            fflush(stdout);
            vmax = 0;
            frames_v = 0;
        }
        float thr = std::max(0.012f, floor_rms * 3.0f);
        bool voice = rms > thr;
        if (!speaking) {
            floor_rms = floor_rms * 0.95f + rms * 0.05f;          // চুপ থাকার সময়ের আওয়াজ শেখা
            if (floor_rms > 0.05f) floor_rms = 0.05f;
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
        bool done = silent >= 7 || utt.size() >= 16000 * 20;
        if (done) {
            std::vector<float> u(utt);
            if (silent >= 7 && u.size() > FRAME * 5) u.resize(u.size() - FRAME * 5);   // শেষের চুপ থাকা বাদ
            if (u.size() >= 16000 / 2) {
                std::vector<float> pad(u);
                if (pad.size() < 16000) pad.resize(16000, 0.0f);               // খুব ছোট হলে ১ সে
                out("F", run(ctx, pad, lang, threads, prompt, translate));
            } else out("F", "");
            speaking = false;
            utt.clear();
        } else if (since_partial >= 25 && utt.size() >= 16000) {              // ~2.5 সে পরপর আন্দাজ
            since_partial = 0;
            out("P", run(ctx, utt, lang, threads, prompt, translate));
        }
    }
    if (speaking && utt.size() >= 16000 / 2) out("F", run(ctx, utt, lang, threads, prompt, translate));
    whisper_free(ctx);
    return 0;
}
