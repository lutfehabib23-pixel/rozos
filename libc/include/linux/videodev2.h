/* rozOS — linux/videodev2.h: ক্যামেরা, /dev/video0 (ধাপ ৪২ছ)
 *
 * Video4Linux2-এর যে অংশ rozOS চেনে: ধরন আর মাপ জানা, বাছা, আর V4L2_MEMORY_USERPTR দিয়ে ছবি নেওয়া।
 * নেই: mmap (V4L2_MEMORY_MMAP), read(), উজ্জ্বলতা ইত্যাদির নিয়ন্ত্রণ। উদাহরণ: `help camera`। */
#ifndef _LINUX_VIDEODEV2_H
#define _LINUX_VIDEODEV2_H

#include <stdint.h>
#include <sys/time.h>
#include <sys/ioctl.h>

#ifdef __cplusplus
extern "C" {
#endif

#define v4l2_fourcc(a, b, c, d) \
    ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))
#define V4L2_PIX_FMT_YUYV  v4l2_fourcc('Y', 'U', 'Y', 'V')
#define V4L2_PIX_FMT_MJPEG v4l2_fourcc('M', 'J', 'P', 'G')

#define V4L2_CAP_VIDEO_CAPTURE 0x00000001
#define V4L2_CAP_STREAMING     0x04000000
#define V4L2_CAP_DEVICE_CAPS   0x80000000
#define V4L2_CAP_TIMEPERFRAME  0x1000
#define V4L2_FMT_FLAG_COMPRESSED 0x0001
#define V4L2_BUF_FLAG_QUEUED   0x00000002
#define V4L2_BUF_FLAG_ERROR    0x00000040
#define V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC 0x00002000
#define V4L2_BUF_CAP_SUPPORTS_USERPTR 0x00000002
#define V4L2_INPUT_TYPE_CAMERA 2

enum v4l2_buf_type { V4L2_BUF_TYPE_VIDEO_CAPTURE = 1 };
enum v4l2_memory { V4L2_MEMORY_MMAP = 1, V4L2_MEMORY_USERPTR = 2 };
enum v4l2_field { V4L2_FIELD_ANY = 0, V4L2_FIELD_NONE = 1 };
enum v4l2_colorspace { V4L2_COLORSPACE_DEFAULT = 0, V4L2_COLORSPACE_SRGB = 8 };
enum v4l2_frmsizetypes { V4L2_FRMSIZE_TYPE_DISCRETE = 1 };
enum v4l2_frmivaltypes { V4L2_FRMIVAL_TYPE_DISCRETE = 1 };

struct v4l2_fract { uint32_t numerator, denominator; };

struct v4l2_capability {
    uint8_t driver[16], card[32], bus_info[32];
    uint32_t version, capabilities, device_caps, reserved[3];
};
struct v4l2_fmtdesc {
    uint32_t index, type, flags;
    uint8_t description[32];
    uint32_t pixelformat, mbus_code, reserved[3];
};
struct v4l2_pix_format {
    uint32_t width, height, pixelformat, field, bytesperline, sizeimage, colorspace, priv, flags, ycbcr_enc,
             quantization, xfer_func;
};
struct v4l2_format {
    uint32_t type;
    union {
        struct v4l2_pix_format pix;
        uint8_t raw_data[200];
        uint64_t __align;
    } fmt;
};
struct v4l2_requestbuffers { uint32_t count, type, memory, capabilities; uint8_t flags, reserved[3]; };
struct v4l2_timecode { uint32_t type, flags; uint8_t frames, seconds, minutes, hours, userbits[4]; };
struct v4l2_buffer {
    uint32_t index, type, bytesused, flags, field;
    struct timeval timestamp;
    struct v4l2_timecode timecode;
    uint32_t sequence, memory;
    union { uint32_t offset; unsigned long userptr; void *planes; int32_t fd; } m;
    uint32_t length, reserved2;
    union { int32_t request_fd; uint32_t reserved; };
};
struct v4l2_captureparm {
    uint32_t capability, capturemode;
    struct v4l2_fract timeperframe;
    uint32_t extendedmode, readbuffers, reserved[4];
};
struct v4l2_streamparm {
    uint32_t type;
    union { struct v4l2_captureparm capture; uint8_t raw_data[200]; } parm;
};
struct v4l2_input {
    uint32_t index;
    uint8_t name[32];
    uint32_t type, audioset, tuner;
    uint64_t std;
    uint32_t status, capabilities, reserved[3];
};
struct v4l2_frmsize_discrete { uint32_t width, height; };
struct v4l2_frmsize_stepwise { uint32_t min_width, max_width, step_width, min_height, max_height, step_height; };
struct v4l2_frmsizeenum {
    uint32_t index, pixel_format, type;
    union { struct v4l2_frmsize_discrete discrete; struct v4l2_frmsize_stepwise stepwise; };
    uint32_t reserved[2];
};
struct v4l2_frmival_stepwise { struct v4l2_fract min, max, step; };
struct v4l2_frmivalenum {
    uint32_t index, pixel_format, width, height, type;
    union { struct v4l2_fract discrete; struct v4l2_frmival_stepwise stepwise; };
    uint32_t reserved[2];
};

#define VIDIOC_QUERYCAP            0x80685600UL
#define VIDIOC_ENUM_FMT            0xC0405602UL
#define VIDIOC_G_FMT               0xC0D05604UL
#define VIDIOC_S_FMT               0xC0D05605UL
#define VIDIOC_REQBUFS             0xC0145608UL
#define VIDIOC_QBUF                0xC058560FUL
#define VIDIOC_DQBUF               0xC0585611UL
#define VIDIOC_STREAMON            0x40045612UL
#define VIDIOC_STREAMOFF           0x40045613UL
#define VIDIOC_G_PARM              0xC0CC5615UL
#define VIDIOC_S_PARM              0xC0CC5616UL
#define VIDIOC_ENUMINPUT           0xC050561AUL
#define VIDIOC_G_INPUT             0x80045626UL
#define VIDIOC_S_INPUT             0xC0045627UL
#define VIDIOC_TRY_FMT             0xC0D05640UL
#define VIDIOC_ENUM_FRAMESIZES     0xC02C564AUL
#define VIDIOC_ENUM_FRAMEINTERVALS 0xC034564BUL

#ifdef __cplusplus
}
#endif
#endif
