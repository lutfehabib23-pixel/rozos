/* rozlibc — sys/soundcard.h (ধাপ ৩৩খ): OSS-এর মতো শব্দ — /dev/dsp আর /dev/mixer
 *
 *   int fd = open("/dev/dsp", O_WRONLY);
 *   int fmt = AFMT_S16_LE, ch = 2, hz = 48000;
 *   ioctl(fd, SNDCTL_DSP_SETFMT, &fmt); ioctl(fd, SNDCTL_DSP_CHANNELS, &ch); ioctl(fd, SNDCTL_DSP_SPEED, &hz);
 *   write(fd, samples, bytes);           // বাজে; buffer ভরা থাকলে অপেক্ষা করে
 *
 * rozOS-এর ড্রাইভার শুধু 16-bit (AFMT_S16_LE), ১ বা ২ চ্যানেল, 8000–96000 Hz (কার্ড যা পারে)
 * — ioctl আসল মান ফেরত দেয়। ধাপ ৩৩ছ: রেকর্ড — open("/dev/dsp", O_RDONLY) আর read() (মাইক/line in,
 * একই rate/channels), SNDCTL_DSP_GETISPACE। help sound */
#ifndef _SYS_SOUNDCARD_H
#define _SYS_SOUNDCARD_H

#define AFMT_QUERY      0x00000000
#define AFMT_MU_LAW     0x00000001
#define AFMT_A_LAW      0x00000002
#define AFMT_U8         0x00000008
#define AFMT_S16_LE     0x00000010
#define AFMT_S16_BE     0x00000020
#define AFMT_S8         0x00000040
#define AFMT_U16_LE     0x00000080
#define AFMT_U16_BE     0x00000100
#define AFMT_S16_NE     AFMT_S16_LE
#define AFMT_S32_LE     0x00001000

typedef struct audio_buf_info {
    int fragments;      /* পুরো খালি fragment কয়টা */
    int fragstotal;
    int fragsize;
    int bytes;          /* এখনই আটকে না গিয়ে কত বাইট লেখা যায় */
} audio_buf_info;

typedef struct count_info {
    int bytes;          /* এ পর্যন্ত কত বাইট বাজানো হয়েছে */
    int blocks;
    int ptr;
} count_info;

#define SNDCTL_DSP_RESET        0x00005000
#define SNDCTL_DSP_SYNC         0x00005001
#define SNDCTL_DSP_SPEED        0xC0045002
#define SNDCTL_DSP_STEREO       0xC0045003
#define SNDCTL_DSP_GETBLKSIZE   0xC0045004
#define SNDCTL_DSP_SETFMT       0xC0045005
#define SNDCTL_DSP_SAMPLESIZE   SNDCTL_DSP_SETFMT
#define SNDCTL_DSP_CHANNELS     0xC0045006
#define SOUND_PCM_WRITE_CHANNELS SNDCTL_DSP_CHANNELS
#define SOUND_PCM_WRITE_RATE    SNDCTL_DSP_SPEED
#define SNDCTL_DSP_POST         0x00005008
#define SNDCTL_DSP_SETFRAGMENT  0xC004500A
#define SNDCTL_DSP_GETFMTS      0x8004500B
#define SNDCTL_DSP_GETOSPACE    0x8010500C
#define SNDCTL_DSP_GETISPACE    0x8010500D
#define SNDCTL_DSP_NONBLOCK     0x0000500E
#define SNDCTL_DSP_GETCAPS      0x8004500F
#define SNDCTL_DSP_GETOPTR      0x800C5012
#define SNDCTL_DSP_GETODELAY    0x80045017

#define DSP_CAP_TRIGGER         0x00001000

#define SOUND_MIXER_NRDEVICES   25
#define SOUND_MIXER_VOLUME      0
#define SOUND_MIXER_PCM         4
#define SOUND_MIXER_MIC         7      /* ধাপ ৩৩ছ: মাইকের জোর (৫০ = ১×, ১০০ = ২×) */
#define SOUND_MIXER_RECLEV      11
#define SOUND_MIXER_READ_MIC        0x80044D07
#define SOUND_MIXER_WRITE_MIC       0xC0044D07
#define SOUND_MIXER_READ_RECSRC     0x80044DFF
#define SOUND_MIXER_READ_VOLUME     0x80044D00
#define SOUND_MIXER_READ_PCM        0x80044D04
#define SOUND_MIXER_READ_DEVMASK    0x80044DFE
#define SOUND_MIXER_READ_STEREODEVS 0x80044DFB
#define SOUND_MIXER_READ_RECMASK    0x80044DFD
#define SOUND_MIXER_READ_CAPS       0x80044DFC
#define SOUND_MIXER_WRITE_VOLUME    0xC0044D00
#define SOUND_MIXER_WRITE_PCM       0xC0044D04
#define MIXER_READ(dev)   (0x80044D00 | (dev))
#define MIXER_WRITE(dev)  (0xC0044D00 | (dev))

#endif
