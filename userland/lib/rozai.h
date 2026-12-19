/* rozOS — librozai: নিজের পিসিতে AI (ধাপ ৩৭খ) — C-তে সহজ ডাক, যেকোনো প্রোগ্রাম থেকে (tcc-তেও)
 *
 * কাজ করে "rozaid" দিয়ে — llama.cpp-র ইঞ্জিন, প্যাকেজ:  rozpkg install llama
 * মডেল একবার নামাতে হয়:                              rozai pull gemma3-4b
 * ইঞ্জিন একটাই চলে (মডেল একবারই RAM-এ), সব প্রোগ্রাম /tmp/.rozai দিয়ে কথা বলে; প্রথম ডাকে নিজে চালু হয়,
 * অনেকক্ষণ (ডিফল্ট ১০ মিনিট) কেউ না ডাকলে নিজে বন্ধ হয়ে RAM ছাড়ে। ইন্টারনেট লাগে না।
 *
 *   char *a = rozai_ask("Write a haiku about Dhaka");   // NULL = ভুল (rozai_error())
 *   puts(a); free(a);
 *
 * কয়েক বার্তার কথোপকথন আর টোকেনে টোকেনে উত্তর:
 *   rozai_msg m[2] = { { "system", "Answer in Bengali." }, { "user", "Hello!" } };
 *   rozai_chat(m, 2, NULL, print_piece, NULL);           // print_piece(piece, len, ud) প্রতিটা টুকরোয়
 *
 * লিংক: tcc prog.c -lrozai   (gcc: -lrozai)                      help rozai, cref rozai */
#ifndef ROZAI_H
#define ROZAI_H

#include <stddef.h>

#define ROZAI_SOCKET "/tmp/.rozai"

typedef struct rozai_msg {
    const char *role;              /* "system", "user", "assistant" */
    const char *content;
} rozai_msg;

typedef struct rozai_opts {
    int      max_tokens;           /* উত্তরের সর্বোচ্চ টোকেন (0 = ৫১২) */
    float    temperature;          /* ০ = সবসময় একই (greedy); ০.৭ সাধারণ (ঋণাত্মক = ডিফল্ট ০.৭) */
    unsigned seed;                 /* ০ = এলোমেলো */
} rozai_opts;

/* প্রতিটা নতুন টুকরো (UTF-8, একটা অক্ষর দুই টুকরোয় ভাগ হতে পারে)। শূন্য-নয় ফেরত দিলে উত্তর সেখানেই থামে। */
typedef int (*rozai_piece_fn)(const char *piece, int len, void *ud);
/* ৩৭ণ: len = 0 (piece = "") = মডেল এখন ভাবছে (Gemma 4) — ভাবনা আসে না, শুধু এই খবর; উত্তর পরে আসে */

/* কথোপকথন: msgs[0..n-1] (আগের সব বার্তা সহ) → মডেলের উত্তর on_piece-এ। opts NULL = ডিফল্ট।
 * ফেরত: কয়টা টোকেন এল (≥ ০), ভুলে < ০ (rozai_error())। ইঞ্জিন না চললে নিজে চালু করে (মডেল লোডে কয়েক সেকেন্ড)। */
int   rozai_chat(const rozai_msg *msgs, int n, const rozai_opts *opts, rozai_piece_fn on_piece, void *ud);

/* এক প্রশ্ন, পুরো উত্তর malloc-করা লেখায় (free করতে হবে); ভুলে NULL */
char *rozai_ask(const char *prompt);

/* লেখার embedding (L2-normalized): out-এ সর্বোচ্চ max সংখ্যা; ফেরত মাত্রা (dim), ভুলে < ০ */
int   rozai_embed(const char *text, float *out, int max);

/* ধাপ ৩৭ঘ: flags-এ ROZAI_EMBED_SEARCH = খোঁজার আলাদা মডেল (embeddinggemma — rozai pull embeddinggemma)
 * দিয়েই, না থাকলে ভুল (চ্যাটের মডেলে ফিরে যায় না)। flags ০ = rozai_embed-এর মতো (খোঁজার মডেল থাকলে সেটা,
 * নইলে চ্যাটের মডেল)। embeddinggemma-র নিয়মে লেখার আগে "task: search result | query: " (প্রশ্ন) বা
 * "title: NAME | text: " (ফাইলের লেখা) জুড়ে দিন। */
#define ROZAI_EMBED_SEARCH 1
int   rozai_embed_ex(const char *text, int flags, float *out, int max);

/* ধাপ ৩৭ঘ: ফাইলের নাম দেখে — খোঁজার (embedding) মডেল কিনা ("embed" আছে নামে); চ্যাটে চলে না */
int   rozai_is_embed_model(const char *file);

/* এখন কোন মডেল: model-এ ফাইলের নাম, n_ctx-এ context-এর মাপ (NULL চলে); ফেরত ০, ভুলে < ০ */
int   rozai_info(char *model, size_t model_size, int *n_ctx);

/* অন্য মডেল (ফাইলের পথ বা models ফোল্ডারের নাম) — ইঞ্জিন নতুনটা লোড করে; ফেরত ০ / < ০ */
int   rozai_load(const char *model);

/* কথা থেকে লেখা (whisper প্যাকেজ): WAV ফাইল → out-এ লেখা; ফেরত ০ / < ০ */
int   rozai_transcribe(const char *wav_path, char *out, size_t out_size);

/* ধাপ ৩৭ঙ: ছবি বা PDF থেকে লেখা (rozocr প্যাকেজ, OCR) → out-এ; ফেরত ০ / < ০ (লেখা না পেলে out খালি, ফেরত ০) */
int   rozai_ocr(const char *path, char *out, size_t out_size);

/* ইঞ্জিন বন্ধ (RAM ছাড়ে) — পরের ডাকে আবার চালু হয় */
int   rozai_stop(void);
/* ৩৭ঢ: 1 = ইঞ্জিন এখন চলছে (সংযোগ করে দেখা; চালু করে না), 0 = নয় */
int   rozai_running(void);

/* শেষ ভুলের কারণ (ইংরেজি এক লাইন) */
const char *rozai_error(void);

#endif
