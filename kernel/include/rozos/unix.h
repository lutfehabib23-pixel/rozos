/* rozOS — Unix domain socket (ধাপ ১৪), net/unix.c দেখুন */
#ifndef ROZOS_UNIX_H
#define ROZOS_UNIX_H

#include <stdint.h>
#include <stddef.h>
#include <rozos/vfs.h>

#define AF_UNIX_K      1
#define UNIX_PATH_MAX  108

/* ধাপ ৪০ছ: SCM_RIGHTS — sendmsg-এ পাঠানো fd-গুলোর description; বাইট-স্রোতের একটা জায়গার সাথে বাঁধা।
 * প্রতিটা f[i]-এ একটা করে ref থাকে (vfs_file_get); unix_scm_free সেগুলো ছাড়ে। */
#define UNIX_SCM_FDS   253                /* এক sendmsg-এ সর্বোচ্চ fd (Linux-এর SCM_MAX_FD) */
struct unix_scm {
    struct unix_scm *next;
    uint64_t pos;                         /* স্রোতের কত নম্বর বাইটের সাথে */
    size_t len;                           /* সেই sendmsg-এর কত বাইট (recvmsg এর পরে যায় না) */
    int n;
    struct file *f[UNIX_SCM_FDS];
};

int     unix_create(int type, struct vnode **out);
int     unix_is_vnode(struct vnode *vn);
int     unix_name(struct vnode *vn, int peer, char *out, size_t n);   /* ধাপ ৪১ঙ */
int     unix_bind(struct vnode *vn, const char *path);
int     unix_listen(struct vnode *vn, int backlog);
int     unix_connect(struct vnode *vn, const char *path);
int     unix_accept(struct vnode *vn, struct vnode **out, int nonblock);
int64_t unix_send(struct vnode *vn, const void *buf, size_t len, int dontwait);
int64_t unix_recv(struct vnode *vn, void *buf, size_t len, int dontwait);
/* ধাপ ৪০ছ */
int     unix_socketpair(int type, struct vnode *out[2]);
/* *scm স্রোতে বসলে *scm = NULL (মালিকানা socket-এর); বাকি থাকলে ডাকা জায়গা ছাড়ে। scm = NULL চলে */
int64_t unix_send_scm(struct vnode *vn, const void *buf, size_t len, int dontwait, struct unix_scm **scm);
/* fd-সহ বাইট পড়া হলে *scm (ডাকা জায়গা unix_scm_free করে); scm = NULL হলে সেই fd-গুলো বন্ধ হয়। peek = সরায় না, fd দেয় না */
int64_t unix_recv_scm(struct vnode *vn, void *buf, size_t len, int dontwait, int peek, struct unix_scm **scm);
void    unix_scm_free(struct unix_scm *scm);
int     unix_getopt(struct vnode *vn, int name, int32_t out[3]);   /* ধাপ ৪০থ: getsockopt(SOL_SOCKET) */
int     unix_shutdown(struct vnode *vn, int how);
int     unix_set_nonblock(struct vnode *vn, int on);

#endif
