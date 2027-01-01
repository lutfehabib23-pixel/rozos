/* rozOS — rozwm (window server) আর অ্যাপের মধ্যে কথা বলার নিয়ম (ধাপ ১৪)
 *
 * পথ: Unix socket ROZWM_SOCKET। প্রতিটা বার্তা একই মাপের (struct wm_msg, 96 বাইট) — stream
 * থেকে টুকরো এলে জমিয়ে পুরো হলে পড়া হয়।
 *
 * অ্যাপ → rozwm                         rozwm → অ্যাপ
 *   WM_HELLO     a = pid                  WM_CREATED  win, a=w b=h c=stride
 *   WM_CREATE    a=w b=h c=x d=y (−1 =         text = shm-এর নাম (পিক্সেল এখানে, 0xAARRGGBB)
 *                নিজে বাছো), flags, text=শিরোনাম  WM_KEY      a = কী (ASCII বা GFX_KEY_*)
 *   WM_DAMAGE    win, a b c d = x y w h      WM_MOUSE    flags = GFX_EV_MOUSE_*, a,b = x,y
 *   WM_TITLE     win, text                       (উইন্ডোর ভেতরের স্থানাঙ্ক), c = buttons,
 *   WM_DESTROY   win                              d = button বা wheel (HWHEEL-এ পাশের)
 *   WM_QUIT      a = 't'/'r'/'p' — ডেস্কটপ বন্ধ (textmode কমান্ড)
 *   WM_KEEP_OPEN win — ধাপ ১৪খ: [X]-এর পর অ্যাপ প্রশ্ন করছে ("Save?"),
 *                ৩ সেকেন্ডের kill বাতিল
 *   WM_SETSIZE   win, a=w b=h — ধাপ ৩২ক: অ্যাপ নিজে মাপ বদলাতে চায় (SDL, ভিডিও);
 *                rozwm পর্দায় আঁটিয়ে WM_RESIZE দিয়ে আসল মাপ জানায়
 *   WM_DRAG_START win, text = দেখানোর নাম — ধাপ ৩৩ঞ: বাঁ বোতাম চেপে টানা শুরু (জিনিসের তালিকা
 *                আগেই ROZWM_DND_FILE-এ, প্রতি লাইনে একটা পথ); rozwm মাউস নেয়, ছাড়লে
 *                নিচের জানালায় WM_DROP (বা ডেস্কটপে নিজে সরায়/কপি করে)
 *   WM_CURSOR    win, a = GFX_CURSOR_* — ধাপ ৪০থ: জানালার ভেতরে তীরের চেহারা
 *                                         WM_DROP     ধাপ ৩৩ঞ: a,b = x,y (জানালার ভেতরে), c = mods
 *                                                     (GFX_MOD_*), text = নাম; তালিকা ROZWM_DND_FILE-এ
 *                                         WM_CLOSE    [X] চাপা হয়েছে (৩ সেকেন্ডে না গেলে kill)
 *                                         WM_RESIZE   a=w b=h (বাফার একই; শুধু মাপ বদলায়)
 *                                         WM_FOCUS    a = 1 সামনে / 0 পেছনে
 *                                         WM_RAWKEY   ধাপ ১৮ক: a = কাঁচা কী-ঘটনা (/dev/keyev-এর
 *                                                     int32: চাপা/ছাড়া), সামনের উইন্ডোতে
 *
 * পিক্সেল-বাফার: rozwm shm_open দিয়ে বানায়, পর্দার মাপের (stride = পর্দার চওড়া), তাই
 * মাপ বদলালেও নতুন বাফার লাগে না। অ্যাপ আঁকে, তারপর WM_DAMAGE পাঠায়; rozwm নিজের
 * back buffer-এ সাজিয়ে পর্দায় কপি করে (কখনো আধা-আঁকা ছবি পর্দায় যায় না — ঝিকমিক নেই)। */
#ifndef ROZWM_PROTO_H
#define ROZWM_PROTO_H

#include <stdint.h>

#define ROZWM_SOCKET "/tmp/.rozwm"
#define ROZWM_SIGNOUT 10            /* ধাপ ৪২প: rozwm-এর exit code — Start > Sign out */
#define ROZWM_DND_FILE "/tmp/.rozdnd"  /* ধাপ ৩৩ঞ: টেনে আনা জিনিসের পথ, প্রতি লাইনে একটা */

enum {
    WM_HELLO = 1, WM_CREATE, WM_DAMAGE, WM_TITLE, WM_DESTROY,
    WM_QUIT,                       /* a = 't' টেক্সট মোড, 'r' restart, 'p' poweroff, 'l' পর্দা লক (textmode প্রোগ্রাম) */
    WM_KEEP_OPEN,                  /* ধাপ ১৪খ: WM_CLOSE-এর পর জোর করে বন্ধ করা বাতিল */
    WM_SETSIZE,                    /* ধাপ ৩২ক: a=w b=h — অ্যাপের চাওয়া মাপ (উত্তর WM_RESIZE) */
    WM_DRAG_START,                 /* ধাপ ৩৩ঞ: text = নাম; তালিকা ROZWM_DND_FILE-এ */
    WM_CTITLE,                     /* ধাপ ৩৮ঞ: a=1 — শিরোনাম-ফিতা অ্যাপ নিজে আঁকে (ট্যাব, — □ ✕); জানালা ওপরে
                                    * TITLE_H বাড়ে (উত্তর WM_RESIZE) */
    WM_WINACT,                     /* ধাপ ৩৮ঞ: a = WMA_MOVE (টেনে সরানো শুরু), WMA_MIN, WMA_MAX (বড়/আগের মাপ), WMA_CLOSE */
    WM_CURSOR,                     /* ধাপ ৪০থ: a = GFX_CURSOR_* — এই জানালার ভেতরে মাউসের তীরের চেহারা */
    WM_CREATED = 100, WM_KEY, WM_MOUSE, WM_CLOSE, WM_RESIZE, WM_FOCUS,
    WM_RAWKEY,                     /* ধাপ ১৮ক */
    WM_DROP                        /* ধাপ ৩৩ঞ: a,b = x,y, c = mods, text = নাম */
};

#define WMA_MOVE  1
#define WMA_MIN   2
#define WMA_MAX   3
#define WMA_CLOSE 4

/* WM_CREATE flags */
#define WMF_FIXED_SIZE 0x01        /* মাপ বদলানো যাবে না */
#define WMF_CENTER     0x02        /* পর্দার মাঝখানে */
#define WMF_FULLSCREEN 0x04        /* ধাপ ৩৬ঝ: পুরো পর্দা, ফ্রেম/প্যানেল/taskbar ছাড়া, সবার ওপরে; সব মাউস আর
                                     * কী এই জানালায় (screen saver — rozsaver প্যাকেজ) */

struct wm_msg {
    uint32_t type;
    uint32_t win;
    int32_t a, b, c, d;
    uint32_t flags;
    uint32_t reserved;
    char text[64];
};

#endif
