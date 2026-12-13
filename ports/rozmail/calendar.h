/* rozmail 2.0 ভাগ ২ — Calendar: appointment, Day/Week/Month, reminder, .ics, মেইলের আমন্ত্রণ
 *
 * সব ঘটনা ~/.config/rozmail/calendar.ics-এ (মানক iCalendar, অন্য প্রোগ্রামেও খোলে) — শুধু এই কম্পিউটারে।
 * সময় UTC-তে রাখা (DTSTART:...Z), দেখানো স্থানীয় সময়ে (mc_local_offset)। */
#ifndef ROZMAIL_CALENDAR_H
#define ROZMAIL_CALENDAR_H

#include <stddef.h>
#include <rozgfx.h>
#include <rozui.h>

struct cal_ev {
    char uid[96];
    char title[160], loc[160], org[200], notes[1200];
    long start, end;            /* UTC সেকেন্ড; সারাদিন হলে স্থানীয় মধ্যরাত (end = শেষ দিনের পরের মধ্যরাত) */
    int allday, color;          /* color 0..5 */
    int remind;                 /* কত মিনিট আগে; -1 = নেই */
    int rrule;                  /* 0 নেই, 1 রোজ, 2 সাপ্তাহিক, 3 মাসিক, 4 বার্ষিক */
    long until;                 /* পুনরাবৃত্তির শেষ (0 = চলতেই থাকে) */
    int status;                 /* 0 ঠিক, 1 Tentative (আমন্ত্রণ) */
};

void cal_set_fonts(gfx_font *font, gfx_font *small, gfx_font *bold, gfx_font *sbold, gfx_font *big);
int  cal_load(void);                         /* ফাইল বদলালে আবার পড়ে; ঘটনার সংখ্যা */
int  cal_save(void);
int  cal_import(const char *path, int *added);
int  cal_export(const char *path);

/* জানালা */
int  cal_ribbon(ui_ctx *u, int x, int y, int w, const char **hint);         /* Calendar-এর ribbon (কার্ডসহ) */
void cal_draw(ui_ctx *u, int x, int y, int w, int h, const char **hint);   /* বাঁয়ে ছোট মাস + মূল দৃশ্য */
int  cal_dialog_open(void);
void cal_dialog(ui_ctx *u, const char **hint);                             /* খোলা থাকলে সবার শেষে আঁকা */
void cal_new_event(long start);                                            /* 0 = আজ, পরের পুরো ঘণ্টা */
void cal_goto(long t);

/* পরের appointment (ওপরের সারি): ১ = আছে; out = "Lunch with Aiko · in 30 min" */
int  cal_next_text(long now, char *out, size_t size, long *when);

/* reminder (tray): এখন জানানোর মতো কিছু থাকলে ১ — ev আর ঘটনার শুরু */
int  cal_reminder_due(long now, struct cal_ev *ev, long *occ_start);
int  cal_remind_window(const char *uid, long occ_start);                   /* rozmail --remind */

/* মেইলের আমন্ত্রণ (.ics): প্রথম VEVENT; method = REQUEST/CANCEL/... */
int  cal_parse_invite(const char *ics, size_t n, struct cal_ev *ev, char *method, size_t msize);
int  cal_has_uid(const char *uid);
int  cal_add_event(const struct cal_ev *ev);                               /* একই UID থাকলে বদলায় */
int  cal_remove_uid(const char *uid);
/* RSVP-র উত্তর: METHOD:REPLY ics লেখা (path-এ) */
int  cal_write_reply(const char *path, const struct cal_ev *ev, const char *me, const char *partstat);
void cal_format_when(const struct cal_ev *ev, long s, long e, char *out, size_t size);

#endif
