/* rozOS — deldlg: ফাইল বা ফোল্ডার মোছার আগে "Are you sure?" জিজ্ঞাসা (ধাপ ২৪ক)
 *
 *   deldlg PATH      Yes চাপলে PATH মোছে (ফোল্ডার হলে ভেতরের সবকিছুসহ)
 *
 * ডেস্কটপের ডান-ক্লিক মেনুর "Delete..." এটা চালায় (Files-এর Delete-এর মতোই কাজ)।
 * তালা দেওয়া ফোল্ডার (.rozlock) মোছা যায় না — আগে Unlock করতে হয়।
 * ধাপ ৩৬ট: এখন Trash-এ সরায় (Files-এ গিয়ে ফেরত আনা যায়); অন্য ড্রাইভে হলে জিজ্ঞেস করে চিরতরে মোছে।
 *   deldlg --forever PATH   আগের মতো সরাসরি মোছা
 * ধাপ ৩৮ঘ: deldlg [--forever] PATH PATH ... — কয়েকটা একসাথে (ডেস্কটপে একাধিক বাছাই): একবারই জিজ্ঞাসা।
 * ফেরত: 0 = মোছা হয়েছে, 1 = বাতিল, 2 = ভুল। */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>
#include <rozgfx.h>
#include <rozui.h>
#include <rozlock.h>

static int remove_tree(const char *p)
{
    struct stat st;
    if (lstat(p, &st) != 0) return -1;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(p);
        struct dirent *de;
        static char names[64][256];
        int n, i, more = 1, rc = 0;
        /* Files-এর মতো: একবারে ৬৪টা নাম পড়ে মোছা (মুছতে মুছতে readdir নয়) */
        while (more && d) {
            n = 0;
            rewinddir(d);
            while ((de = readdir(d)) && n < 64) {
                if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
                snprintf(names[n++], 256, "%s", de->d_name);
            }
            more = n > 0;
            for (i = 0; i < n; i++) {
                char c[1300];
                snprintf(c, sizeof(c), "%s/%s", p, names[i]);
                if (rozlock_is_lockfile(c)) { errno = EPERM; rc = -1; more = 0; break; }
                if (remove_tree(c) < 0) { rc = -1; more = 0; break; }
            }
        }
        if (d) closedir(d);
        if (rc < 0) return -1;
        return rmdir(p);
    }
    return unlink(p);
}

/* ধাপ ৩৮ঘ: কয়েকটা জিনিস একসাথে — একবার জিজ্ঞাসা; তালা দেওয়া ফোল্ডার বাদ (জানিয়ে); Trash-এ না গেলে
 * (অন্য ড্রাইভ) শেষে একবার জিজ্ঞেস করে চিরতরে */
static int delete_many(char **paths, int n, int forever)
{
    char m[700];
    int i, locked = 0, failed = 0, nf = 0, bad = 0;
    char **left = (char **)calloc((size_t)n, sizeof(char *));
    if (!left) return 2;
    if (!forever) snprintf(m, sizeof(m), "Move these %d items to the Trash?", n);
    else snprintf(m, sizeof(m), "Are you sure you want to delete\nthese %d items for ever?", n);
    if (ui_msgbox_window("Delete", m, UI_MB_YESNO | (forever ? UI_MB_WARN : UI_MB_QUESTION)) != UI_YES) { free(left); return 1; }
    for (i = 0; i < n; i++) {
        struct stat st;
        if (lstat(paths[i], &st) != 0) continue;
        if (rozlock_is_lockfile(paths[i])) { locked++; continue; }
        if (!forever && ui_trash_put(paths[i]) == 0) continue;
        if (!forever) { left[nf++] = paths[i]; continue; }
        if (remove_tree(paths[i]) != 0) failed++;
    }
    if (nf) {
        snprintf(m, sizeof(m), "%d of them cannot go to the Trash\n(another drive).\n\nDelete them for ever instead?", nf);
        if (ui_msgbox_window("Delete", m, UI_MB_YESNO | UI_MB_WARN) == UI_YES)
            for (i = 0; i < nf; i++) if (remove_tree(left[i]) != 0) failed++;
    }
    free(left);
    if (locked || failed) {
        snprintf(m, sizeof(m), "%s%s", locked ? "Locked folders were not deleted - unlock them first.\n" : "",
                 failed ? "Some items could not be deleted." : "");
        ui_msgbox_window("Delete", m, UI_MB_OK | UI_MB_WARN);
        bad = 1;
    }
    return bad ? 2 : 0;
}

int main(int argc, char **argv)
{
    char m[700], shown[256];
    const char *path, *base;
    struct stat st;
    int isdir, r, forever = 0;

    if (argc > 2 && !strcmp(argv[1], "--forever")) { forever = 1; argv++; argc--; }   /* ধাপ ৩৬ট */
    if (argc < 2) {
        fprintf(stderr, "usage: deldlg [--forever] PATH [PATH ...]\n");
        return 2;
    }
    if (argc > 2) return delete_many(argv + 1, argc - 1, forever);   /* ধাপ ৩৮ঘ: কয়েকটা */
    path = argv[1];
    if (lstat(path, &st) != 0) {
        fprintf(stderr, "deldlg: %s: %s\n", path, strerror(errno));
        return 2;
    }
    isdir = S_ISDIR(st.st_mode);
    base = strrchr(path, '/');
    base = base ? base + 1 : path;
    snprintf(shown, sizeof(shown), "%.60s", base);
    /* ধাপ ২৪খ: আলাদা উইন্ডোর ভেতরে বাক্স নয় — বার্তাটাই নিজের উইন্ডো (ui_msgbox_window) */
    if (rozlock_is_lockfile(path)) {
        rozlock_display_name(path, shown, sizeof(shown));
        ui_msgbox_window("Delete", "A locked folder cannot be deleted.\nUnlock it first.", UI_MB_OK | UI_MB_WARN);
        return 1;
    }
    if (!forever) {                              /* ধাপ ৩৬ট: Trash-এ */
        snprintf(m, sizeof(m), isdir ? "Move the folder \"%s\"\nand everything in it to the Trash?"
                                     : "Move \"%s\" to the Trash?", shown);
        if (ui_msgbox_window("Delete", m, UI_MB_YESNO | UI_MB_QUESTION) != UI_YES) return 1;
        if (ui_trash_put(path) == 0) return 0;
        snprintf(m, sizeof(m), "\"%s\" cannot go to the Trash\n(%s).\n\nDelete it for ever instead?", shown,
                 errno == EXDEV ? "it is on another drive" : strerror(errno));
        if (ui_msgbox_window("Delete", m, UI_MB_YESNO | UI_MB_WARN) != UI_YES) return 1;
    } else {
    snprintf(m, sizeof(m), isdir ? "Are you sure you want to delete the folder\n\"%s\" and everything in it?"
                                 : "Are you sure you want to delete\n\"%s\"?", shown);
    if (ui_msgbox_window("Delete", m, UI_MB_YESNO | UI_MB_WARN) != UI_YES) {
        return 1;
    }
    }
    r = remove_tree(path);
    if (r != 0) {
        if (errno == EPERM) snprintf(m, sizeof(m), "Cannot delete everything:\nthere is a locked folder inside.\nUnlock it first.");
        else snprintf(m, sizeof(m), "Cannot delete \"%s\":\n%s", shown, strerror(errno));
        ui_msgbox_window("Delete", m, UI_MB_OK | UI_MB_ERROR);
        return 2;
    }
    return 0;
}
