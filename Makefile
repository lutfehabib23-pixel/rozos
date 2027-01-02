# rozOS — টপ-লেভেল Makefile
#
#   make            কার্নেল বিল্ড (build/rozos.elf)
#   make initrd     sysroot/ থেকে build/initrd.tar (USTAR) — ISO-র পুরো সিস্টেম
#   make rescue-initrd   build/initrd-rescue.tar — ডিস্কের boot partition-এর ছোট উদ্ধার-সিস্টেম
#   make usb        build/usb/ — FAT32 পেন ড্রাইভে কপি করার ফাইল (আসল কম্পিউটারে, ধাপ ১৯ঝ)
#   make iso        বুটযোগ্য ISO (rozos.iso) — BIOS ও UEFI দুটোতেই চলে
#   make disk       sysroot/ থেকে ext2 ডিস্ক ইমেজ (rozos-disk.img) — শুধু না থাকলে বানায়
#   make disk-reset ডিস্ক ইমেজ মুছে sysroot/ থেকে নতুন করে (ভেতরের সব পরিবর্তন হারাবে!)
#   make disk-check হোস্টের e2fsck দিয়ে ডিস্ক ইমেজ যাচাই (কিছু বদলায় না)
#   make libc       rozlibc (ধাপ ৭): build/libc/libc.a + crt0.o (+ crti/crtn, ধাপ ৮)
#   ./toolchain/get-tcc.sh   TCC সোর্স আনা (ধাপ ৮) — তারপর make userland-এ /bin/tcc
#   ./toolchain/get-lua.sh, get-zlib.sh   ধাপ ১৬খ-১: Lua ও zlib সোর্স — /bin/lua, gzip, liblua.a, libz.a
#   ./toolchain/get-freetype.sh ধাপ ২৩ক: FreeType সোর্স — মসৃণ TrueType লেখা
#   ./toolchain/get-kbts.sh    ধাপ ২৩খ: kb_text_shape — বাংলা যুক্তাক্ষর (shaping)
#   ./toolchain/get-libwebp.sh ধাপ ৪২থ: libwebp — .webp ছবি পড়া (স্থির আর চলমান)
#   ./toolchain/get-fonts.sh   ধাপ ২৩ক: Inter, JetBrains Mono, Noto, বাংলা ফন্ট ইত্যাদি
#   ./toolchain/get-sbase.sh   ধাপ ১৯ছ: sbase সোর্স — grep, sed, sort, head, tail, find, xargs ...
#   make userland   ইউজার প্রোগ্রাম (ধাপ ৬-৭): build/userland/bin/* (init, rozsh, edit, ls ...)
#   make disk JOURNAL=0  নতুন ডিস্কের root-এ journal ছাড়া, সাধারণ ext2 (ধাপ ৪১র: journal ডিফল্ট; চলতি ডিস্কে: rozOS-এ `journal add`)
#   make disk-update ডিস্কের /bin, /usr/lib, /usr/include-এ শুধু নতুন বিল্ড বসায় (বাকি ডেটা অক্ষত)
#   make self-iso    ধাপ ১১: rozOS-এর ভেতরে বানানো kernel (ডিস্ক থেকে) দিয়ে rozos-self.iso
#   make run-self    সেই ISO দিয়ে boot (serial টার্মিনালে)
#   make disk-migrate ধাপ ১১খ: পুরোনো ডিস্ক → GPT (boot FAT32 + ext2 root), ফাইল অক্ষত
#   make run-iso     ISO থেকে boot (rescue); make run / run-serial এখন ডিস্ক থেকে
#                   — run টার্গেটগুলো প্রোগ্রাম বদলালে এটা নিজেই চালায়
#   make run        QEMU-তে BIOS মোডে চালানো (জানালা + serial টার্মিনালে)
#   make run-uefi   QEMU-তে UEFI (OVMF) মোডে চালানো
#   make run-serial জানালা ছাড়া, শুধু serial আউটপুট টার্মিনালে
#   make debug      QEMU থামিয়ে রাখে, GDB-র জন্য অপেক্ষা করে (localhost:1234)
#   make gdb        অন্য টার্মিনাল থেকে GDB দিয়ে যুক্ত হওয়া
#   make clean      বিল্ডের সব আউটপুট মোছা

include config.mk

BUILD      := build
KERNEL     := $(BUILD)/rozos.elf
ISO        := rozos.iso
ISO_ROOT   := $(BUILD)/iso_root
LIMINE_DIR := limine
SYSROOT    := sysroot
INITRD     := $(BUILD)/initrd.tar
# ধাপ ১৯জ: ডিস্কের boot partition-এ ছোট rescue initrd (ISO-তে পুরোটা থাকে)
RESCUE_INITRD := $(BUILD)/initrd-rescue.tar
# ধাপ ১৯চ: Windows থেকে কপি করলে আসা "...:Zone.Identifier" ফাইল নিজে থেকেই মোছা (কোনো কাজের নয়,
# আর নামের ':' make-কে আটকে দেয়); sysroot-এ নামে ফাঁকা জায়গা বা ':' থাকলে পরিষ্কার বার্তা দিয়ে থামা
ZONE_REMOVED := $(shell n=$$(find . -name '*:Zone.Identifier' -not -path './build/*' 2>/dev/null | wc -l); \
                  [ "$$n" -gt 0 ] && find . -name '*:Zone.Identifier' -not -path './build/*' -delete 2>/dev/null; echo $$n)
ifneq ($(strip $(ZONE_REMOVED)),0)
$(info   CLEAN   removed $(strip $(ZONE_REMOVED)) Windows "Zone.Identifier" file(s))
endif
BAD_NAMES := $(shell find $(SYSROOT) \( -name '* *' -o -name '*:*' \) 2>/dev/null | head -n 5 | tr '\n' '|')
ifneq ($(BAD_NAMES),)
$(error sysroot has file names with a space or ':' - rename them (letters, digits, - _ . only): $(BAD_NAMES))
endif
SYSROOT_FILES := $(shell find $(SYSROOT) -type f -o -type d 2>/dev/null)
DISK       := rozos-disk.img
DISK_SIZE  ?= 64M          # ধাপ ৫-১১ক-এর পুরোনো ডিস্ক (partition ছাড়া) — শুধু তথ্য
# ধাপ ১১খ: GPT ডিস্ক — sda1 FAT32 boot (ESP_MIB), sda2 ext2 root (বাকিটা)
# ধাপ ১২ক: 512 MiB; ধাপ ৪২ac: 1024 MiB — GCC আর binutils বসে (আগের ছোট ডিস্ক disk-update-এ ডেটা অক্ষত রেখে বড় হয় — toolchain/disk-grow.sh)
DISK_MIB   ?= 1024
ESP_MIB    ?= 64
ESP_STAGE  := $(BUILD)/esp-stage
DISK_STAGE := $(BUILD)/disk-root
# q35-এ index=0 মানে AHCI-র প্রথম পোর্ট (CD-ROM থাকে index 2-এ)
QEMU_DISK  = -drive file=$(DISK),format=raw,index=0,media=disk
# ধাপ ৪২ট: make run VIRTIO=1 — ডিস্ক (/dev/vda) আর নেটওয়ার্ক virtio-তে (AHCI/e1000e-র বদলে)
VIRTIO     ?= 0
ifeq ($(VIRTIO),1)
QEMU_DISK  = -drive file=$(DISK),format=raw,if=virtio,media=disk
QEMU_NET   ?= -nic user,model=virtio-net-pci
# ধাপ ৪২aw: পর্দাও (virtio-vga: বুটের সময় সাধারণ VGA, তারপর virtio-gpu; Settings > Display-এ মাপ বদলানো যায়)
QEMU_DISK += -vga none -device virtio-vga
endif
# ধাপ ১৫ক: make run NVME=1 — ৬৪ MiB-এর একটা NVMe SSD (nvme-disk.img, FAT32; প্রথমবার বানানো হয়)
NVME       ?= 0
NVME_IMG   ?= nvme-disk.img
ifeq ($(NVME),1)
QEMU_DISK += -drive file=$(NVME_IMG),format=raw,if=none,id=nvme0 -device nvme,serial=rozos-nvme,drive=nvme0
NVME_DEP   := $(NVME_IMG)
endif
# ধাপ ১৫খ: make run USB=1 — xHCI কন্ট্রোলার + পেন ড্রাইভ (usb-disk.img, ৬৪ MiB, MBR + FAT32)
# + USB কিবোর্ড ও মাউস। আসল পেন ড্রাইভ: make run USB=1 USB_DEV=/dev/sdX (WSL-এ usbipd দিয়ে
# জোড়া ডিস্ক; help usb)
USB        ?= 0
USB_IMG    ?= usb-disk.img
USB_DEV    ?=
ifeq ($(USB),1)
QEMU_DISK += -device qemu-xhci,id=xhci -drive file=$(if $(USB_DEV),$(USB_DEV),$(USB_IMG)),format=raw,if=none,id=usbstick \
             -device usb-storage,bus=xhci.0,drive=usbstick -device usb-kbd,bus=xhci.0 -device usb-mouse,bus=xhci.0
USB_DEP    := $(if $(USB_DEV),,$(USB_IMG))
endif

# ---------- rozlibc ও ইউজার প্রোগ্রাম (ধাপ ৬-৭) ----------
# rozlibc (libc/): নিজস্ব ছোট C লাইব্রেরি → build/libc/libc.a + crt0.o। হোস্টের কোনো
# হেডার যেন না ঢোকে তাই -nostdinc; কম্পাইলারের নিজের stddef/stdarg/stdint (-isystem)।
# প্রোগ্রাম: userland/<dir>/<নাম>.c → /bin/<নাম> (স্ট্যাটিক, non-PIE, 0x400000)।
USER_AR      := $(CROSS)ar
USER_STRIP   := $(CROSS)strip
CC_INCLUDE   := $(shell $(CC) -print-file-name=include)
LIBC_BUILD   := $(BUILD)/libc
LIBC_OBJS    := $(patsubst libc/src/%.c,$(LIBC_BUILD)/%.o,$(wildcard libc/src/*.c)) \
                $(LIBC_BUILD)/setjmp.o $(LIBC_BUILD)/sigrestore.o $(LIBC_BUILD)/clone.o
LIBC_A       := $(LIBC_BUILD)/libc.a
LIBC_M       := $(LIBC_BUILD)/libm.a      # math আসলে libc-তেই; -lm চাওয়া প্রোগ্রামের জন্য
LIBC_CRT0    := $(LIBC_BUILD)/crt0.o
LIBC_PTHREAD := $(LIBC_BUILD)/libpthread.a # ধাপ ১৬খ-২: pthread-ও libc-তে; -lpthread চাওয়া প্রোগ্রামের জন্য
LIBC_RT      := $(LIBC_BUILD)/librt.a      # ধাপ ১৬খ-২: -lrt (clock_* , timer) — আসলে libc-তে
LIBC_CRTS    := $(LIBC_BUILD)/crti.o $(LIBC_BUILD)/crtn.o $(LIBC_M) $(LIBC_PTHREAD) $(LIBC_RT)   # TCC-র লিংকের জন্য
USER_BUILD   := $(BUILD)/userland
USER_DIRS    := init shell editor coreutils bin tests net gfx games
USER_SRCS    := $(foreach d,$(USER_DIRS),$(wildcard userland/$(d)/*.c))
USER_PROGS   := $(sort $(notdir $(basename $(USER_SRCS))))
USER_BINS    := $(addprefix $(USER_BUILD)/bin/,$(USER_PROGS))
# rozOS-এ যায় debug-তথ্য ছাড়া কপি (৪-৫ গুণ ছোট); build/userland/bin-এরগুলো gdb-র জন্য থাকে
USER_STRIPPED := $(addprefix $(USER_BUILD)/stripped/,$(USER_PROGS))
USER_CFLAGS  := -std=c99 $(OPT) -g -pipe -Wall -Wextra -m64 -march=x86-64 \
                -ffreestanding -nostdinc -isystem $(CC_INCLUDE) -Ilibc/include \
                $(USER_SSP_FLAGS) -fno-pie -fno-pic -fno-asynchronous-unwind-tables \
                -Werror=implicit-function-declaration -Werror=int-conversion \
                -Werror=incompatible-pointer-types $(EXTRA_USER_CFLAGS)
# ধাপ ৩৮ধ: EXTRA_USER_CFLAGS — .so-র PIC কপির sub-make এখানে -fPIC দেয় (সাধারণ বিল্ডে ফাঁকা)
LIBC_CFLAGS  := $(USER_CFLAGS) -fno-builtin -fno-tree-loop-distribute-patterns
USER_LDFLAGS := -nostdlib -static -no-pie -Wl,-z,max-page-size=0x1000 \
                -Wl,--build-id=none -Wl,-Ttext-segment=0x400000
# ধাপ ৪০ভ: PIE_LINK=1 — নিচের PIC sub-make static প্রোগ্রামকে static-pie করে (ঠিকানা প্রতি চালুতে এলোমেলো;
# crt0.S নিজের relocation বসায়)। সাধারণ বিল্ডে ফাঁকা — libc.a, TCC আর dynamic প্রোগ্রাম আগের মতো।
ifeq ($(PIE_LINK),1)
USER_LDFLAGS := -nostdlib -static-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-z,text
endif
vpath %.c $(addprefix userland/,$(USER_DIRS))

# ---------- BearSSL (ধাপ ১০: TLS) ----------
# সোর্স: ./toolchain/get-bearssl.sh → ports/bearssl/src। না থাকলে https ছাড়া বিল্ড হয়।
BEARSSL_SRC  := ports/bearssl/src
BEARSSL_BUILD := $(BUILD)/bearssl
HAVE_BEARSSL := $(if $(wildcard $(BEARSSL_SRC)/inc/bearssl.h),1,)
BEARSSL_OBJS := $(patsubst $(BEARSSL_SRC)/src/%.c,$(BEARSSL_BUILD)/%.o,$(shell find $(BEARSSL_SRC)/src -name '*.c' 2>/dev/null))
BEARSSL_A    := $(BEARSSL_BUILD)/libbearssl.a
BEARSSL_CFLAGS := $(USER_CFLAGS) -I$(BEARSSL_SRC)/inc -I$(BEARSSL_SRC)/src \
                  -DBR_USE_URANDOM=1 -DBR_USE_UNIX_TIME=1 -w

# ---------- Mbed TLS (ধাপ ২৯গ: TLS 1.3 + 1.2) ----------
# সোর্স: ./toolchain/get-mbedtls.sh → ports/mbedtls/src (3.6 LTS)। থাকলে rozhttp TLS-এর জন্য এটা
# ব্যবহার করে (TLS 1.3); না থাকলে বা `make TLS=bearssl` দিলে আগের মতো BearSSL (TLS 1.2)।
# অবজেক্টগুলো librozhttp.a-র ভেতরেই যায় — প্রোগ্রামে আগের মতো -lrozhttp (-lbearssl) যথেষ্ট।
TLS          ?= mbedtls
MBEDTLS_SRC  := ports/mbedtls/src
MBEDTLS_BUILD := $(BUILD)/mbedtls
HAVE_MBEDTLS := $(if $(and $(wildcard $(MBEDTLS_SRC)/include/mbedtls/ssl.h),$(filter mbedtls,$(TLS))),1,)
MBEDTLS_OBJS := $(if $(HAVE_MBEDTLS),$(patsubst $(MBEDTLS_SRC)/library/%.c,$(MBEDTLS_BUILD)/%.o,$(wildcard $(MBEDTLS_SRC)/library/*.c)) \
                $(MBEDTLS_BUILD)/rozos-entropy.o)
MBEDTLS_CFLAGS := $(USER_CFLAGS) -w -Iports/mbedtls -I$(MBEDTLS_SRC)/include -I$(MBEDTLS_SRC)/library \
                  '-DMBEDTLS_USER_CONFIG_FILE="rozos-mbedtls-user.h"'

# ---------- FreeType (ধাপ ২৩ক: মসৃণ TrueType লেখা) ----------
# সোর্স: ./toolchain/get-freetype.sh → ports/freetype/src; ফন্ট: ./toolchain/get-fonts.sh →
# ports/fonts/src। FreeType-এর অবজেক্ট librozgfx.a-র ভেতরেই যায় (প্রোগ্রামে -lrozgfx-ই যথেষ্ট)।
# না থাকলে আগের মতো PSF বিটম্যাপ ফন্টে আঁকা হয়।
FT_SRC       := ports/freetype/src
FT_BUILD     := $(BUILD)/freetype
HAVE_FREETYPE := $(if $(wildcard $(FT_SRC)/include/ft2build.h),1,)
FT_MODS      := base/ftsystem base/ftinit base/ftdebug base/ftbase base/ftbbox base/ftbitmap \
                base/ftglyph base/ftmm base/ftsynth autofit/autofit truetype/truetype cff/cff \
                psaux/psaux pshinter/pshinter psnames/psnames sfnt/sfnt smooth/smooth
FT_OBJS      := $(if $(HAVE_FREETYPE),$(patsubst %,$(FT_BUILD)/%.o,$(FT_MODS)))
FT_CFLAGS    := $(USER_CFLAGS) -w -DFT2_BUILD_LIBRARY -Iports/freetype/rozos -I$(FT_SRC)/include \
                '-DFT_CONFIG_MODULES_H=<rozft-module.h>' '-DFT_CONFIG_OPTIONS_H=<rozft-option.h>'
FONT_EXTRA   := $(wildcard ports/fonts/src/*.ttf ports/fonts/src/LICENSE-*.txt)
# ধাপ ২৩খ: kb_text_shape (বাংলা যুক্তাক্ষর) — ./toolchain/get-kbts.sh → ports/kbts/src
KBTS_SRC     := ports/kbts/src
HAVE_KBTS    := $(if $(and $(HAVE_FREETYPE),$(wildcard $(KBTS_SRC)/kb_text_shape.h)),1,)

# ---------- libwebp (ধাপ ৪২থ: .webp ছবি) ----------
# সোর্স: ./toolchain/get-libwebp.sh → ports/libwebp/src। শুধু পড়ার অংশ (dec, demux, dsp, utils; encoder নয়)।
# FreeType-এর মতো অবজেক্ট librozgfx.a/.so-র ভেতরেই যায়। না থাকলে .webp খোলে না, বাকি সব আগের মতো।
WEBP_SRC     := ports/libwebp/src
WEBP_BUILD   := $(BUILD)/libwebp
HAVE_WEBP    := $(if $(wildcard $(WEBP_SRC)/src/webp/decode.h),1,)
WEBP_DSP     := alpha_processing alpha_processing_sse2 alpha_processing_sse41 cpu dec dec_clip_tables dec_sse2 dec_sse41 \
                filters filters_sse2 lossless lossless_sse2 lossless_sse41 rescaler rescaler_sse2 upsampling \
                upsampling_sse2 upsampling_sse41 yuv yuv_sse2 yuv_sse41
WEBP_UTILS   := bit_reader_utils color_cache_utils filters_utils huffman_utils palette quant_levels_dec_utils \
                rescaler_utils random_utils thread_utils utils
WEBP_MODS    := $(patsubst %,dec/%,alpha_dec buffer_dec frame_dec idec_dec io_dec quant_dec tree_dec vp8_dec vp8l_dec webp_dec) \
                demux/demux demux/anim_decode $(addprefix dsp/,$(WEBP_DSP)) $(addprefix utils/,$(WEBP_UTILS))
WEBP_OBJS    := $(if $(HAVE_WEBP),$(patsubst %,$(WEBP_BUILD)/%.o,$(WEBP_MODS)))
WEBP_CFLAGS  := $(USER_CFLAGS) -w -I$(WEBP_SRC) -I$(WEBP_SRC)/src

# ---------- rozhttp (ধাপ ১০): http/https ক্লায়েন্ট লাইব্রেরি — http-get ও rozpkg ব্যবহার করে ----------
ROZHTTP_SRCS := userland/lib/rozhttp.c    # শুধু এটা — পুরোনো ধাপ ৬-এর userland/lib/ulib.c (থাকলে) বাদ
ROZHTTP_OBJS := $(patsubst userland/lib/%.c,$(USER_BUILD)/lib/%.o,$(ROZHTTP_SRCS))
ROZHTTP_A    := $(USER_BUILD)/lib/librozhttp.a
# ধাপ ১৩: librozgfx (গ্রাফিক্স; rozgfx_ttf.c-তে stb_truetype)
ROZGFX_SRCS  := userland/lib/rozgfx.c userland/lib/rozgfx_ttf.c userland/lib/rozgfx_img.c userland/lib/rozgfx_out.c \
                $(if $(HAVE_FREETYPE),userland/lib/rozgfx_ft.c) $(if $(HAVE_KBTS),userland/lib/rozgfx_shape.c)
ROZGFX_OBJS  := $(patsubst userland/lib/%.c,$(USER_BUILD)/lib/%.o,$(ROZGFX_SRCS))
GFX_EXT_OBJS := $(FT_OBJS) $(WEBP_OBJS)                 # ধাপ ৪২থ: librozgfx-এর ভেতরের বাইরের লাইব্রেরি
ROZGFX_A     := $(USER_BUILD)/lib/librozgfx.a
# ধাপ ১৪: rozui (3D UI) — rozgfx-এর ওপর
ROZUI_SRCS   := userland/lib/rozui.c userland/lib/rozbn.c userland/lib/rozthumb.c userland/lib/rozjpegdc.c userland/lib/rozglyph.c   # ধাপ ২৩গ: rozbn = অভ্র phonetic; ২৮চ-১/২: rozthumb, rozjpegdc; ৩৬ঙ: rozglyph (মসৃণ আইকন, Win11 মেনু)
ROZUI_OBJS   := $(patsubst userland/lib/%.c,$(USER_BUILD)/lib/%.o,$(ROZUI_SRCS))
ROZUI_A      := $(USER_BUILD)/lib/librozui.a
# ধাপ ১৮ক: librozgame (গেম লুপ, ইনপুট, sprite, সংঘর্ষ) — rozgfx-এর ওপর
ROZGAME_SRCS := userland/lib/rozgame.c
ROZGAME_OBJS := $(patsubst userland/lib/%.c,$(USER_BUILD)/lib/%.o,$(ROZGAME_SRCS))
ROZGAME_A    := $(USER_BUILD)/lib/librozgame.a
# ধাপ ১৯ক: librozcref (C সহায়িকার .ref পড়া) — cref, crefview, Code, edit
ROZCREF_SRCS := userland/lib/rozcref.c
ROZCREF_OBJS := $(patsubst userland/lib/%.c,$(USER_BUILD)/lib/%.o,$(ROZCREF_SRCS))
ROZCREF_A    := $(USER_BUILD)/lib/librozcref.a
# ধাপ ১৯ছ: librozlock (ফোল্ডার লক = ChaCha20-Poly1305, লুকানো = .hidden) — BearSSL-এর ওপর
ROZLOCK_SRCS := userland/lib/rozlock.c
ROZLOCK_OBJS := $(patsubst userland/lib/%.c,$(USER_BUILD)/lib/%.o,$(ROZLOCK_SRCS))
ROZLOCK_A    := $(USER_BUILD)/lib/librozlock.a
# ধাপ ৩৭খ: librozai — নিজের পিসিতে AI (rozaid ইঞ্জিনের সাথে Unix socket-এ; ইঞ্জিন "llama" প্যাকেজে)
ROZAI_SRCS   := userland/lib/rozai.c
ROZAI_OBJS   := $(patsubst userland/lib/%.c,$(USER_BUILD)/lib/%.o,$(ROZAI_SRCS))
ROZAI_A      := $(USER_BUILD)/lib/librozai.a
# ধাপ ৪১ভ: librozmtp — USB-তে লাগানো ফোনের ফাইল (`phone`)
ROZMTP_SRCS  := userland/lib/rozmtp.c
ROZMTP_OBJS  := $(patsubst userland/lib/%.c,$(USER_BUILD)/lib/%.o,$(ROZMTP_SRCS))
ROZMTP_A     := $(USER_BUILD)/lib/librozmtp.a
USER_LIBS    := $(ROZMTP_A) $(ROZHTTP_A) $(ROZUI_A) $(ROZGAME_A) $(ROZCREF_A) $(ROZLOCK_A) $(ROZAI_A) $(ROZGFX_A)
ifeq ($(HAVE_BEARSSL),1)
  USER_CFLAGS += -DROZOS_HAVE_BEARSSL -I$(BEARSSL_SRC)/inc
  USER_LIBS += $(BEARSSL_A)
endif

# ধাপ ১০: TLS-এর বিশ্বস্ত CA — হোস্টের Mozilla bundle (Debian/Ubuntu: ca-certificates প্যাকেজ)
# → rozOS-এর /etc/ssl/certs.pem। CA_EXTRA=file.pem দিলে সেটাও যোগ হয় (নিজের/পরীক্ষার CA)।
CA_BUNDLE    ?= /etc/ssl/certs/ca-certificates.crt
CA_EXTRA     ?=
CA_PEM       := $(BUILD)/ssl/certs.pem
# TCC দিয়ে rozOS-এর ভেতরে https প্রোগ্রাম লেখার জন্য: /usr/lib + /usr/include-এ বসে
# (debug তথ্য ছাড়া কপি — libbearssl.a 4.5 MB থেকে অনেক ছোট হয়)
DEV_LIBS     := $(BUILD)/devlib/librozhttp.a $(BUILD)/devlib/librozgfx.a $(BUILD)/devlib/librozui.a $(BUILD)/devlib/librozgame.a $(BUILD)/devlib/librozcref.a $(BUILD)/devlib/librozlock.a $(BUILD)/devlib/librozai.a $(BUILD)/devlib/librozmtp.a $(if $(HAVE_BEARSSL),$(BUILD)/devlib/libbearssl.a) \
                $(if $(wildcard ports/lua/src/lua.h),$(BUILD)/devlib/liblua.a) $(if $(wildcard ports/zlib/src/zlib.h),$(BUILD)/devlib/libz.a)
DEV_HEADERS  := userland/lib/rozsetup.h userland/lib/rozhttp.h userland/lib/rozgfx.h userland/lib/rozui.h userland/lib/rozbn.h userland/lib/rozthumb.h userland/lib/rozgame.h userland/lib/rozcref.h userland/lib/rozlock.h userland/lib/rozwm_proto.h userland/lib/rozglyph.h userland/lib/rozai.h userland/lib/rozmtp.h userland/lib/rozlang.h userland/lib/rozhome.h userland/lib/rozauth.h userland/lib/rozface.h $(if $(HAVE_BEARSSL),$(wildcard $(BEARSSL_SRC)/inc/*.h))

# ধাপ ১১: kernel-এর সোর্স rozOS-এর /usr/src/rozos-এ — ভেতরে `make` (pdpmake + tcc) দিয়ে বিল্ড।
# সেখানকার Makefile হোস্টে toolchain/gen-kernel-mk.sh বানায় (ফাইলের তালিকা এখানের সাথে মেলে)।
KSRC_FILES   := $(shell find kernel -type f | sort)
KSRC_DIRS    := $(shell find kernel -type d | sort)
KSRC_MK      := $(BUILD)/rozos-src/Makefile
KSRC_OBJS    := $(BUILD)/rozos-src/objs.list
# rozOS-এর ভেতরে বানানো kernel (ডিস্ক থেকে বের করে) দিয়ে আলাদা ISO: make self-iso / run-self
SELF_KERNEL  := $(BUILD)/self/rozos.elf
SELF_ISO     := rozos-self.iso

# সাহায্যের পাতা (ধাপ ৮): docs/help/*.txt → /usr/share/help (rozhelp / shell-এর help)
HELP_FILES   := $(wildcard docs/help/*.txt)
# ধাপ ৪০ড: বাংলা help পাতা → /usr/share/help/bn (make help-check দুই ভাষা মেলায়)
HELP_BN_FILES := $(wildcard docs/help/bn/*.txt)

# ---------- TCC (ধাপ ৮) ----------
# সোর্স: ./toolchain/get-tcc.sh → ports/tcc/src (নির্দিষ্ট mob commit + rozos.patch)।
# না থাকলে বাকি সব বিল্ড হয়, শুধু /bin/tcc বাদ যায় (একটা সতর্কবার্তা সহ)।
TCC_SRC      := ports/tcc/src
TCC_BUILD    := $(BUILD)/tcc
HAVE_TCC     := $(if $(wildcard $(TCC_SRC)/tcc.c),1,)
TCC_LIB1_OBJS := $(addprefix $(TCC_BUILD)/lib/,libtcc1.o stdatomic.o atomic.o builtin.o \
                 alloca.o alloca-bt.o va_list.o dsohandle.o)
TCC_LIB1     := $(TCC_BUILD)/libtcc1.a
TCC_RUNMAIN  := $(TCC_BUILD)/lib/runmain.o     # `tcc -run`-এর জন্য ({B}/runmain.o)
TCC_CFLAGS   := $(USER_CFLAGS) -Iports/tcc -I$(TCC_SRC) -w
# rozOS-এর /usr/src/tcc-তে যায় (ভেতরে TCC দিয়ে TCC আবার বানানোর জন্য)
TCC_SRC_FILES := $(wildcard $(TCC_SRC)/*.c $(TCC_SRC)/*.h $(TCC_SRC)/*.def $(TCC_SRC)/COPYING)
ifeq ($(HAVE_TCC),1)
  USER_PROGS += tcc
  USER_BINS += $(USER_BUILD)/bin/tcc
  USER_STRIPPED += $(USER_BUILD)/stripped/tcc
  TCC_EXTRA := $(TCC_LIB1) $(TCC_RUNMAIN)
endif
# ---------- pdpmake = /bin/make (ধাপ ১১) ----------
# সোর্স: ./toolchain/get-pdpmake.sh → ports/pdpmake/src। না থাকলে /bin/make বাদ।
PDPMAKE_SRC   := ports/pdpmake/src
PDPMAKE_BUILD := $(BUILD)/pdpmake
HAVE_PDPMAKE  := $(if $(wildcard $(PDPMAKE_SRC)/make.h),1,)
PDPMAKE_OBJS  := $(patsubst $(PDPMAKE_SRC)/%.c,$(PDPMAKE_BUILD)/%.o,$(wildcard $(PDPMAKE_SRC)/*.c))
ifeq ($(HAVE_PDPMAKE),1)
  USER_PROGS += make
  USER_BINS += $(USER_BUILD)/bin/make
  USER_STRIPPED += $(USER_BUILD)/stripped/make
endif
# ---------- Lua ও zlib (ধাপ ১৬খ-১) ----------
# সোর্স: ./toolchain/get-lua.sh → ports/lua/src, ./toolchain/get-zlib.sh → ports/zlib/src।
# না থাকলে /bin/lua বা libz/gzip বাদ (সতর্কবার্তা সহ)। rozOS-এ /usr/lib/liblua.a, libz.a,
# হেডার /usr/include-এ, সোর্স /usr/src/lua আর /usr/src/zlib-এ (ভেতরে tcc দিয়ে আবার বানানো যায়)।
LUA_SRC      := ports/lua/src
LUA_BUILD    := $(BUILD)/lua
HAVE_LUA     := $(if $(wildcard $(LUA_SRC)/lua.h),1,)
LUA_LIB_SRCS := $(filter-out $(LUA_SRC)/lua.c $(LUA_SRC)/luac.c $(LUA_SRC)/onelua.c $(LUA_SRC)/ltests.c,$(wildcard $(LUA_SRC)/*.c))
LUA_OBJS     := $(patsubst $(LUA_SRC)/%.c,$(LUA_BUILD)/%.o,$(LUA_LIB_SRCS))
LUA_A        := $(LUA_BUILD)/liblua.a
LUA_CFLAGS   := $(USER_CFLAGS) -DLUA_USE_POSIX -w
LUA_HEADERS  := $(addprefix $(LUA_SRC)/,lua.h luaconf.h lualib.h lauxlib.h)
LUA_SRC_FILES := $(wildcard $(LUA_SRC)/*.c $(LUA_SRC)/*.h)
ZLIB_SRC     := ports/zlib/src
ZLIB_BUILD   := $(BUILD)/zlib
HAVE_ZLIB    := $(if $(wildcard $(ZLIB_SRC)/zlib.h),1,)
ZLIB_NAMES   := adler32 crc32 deflate infback inffast inflate inftrees trees zutil compress uncompr \
                gzclose gzlib gzread gzwrite
ZLIB_OBJS    := $(addprefix $(ZLIB_BUILD)/,$(addsuffix .o,$(ZLIB_NAMES)))
ZLIB_A       := $(ZLIB_BUILD)/libz.a
ZLIB_ZCONF   := $(ZLIB_BUILD)/include/zconf.h      # Z_HAVE_UNISTD_H চালু করা কপি
ZLIB_CFLAGS  := $(USER_CFLAGS) -I$(ZLIB_BUILD)/include -I$(ZLIB_SRC) -w
ZLIB_SRC_FILES := $(wildcard $(ZLIB_SRC)/*.c $(ZLIB_SRC)/*.h) $(ZLIB_SRC)/LICENSE $(ZLIB_SRC)/test/minigzip.c \
                $(ZLIB_SRC)/test/example.c
ifeq ($(HAVE_LUA),1)
  USER_PROGS += lua
  USER_BINS += $(USER_BUILD)/bin/lua
  USER_STRIPPED += $(USER_BUILD)/stripped/lua
  # ধাপ ১৮খ: luagame — Lua + librozgame ("game" মডিউল)
  USER_PROGS += luagame
  USER_BINS += $(USER_BUILD)/bin/luagame
  USER_STRIPPED += $(USER_BUILD)/stripped/luagame
endif
ifeq ($(HAVE_ZLIB),1)
  USER_PROGS += gzip gunzip
  USER_BINS += $(USER_BUILD)/bin/gzip $(USER_BUILD)/bin/gunzip
  USER_STRIPPED += $(USER_BUILD)/stripped/gzip $(USER_BUILD)/stripped/gunzip
endif
# ---------- NASM 3.02 (ধাপ ৪২w): /bin/nasm আর /bin/ndisasm — rozOS-এর ভেতরেই OS বানানোর assembler ----------
# সোর্স: ./toolchain/get-nasm.sh → ports/nasm/src (perl দিয়ে বানানো ফাইলসহ)। না থাকলে বাদ (সতর্কবার্তা সহ)।
# config: ports/nasm/config/config.h (rozlibc-র জন্য)। zlib NASM-এর নিজের। বস্তুর তালিকা NASM-এর Makefile.in থেকে।
NASM_SRC     := ports/nasm/src
NASM_BUILD   := $(BUILD)/nasm
HAVE_NASM    := $(if $(wildcard $(NASM_SRC)/x86/insnsa.c),1,)
NASM_COM     := stdlib/snprintf stdlib/vsnprintf stdlib/strlcpy stdlib/strnlen \
                nasmlib/ver nasmlib/alloc nasmlib/asprintf nasmlib/crc32b nasmlib/crc64 nasmlib/md5c \
                nasmlib/string nasmlib/nctype nasmlib/file nasmlib/fileio nasmlib/mmap nasmlib/realpath \
                nasmlib/path nasmlib/ilog2 nasmlib/numstr nasmlib/rlimit nasmlib/zerobuf nasmlib/bsi \
                nasmlib/rbtree nasmlib/hashtbl nasmlib/raa nasmlib/saa nasmlib/strlist nasmlib/perfhash \
                nasmlib/badenum nasmlib/readnum common/common common/errstubs \
                x86/insnsa x86/insnsb x86/insnsn x86/regs x86/regvals x86/regflags x86/iflag \
                zlib/adler32 zlib/crc32 zlib/infback zlib/inffast zlib/inflate zlib/inftrees zlib/zutil
NASM_ASM     := asm/error asm/floats asm/directiv asm/pragma asm/assemble asm/labels asm/parser asm/preproc \
                asm/quote asm/listing asm/eval asm/exprlib asm/exprdump asm/stdscan asm/getbool asm/strfunc \
                asm/segalloc asm/rdstrnum asm/srcfile asm/directbl asm/pptok asm/tokhash asm/uncompress \
                macros/macros asm/warnings \
                output/outform output/outlib output/nulldbg output/nullout output/outbin output/outaout \
                output/outcoff output/outelf output/outobj output/outas86 output/outdbg output/outieee \
                output/outmacho output/codeview
NASM_DIS     := disasm/disasm disasm/sync disasm/prefix disasm/diserror x86/insnsd x86/regdis
nasm_o        = $(addprefix $(NASM_BUILD)/,$(addsuffix .o,$(1)))
NASM_OBJS    := $(call nasm_o,$(NASM_COM) $(NASM_ASM) $(NASM_DIS))
NASM_A       := $(NASM_BUILD)/libnasm.a        # NASM-এর মতোই তিন ভাগ: সবার (libnasm), nasm-এর (libasm), ndisasm-এর (libdis)
NASM_ASM_A   := $(NASM_BUILD)/libasm.a
NASM_DIS_A   := $(NASM_BUILD)/libdis.a
NASM_EXAMPLES := $(wildcard ports/nasm/examples/*.asm)     # rozOS-এ /usr/share/doc/nasm (help nasm)
NASM_CFLAGS  := $(USER_CFLAGS) -std=c17 -U__STRICT_ANSI__ -fwrapv -fno-common -DHAVE_CONFIG_H -Iports/nasm \
                -I$(NASM_SRC) -I$(NASM_SRC)/include -I$(NASM_SRC)/x86 -I$(NASM_SRC)/asm -I$(NASM_SRC)/disasm \
                -I$(NASM_SRC)/output -I$(NASM_SRC)/zlib -w
ifeq ($(HAVE_NASM),1)
  USER_PROGS += nasm ndisasm
  USER_BINS += $(USER_BUILD)/bin/nasm $(USER_BUILD)/bin/ndisasm
  USER_STRIPPED += $(USER_BUILD)/stripped/nasm $(USER_BUILD)/stripped/ndisasm
endif
# ---------- GNU xorriso 1.5.6 (ধাপ ৪২y): /bin/xorriso — rozOS-এর ভেতরেই ISO বানানো, পড়া, বদলানো ----------
# সোর্স: ./toolchain/get-xorriso.sh → ports/xorriso/src (ftp.gnu.org-এর tarball, sha256 মেলানো)। না থাকলে বাদ (সতর্কবার্তা সহ)।
# GPL-3.0-or-later: আলাদা প্রোগ্রাম, লাইসেন্স /usr/share/licenses/LICENSE-xorriso.txt, সোর্সের ঠিকানা help xorriso-তে।
# config: ports/xorriso/config.h → src/config.h (সোর্স "../config.h" চায়)। __linux__ বাদ: libburn-এর sg-dummy, তাই CD/DVD-তে
# লেখা নেই, শুধু ছবি। rozlibc-তে wait3 নেই: xorriso শুধু পুরোনো মৃত সন্তান সরাতে ডাকে, তাই waitpid(-1, ...)।
# ফাইলের তালিকা xorriso-র Makefile.am-এর xorriso_xorriso_SOURCES থেকে।
XORRISO_SRC  := ports/xorriso/src
XORRISO_BUILD := $(BUILD)/xorriso
HAVE_XORRISO := $(if $(wildcard $(XORRISO_SRC)/xorriso/xorriso_main.c),1,)
XORRISO_NAMES := xorriso/xorriso_main xorriso/sfile xorriso/aux_objects xorriso/findjob xorriso/check_media  \
                 xorriso/misc_funct xorriso/text_io xorriso/match xorriso/emulators xorriso/disk_ops  \
                 xorriso/cmp_update xorriso/parse_exec xorriso/opts_a_c xorriso/opts_d_h xorriso/opts_i_o  \
                 xorriso/opts_p_z xorriso/base_obj xorriso/lib_mgt xorriso/sort_cmp xorriso/drive_mgt  \
                 xorriso/iso_img xorriso/iso_tree xorriso/iso_manip xorriso/write_run xorriso/read_run  \
                 xorriso/filters libisoburn/isoburn libisoburn/isofs_wrap libisoburn/burn_wrap  \
                 libisoburn/data_source libisofs/builder libisofs/node libisofs/tree libisofs/image  \
                 libisofs/iso1999 libisofs/fsource libisofs/fs_local libisofs/fs_image libisofs/messages  \
                 libisofs/libiso_msgs libisofs/stream libisofs/util libisofs/util_rbtree libisofs/util_htable  \
                 libisofs/filesrc libisofs/ecma119 libisofs/ecma119_tree libisofs/buffer libisofs/rockridge  \
                 libisofs/rockridge_read libisofs/joliet libisofs/hfsplus libisofs/hfsplus_decompose  \
                 libisofs/hfsplus_classes libisofs/hfsplus_case libisofs/eltorito libisofs/data_source  \
                 libisofs/find libisofs/filter libisofs/filters/external libisofs/filters/zisofs  \
                 libisofs/filters/gzip libisofs/system_area libisofs/make_isohybrid_mbr libisofs/aaip_0_2  \
                 libisofs/md5 libjte/libjte libjte/jte libjte/checksum libjte/endian libjte/md5 libjte/rsync  \
                 libjte/sha1 libjte/sha256 libjte/sha512 libburn/async libburn/cdtext libburn/cleanup  \
                 libburn/debug libburn/drive libburn/ecma130ab libburn/file libburn/init  \
                 libburn/libdax_audioxtr libburn/libdax_msgs libburn/mmc libburn/null libburn/options  \
                 libburn/read libburn/sbc libburn/sector libburn/sg libburn/source libburn/spc  \
                 libburn/structure libburn/toc libburn/util libburn/write
XORRISO_OBJS := $(addprefix $(XORRISO_BUILD)/,$(addsuffix .o,$(XORRISO_NAMES)))
# rozOS-এর ভেতরে নিজের বুটযোগ্য ISO-র জন্য Limine-এর CD ফাইল → /usr/share/limine (xorriso -as mkisofs -b ...; limine bios-install)
LIMINE_SHARE := $(addprefix $(LIMINE_DIR)/,limine-bios-cd.bin limine-uefi-cd.bin limine-bios.sys BOOTX64.EFI BOOTIA32.EFI LICENSE)
XORRISO_CFLAGS := $(USER_CFLAGS) -std=gnu11 -DHAVE_CONFIG_H -I$(XORRISO_SRC) -I$(XORRISO_SRC)/libburn -I$(XORRISO_SRC)/libisofs \
                -I$(XORRISO_SRC)/libisoburn -I$(XORRISO_SRC)/xorriso -U__linux__ -U__linux -Ulinux -U__gnu_linux__ \
                '-Dwait3(s,o,r)=waitpid(-1,s,o)' -w
ifeq ($(HAVE_XORRISO),1)
  USER_PROGS += xorriso
  USER_BINS += $(USER_BUILD)/bin/xorriso
  USER_STRIPPED += $(USER_BUILD)/stripped/xorriso
endif
# ---------- dosfstools 4.2 (ধাপ ৪২aq): /bin/mkfs.fat, fsck.fat, fatlabel — FAT ডিস্ক/ছবি বানানো, পরীক্ষা, নাম ----------
# সোর্স: ./toolchain/get-dosfstools.sh → ports/dosfstools/src (GitHub release, sha256 মেলানো)। না থাকলে বাদ (সতর্কবার্তা সহ)।
# GPL-3.0-or-later: লাইসেন্স /usr/share/licenses/LICENSE-dosfstools.txt। config: ports/dosfstools/config.h (-include),
# version.h। নিরাপত্তা ports/dosfstools/rozos-dev.c (নিয়ম ports/fatsafe, mtools-এর সাথে একই): mount করা বা rozOS-এর
# নিজের ডিস্কে লেখা না — সোর্সে হাত না দিয়ে,
# device_info.c-র is_device_mounted আর io.c-র fs_open নাম বদলে (-D) rozOS-এর নিজেরটা বসে। help fat-tools।
# ফাইলের তালিকা dosfstools-এর src/Makefile.am থেকে।
DOSFS_SRC    := ports/dosfstools/src
DOSFS_BUILD  := $(BUILD)/dosfstools
HAVE_DOSFS   := $(if $(wildcard $(DOSFS_SRC)/src/mkfs.fat.c),1,)
DOSFS_LABEL  := boot common fat io charconv
DOSFS_MKFS   := $(addprefix $(DOSFS_BUILD)/,$(addsuffix .o,mkfs.fat common charconv device_info blkdev/blkdev blkdev/linux_version rozos-dev fatsafe))
DOSFS_FSCK   := $(addprefix $(DOSFS_BUILD)/,$(addsuffix .o,fsck.fat check file lfn $(DOSFS_LABEL) rozos-dev fatsafe))
DOSFS_FLABEL := $(addprefix $(DOSFS_BUILD)/,$(addsuffix .o,fatlabel $(DOSFS_LABEL) rozos-dev fatsafe))
DOSFS_OBJS   := $(sort $(DOSFS_MKFS) $(DOSFS_FSCK) $(DOSFS_FLABEL))
DOSFS_CFLAGS := $(USER_CFLAGS) -std=gnu11 -w -include ports/dosfstools/config.h -Iports/dosfstools -I$(DOSFS_SRC)/src \
                -I$(DOSFS_SRC)/src/blkdev
ifeq ($(HAVE_DOSFS),1)
  USER_PROGS += mkfs.fat fsck.fat fatlabel
  USER_BINS += $(addprefix $(USER_BUILD)/bin/,mkfs.fat fsck.fat fatlabel)
  USER_STRIPPED += $(addprefix $(USER_BUILD)/stripped/,mkfs.fat fsck.fat fatlabel)
endif
# ---------- GNU mtools 4.0.50 (ধাপ ৪২aq): /bin/mtools আর mcopy, mdir, mmd, mformat, mpartition ... ----------
# সোর্স: ./toolchain/get-mtools.sh → ports/mtools/src (ftp.gnu.org-এর tarball, sha256 মেলানো)। না থাকলে বাদ (সতর্কবার্তা সহ)।
# GPL-3.0-or-later: লাইসেন্স /usr/share/licenses/LICENSE-mtools.txt। config: ports/mtools/config.h (rozlibc-র বিরুদ্ধে
# configure, HAVE_ICONV_H বাদ)। নিরাপত্তা আর ডিস্কের মাপ ports/mtools/rozos-mtools.c: plain_io.c-র open, fstat-এর বদলে (-D),
# নিয়ম ports/fatsafe।
# কমান্ডের নামগুলো (MTOOLS_LINKS) ছোট প্রোগ্রাম ports/mtools/mlink.c: নাম রেখে /bin/mtools চালায় (initrd-এ symlink নেই)।
# ফাইলের তালিকা mtools-এর Makefile.in-এর OBJS_MTOOLS থেকে (floppyd আর XDF বাদ)। help fat-tools।
MTOOLS_SRC   := ports/mtools/src
MTOOLS_BUILD := $(BUILD)/mtools
HAVE_MTOOLS  := $(if $(wildcard $(MTOOLS_SRC)/mcopy.c),1,)
MTOOLS_NAMES := buffer charsetConv codepages config copyfile device devices dirCache directory direntry dos2unix \
                expand fat fat_free file file_name force_io hash init lba llong lockdev match mainloop mattrib \
                mbadblocks mcat mcd mcopy mdel mdir mdoctorfat mdu mformat minfo misc missFuncs mk_direntry mlabel \
                mmd mmount mmove mpartition mshortname mshowfat mzip mtools offset old_dos open_image patchlevel \
                partition plain_io precmd privileges remap scsi_io scsi signal stream streamcache swap unix2dos \
                unixdir tty vfat strtonum
MTOOLS_OBJS  := $(addprefix $(MTOOLS_BUILD)/,$(addsuffix .o,$(MTOOLS_NAMES) rozos-mtools fatsafe))
# rozOS-এ যে নামগুলো থাকে (mbadblocks, mcd, mmount, mzip, mdoctorfat, floppy-র জিনিস বাদ; `mtools -c NAME` দিয়ে সবই চলে)
MTOOLS_LINKS := mattrib mcat mcopy mdel mdeltree mdir mdu mformat minfo mlabel mmd mmove mpartition mrd mren mshowfat mtype
MTOOLS_CFLAGS := $(USER_CFLAGS) -std=gnu11 -w -DHAVE_CONFIG_H '-DSYSCONFDIR="/etc"' -DCPU_x86_64 -DVENDOR_unknown -DOS_rozos \
                 -Iports/mtools -I$(MTOOLS_SRC)
ifeq ($(HAVE_MTOOLS),1)
  USER_PROGS += mtools $(MTOOLS_LINKS)
  USER_BINS += $(addprefix $(USER_BUILD)/bin/,mtools $(MTOOLS_LINKS))
  USER_STRIPPED += $(addprefix $(USER_BUILD)/stripped/,mtools $(MTOOLS_LINKS))
endif
# ---------- ধাপ ৪২ac: সিস্টেমের সাথে আসা প্যাকেজ (GCC 15.3, binutils 2.46) — help rozpkg ----------
# তালিকা ports/packages/bundled.txt (সবসময় /usr/share/rozos/bundled.txt-এ); ফাইল ./toolchain/get-bundled.sh → ports/packages/bundled/।
# ফাইল থাকলে: ISO-র boot/bundle (Limine module নয়: লাইভ বুটের RAM বাড়ে না; rozinstall আর OTA সেখান থেকে নেয়) আর
# disk-update-এ /var/cache/rozpkg। ইন্সটল করা rozOS প্রথম চালুতে বসায় (init: rozpkg bundled --offline)।
# ISO-তে boot/bundle/PKG1.DAT, PKG2.DAT ... (bundled.txt-এর লাইনের ক্রমে): ISO9660-এর সাধারণ নামে "gcc-15.3.0.tar.gz" বদলে যায়
# আর ফোল্ডারের নাম ৮ অক্ষরের বেশি হয় না; rozinstall Rock Ridge পড়ে না।
BUNDLED_TXT  := ports/packages/bundled.txt
BUNDLED_DIR  := ports/packages/bundled
BUNDLED_FILES := $(addprefix $(BUNDLED_DIR)/,$(shell sed -n 's/^[a-z0-9][^ ]* [^ ]* [0-9a-f]\{64\} [0-9]* \([^ ]*\).*/\1/p' $(BUNDLED_TXT) 2>/dev/null))
HAVE_BUNDLED := $(if $(BUNDLED_FILES),$(if $(filter-out $(wildcard $(BUNDLED_FILES)),$(BUNDLED_FILES)),,1),)
# ---------- sbase (ধাপ ১৯ছ): suckless-এর Unix টুল — grep, sed, sort, head, tail, find ... ----------
# সোর্স: ./toolchain/get-sbase.sh → ports/sbase/src। না থাকলে এগুলো বাদ (সতর্কবার্তা সহ)।
# rozOS-এর নিজের যেগুলো আছে আর যেগুলোর rozOS-এ মানে নেই (chroot ...) — SBASE_SKIP।
# ধাপ ৪১ঞ: ln, link, readlink এখন আছে (ext2-তে symlink আর hard link)। ধাপ ৪২ড: chown, chgrp-ও।
SBASE_SRC    := ports/sbase/src
SBASE_BUILD  := $(BUILD)/sbase
HAVE_SBASE   := $(if $(wildcard $(SBASE_SRC)/util.h),1,)
SBASE_SKIP   := cat cp date echo ls mkdir mv rm rmdir sleep touch uname wc \
                chroot cron getconf logger tftp mknod mkfifo setsid flock \
                xinstall hostname logname
SBASE_TOOLS  := $(filter-out $(SBASE_SKIP),$(notdir $(basename $(wildcard $(SBASE_SRC)/*.c))))
SBASE_LIB_SRCS := $(wildcard $(SBASE_SRC)/libutil/*.c $(SBASE_SRC)/libutf/*.c)
SBASE_LIB_OBJS := $(patsubst $(SBASE_SRC)/%.c,$(SBASE_BUILD)/%.o,$(SBASE_LIB_SRCS))
SBASE_A      := $(SBASE_BUILD)/libsbase.a
SBASE_BINS   := $(addprefix $(USER_BUILD)/bin/,$(SBASE_TOOLS))
ifeq ($(HAVE_SBASE),1)
  USER_PROGS += $(SBASE_TOOLS)
  USER_BINS += $(SBASE_BINS)
  USER_STRIPPED += $(addprefix $(USER_BUILD)/stripped/,$(SBASE_TOOLS))
endif
# /bin/sh = rozsh-এর কপি (system(), make-এর রেসিপি `sh -c` দিয়ে চলে)
USER_PROGS += sh
USER_BINS += $(USER_BUILD)/bin/sh
USER_STRIPPED += $(USER_BUILD)/stripped/sh
# ধাপ ১২: /bin/menu = rozmenu-এর কপি (shell-এ `menu`)
USER_PROGS += menu
USER_BINS += $(USER_BUILD)/bin/menu
USER_STRIPPED += $(USER_BUILD)/stripped/menu
# ধাপ ৩৬ছ: /bin/limine — Limine-এর নিজের installer (limine/limine.c, BSD-2), rozinstall-এর BIOS বুটের জন্য
ifneq ($(wildcard $(LIMINE_DIR)/limine.c),)
USER_PROGS += limine
USER_BINS += $(USER_BUILD)/bin/limine
USER_STRIPPED += $(USER_BUILD)/stripped/limine
endif
# ধাপ ১২: মেনুর এন্ট্রি (sysroot/usr/share/apps/*.app) — disk-update-এ হালনাগাদ হয়
APP_FILES    := $(wildcard sysroot/usr/share/apps/*.app)
# ধাপ ১২ক: edit --new-এর টেমপ্লেট (sysroot/usr/share/templates/*)
TEMPLATE_FILES := $(wildcard sysroot/usr/share/templates/*)
# ধাপ ১৩: ফন্ট (PSF কনসোল-ফন্ট, TrueType) আর গ্রাফিক্স ডেমোর ছবি
FONT_FILES   := $(wildcard sysroot/usr/share/fonts/*) $(FONT_EXTRA)
IMAGE_FILES  := $(wildcard sysroot/usr/share/images/*)
# ধাপ ১৪খ: আইকনের ছবি (/usr/share/icons/<নাম>.png — না থাকলে আঁকা চিহ্ন)
ICON_FILES   := $(filter-out %/modern,$(wildcard sysroot/usr/share/icons/*))
# ধাপ ৩২চ: Modern থিমের আইকন (/usr/share/icons/modern/<নাম>.png — toolchain/mk-modern-icons.py)
MODERN_ICON_FILES := $(wildcard sysroot/usr/share/icons/modern/*.png)
# ধাপ ৩৮ঢ: Hardware Information-এর নামের তালিকা, তাদের লাইসেন্স আর README (/usr/share/hwinfo)
HWINFO_FILES := $(wildcard sysroot/usr/share/hwinfo/*)
# ধাপ ১৫ক: উদাহরণ কার্নেল মডিউল (modules/*.c → /lib/modules/*.ko, সোর্স /usr/src/modules)
MOD_SRCS     := $(wildcard modules/*.c)
MOD_KOS      := $(patsubst modules/%.c,$(BUILD)/modules/%.ko,$(MOD_SRCS))
# ধাপ ১৩: গ্রাফিক্স ডেমোর সোর্স /usr/src/gfx-এ (নিজে বদলে tcc দিয়ে চালানোর জন্য)
GFX_SRC_FILES := $(wildcard userland/gfx/*.c)
# ধাপ ১৮ক: গেমের সোর্স /usr/src/games-এ, ছবি /usr/share/games-এ
GAME_SRC_FILES := $(wildcard userland/games/*.c) userland/lua/luagame.c
GAME_DATA_FILES := $(wildcard sysroot/usr/share/games/*)
# ধাপ ১৯ক: C সহায়িকা (docs/cref/*.ref → /usr/share/cref)
CREF_FILES   := $(wildcard docs/cref/*.ref)
# ধাপ ৪০ঞ: বাংলা সহায়িকা (docs/cref/bn/*.ref → /usr/share/cref/bn; একই @entry, বাংলা লেখা)
CREF_BN_FILES := $(wildcard docs/cref/bn/*.ref)
# ধাপ ৩০খ: AI-কে দেওয়ার মতো এক ফাইলে পুরো রেফারেন্স → /usr/share/doc/rozos/
# ধাপ ৩৪চ: দুটো ফাইল — গেমের জন্য আর সিস্টেম/অ্যাপের জন্য; প্রতিটায় AI-এর প্রম্পট + আসল header (rozui.h ...)
AI_GAMES_DOC := $(BUILD)/rozos-for-games-ai.txt
AI_SYS_DOC   := $(BUILD)/rozos-for-system-ai.txt
AI_DOC       := $(AI_GAMES_DOC) $(AI_SYS_DOC)
AI_GAMES_HDR := userland/lib/rozgame.h userland/lib/rozgfx.h userland/lib/rozui.h
AI_SYS_HDR   := userland/lib/rozui.h userland/lib/rozgfx.h userland/lib/rozglyph.h userland/lib/rozai.h libc/include/rozos.h
AI_GAMES_REF := $(filter $(addprefix docs/cref/,00-% 10-% 11-% 12-% 13-% 14-% 15-% 23-% 30-% 31-% 32-% 34-%),$(CREF_FILES))
AI_SYS_REF   := $(filter-out $(addprefix docs/cref/,32-% 34-%),$(CREF_FILES))
EXAMPLE_SRC_FILES := userland/bin/smptest.c

# initrd ও ডিস্কের জন্য sysroot + বিল্ড করা প্রোগ্রাম একসাথে
ROOT_STAGE   := $(BUILD)/root-stage
DISK_BIN_STAMP := $(BUILD)/.disk-bin-stamp

# ---------- সোর্স ফাইল খোঁজা ----------
# kernel/cxx/ বাদে সব .c আর .S; C++ শুধু ENABLE_KCXX=1 হলে
C_SRCS   := $(shell find kernel -name '*.c' -not -path 'kernel/cxx/*' | sort)
S_SRCS   := $(shell find kernel -name '*.S' | sort)
ifeq ($(ENABLE_KCXX),1)
  CXX_SRCS := $(shell find kernel/cxx -name '*.cpp' | sort)
else
  CXX_SRCS :=
endif

OBJS := $(patsubst %,$(BUILD)/%.o,$(C_SRCS) $(S_SRCS) $(CXX_SRCS))
DEPS := $(OBJS:.o=.d)

.PHONY: all kernel libc userland tcc-check disk-update initrd iso disk disk-reset disk-check run run-uefi run-serial debug gdb clean check-tools info self-iso run-self disk-migrate run-iso run-iso-serial run-uefi-iso disk-grow

all: kernel userland $(MOD_KOS)

kernel: $(KERNEL)

libc: $(LIBC_A) $(LIBC_CRT0) $(LIBC_CRTS)

userland: $(USER_BINS) $(LIBC_CRTS) $(TCC_EXTRA) tcc-check

# ---------- কম্পাইল ----------
$(BUILD)/%.c.o: %.c config.mk
	@mkdir -p $(dir $@)
	@echo "  CC      $<"
	@$(CC) $(KERNEL_CFLAGS) -c $< -o $@

$(BUILD)/%.S.o: %.S config.mk
	@mkdir -p $(dir $@)
	@echo "  AS      $<"
	@$(CC) $(KERNEL_ASFLAGS) -c $< -o $@

$(BUILD)/%.cpp.o: %.cpp config.mk
	@mkdir -p $(dir $@)
	@echo "  CXX     $<"
	@$(CXX) $(KERNEL_CXXFLAGS) -c $< -o $@

# ---------- লিংক ----------
# ধাপ ১১খ: প্রতিটি লিংকে বিল্ড নম্বর +১ (রিপোর .build-number — make clean-এও থাকে),
# তারপর build/gen/buildinfo.c বানিয়ে কম্পাইল (rozos/buildinfo.h দেখুন)
BUILD_NUMBER_FILE := .build-number
BUILDINFO_C := $(BUILD)/gen/buildinfo.c
BUILDINFO_O := $(BUILD)/gen/buildinfo.o

$(KERNEL): $(OBJS) kernel/linker.ld
	@mkdir -p $(dir $@) $(BUILD)/gen
	@n=$$(cat $(BUILD_NUMBER_FILE) 2>/dev/null || echo 0); n=$$((n + 1)); echo $$n > $(BUILD_NUMBER_FILE); \
	 d=$$(date -u '+%Y-%m-%d %H:%M UTC'); \
	 printf '/* make তৈরি করে — বদলাবেন না */\nconst char rozos_build_id[] = "%s";\nconst char rozos_build_compiler[] = "gcc";\nconst char rozos_build_where[] = "build host";\nconst char rozos_build_date[] = "%s";\nconst char rozos_build_tag[] = "ROZOS-BUILD:%s:gcc:build host:%s";\n' \
	   "$$n" "$$d" "$$n" "$$d" > $(BUILDINFO_C); \
	 echo "  BUILD   #$$n"
	@$(CC) $(KERNEL_CFLAGS) -c $(BUILDINFO_C) -o $(BUILDINFO_O)
	@echo "  LD      $@"
	@$(CC) $(KERNEL_LDFLAGS) $(OBJS) $(BUILDINFO_O) $(KERNEL_LIBS) -o $@
ifeq ($(KASLR),1)
	@# ধাপ ৪২ar: base শূন্য নয় বলে ld ELF type EXEC লেখে; Limine শুধু ET_DYN (3) সরায়। base শূন্য করলে gdb/objdump-এর ঠিকানা বদলাত
	@printf '\003' | dd of=$@ bs=1 seek=16 conv=notrunc status=none
endif

-include $(DEPS)

# ধাপ ৯: lwIP (kernel/net/lwip) ও তার port — নিজস্ব include পথ, আর lwIP-এর
# নিজের কোডে warning বন্ধ (আমরা ওটা বদলাই না)
$(BUILD)/kernel/net/%: KERNEL_CFLAGS += -Ikernel/net/port/include -Ikernel/net/lwip/include
$(BUILD)/kernel/net/lwip/%: KERNEL_CFLAGS += -w -Werror=implicit-function-declaration \
    -Werror=int-conversion -Werror=incompatible-pointer-types   # GCC 14+ এগুলো সবসময় error
$(BUILD)/kernel/syscall/sys_net.c.o: KERNEL_CFLAGS += -Ikernel/net/port/include -Ikernel/net/lwip/include
-include $(wildcard $(USER_BUILD)/*/*.d $(LIBC_BUILD)/*.d)

# ---------- rozlibc বিল্ড ----------
$(LIBC_BUILD)/%.o: libc/src/%.c config.mk
	@mkdir -p $(dir $@)
	@echo "  CC      $< (libc)"
	@$(CC) $(LIBC_CFLAGS) -MMD -MP -c $< -o $@

$(LIBC_BUILD)/%.o: libc/src/%.S config.mk
	@mkdir -p $(dir $@)
	@echo "  AS      $< (libc)"
	@$(CC) $(LIBC_CFLAGS) -c $< -o $@

$(LIBC_A): $(LIBC_OBJS)
	@echo "  AR      $@"
	@rm -f $@
	@$(USER_AR) rcs $@ $(LIBC_OBJS)

$(LIBC_M): $(LIBC_BUILD)/math.o
	@rm -f $@
	@$(USER_AR) rcs $@ $<

$(LIBC_PTHREAD): $(LIBC_BUILD)/pthread.o
	@rm -f $@
	@$(USER_AR) rcs $@ $<

$(LIBC_RT): $(LIBC_BUILD)/time.o
	@rm -f $@
	@$(USER_AR) rcs $@ $<

# ---------- ধাপ ৩৮ধ: shared library (.so) আর ld-rozos.so ----------
# PIC কপি: একই Makefile আবার (sub-make) BUILD=$(BUILD)/pic আর -fPIC দিয়ে — প্রতিটা ফাইলের নিজের flag
# (FreeType, Mbed TLS …) একই থাকে। সেই অবজেক্ট থেকে .so; static .a আর /bin-এর প্রোগ্রাম আগের মতোই।
# rozOS-এ: /lib/ld-rozos.so (dynamic linker), /usr/lib/lib*.so (debug তথ্য ছাড়া কপি)। help ld-rozos
PIC_BUILD    := $(BUILD)/pic
SO_BUILD     := $(BUILD)/so
pic          = $(patsubst $(BUILD)/%,$(PIC_BUILD)/%,$(1))
SO_LDFLAGS   := -nostdlib -shared -Wl,-z,max-page-size=0x1000 -Wl,--hash-style=both -Wl,-z,now \
                -Wl,-z,relro -Wl,-z,noexecstack -Wl,--build-id=none -Wl,-z,defs -L$(SO_BUILD)
LIBC_SO      := $(SO_BUILD)/libc.so
LD_ROZOS     := $(SO_BUILD)/ld-rozos.so
SO_LIBS      := $(LIBC_SO) $(SO_BUILD)/librozgfx.so $(SO_BUILD)/librozui.so $(SO_BUILD)/librozhttp.so \
                $(if $(HAVE_ZLIB),$(SO_BUILD)/libz.so) $(if $(HAVE_LUA),$(SO_BUILD)/liblua.so)
SO_STRIPPED  := $(patsubst $(SO_BUILD)/%,$(SO_BUILD)/strip/%,$(SO_LIBS))
LD_STRIPPED  := $(SO_BUILD)/strip/ld-rozos.so
PIC_STAMP    := $(PIC_BUILD)/.stamp
PIC_OBJS_ALL := $(LIBC_OBJS) $(ROZGFX_OBJS) $(GFX_EXT_OBJS) $(ROZUI_OBJS) $(ROZHTTP_OBJS) $(MBEDTLS_OBJS) \
                $(if $(HAVE_ZLIB),$(ZLIB_OBJS)) $(if $(HAVE_LUA),$(LUA_OBJS))
LD_CFLAGS    := -std=c99 $(OPT) -g -pipe -Wall -Wextra -m64 -march=x86-64 -ffreestanding -nostdinc \
                -isystem $(CC_INCLUDE) -Ilibc/include -Ilibc/src -fPIC -fvisibility=hidden \
                -fno-stack-protector -fno-builtin -fno-asynchronous-unwind-tables

# সাধারণ অবজেক্ট নতুন হলে (সোর্স বদলেছে) PIC কপিও — sub-make শুধু বদলানোগুলো আবার বানায়
$(PIC_STAMP): $(PIC_OBJS_ALL) $(if $(HAVE_ZLIB),$(ZLIB_ZCONF))
	@echo "  PIC     -fPIC copies of libc, rozgfx, rozui, rozhttp$(if $(HAVE_ZLIB), zlib)$(if $(HAVE_LUA), lua) (for .so)"
	@$(MAKE) --no-print-directory BUILD=$(PIC_BUILD) EXTRA_USER_CFLAGS=-fPIC \
	  $(call pic,$(PIC_OBJS_ALL)) $(if $(HAVE_ZLIB),$(call pic,$(ZLIB_ZCONF)))
	@touch $@

$(LIBC_SO): $(PIC_STAMP)
	@mkdir -p $(dir $@)
	@echo "  SO      $@"
	@$(CC) $(SO_LDFLAGS) -Wl,-soname,libc.so -o $@ $(call pic,$(LIBC_OBJS)) -lgcc

$(SO_BUILD)/librozgfx.so: $(PIC_STAMP) $(LIBC_SO)
	@echo "  SO      $@"
	@$(CC) $(SO_LDFLAGS) -Wl,-soname,librozgfx.so -o $@ $(call pic,$(ROZGFX_OBJS) $(GFX_EXT_OBJS)) -lc -lgcc

$(SO_BUILD)/librozui.so: $(PIC_STAMP) $(SO_BUILD)/librozgfx.so $(LIBC_SO)
	@echo "  SO      $@"
	@$(CC) $(SO_LDFLAGS) -Wl,-soname,librozui.so -o $@ $(call pic,$(ROZUI_OBJS)) -lrozgfx -lc -lgcc

$(SO_BUILD)/librozhttp.so: $(PIC_STAMP) $(LIBC_SO) $(if $(HAVE_ZLIB),$(SO_BUILD)/libz.so)
	@echo "  SO      $@"
	@$(CC) $(SO_LDFLAGS) -Wl,-soname,librozhttp.so -o $@ $(call pic,$(ROZHTTP_OBJS) $(MBEDTLS_OBJS)) \
	  $(if $(HAVE_ZLIB),-lz) -lc -lgcc

$(SO_BUILD)/libz.so: $(PIC_STAMP) $(LIBC_SO)
	@echo "  SO      $@"
	@$(CC) $(SO_LDFLAGS) -Wl,-soname,libz.so -o $@ $(call pic,$(ZLIB_OBJS)) -lc -lgcc

$(SO_BUILD)/liblua.so: $(PIC_STAMP) $(LIBC_SO)
	@echo "  SO      $@"
	@$(CC) $(SO_LDFLAGS) -Wl,-soname,liblua.so -o $@ $(call pic,$(LUA_OBJS)) -lc -lgcc

# ld-rozos.so: libc ছাড়া, নিজেকে নিজে relocate করে (শুধু RELATIVE থাকতে পারে — নিচে যাচাই)
$(BUILD)/ld/%.o: userland/ld/%.c libc/src/rozdl.h libc/include/elf.h libc/include/link.h config.mk
	@mkdir -p $(dir $@)
	@echo "  CC      $< (ld-rozos.so)"
	@$(CC) $(LD_CFLAGS) -c $< -o $@

$(BUILD)/ld/%.o: userland/ld/%.S config.mk
	@mkdir -p $(dir $@)
	@echo "  AS      $< (ld-rozos.so)"
	@$(CC) $(LD_CFLAGS) -c $< -o $@

$(LD_ROZOS): $(BUILD)/ld/start.o $(BUILD)/ld/ld-rozos.o
	@mkdir -p $(dir $@)
	@echo "  SO      $@ (dynamic linker)"
	@$(CC) -nostdlib -shared -Wl,-Bsymbolic -Wl,-e,_dl_start -Wl,-soname,ld-rozos.so -Wl,--hash-style=both \
	  -Wl,-z,max-page-size=0x1000 -Wl,-z,now -Wl,-z,relro -Wl,-z,noexecstack -Wl,--build-id=none -o $@ $^
	@if $(CROSS)readelf -rW $@ | grep -q "R_X86_64_" && $(CROSS)readelf -rW $@ | grep "R_X86_64_" | grep -vq "R_X86_64_RELATIVE"; then \
	  echo "ld-rozos.so: relocation other than RELATIVE - it cannot relocate itself"; rm -f $@; exit 1; fi

$(SO_BUILD)/strip/%.so: $(SO_BUILD)/%.so
	@mkdir -p $(dir $@)
	@$(USER_STRIP) --strip-unneeded -o $@ $<

# dyntest (systest): GCC + GNU ld-এর dynamic প্রোগ্রাম আর তার লাইব্রেরি → /usr/lib/rozos-tests/
# (RUNPATH=$$ORIGIN: libdyntest.so পাশেই থাকে)। zlib আর Lua লাগে।
DYNTEST_DIR  := $(BUILD)/dyntest
DYNTEST_FILES := $(if $(and $(HAVE_ZLIB),$(HAVE_LUA)),$(SO_BUILD)/strip/dyntest $(SO_BUILD)/strip/libdyntest.so)
DYNTEST_FILES += $(DYNTEST_DIR)/piedbg       # ধাপ ৪০ভ-২ (debug-তথ্য রাখা — rozdbg-এর পরীক্ষা)

$(DYNTEST_DIR)/libdyntest.so: userland/dyntest/libdyntest.c $(LIBC_SO) config.mk
	@mkdir -p $(dir $@)
	@echo "  SO      $@ (test)"
	@$(CC) $(USER_CFLAGS) -fPIC -c $< -o $(DYNTEST_DIR)/libdyntest.o
	@$(CC) $(SO_LDFLAGS) -Wl,-soname,libdyntest.so -o $@ $(DYNTEST_DIR)/libdyntest.o -lc -lgcc

$(DYNTEST_DIR)/dyntest: userland/dyntest/dyntest.c $(DYNTEST_DIR)/libdyntest.so $(SO_LIBS) $(LIBC_CRT0) config.mk
	@echo "  LD      $@ (dynamic test)"
	@$(CC) $(USER_CFLAGS) -Iuserland/lib -I$(ZLIB_BUILD)/include -I$(ZLIB_SRC) -I$(LUA_SRC) -c $< -o $(DYNTEST_DIR)/dyntest.o
	@$(CC) -nostdlib -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--dynamic-linker=/lib/ld-rozos.so \
	  -Wl,--hash-style=both -Wl,--build-id=none -Wl,-rpath,'$$ORIGIN' -Wl,--enable-new-dtags -Wl,--no-as-needed \
	  $(LIBC_CRT0) $(DYNTEST_DIR)/dyntest.o -L$(DYNTEST_DIR) -ldyntest -L$(SO_BUILD) \
	  -lrozui -lrozgfx -lrozhttp -lz -llua -lc -lgcc -o $@

$(SO_BUILD)/strip/dyntest: $(DYNTEST_DIR)/dyntest
	@mkdir -p $(dir $@)
	@$(USER_STRIP) --strip-unneeded -o $@ $<

$(SO_BUILD)/strip/libdyntest.so: $(DYNTEST_DIR)/libdyntest.so
	@mkdir -p $(dir $@)
	@$(USER_STRIP) --strip-unneeded -o $@ $<

# ধাপ ৪০ভ-২: debug-তথ্যসহ static-pie পরীক্ষা-প্রোগ্রাম (rozdbg PIE-তে ঠিকানা মেলায় কিনা) — libc-র PIC অবজেক্ট থেকে
$(DYNTEST_DIR)/piedbg: userland/dyntest/piedbg.c $(PIC_STAMP) $(LIBC_CRT0) config.mk
	@mkdir -p $(dir $@)
	@echo "  LD      $@ (static-pie test)"
	@$(CC) $(USER_CFLAGS) -fPIC -O0 -g -c $< -o $(DYNTEST_DIR)/piedbg.o
	@rm -f $(DYNTEST_DIR)/libc-pic.a && $(USER_AR) rcs $(DYNTEST_DIR)/libc-pic.a $(call pic,$(LIBC_OBJS))
	@$(USER_STRIP) --strip-debug $(DYNTEST_DIR)/libc-pic.a
	@$(CC) -nostdlib -static-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-z,text \
	  $(LIBC_CRT0) $(DYNTEST_DIR)/piedbg.o $(DYNTEST_DIR)/libc-pic.a -lgcc -o $@

userland: $(SO_STRIPPED) $(LD_STRIPPED) $(DYNTEST_FILES)

# ---------- ইউজার প্রোগ্রাম বিল্ড ----------
$(USER_BUILD)/obj/%.o: %.c config.mk
	@mkdir -p $(dir $@)
	@echo "  CC      $< (user)"
	@$(CC) $(USER_CFLAGS) $(PROG_EXTRA_CFLAGS) -Iuserland/lib -MMD -MP -c $< -o $@

# ধাপ ৩৭ন: rozwifid-এর WPA3 (SAE) Mbed TLS-এর bignum/elliptic curve ব্যবহার করে (librozhttp-এ আগেই আছে)
$(USER_BUILD)/obj/rozwifid.o: PROG_EXTRA_CFLAGS := $(if $(HAVE_MBEDTLS),-DROZOS_HAVE_MBEDTLS -Iports/mbedtls \
    -I$(MBEDTLS_SRC)/include '-DMBEDTLS_USER_CONFIG_FILE="rozos-mbedtls-user.h"')

# ধাপ ৩৯খ: আপডেট/প্যাকেজ তালিকার Ed25519 স্বাক্ষর (userland/lib/rozsign.h) — keys/*.pub থেকে প্রকাশ্য চাবি
# build/gen/rozos_keys.h হয়ে rozpkg, rozupdate আর systest-এর ভেতরে বসে। চাবি নেই → make CROSS= keygen
KEYS_H       := $(BUILD)/gen/rozos_keys.h
KEY_PUBS     := $(wildcard keys/rozos-sign.pub keys/rozos-sign-next.pub)
$(KEYS_H): $(KEY_PUBS)
	@test -f keys/rozos-sign.pub || { echo "  ERROR   no signing key yet (keys/rozos-sign.pub) - run first:  make CROSS= keygen"; exit 1; }
	@mkdir -p $(dir $@)
	@echo "  GEN     $@ ($(words $(KEY_PUBS)) key$(if $(filter 1,$(words $(KEY_PUBS))),,s))"
	@{ echo "/* keys ফোল্ডারের .pub থেকে বানানো (Makefile) - হাতে বদলাবেন না */"; \
	   for f in $(KEY_PUBS); do \
	     k=$$(sed -n 's/^ed25519 \([0-9a-f]\{64\}\)$$/\1/p' $$f); \
	     test -n "$$k" || { echo "  ERROR   $$f is not an ed25519 public key" >&2; exit 1; }; \
	     echo "\"$$k\","; \
	   done; } > $@.tmp && mv $@.tmp $@
$(USER_BUILD)/obj/rozpkg.o $(USER_BUILD)/obj/rozupdate.o $(USER_BUILD)/obj/systest.o: $(KEYS_H)
$(USER_BUILD)/obj/rozpkg.o $(USER_BUILD)/obj/rozupdate.o $(USER_BUILD)/obj/systest.o: PROG_EXTRA_CFLAGS := -I$(BUILD)/gen

.PHONY: keygen
keygen:
	sh tools/rozos-keygen.sh

# ধাপ ৩৭ক: `প্রোগ্রাম --version` — rozOS-এর সংস্করণ (kernel/main.c-র ROZOS_VERSION) একটা ছোট object-এ, সব নিজের
# প্রোগ্রামে জোড়া; libc-র __libc_start দেখে (libc/src/stdlib.c)। সংস্করণ বদলালে নতুন করে বানায়।
ROZOS_VER_STR := $(shell sed -n 's/^\#define ROZOS_VERSION "\(.*\)"/\1/p' kernel/main.c)
APPVER_O     := $(USER_BUILD)/obj/appver.o
$(APPVER_O): kernel/main.c config.mk
	@mkdir -p $(dir $@)
	@echo "  GEN     appver.o (rozOS $(ROZOS_VER_STR))"
	@printf 'const char rozos_app_version[] = "%s (rozOS)";\n' "$(ROZOS_VER_STR)" > $(USER_BUILD)/obj/appver.c
	@$(CC) $(USER_CFLAGS) -c $(USER_BUILD)/obj/appver.c -o $@

$(USER_BUILD)/bin/%: $(USER_BUILD)/obj/%.o $(LIBC_A) $(LIBC_CRT0) $(USER_LIBS) $(APPVER_O) $(USER_BUILD)/obj/dyn-progs.list
	@mkdir -p $(dir $@)
	@echo "  LD      $@"
	@$(CC) $(USER_LDFLAGS) $(LIBC_CRT0) $(APPVER_O) $< $(USER_LIBS) $(LIBC_A) -lgcc -o $@

# ধাপ ৩৮প: সিস্টেমের গ্রাফিক্যাল অ্যাপ আর গেম dynamic — libc/rozgfx/rozui/rozhttp(/z/lua)-র .so থেকে। কোড RAM-এ
# একবারই (kernel-এর ভাগ করা পাতা), ফাইল ~১.২ MB-র জায়গায় কয়েক KB থেকে কয়েকশো KB। যাদের .so নেই (rozgame, rozcref,
# rozlock, rozai) তারা আগের মতো .a থেকে প্রোগ্রামের ভেতরে জোড়া। ইচ্ছা করে static থাকে (লাইব্রেরি নষ্ট হলেও
# সিস্টেম চালু হয়, মেরামত করা যায়): init, শেল, coreutils/sbase, rescue-র সব, kinstall/rozinstall, tcc, make,
# rozpkg, rozdbg, systest, আর গ্রাফিক্সে rozwm, desktop, rozterm, textmode, rozupdate, rozinstall-gui।
# আরও অ্যাপ: নাম DYN_PROGS-এ যোগ।
DYN_PROGS    := gcalc calendar about fontview gfxdemo gfxevents screenshot \
                files notepad paint imgview settings hwinfo code crefview propdlg deldlg lockdlg rozrec camera rozaichat fwask \
                breakout fighter platformer snake tetris print rozprint rozaccounts
DYN_BINS     := $(addprefix $(USER_BUILD)/bin/,$(DYN_PROGS))
# তালিকা বদলালে (নতুন নাম যোগ বা বাদ) ওই প্রোগ্রামগুলো আবার লিংক হয় — শুধু তালিকা বদলালেই এই ফাইল লেখা হয়
DYN_STAMP    := $(USER_BUILD)/obj/dyn-progs.list
$(shell mkdir -p $(USER_BUILD)/obj && (echo '$(DYN_PROGS)' | cmp -s - $(DYN_STAMP) || echo '$(DYN_PROGS)' > $(DYN_STAMP)))
DYN_STATIC_A := $(ROZGAME_A) $(ROZCREF_A) $(ROZLOCK_A) $(ROZAI_A) $(ROZMTP_A) $(if $(filter 1,$(HAVE_BEARSSL)),$(BEARSSL_A))
DYN_SO_LIBS  := -lrozhttp -lrozui -lrozgfx $(if $(HAVE_ZLIB),-lz) $(if $(HAVE_LUA),-llua) -lc
$(DYN_BINS): $(USER_BUILD)/bin/%: $(USER_BUILD)/obj/%.o $(SO_LIBS) $(DYN_STATIC_A) $(LIBC_CRT0) $(APPVER_O) $(DYN_STAMP)
	@mkdir -p $(dir $@)
	@echo "  LD      $@ (dynamic)"
	@$(CC) -nostdlib -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--dynamic-linker=/lib/ld-rozos.so \
	  -Wl,--hash-style=both -Wl,--build-id=none -Wl,-z,noexecstack \
	  $(LIBC_CRT0) $(APPVER_O) $< -Wl,--start-group $(DYN_STATIC_A) -Wl,--end-group \
	  -L$(SO_BUILD) -Wl,--as-needed $(DYN_SO_LIBS) -Wl,--no-as-needed -lgcc -o $@

# ---------- rozhttp ও BearSSL বিল্ড ----------
$(USER_BUILD)/lib/%.o: userland/lib/%.c config.mk
	@mkdir -p $(dir $@)
	@echo "  CC      $< (lib)"
	@$(CC) $(USER_CFLAGS) $(LIB_EXTRA_CFLAGS) -Iuserland/lib -MMD -MP -c $< -o $@

# stb_truetype (বাইরের কোড) — সতর্কবার্তা বন্ধ
$(USER_BUILD)/lib/rozgfx_ttf.o: LIB_EXTRA_CFLAGS := -w
$(USER_BUILD)/lib/rozgfx_img.o: LIB_EXTRA_CFLAGS := -w

# ধাপ ২৩ক: FreeType থাকলে rozgfx.c/rozgfx_ft.c সেটা ব্যবহার করে
ifeq ($(HAVE_FREETYPE),1)
$(USER_BUILD)/lib/rozgfx.o: LIB_EXTRA_CFLAGS := -DROZOS_HAVE_FREETYPE
$(USER_BUILD)/lib/rozgfx_ft.o: LIB_EXTRA_CFLAGS := -DROZOS_HAVE_FREETYPE -I$(FT_SRC)/include $(if $(HAVE_KBTS),-DROZOS_HAVE_KBTS)
endif
$(USER_BUILD)/lib/rozgfx_shape.o: LIB_EXTRA_CFLAGS := -w -I$(KBTS_SRC)
# ধাপ ৪২থ: libwebp থাকলে rozgfx_img.c .webp পড়ে
ifeq ($(HAVE_WEBP),1)
$(USER_BUILD)/lib/rozgfx_img.o: LIB_EXTRA_CFLAGS := -w -DROZOS_HAVE_WEBP -I$(WEBP_SRC)/src
$(USER_BUILD)/lib/rozgfx_img.o: $(WEBP_SRC)/src/webp/decode.h
endif

$(WEBP_BUILD)/%.o: $(WEBP_SRC)/src/%.c
	@mkdir -p $(dir $@)
	@echo "  CC      $< (libwebp)"
	@$(CC) $(WEBP_CFLAGS) -c $< -o $@

$(FT_BUILD)/%.o: $(FT_SRC)/src/%.c ports/freetype/rozos/rozft-module.h ports/freetype/rozos/rozft-option.h
	@mkdir -p $(dir $@)
	@echo "  CC      $< (freetype)"
	@$(CC) $(FT_CFLAGS) -c $< -o $@

$(ROZGFX_A): $(ROZGFX_OBJS) $(GFX_EXT_OBJS)
	@echo "  AR      $@"
	@rm -f $@
	@$(USER_AR) rcs $@ $(ROZGFX_OBJS) $(GFX_EXT_OBJS)

$(ROZUI_A): $(ROZUI_OBJS)
	@echo "  AR      $@"
	@rm -f $@
	@$(USER_AR) rcs $@ $(ROZUI_OBJS)

$(ROZGAME_A): $(ROZGAME_OBJS)
	@echo "  AR      $@"
	@rm -f $@
	@$(USER_AR) rcs $@ $(ROZGAME_OBJS)

$(ROZCREF_A): $(ROZCREF_OBJS)
	@echo "  AR      $@"
	@rm -f $@
	@$(USER_AR) rcs $@ $(ROZCREF_OBJS)

$(ROZLOCK_A): $(ROZLOCK_OBJS)
	@echo "  AR      $@"
	@rm -f $@
	@$(USER_AR) rcs $@ $(ROZLOCK_OBJS)

$(ROZMTP_A): $(ROZMTP_OBJS)
	@echo "  AR      $@"
	@rm -f $@
	@$(USER_AR) rcs $@ $(ROZMTP_OBJS)

$(ROZAI_A): $(ROZAI_OBJS)
	@echo "  AR      $@"
	@rm -f $@
	@$(USER_AR) rcs $@ $(ROZAI_OBJS)

# ধাপ ২৯গ: Mbed TLS আর zlib-এর inflate অংশ librozhttp.a-র ভেতরে (gzip/deflate উত্তর খোলা)
ROZHTTP_ZOBJS := $(if $(HAVE_ZLIB),$(addprefix $(ZLIB_BUILD)/,inflate.o inftrees.o inffast.o zutil.o adler32.o crc32.o))
$(USER_BUILD)/lib/rozhttp.o: LIB_EXTRA_CFLAGS := $(if $(HAVE_MBEDTLS),-DROZOS_HAVE_MBEDTLS -Iports/mbedtls \
    -I$(MBEDTLS_SRC)/include '-DMBEDTLS_USER_CONFIG_FILE="rozos-mbedtls-user.h"') \
    $(if $(HAVE_ZLIB),-DROZOS_HAVE_ZLIB -I$(ZLIB_BUILD)/include -I$(ZLIB_SRC))
$(USER_BUILD)/lib/rozhttp.o: $(if $(HAVE_ZLIB),$(ZLIB_ZCONF))

$(ROZHTTP_A): $(ROZHTTP_OBJS) $(MBEDTLS_OBJS) $(ROZHTTP_ZOBJS)
	@echo "  AR      $@"
	@rm -f $@
	@$(USER_AR) rcs $@ $(ROZHTTP_OBJS) $(MBEDTLS_OBJS) $(ROZHTTP_ZOBJS)

$(MBEDTLS_BUILD)/%.o: $(MBEDTLS_SRC)/library/%.c ports/mbedtls/rozos-mbedtls-user.h
	@mkdir -p $(dir $@)
	@echo "  CC      $< (mbedtls)"
	@$(CC) $(MBEDTLS_CFLAGS) -c $< -o $@

$(MBEDTLS_BUILD)/rozos-entropy.o: ports/mbedtls/rozos-entropy.c
	@mkdir -p $(dir $@)
	@echo "  CC      $< (mbedtls)"
	@$(CC) $(MBEDTLS_CFLAGS) -c $< -o $@

$(BEARSSL_BUILD)/%.o: $(BEARSSL_SRC)/src/%.c config.mk
	@mkdir -p $(dir $@)
	@echo "  CC      $< (bearssl)"
	@$(CC) $(BEARSSL_CFLAGS) -c $< -o $@

$(BEARSSL_A): $(BEARSSL_OBJS)
	@echo "  AR      $@"
	@rm -f $@
	@$(USER_AR) rcs $@ $(BEARSSL_OBJS)

$(USER_BUILD)/stripped/%: $(USER_BUILD)/bin/% $(USER_BUILD)/obj/pie.flag
	@mkdir -p $(dir $@)
	@$(USER_STRIP) -o $@ $<

# ---------- ধাপ ৪০ভ: static-pie ----------
# static প্রোগ্রামগুলো (DYN_PROGS ছাড়া সব সাধারণ প্রোগ্রাম) PIC sub-make-এ (-fPIC, BUILD=$(PIC_BUILD)) আবার কম্পাইল
# আর -static-pie দিয়ে লিংক — লাইব্রেরির PIC অবজেক্ট .so-র জন্য আগে থেকেই বানানো থাকে। তারপর সেই কপিই
# $(USER_BUILD)/stripped/-এ (ডিস্ক, ISO, rescue সব একই জায়গা থেকে নেয়)। kernel ET_DYN-কে এলোমেলো ঠিকানায়
# বসায় (ধাপ ৩৯ঝ, `noaslr`-এ স্থির)। `make PIE=0` = আগের মতো সব 0x400000-এ। PIE_EXCLUDE-এ নাম দিলে সেটা non-PIE।
PIE          ?= 1
PIE_EXCLUDE  ?=
# PIE (বা PIE_EXCLUDE) বদলালে এই ফাইল বদলায় — তখন stripped কপিগুলো আবার (PIE=0-তে আগের non-PIE ফেরে)
$(shell mkdir -p $(USER_BUILD)/obj && (echo '$(PIE) $(PIE_EXCLUDE)' | cmp -s - $(USER_BUILD)/obj/pie.flag || echo '$(PIE) $(PIE_EXCLUDE)' > $(USER_BUILD)/obj/pie.flag))
ifeq ($(PIE),1)
ifneq ($(PIE_LINK),1)
PIE_PROGS    := $(filter-out $(DYN_PROGS) $(MTOOLS_LINKS) $(PIE_EXCLUDE),$(USER_PROGS))
PIE_SRC      := $(addprefix $(PIC_BUILD)/userland/stripped/,$(PIE_PROGS))
# প্রতিবার sub-make (নিজেই শুধু বদলানোগুলো বানায়); stripped কপি বদলায় শুধু আসলেই আলাদা হলে
.PHONY: pie-progs
pie-progs: $(PIC_STAMP)
	@echo "  PIE     static-pie copies of $(words $(PIE_PROGS)) programs"
	@$(MAKE) --no-print-directory BUILD=$(PIC_BUILD) EXTRA_USER_CFLAGS=-fPIC PIE_LINK=1 $(PIE_SRC)
$(addprefix $(USER_BUILD)/stripped/,$(PIE_PROGS)): $(USER_BUILD)/stripped/%: pie-progs
	@mkdir -p $(dir $@)
	@cmp -s $(PIC_BUILD)/userland/stripped/$* $@ || cp $(PIC_BUILD)/userland/stripped/$* $@
endif
endif

# ---------- pdpmake ও sh ----------
$(PDPMAKE_BUILD)/%.o: $(PDPMAKE_SRC)/%.c $(PDPMAKE_SRC)/make.h config.mk
	@mkdir -p $(dir $@)
	@echo "  CC      $< (pdpmake)"
	@$(CC) $(USER_CFLAGS) -w -c $< -o $@

$(USER_BUILD)/bin/make: $(PDPMAKE_OBJS) $(LIBC_A) $(LIBC_CRT0)
	@mkdir -p $(dir $@)
	@echo "  LD      $@"
	@$(CC) $(USER_LDFLAGS) $(LIBC_CRT0) $(PDPMAKE_OBJS) $(LIBC_A) -lgcc -o $@

$(USER_BUILD)/bin/sh: $(USER_BUILD)/bin/rozsh
	@cp $< $@

# ধাপ ৩৬ছ: Limine-এর installer rozOS-এর জন্য (limine-bios-hdd.h = BIOS বুট কোড, ভেতরেই)
$(USER_BUILD)/bin/limine: $(LIMINE_DIR)/limine.c $(LIMINE_DIR)/limine-bios-hdd.h $(LIBC_A) $(LIBC_CRT0) config.mk
	@mkdir -p $(dir $@) $(USER_BUILD)/obj
	@echo "  CC      $< (limine)"
	@$(CC) $(USER_CFLAGS) -w -I$(LIMINE_DIR) -c $< -o $(USER_BUILD)/obj/limine-tool.o
	@$(CC) $(USER_LDFLAGS) $(LIBC_CRT0) $(USER_BUILD)/obj/limine-tool.o $(LIBC_A) -lgcc -o $@

# ---------- sbase (ধাপ ১৯ছ) ----------
$(SBASE_BUILD)/%.o: $(SBASE_SRC)/%.c config.mk
	@mkdir -p $(dir $@)
	@echo "  CC      $< (sbase)"
	@$(CC) $(USER_CFLAGS) -w -c $< -o $@

# rozlibc-তেও reallocarray আছে — sbase-এর নিজেরটার নাম বদলে দুটো একসাথে থাকে
$(SBASE_BUILD)/libutil/reallocarray.o: $(SBASE_SRC)/libutil/reallocarray.c config.mk
	@mkdir -p $(dir $@)
	@echo "  CC      $< (sbase)"
	@$(CC) $(USER_CFLAGS) -w -c $< -o $@
	@$(CROSS)objcopy --redefine-sym reallocarray=sbase_reallocarray $@

$(SBASE_A): $(SBASE_LIB_OBJS)
	@echo "  AR      $@"
	@rm -f $@
	@$(USER_AR) rcs $@ $(SBASE_LIB_OBJS)

$(SBASE_BINS): $(USER_BUILD)/bin/%: $(SBASE_BUILD)/%.o $(SBASE_A) $(LIBC_A) $(LIBC_CRT0)
	@mkdir -p $(dir $@)
	@echo "  LD      $@ (sbase)"
	@$(CC) $(USER_LDFLAGS) $(LIBC_CRT0) $< $(SBASE_A) $(LIBC_A) -lgcc -o $@

# ---------- Lua ও zlib (ধাপ ১৬খ-১) ----------
$(LUA_BUILD)/%.o: $(LUA_SRC)/%.c config.mk
	@mkdir -p $(dir $@)
	@echo "  CC      $< (lua)"
	@$(CC) $(LUA_CFLAGS) -c $< -o $@

$(LUA_A): $(LUA_OBJS)
	@echo "  AR      $@"
	@rm -f $@
	@$(USER_AR) rcs $@ $(LUA_OBJS)

$(USER_BUILD)/bin/lua: $(LUA_BUILD)/lua.o $(LUA_A) $(LIBC_A) $(LIBC_CRT0)
	@mkdir -p $(dir $@)
	@echo "  LD      $@"
	@$(CC) $(USER_LDFLAGS) $(LIBC_CRT0) $(LUA_BUILD)/lua.o $(LUA_A) $(LIBC_A) -lgcc -o $@

# ---------- xorriso (ধাপ ৪২y) ----------
$(XORRISO_SRC)/config.h: ports/xorriso/config.h $(XORRISO_SRC)/.rozos-sha256
	@cp $< $@

$(XORRISO_BUILD)/%.o: $(XORRISO_SRC)/%.c $(XORRISO_SRC)/config.h config.mk
	@mkdir -p $(dir $@)
	@echo "  CC      $< (xorriso)"
	@$(CC) $(XORRISO_CFLAGS) -c $< -o $@

$(USER_BUILD)/bin/xorriso: $(XORRISO_OBJS) $(LIBC_A) $(LIBC_CRT0)
	@mkdir -p $(dir $@)
	@echo "  LD      $@"
	@$(CC) $(USER_LDFLAGS) $(LIBC_CRT0) $(XORRISO_OBJS) $(LIBC_A) -lgcc -o $@

# ---------- dosfstools (ধাপ ৪২aq) ----------
$(DOSFS_BUILD)/device_info.o: DOSFS_EXTRA := -Dis_device_mounted=dosfs_orig_is_device_mounted -Dget_device_info=dosfs_orig_get_device_info
$(DOSFS_BUILD)/io.o: DOSFS_EXTRA := -Dfs_open=dosfs_orig_fs_open -Dread=rozos_dosfs_read -Dwrite=rozos_dosfs_write
$(DOSFS_BUILD)/mkfs.fat.o: DOSFS_EXTRA := -Dread=rozos_dosfs_read -Dwrite=rozos_dosfs_write
$(DOSFS_BUILD)/rozos-dev.o: ports/dosfstools/rozos-dev.c ports/fatsafe/fatsafe.h $(DOSFS_SRC)/.rozos-sha256 config.mk
	@mkdir -p $(dir $@)
	@echo "  CC      $< (dosfstools)"
	@$(CC) $(USER_CFLAGS) -I$(DOSFS_SRC)/src -c $< -o $@

$(DOSFS_BUILD)/fatsafe.o: ports/fatsafe/fatsafe.c ports/fatsafe/fatsafe.h config.mk
	@mkdir -p $(dir $@)
	@echo "  CC      $< (dosfstools)"
	@$(CC) $(USER_CFLAGS) -c $< -o $@

$(DOSFS_BUILD)/%.o: $(DOSFS_SRC)/src/%.c ports/dosfstools/config.h ports/dosfstools/version.h $(DOSFS_SRC)/.rozos-sha256 config.mk
	@mkdir -p $(dir $@)
	@echo "  CC      $< (dosfstools)"
	@$(CC) $(DOSFS_CFLAGS) $(DOSFS_EXTRA) -c $< -o $@

$(USER_BUILD)/bin/mkfs.fat: $(DOSFS_MKFS) $(LIBC_A) $(LIBC_CRT0)
	@mkdir -p $(dir $@)
	@echo "  LD      $@"
	@$(CC) $(USER_LDFLAGS) $(LIBC_CRT0) $(DOSFS_MKFS) $(LIBC_A) -lgcc -o $@

$(USER_BUILD)/bin/fsck.fat: $(DOSFS_FSCK) $(LIBC_A) $(LIBC_CRT0)
	@mkdir -p $(dir $@)
	@echo "  LD      $@"
	@$(CC) $(USER_LDFLAGS) $(LIBC_CRT0) $(DOSFS_FSCK) $(LIBC_A) -lgcc -o $@

$(USER_BUILD)/bin/fatlabel: $(DOSFS_FLABEL) $(LIBC_A) $(LIBC_CRT0)
	@mkdir -p $(dir $@)
	@echo "  LD      $@"
	@$(CC) $(USER_LDFLAGS) $(LIBC_CRT0) $(DOSFS_FLABEL) $(LIBC_A) -lgcc -o $@

# ---------- mtools (ধাপ ৪২aq) ----------
$(MTOOLS_BUILD)/plain_io.o: MTOOLS_EXTRA := -Dopen=rozos_mtools_open -Dfstat=rozos_mtools_fstat
$(MTOOLS_BUILD)/rozos-mtools.o: ports/mtools/rozos-mtools.c ports/fatsafe/fatsafe.h config.mk
	@mkdir -p $(dir $@)
	@echo "  CC      $< (mtools)"
	@$(CC) $(USER_CFLAGS) -c $< -o $@

$(MTOOLS_BUILD)/fatsafe.o: ports/fatsafe/fatsafe.c ports/fatsafe/fatsafe.h config.mk
	@mkdir -p $(dir $@)
	@echo "  CC      $< (mtools)"
	@$(CC) $(USER_CFLAGS) -c $< -o $@

$(MTOOLS_BUILD)/mlink.o: ports/mtools/mlink.c config.mk
	@mkdir -p $(dir $@)
	@echo "  CC      $< (mtools)"
	@$(CC) $(USER_CFLAGS) -c $< -o $@

$(MTOOLS_BUILD)/%.o: $(MTOOLS_SRC)/%.c ports/mtools/config.h $(MTOOLS_SRC)/.rozos-sha256 config.mk
	@mkdir -p $(dir $@)
	@echo "  CC      $< (mtools)"
	@$(CC) $(MTOOLS_CFLAGS) $(MTOOLS_EXTRA) -c $< -o $@

$(USER_BUILD)/bin/mtools: $(MTOOLS_OBJS) $(LIBC_A) $(LIBC_CRT0)
	@mkdir -p $(dir $@)
	@echo "  LD      $@"
	@$(CC) $(USER_LDFLAGS) $(LIBC_CRT0) $(MTOOLS_OBJS) $(LIBC_A) -lgcc -o $@

# নামগুলো dynamic (libc.so): static হলে প্রতিটা ~160 KB, লাইভ ISO-র RAM-এ ১৭ গুণ; dynamic-এ কয়েক KB। তাই PIE-র তালিকায় নেই।
$(addprefix $(USER_BUILD)/bin/,$(MTOOLS_LINKS)): $(MTOOLS_BUILD)/mlink.o $(SO_LIBS) $(LIBC_CRT0)
	@mkdir -p $(dir $@)
	@echo "  LD      $@ (dynamic)"
	@$(CC) -nostdlib -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--dynamic-linker=/lib/ld-rozos.so \
	  -Wl,--hash-style=both -Wl,--build-id=none -Wl,-z,noexecstack \
	  $(LIBC_CRT0) $(MTOOLS_BUILD)/mlink.o -L$(SO_BUILD) -lc -lgcc -o $@

# ---------- NASM (ধাপ ৪২w) ----------
$(NASM_BUILD)/%.o: $(NASM_SRC)/%.c ports/nasm/config/config.h $(NASM_SRC)/.rozos-commit config.mk
	@mkdir -p $(dir $@)
	@echo "  CC      $< (nasm)"
	@$(CC) $(NASM_CFLAGS) -c $< -o $@

$(NASM_A): $(call nasm_o,$(NASM_COM))
$(NASM_ASM_A): $(call nasm_o,$(NASM_ASM))
$(NASM_DIS_A): $(call nasm_o,$(NASM_DIS))
$(NASM_A) $(NASM_ASM_A) $(NASM_DIS_A):
	@echo "  AR      $@"
	@rm -f $@
	@$(USER_AR) rcs $@ $^

$(USER_BUILD)/bin/nasm: $(NASM_BUILD)/nasm.o $(NASM_ASM_A) $(NASM_A) $(LIBC_A) $(LIBC_CRT0)
	@mkdir -p $(dir $@)
	@echo "  LD      $@"
	@$(CC) $(USER_LDFLAGS) $(LIBC_CRT0) $< $(NASM_ASM_A) $(NASM_A) $(LIBC_A) -lgcc -o $@

$(USER_BUILD)/bin/ndisasm: $(NASM_BUILD)/ndisasm.o $(NASM_DIS_A) $(NASM_A) $(LIBC_A) $(LIBC_CRT0)
	@mkdir -p $(dir $@)
	@echo "  LD      $@"
	@$(CC) $(USER_LDFLAGS) $(LIBC_CRT0) $< $(NASM_DIS_A) $(NASM_A) $(LIBC_A) -lgcc -o $@

$(NASM_BUILD)/nasm.o: $(NASM_SRC)/asm/nasm.c ports/nasm/config/config.h $(NASM_SRC)/.rozos-commit config.mk
	@mkdir -p $(dir $@)
	@echo "  CC      $< (nasm)"
	@$(CC) $(NASM_CFLAGS) -c $< -o $@

$(NASM_BUILD)/ndisasm.o: $(NASM_SRC)/disasm/ndisasm.c ports/nasm/config/config.h $(NASM_SRC)/.rozos-commit config.mk
	@mkdir -p $(dir $@)
	@echo "  CC      $< (nasm)"
	@$(CC) $(NASM_CFLAGS) -c $< -o $@

# ধাপ ১৭খ: rozpkg zlib দিয়ে (.tar.gz প্যাকেজ); zlib না থাকলে সাধারণ নিয়মেই (শুধু .tar)
ifeq ($(HAVE_ZLIB),1)
$(USER_BUILD)/obj/rozpkg.o: userland/net/rozpkg.c $(ZLIB_ZCONF) config.mk
	@mkdir -p $(dir $@)
	@echo "  CC      $< (user, zlib)"
	@$(CC) $(USER_CFLAGS) $(PROG_EXTRA_CFLAGS) -Iuserland/lib -DROZPKG_ZLIB -I$(ZLIB_BUILD)/include -I$(ZLIB_SRC) -MMD -MP -c $< -o $@

$(USER_BUILD)/bin/rozpkg: $(USER_BUILD)/obj/rozpkg.o $(ZLIB_A) $(USER_LIBS) $(LIBC_A) $(LIBC_CRT0)
	@mkdir -p $(dir $@)
	@echo "  LD      $@"
	@$(CC) $(USER_LDFLAGS) $(LIBC_CRT0) $< $(USER_LIBS) $(ZLIB_A) $(LIBC_A) -lgcc -o $@
endif

$(USER_BUILD)/obj/luagame.o: userland/lua/luagame.c userland/lib/rozgame.h userland/lib/rozgfx.h config.mk
	@mkdir -p $(dir $@)
	@echo "  CC      $<"
	@$(CC) $(USER_CFLAGS) -Iuserland/lib -I$(LUA_SRC) -c $< -o $@

$(USER_BUILD)/bin/luagame: $(USER_BUILD)/obj/luagame.o $(LUA_A) $(USER_LIBS) $(LIBC_A) $(LIBC_CRT0)
	@mkdir -p $(dir $@)
	@echo "  LD      $@"
	@$(CC) $(USER_LDFLAGS) $(LIBC_CRT0) $< $(LUA_A) $(USER_LIBS) $(LIBC_A) -lgcc -o $@

$(ZLIB_ZCONF): $(ZLIB_SRC)/zconf.h
	@mkdir -p $(dir $@)
	@sed 's|^#ifdef HAVE_UNISTD_H    /\* may be set to #if 1 by ./configure \*/|#if 1    /* rozOS: unistd.h আছে */|' $< > $@

$(ZLIB_BUILD)/%.o: $(ZLIB_SRC)/%.c $(ZLIB_ZCONF) config.mk
	@mkdir -p $(dir $@)
	@echo "  CC      $< (zlib)"
	@$(CC) $(ZLIB_CFLAGS) -c $< -o $@

$(ZLIB_BUILD)/minigzip.o: $(ZLIB_SRC)/test/minigzip.c $(ZLIB_ZCONF) config.mk
	@mkdir -p $(dir $@)
	@echo "  CC      $< (zlib)"
	@$(CC) $(ZLIB_CFLAGS) -c $< -o $@

$(ZLIB_A): $(ZLIB_OBJS)
	@echo "  AR      $@"
	@rm -f $@
	@$(USER_AR) rcs $@ $(ZLIB_OBJS)

$(USER_BUILD)/bin/gzip: $(ZLIB_BUILD)/minigzip.o $(ZLIB_A) $(LIBC_A) $(LIBC_CRT0)
	@mkdir -p $(dir $@)
	@echo "  LD      $@"
	@$(CC) $(USER_LDFLAGS) $(LIBC_CRT0) $(ZLIB_BUILD)/minigzip.o $(ZLIB_A) $(LIBC_A) -lgcc -o $@

$(USER_BUILD)/bin/gunzip: $(USER_BUILD)/bin/gzip
	@cp $< $@

$(BUILD)/devlib/liblua.a: $(LUA_A)
	@mkdir -p $(dir $@)
	@strip --strip-debug -o $@ $<

$(BUILD)/devlib/libz.a: $(ZLIB_A)
	@mkdir -p $(dir $@)
	@strip --strip-debug -o $@ $<

$(USER_BUILD)/bin/menu: $(USER_BUILD)/bin/rozmenu
	@cp $< $@

# ---------- TCC বিল্ড (হোস্টের ক্রস-কম্পাইলার দিয়ে, rozlibc-র সাথে) ----------
# ধাপ ৩৮ধ: rozos.patch বদলালে আগের clone-এ নতুন প্যাচ (ইন্টারনেট লাগে না; toolchain/get-tcc.sh)
$(TCC_SRC)/.rozos-commit: ports/tcc/rozos.patch
	@./toolchain/get-tcc.sh && touch $@

$(TCC_BUILD)/tcc.o: $(TCC_SRC)/tcc.c ports/tcc/config.h $(TCC_SRC)/.rozos-commit $(wildcard $(TCC_SRC)/*.c $(TCC_SRC)/*.h)
	@mkdir -p $(dir $@)
	@echo "  CC      $< (tcc)"
	@$(CC) $(TCC_CFLAGS) -c $< -o $@

$(USER_BUILD)/bin/tcc: $(TCC_BUILD)/tcc.o $(LIBC_A) $(LIBC_CRT0)
	@mkdir -p $(dir $@)
	@echo "  LD      $@"
	@$(CC) $(USER_LDFLAGS) $(LIBC_CRT0) $< $(LIBC_A) -lgcc -o $@

# ধাপ ৩৮ধ: libtcc1.a-র অবজেক্ট -fPIC (আর লুকানো): `tcc -shared`-এর .so-তেও বসে (absolute ঠিকানা নয়),
# static প্রোগ্রামে আগের মতোই কাজ করে। runmain.o (tcc -run) আগের মতো।
$(TCC_LIB1_OBJS): TCC_LIB_PIC := -fPIC -fvisibility=hidden

$(TCC_BUILD)/lib/%.o: $(TCC_SRC)/lib/%.c config.mk $(TCC_SRC)/.rozos-commit
	@mkdir -p $(dir $@)
	@echo "  CC      $< (libtcc1)"
	@$(CC) $(TCC_CFLAGS) $(TCC_LIB_PIC) -fno-omit-frame-pointer -c $< -o $@

$(TCC_BUILD)/lib/%.o: $(TCC_SRC)/lib/%.S config.mk $(TCC_SRC)/.rozos-commit
	@mkdir -p $(dir $@)
	@echo "  AS      $< (libtcc1)"
	@$(CC) $(TCC_CFLAGS) $(TCC_LIB_PIC) -c $< -o $@

$(TCC_LIB1): $(TCC_LIB1_OBJS)
	@echo "  AR      $@"
	@rm -f $@
	@$(USER_AR) rcs $@ $(TCC_LIB1_OBJS)

tcc-check:
	@test -n "$(HAVE_TCC)" || echo "  NOTE    TCC সোর্স নেই — /bin/tcc বাদ। আনতে: ./toolchain/get-tcc.sh"
	@test -n "$(HAVE_PDPMAKE)" || echo "  NOTE    pdpmake সোর্স নেই — /bin/make বাদ। আনতে: ./toolchain/get-pdpmake.sh"
	@test -n "$(HAVE_BEARSSL)" || echo "  NOTE    BearSSL সোর্স নেই — https ও rozpkg চলবে না। আনতে: ./toolchain/get-bearssl.sh"
	@test -n "$(HAVE_FREETYPE)" || echo "  NOTE    FreeType সোর্স নেই — লেখা আগের মতো বিটম্যাপে। আনতে: ./toolchain/get-freetype.sh"
	@test -n "$(HAVE_KBTS)" || echo "  NOTE    kb_text_shape নেই — বাংলা যুক্তাক্ষর জোড়া লাগবে না। আনতে: ./toolchain/get-kbts.sh"
	@test -n "$(HAVE_WEBP)" || echo "  NOTE    libwebp নেই — .webp ছবি খুলবে না। আনতে: ./toolchain/get-libwebp.sh"
	@test -n "$(FONT_EXTRA)" || echo "  NOTE    TrueType ফন্ট নেই (Inter, JetBrains Mono ...)। আনতে: ./toolchain/get-fonts.sh"
	@test -n "$(HAVE_SBASE)" || echo "  NOTE    sbase সোর্স নেই — grep, sed, sort, head, tail ... বাদ। আনতে: ./toolchain/get-sbase.sh"
	@test -n "$(HAVE_LUA)" || echo "  NOTE    Lua সোর্স নেই — /bin/lua বাদ। আনতে: ./toolchain/get-lua.sh"
	@test -n "$(HAVE_ZLIB)" || echo "  NOTE    zlib সোর্স নেই — libz ও gzip বাদ। আনতে: ./toolchain/get-zlib.sh"
	@test -n "$(HAVE_NASM)" || echo "  NOTE    NASM সোর্স নেই — /bin/nasm, ndisasm বাদ। আনতে: ./toolchain/get-nasm.sh"
	@test -n "$(HAVE_XORRISO)" || echo "  NOTE    xorriso সোর্স নেই — /bin/xorriso বাদ। আনতে: ./toolchain/get-xorriso.sh"
	@test -n "$(HAVE_DOSFS)" || echo "  NOTE    dosfstools সোর্স নেই — /bin/mkfs.fat, fsck.fat, fatlabel বাদ। আনতে: ./toolchain/get-dosfstools.sh"
	@test -n "$(HAVE_MTOOLS)" || echo "  NOTE    mtools সোর্স নেই — /bin/mtools, mcopy, mdir ... বাদ। আনতে: ./toolchain/get-mtools.sh"
	@test -n "$(HAVE_BUNDLED)" || echo "  NOTE    GCC/binutils-এর প্যাকেজ নেই — ISO আর ডিস্কে বাদ। আনতে: ./toolchain/get-bundled.sh"

# মধ্যবর্তী .o ফাইল make যেন মুছে না ফেলে (নইলে প্রতিবার আবার বিল্ড)
.SECONDARY: $(FT_OBJS) $(WEBP_OBJS) $(LUA_OBJS) $(LUA_BUILD)/lua.o $(NASM_OBJS) $(NASM_BUILD)/nasm.o $(NASM_BUILD)/ndisasm.o $(XORRISO_OBJS) $(DOSFS_OBJS) $(MTOOLS_OBJS) $(MTOOLS_BUILD)/mlink.o $(ZLIB_OBJS) $(ZLIB_BUILD)/minigzip.o $(PDPMAKE_OBJS) $(BEARSSL_OBJS) $(ROZHTTP_OBJS) $(ROZGFX_OBJS) $(ROZUI_OBJS) $(ROZGAME_OBJS) $(ROZCREF_OBJS) $(ROZLOCK_OBJS) $(SBASE_LIB_OBJS) $(patsubst %,$(SBASE_BUILD)/%.o,$(SBASE_TOOLS)) $(LIBC_OBJS) $(LIBC_CRT0) $(LIBC_CRTS) $(TCC_LIB1_OBJS) $(TCC_RUNMAIN) $(TCC_BUILD)/tcc.o $(patsubst %,$(USER_BUILD)/obj/%.o,$(USER_PROGS)) $(USER_BINS)

# sysroot + /bin-এর প্রোগ্রাম + rozlibc (/usr/include, /usr/lib — ধাপ ৮-এর TCC-র জন্য)
$(BUILD)/modules/%.ko: modules/%.c kernel/include/rozos/module.h kernel/include/rozos/driver.h kernel/include/rozos/pci.h
	@mkdir -p $(dir $@)
	@echo "  MOD     $@"
	@$(CC) $(filter-out -ffunction-sections -fdata-sections -MMD -MP -g $(KERNEL_ADDR_FLAGS),$(KERNEL_CFLAGS)) $(KERNEL_FIXED_FLAGS) -c $< -o $@

define stage_root
	@rm -rf $(1) && mkdir -p $(1)
	@tar -C $(SYSROOT) --exclude=.keep -cf - . | tar -C $(1) -xf -
	@mkdir -p $(1)/bin $(1)/tmp $(1)/dev $(1)/usr/include $(1)/usr/lib
	@cp $(USER_STRIPPED) $(1)/bin/
	@cp -r libc/include/. $(1)/usr/include/
	@cp $(LIBC_A) $(LIBC_CRT0) $(LIBC_CRTS) $(1)/usr/lib/
	@cp $(LIBC_CRT0) $(1)/usr/lib/crt1.o
	@mkdir -p $(1)/lib && cp $(LD_STRIPPED) $(1)/lib/ && cp $(SO_STRIPPED) $(1)/usr/lib/
	$(if $(DYNTEST_FILES),@mkdir -p $(1)/usr/lib/rozos-tests && cp $(DYNTEST_FILES) $(1)/usr/lib/rozos-tests/)
	@mkdir -p $(1)/usr/share/help && cp $(HELP_FILES) $(1)/usr/share/help/
	@mkdir -p $(1)/usr/share/help/bn && $(if $(HELP_BN_FILES),cp $(HELP_BN_FILES) $(1)/usr/share/help/bn/,true)
	@mkdir -p $(1)/usr/share/doc/rozos/cref $(1)/usr/src/examples && cp $(AI_DOC) README.md $(1)/usr/share/doc/rozos/ && \
	  cp $(CREF_FILES) $(1)/usr/share/doc/rozos/cref/ && cp $(EXAMPLE_SRC_FILES) $(1)/usr/src/examples/
	@mkdir -p $(1)/usr/share/rozinstall && cp $(KERNEL) $(1)/usr/share/rozinstall/rozos-factory.elf && \
	  cp $(RESCUE_INITRD) $(1)/usr/share/rozinstall/initrd-rescue.tar && \
	  cp $(LIMINE_DIR)/BOOTX64.EFI $(LIMINE_DIR)/limine-bios.sys $(1)/usr/share/rozinstall/ && cp limine-disk.conf $(1)/usr/share/rozinstall/limine.conf
	@mkdir -p $(1)/etc/ssl $(1)/var/cache/rozpkg $(1)/var/lib/rozpkg/installed $(1)/var/log && cp $(CA_PEM) $(1)/etc/ssl/certs.pem
	@cp $(DEV_LIBS) $(1)/usr/lib/ && cp $(DEV_HEADERS) $(1)/usr/include/
	@mkdir -p $(1)/usr/src/gfx && cp $(GFX_SRC_FILES) $(1)/usr/src/gfx/
	$(if $(FONT_EXTRA),@cp $(FONT_EXTRA) $(1)/usr/share/fonts/)
	$(if $(HAVE_FREETYPE),@cp $(FT_SRC)/docs/FTL.TXT $(1)/usr/share/fonts/LICENSE-FreeType.txt)
	$(if $(HAVE_WEBP),@mkdir -p $(1)/usr/share/licenses && cp $(WEBP_SRC)/COPYING $(1)/usr/share/licenses/LICENSE-libwebp.txt && cp $(WEBP_SRC)/PATENTS $(1)/usr/share/licenses/PATENTS-libwebp.txt)
	$(if $(HAVE_NASM),@mkdir -p $(1)/usr/share/licenses $(1)/usr/share/doc/nasm && cp $(NASM_SRC)/LICENSE $(1)/usr/share/licenses/LICENSE-nasm.txt && cp $(NASM_EXAMPLES) $(1)/usr/share/doc/nasm/)
	$(if $(HAVE_XORRISO),@mkdir -p $(1)/usr/share/licenses && cp $(XORRISO_SRC)/COPYING $(1)/usr/share/licenses/LICENSE-xorriso.txt)
	$(if $(HAVE_DOSFS),@mkdir -p $(1)/usr/share/licenses && cp $(DOSFS_SRC)/COPYING $(1)/usr/share/licenses/LICENSE-dosfstools.txt)
	$(if $(HAVE_MTOOLS),@mkdir -p $(1)/usr/share/licenses && cp $(MTOOLS_SRC)/COPYING $(1)/usr/share/licenses/LICENSE-mtools.txt)
	@mkdir -p $(1)/usr/share/limine && cp $(LIMINE_SHARE) $(1)/usr/share/limine/
	@mkdir -p $(1)/usr/share/rozos && cp $(BUNDLED_TXT) $(1)/usr/share/rozos/bundled.txt
	@mkdir -p $(1)/usr/src/games $(1)/usr/share/games && cp $(GAME_SRC_FILES) $(1)/usr/src/games/
	@mkdir -p $(1)/usr/share/cref && $(if $(CREF_FILES),cp $(CREF_FILES) $(1)/usr/share/cref/,true)
	@mkdir -p $(1)/usr/share/cref/bn && $(if $(CREF_BN_FILES),cp $(CREF_BN_FILES) $(1)/usr/share/cref/bn/,true)
	@mkdir -p $(1)/lib/modules $(1)/usr/src/modules && cp $(MOD_KOS) $(1)/lib/modules/ && cp $(MOD_SRCS) $(1)/usr/src/modules/
	@mkdir -p $(1)/usr/src/rozos && cp -r kernel $(1)/usr/src/rozos/ && cp $(KSRC_MK) $(1)/usr/src/rozos/Makefile && cp $(KSRC_OBJS) $(1)/usr/src/rozos/objs.list && (cat $(BUILD_NUMBER_FILE) 2>/dev/null || echo 0) > $(1)/usr/src/rozos/.build-base
	$(if $(HAVE_TCC),@mkdir -p $(1)/usr/lib/tcc/include && cp $(TCC_SRC)/include/*.h $(1)/usr/lib/tcc/include/ && cp $(TCC_LIB1) $(TCC_RUNMAIN) $(1)/usr/lib/tcc/)
	$(if $(HAVE_TCC),@mkdir -p $(1)/usr/src/tcc && cp $(TCC_SRC_FILES) ports/tcc/config.h ports/tcc/build-in-rozos.sh $(1)/usr/src/tcc/ && cp -r $(TCC_SRC)/include $(TCC_SRC)/lib $(1)/usr/src/tcc/)
	$(if $(HAVE_LUA),@cp $(LUA_HEADERS) $(1)/usr/include/ && mkdir -p $(1)/usr/src/lua && cp $(LUA_SRC_FILES) $(1)/usr/src/lua/)
	$(if $(HAVE_ZLIB),@cp $(ZLIB_SRC)/zlib.h $(ZLIB_ZCONF) $(1)/usr/include/ && mkdir -p $(1)/usr/src/zlib && cp $(ZLIB_SRC_FILES) $(1)/usr/src/zlib/ && cp $(ZLIB_ZCONF) $(1)/usr/src/zlib/zconf.h)
	@# ধাপ ৩৬ঢ: সব সিস্টেম ফাইলের তালিকা — Upgrade-এ init আগের তালিকার সাথে মিলিয়ে বাদ পড়া ফাইল মোছে
	@(cd $(1) && { find . -type f; echo ./usr/share/rozinstall/files.list; } | sed 's|^\.||' | LC_ALL=C sort -u) > $(1).files && \
	  mv $(1).files $(1)/usr/share/rozinstall/files.list
endef

$(BUILD)/devlib/librozhttp.a: $(ROZHTTP_A)
	@mkdir -p $(dir $@)
	@strip --strip-debug -o $@ $<

$(BUILD)/devlib/librozgfx.a: $(ROZGFX_A)
	@mkdir -p $(dir $@)
	@strip --strip-debug -o $@ $<

$(BUILD)/devlib/librozui.a: $(ROZUI_A)
	@mkdir -p $(dir $@)
	@strip --strip-debug -o $@ $<

$(BUILD)/devlib/librozgame.a: $(ROZGAME_A)
	@mkdir -p $(dir $@)
	@strip --strip-debug -o $@ $<

$(BUILD)/devlib/librozcref.a: $(ROZCREF_A)
	@mkdir -p $(dir $@)
	@strip --strip-debug -o $@ $<

$(BUILD)/devlib/librozlock.a: $(ROZLOCK_A)
	@mkdir -p $(dir $@)
	@strip --strip-debug -o $@ $<

$(BUILD)/devlib/librozmtp.a: $(ROZMTP_A)
	@mkdir -p $(dir $@)
	@strip --strip-debug -o $@ $<

$(BUILD)/devlib/librozai.a: $(ROZAI_A)
	@mkdir -p $(dir $@)
	@strip --strip-debug -o $@ $<

$(BUILD)/devlib/libbearssl.a: $(BEARSSL_A)
	@mkdir -p $(dir $@)
	@echo "  STRIP   $@"
	@strip --strip-debug -o $@ $<

$(KSRC_MK): toolchain/gen-kernel-mk.sh $(KSRC_FILES)
	@mkdir -p $(dir $@)
	@echo "  GEN     $@ (rozOS-এর ভেতরের kernel Makefile)"
	@./toolchain/gen-kernel-mk.sh > $@
	@./toolchain/gen-kernel-mk.sh --objs > $(KSRC_OBJS)

$(CA_PEM): $(wildcard $(CA_BUNDLE)) $(CA_EXTRA)
	@mkdir -p $(dir $@)
	@if [ -f "$(CA_BUNDLE)" ]; then cat $(CA_BUNDLE) $(CA_EXTRA) > $@; \
	  echo "  CA      $@ ($$(grep -c 'BEGIN CERTIFICATE' $@) trusted certificates)"; \
	else cat /dev/null $(CA_EXTRA) > $@; \
	  echo "  NOTE    $(CA_BUNDLE) নেই — sudo apt install ca-certificates (নইলে https যাচাই ব্যর্থ হবে)"; fi

# ---------- initrd ----------
# USTAR ফরম্যাট (কার্নেলের initrd.c এটাই পড়ে); মালিক root, যাতে হোস্টের ইউজার নাম না ঢোকে
initrd: $(INITRD)

$(AI_GAMES_DOC): docs/ai-games-intro.txt $(AI_GAMES_HDR) $(AI_GAMES_REF)
	@mkdir -p $(dir $@)
	@{ cat docs/ai-games-intro.txt; echo "== The headers =="; \
	   for h in $(AI_GAMES_HDR); do echo; echo "==== $$(basename $$h) ===="; cat $$h; done; \
	   echo; echo "== The reference =="; cat $(AI_GAMES_REF); } > $@

$(AI_SYS_DOC): docs/ai-system-intro.txt $(AI_SYS_HDR) $(AI_SYS_REF)
	@mkdir -p $(dir $@)
	@{ cat docs/ai-system-intro.txt; echo "== The headers =="; \
	   for h in $(AI_SYS_HDR); do echo; echo "==== $$(basename $$h) ===="; cat $$h; done; \
	   echo; echo "== The reference =="; cat $(AI_SYS_REF); } > $@

$(INITRD): $(AI_DOC) $(NASM_EXAMPLES) $(LIMINE_SHARE) $(BUNDLED_TXT) $(KERNEL) $(RESCUE_INITRD) limine-disk.conf $(SYSROOT_FILES) $(USER_STRIPPED) $(LIBC_A) $(LIBC_CRTS) $(SO_STRIPPED) $(LD_STRIPPED) $(DYNTEST_FILES) $(TCC_EXTRA) $(HELP_FILES) $(HELP_BN_FILES) $(CREF_FILES) $(CREF_BN_FILES) $(CA_PEM) $(DEV_LIBS) $(DEV_HEADERS) $(KSRC_MK) $(KSRC_FILES) $(MOD_KOS)
	@mkdir -p $(dir $@)
	@echo "  TAR     $@"
	$(call stage_root,$(ROOT_STAGE))
	@tar --format=ustar --owner=0 --group=0 --numeric-owner --sort=name \
	    -cf $@ -C $(ROOT_STAGE) .

# ---------- rescue initrd (ধাপ ১৯জ) ----------
# ডিস্ক থেকে বুটে root = ext2, তখন কার্নেল initrd ছোঁয় না — কিন্তু Limine প্রতিবার পুরোটা
# মেমোরিতে তোলে আর তা ফেরত হয় না। তাই boot partition-এ শুধু উদ্ধারের জিনিস: টেক্সট shell,
# ফাইল/ডিস্কের টুল, tar/find/grep/head/tail, edit, kinstall, kmon, দরকারি help পাতা।
# /etc/rozos.conf (mode=text) আর /etc/motd ("RESCUE MODE") আসে rescue/etc থেকে।
RESCUE_PROGS := init rozsh sh ls cat cp mv rm mkdir rmdir touch wc echo clear sleep stty uname date \
                mount umount journal growfs lsusb kinstall reboot poweroff kmon edit rozhelp chattr lsattr \
                tar find grep head tail sync dmesg rozlog \
                id chown chgrp
RESCUE_BINS  := $(addprefix $(USER_BUILD)/stripped/,$(filter $(RESCUE_PROGS),$(USER_PROGS)))
RESCUE_HELP  := $(wildcard $(addprefix docs/help/,$(addsuffix .txt,rescue index help keys rozsh builtins redirect \
                mount journal growfs usb disks partitions fat kinstall boot-menu reboot edit sbase rozlock files)))
RESCUE_STAGE := $(BUILD)/rescue-stage
rescue-initrd: $(RESCUE_INITRD)

$(RESCUE_INITRD): $(RESCUE_BINS) $(RESCUE_HELP) $(wildcard rescue/etc/*) sysroot/etc/passwd sysroot/etc/group sysroot/etc/hosts sysroot/etc/hostname
	@mkdir -p $(dir $@)
	@echo "  TAR     $@ (rescue: $(words $(RESCUE_BINS)) programs)"
	@rm -rf $(RESCUE_STAGE)
	@mkdir -p $(RESCUE_STAGE)/bin $(RESCUE_STAGE)/etc $(RESCUE_STAGE)/tmp $(RESCUE_STAGE)/dev $(RESCUE_STAGE)/home \
	          $(RESCUE_STAGE)/mnt/disk $(RESCUE_STAGE)/mnt/usb $(RESCUE_STAGE)/usr/share/help $(RESCUE_STAGE)/var/log
	@cp $(RESCUE_BINS) $(RESCUE_STAGE)/bin/
	@cp sysroot/etc/passwd sysroot/etc/group sysroot/etc/hosts sysroot/etc/hostname $(RESCUE_STAGE)/etc/
	@cp rescue/etc/* $(RESCUE_STAGE)/etc/
	@cp $(RESCUE_HELP) $(RESCUE_STAGE)/usr/share/help/
	@tar --format=ustar --owner=0 --group=0 --numeric-owner --sort=name \
	    -cf $@ -C $(RESCUE_STAGE) .
.PHONY: rescue-initrd

# ---------- ডিস্ক ইমেজ (ধাপ ৫) ----------
# ইচ্ছাকৃতভাবে sysroot/-এর ওপর নির্ভরশীল নয়: একবার বানানোর পর rozOS-এর ভেতরে লেখা
# ফাইল যেন পরের make-এ মুছে না যায়। sysroot বদলালে `make disk-reset` চালাতে হয়।
disk: $(DISK)

# প্রোগ্রামগুলো order-only: প্রোগ্রাম বদলালে পুরো ডিস্ক নতুন হয় না (disk-update দেখুন)
# ধাপ ১১খ: GPT ডিস্ক — toolchain/mkdisk.sh (sgdisk, mkfs.fat, mtools লাগে)
$(DISK): | $(USER_STRIPPED) $(LIBC_A) $(LIBC_CRTS) $(SO_STRIPPED) $(LD_STRIPPED) $(DYNTEST_FILES) $(TCC_EXTRA) $(CA_PEM) $(DEV_LIBS) $(KSRC_MK) $(KERNEL) $(RESCUE_INITRD) $(LIMINE_FILES) $(MOD_KOS)
	@command -v mke2fs >/dev/null || { echo "mke2fs নেই — sudo apt install e2fsprogs"; exit 1; }
	@echo "  MKDISK  $@ ($(DISK_MIB) MiB: FAT32 boot $(ESP_MIB) MiB + ext2 root, from $(SYSROOT)/ + build/userland/bin)"
	$(call stage_root,$(DISK_STAGE))
	$(call stage_esp,$(ESP_STAGE))
	@JOURNAL=$(JOURNAL) LIMINE=$(LIMINE_DIR)/limine ./toolchain/mkdisk.sh $@ $(DISK_MIB) $(ESP_MIB) $(DISK_STAGE) $(ESP_STAGE)

# boot partition-এর ফাইল: factory kernel (gcc), initrd, Limine (BIOS + UEFI), প্রথম মেনু
# ধাপ ১৯জ: initrd.tar = ছোট rescue initrd (নাম একই, তাই limine.conf/kinstall বদলায় না)
define stage_esp
	@rm -rf $(1) && mkdir -p $(1)/EFI/BOOT $(1)/kernels
	@cp $(KERNEL) $(1)/rozos-factory.elf
	@cp $(RESCUE_INITRD) $(1)/initrd.tar
	@cp limine-disk.conf $(1)/limine.conf
	@cp $(LIMINE_DIR)/limine-bios.sys $(1)/
	@cp $(LIMINE_DIR)/BOOTX64.EFI $(LIMINE_DIR)/BOOTIA32.EFI $(1)/EFI/BOOT/
	@echo "factory" > $(1)/kernels/default
	@: > $(1)/kernels/list
endef

# ধাপ ১১খ: পুরোনো ডিস্ক (partition ছাড়া পুরোটা ext2) → নতুন GPT ডিস্ক; সব ফাইল অক্ষত
# (পুরোনোটা হুবহু sda2-তে, মাপ বাড়ানো)। পুরোনো image-এর কপি $(DISK).old-ext2-তে থাকে।
disk-migrate: $(KERNEL) $(RESCUE_INITRD) $(LIMINE_FILES)
	@test -f $(DISK) || { echo "$(DISK) নেই — make disk দিয়ে নতুন বানান"; exit 1; }
	@if [ "$$(./toolchain/disk-offsets.sh $(DISK))" != old ]; then echo "  OK      $(DISK) আগেই partition-সহ (নতুন ধরনের)"; exit 0; fi; \
	 echo "  MIGRATE $(DISK): পুরোনো ext2 → GPT (FAT32 boot + ext2 root); কপি: $(DISK).old-ext2"; \
	 cp $(DISK) $(DISK).old-ext2
	$(call stage_esp,$(ESP_STAGE))
	@if [ "$$(./toolchain/disk-offsets.sh $(DISK))" = old ]; then \
	   LIMINE=$(LIMINE_DIR)/limine ./toolchain/mkdisk.sh $(DISK) $(DISK_MIB) $(ESP_MIB) $(DISK_STAGE) $(ESP_STAGE) $(DISK).old-ext2 && \
	   rm -f $(DISK_BIN_STAMP); fi

# ধাপ ১২ক: ডিস্ক বড় করা (যেমন make disk-grow DISK_MIB=1024) — তারপর disk-update
disk-grow: | $(DISK)
	@./toolchain/disk-grow.sh $(DISK) $(DISK_MIB)
	@rm -f $(DISK_BIN_STAMP)
	@$(MAKE) --no-print-directory disk-update

# ধাপ ১৫ক: NVMe পরীক্ষার ডিস্ক — পুরোটা FAT32 (পেন ড্রাইভের মতো), ভেতরে README.TXT
$(NVME_IMG):
	@echo "  NVME    $@ (64 MiB FAT32, label ROZNVME)"
	@rm -f $@ && truncate -s 64M $@ && mkfs.fat -F 32 -n ROZNVME $@ >/dev/null
	@printf 'Hello from the NVMe disk!\nmount /dev/nvmea /mnt/nvme  then  ls /mnt/nvme\n' > $(BUILD)/nvme-readme.txt 2>/dev/null || { mkdir -p $(BUILD); printf 'Hello from the NVMe disk!\n' > $(BUILD)/nvme-readme.txt; }
	@mcopy -i $@ $(BUILD)/nvme-readme.txt ::README.TXT

# ধাপ ১৫খ: পরীক্ষার পেন ড্রাইভ — MBR, একটা FAT32 partition (১ MiB থেকে), ভেতরে README.TXT
$(USB_IMG):
	@echo "  USB     $@ (64 MiB, MBR + FAT32 partition, label ROZUSB)"
	@rm -f $@ && truncate -s 64M $@
	@mkdir -p $(BUILD)
	@# MBR হাতে: partition 1 = টাইপ 0x0C (FAT32 LBA), LBA 2048 থেকে 129024 sector; শেষে 55 AA
	@printf '\000\040\041\000\014\376\377\377\000\010\000\000\000\370\001\000' | dd of=$@ bs=1 seek=446 conv=notrunc status=none
	@printf '\125\252' | dd of=$@ bs=1 seek=510 conv=notrunc status=none
	@mkfs.fat -F 32 -n ROZUSB --offset=2048 $@ >/dev/null
	@printf 'Hello from the USB pen drive!\nrozOS mounts it on /mnt/usb - umount /mnt/usb before pulling it out.\n' > $(BUILD)/usb-readme.txt
	@mcopy -i $@@@1M $(BUILD)/usb-readme.txt ::README.TXT

disk-reset:
	rm -f $(DISK)
	@$(MAKE) --no-print-directory disk

disk-check: $(DISK)
	@o=$$(./toolchain/disk-offsets.sh $(DISK)); if [ "$$o" = old ]; then e2fsck -fn $(DISK); else \
	 set -- $$o; e2fsck -fn "$(DISK)?offset=$$2"; \
	 command -v fsck.fat >/dev/null && { dd if=$(DISK) of=$(BUILD)/esp-check.img bs=512 skip=$$(($$1 / 512)) count=$$(($(ESP_MIB) * 2048)) status=none; \
	 fsck.fat -n $(BUILD)/esp-check.img; rm -f $(BUILD)/esp-check.img; }; fi

# ধাপ ৬: ডিস্কের /bin-এ শুধু আমাদের প্রোগ্রামগুলো বদলানো (debugfs দিয়ে) — rozOS-এর
# (ধাপ ৯: /etc/hosts শুধু না থাকলে লেখা হয় — debugfs আগের ফাইল বদলায় না; ধাপ ১০-এর
#  /etc/rozpkg.conf-ও তাই। /etc/ssl/certs.pem, /usr/lib-এর lib আর হেডার প্রতিবার নতুন)
# ভেতরে লেখা বাকি সব ফাইল থাকে। QEMU চলার সময় চালাবেন না।
# ধাপ ৪১ধ: আগে e2fsck -p — হঠাৎ বন্ধ হওয়া ডিস্কের অসমাপ্ত journal আগে না বসালে পরে সেটা নতুন লেখার ওপর বসত; আর
# যে ফোল্ডার আগেই আছে তার mkdir বাদ (debugfs তখন একটা inode নামহীন রেখে যেত); শেষে e2fsck -fy — আগের বারের রয়ে যাওয়াগুলো ফেরত।
disk-update: $(DISK_BIN_STAMP)

$(DISK_BIN_STAMP): $(USER_STRIPPED) $(NASM_EXAMPLES) $(LIMINE_SHARE) $(BUNDLED_TXT) $(if $(HAVE_BUNDLED),$(BUNDLED_FILES)) $(if $(HAVE_ZLIB),$(ZLIB_ZCONF)) $(LIBC_A) $(LIBC_CRT0) $(LIBC_CRTS) $(SO_STRIPPED) $(LD_STRIPPED) $(DYNTEST_FILES) $(TCC_EXTRA) $(HELP_FILES) $(HELP_BN_FILES) $(APP_FILES) $(TEMPLATE_FILES) $(FONT_FILES) $(IMAGE_FILES) $(ICON_FILES) $(MODERN_ICON_FILES) $(GFX_SRC_FILES) $(HWINFO_FILES) $(GAME_SRC_FILES) $(GAME_DATA_FILES) $(CREF_FILES) $(CREF_BN_FILES) $(AI_DOC) sysroot/usr/share/autostart/rozbtd.app sysroot/usr/share/autostart/rozwifid.app sysroot/usr/share/autostart/rozupdate.app sysroot/usr/share/autostart/fwask.app sysroot/usr/share/autostart/fwaskd.app sysroot/etc/rozopen.conf sysroot/usr/share/rozai/models.txt sysroot/lib/firmware/rtlwifi/rtl8188eufw.bin sysroot/lib/firmware/rtlwifi/rtl8188fufw.bin $(MOD_KOS) $(CA_PEM) $(DEV_LIBS) $(DEV_HEADERS) $(KSRC_MK) $(KSRC_FILES) $(KERNEL) $(RESCUE_INITRD) | $(DISK)
	@command -v debugfs >/dev/null || { echo "debugfs নেই — sudo apt install e2fsprogs"; exit 1; }
	@if [ "$$(./toolchain/disk-offsets.sh $(DISK))" = old ]; then $(MAKE) --no-print-directory disk-migrate; fi
	@./toolchain/disk-grow.sh $(DISK) $(DISK_MIB)
	@echo "  UPDATE  $(DISK): /bin ($(words $(USER_PROGS)) programs), /usr/lib, /usr/include, /usr/share/help, /usr/share/apps, /etc/ssl, /usr/src/rozos$(if $(HAVE_TCC),$(comma) /usr/src/tcc)"
	@{ echo "mkdir /bin"; echo "mkdir /usr"; echo "mkdir /usr/lib"; echo "mkdir /usr/include"; \
	   for p in $(USER_PROGS); do echo "rm /bin/$$p"; echo "write $(USER_BUILD)/stripped/$$p /bin/$$p"; \
	   echo "sif /bin/$$p mode 0100755"; echo "sif /bin/$$p uid 0"; echo "sif /bin/$$p gid 0"; done; \
	   for f in $(notdir $(LIBC_A) $(LIBC_CRT0) $(LIBC_CRTS)); do echo "rm /usr/lib/$$f"; \
	   echo "write $(LIBC_BUILD)/$$f /usr/lib/$$f"; done; \
	   echo "rm /usr/lib/crt1.o"; echo "write $(LIBC_CRT0) /usr/lib/crt1.o"; \
	   echo "mkdir /lib"; echo "rm /lib/ld-rozos.so"; echo "write $(LD_STRIPPED) /lib/ld-rozos.so"; \
	   echo "rm /usr/lib/rozos-dynamic.specs"; echo "write sysroot/usr/lib/rozos-dynamic.specs /usr/lib/rozos-dynamic.specs"; \
	   echo "sif /lib/ld-rozos.so mode 0100755"; \
	   for f in $(SO_STRIPPED); do echo "rm /usr/lib/$$(basename $$f)"; echo "write $$f /usr/lib/$$(basename $$f)"; \
	   echo "sif /usr/lib/$$(basename $$f) mode 0100755"; done; \
	   $(if $(DYNTEST_FILES),echo "mkdir /usr/lib/rozos-tests"; for f in $(DYNTEST_FILES); do \
	   echo "rm /usr/lib/rozos-tests/$$(basename $$f)"; echo "write $$f /usr/lib/rozos-tests/$$(basename $$f)"; \
	   echo "sif /usr/lib/rozos-tests/$$(basename $$f) mode 0100755"; done;) \
	   echo "write sysroot/etc/hosts /etc/hosts"; \
	   echo "write sysroot/etc/rozos.conf /etc/rozos.conf"; \
	   echo "write sysroot/etc/rozpkg.conf /etc/rozpkg.conf"; \
	   echo "rm /etc/rozopen.conf"; echo "write sysroot/etc/rozopen.conf /etc/rozopen.conf"; \
	   echo "write sysroot/etc/passwd /etc/passwd"; echo "write sysroot/etc/group /etc/group"; \
	   echo "mkdir /etc/ssl"; echo "rm /etc/ssl/certs.pem"; echo "write $(CA_PEM) /etc/ssl/certs.pem"; \
	   echo "mkdir /var"; echo "mkdir /var/cache"; echo "mkdir /var/cache/rozpkg"; \
	   echo "mkdir /var/lib"; echo "mkdir /var/lib/rozpkg"; echo "mkdir /var/lib/rozpkg/installed"; echo "mkdir /var/log"; \
	   for f in $(DEV_LIBS); do echo "rm /usr/lib/$$(basename $$f)"; echo "write $$f /usr/lib/$$(basename $$f)"; done; \
	   for f in $(DEV_HEADERS); do echo "rm /usr/include/$$(basename $$f)"; echo "write $$f /usr/include/$$(basename $$f)"; done; \
	   $(if $(HAVE_LUA),for f in $(LUA_HEADERS); do echo "rm /usr/include/$$(basename $$f)"; echo "write $$f /usr/include/$$(basename $$f)"; done; \
	   echo "mkdir /usr/src"; echo "mkdir /usr/src/lua"; \
	   for f in $(LUA_SRC_FILES); do echo "rm /usr/src/lua/$$(basename $$f)"; echo "write $$f /usr/src/lua/$$(basename $$f)"; done;) \
	   $(if $(HAVE_ZLIB),echo "rm /usr/include/zlib.h"; echo "write $(ZLIB_SRC)/zlib.h /usr/include/zlib.h"; \
	   echo "rm /usr/include/zconf.h"; echo "write $(ZLIB_ZCONF) /usr/include/zconf.h"; \
	   echo "mkdir /usr/src"; echo "mkdir /usr/src/zlib"; \
	   for f in $(ZLIB_SRC_FILES); do echo "rm /usr/src/zlib/$$(basename $$f)"; echo "write $$f /usr/src/zlib/$$(basename $$f)"; done; \
	   echo "rm /usr/src/zlib/zconf.h"; echo "write $(ZLIB_ZCONF) /usr/src/zlib/zconf.h";) \
	   echo "mkdir /usr/local"; echo "mkdir /usr/local/bin"; echo "mkdir /home/bin"; \
	   echo "mkdir /usr/share"; echo "mkdir /usr/share/apps"; \
	   for f in $(APP_FILES); do echo "rm /usr/share/apps/$$(basename $$f)"; echo "write $$f /usr/share/apps/$$(basename $$f)"; done; \
	   echo "mkdir /usr/share/autostart"; echo "rm /usr/share/autostart/rozbtd.app"; \
	   echo "write sysroot/usr/share/autostart/rozbtd.app /usr/share/autostart/rozbtd.app"; \
	   echo "rm /usr/share/autostart/rozwifid.app"; \
	   echo "write sysroot/usr/share/autostart/rozwifid.app /usr/share/autostart/rozwifid.app"; \
	   echo "rm /usr/share/autostart/rozupdate.app"; \
	   echo "write sysroot/usr/share/autostart/rozupdate.app /usr/share/autostart/rozupdate.app"; \
	   echo "rm /usr/share/autostart/fwask.app"; \
	   echo "write sysroot/usr/share/autostart/fwask.app /usr/share/autostart/fwask.app"; \
	   echo "rm /usr/share/autostart/fwaskd.app"; \
	   echo "write sysroot/usr/share/autostart/fwaskd.app /usr/share/autostart/fwaskd.app"; \
	   echo "rm /usr/share/autostart/rozsetup.app"; \
	   echo "write sysroot/usr/share/autostart/rozsetup.app /usr/share/autostart/rozsetup.app"; \
	   echo "mkdir /usr/share/rozai"; echo "rm /usr/share/rozai/models.txt"; \
	   echo "write sysroot/usr/share/rozai/models.txt /usr/share/rozai/models.txt"; \
	   echo "mkdir /lib"; echo "mkdir /lib/firmware"; echo "mkdir /lib/firmware/rtlwifi"; \
	   for f in rtl8188eufw.bin rtl8188fufw.bin LICENSE.txt; do echo "rm /lib/firmware/rtlwifi/$$f"; \
	   echo "write sysroot/lib/firmware/rtlwifi/$$f /lib/firmware/rtlwifi/$$f"; done; \
	   echo "mkdir /usr/share/templates"; \
	   for f in $(TEMPLATE_FILES); do echo "rm /usr/share/templates/$$(basename $$f)"; echo "write $$f /usr/share/templates/$$(basename $$f)"; done; \
	   echo "mkdir /usr/share/fonts"; echo "mkdir /usr/share/images"; \
	   for f in $(FONT_FILES); do echo "rm /usr/share/fonts/$$(basename $$f)"; echo "write $$f /usr/share/fonts/$$(basename $$f)"; done; \
	   $(if $(HAVE_FREETYPE),echo "rm /usr/share/fonts/LICENSE-FreeType.txt"; echo "write $(FT_SRC)/docs/FTL.TXT /usr/share/fonts/LICENSE-FreeType.txt";) \
	   $(if $(HAVE_WEBP),echo "mkdir /usr/share/licenses"; for f in LICENSE:COPYING PATENTS:PATENTS; do echo "rm /usr/share/licenses/$${f%%:*}-libwebp.txt"; \
	     echo "write $(WEBP_SRC)/$${f#*:} /usr/share/licenses/$${f%%:*}-libwebp.txt"; done;) \
	   $(if $(HAVE_NASM),echo "mkdir /usr/share/licenses"; echo "rm /usr/share/licenses/LICENSE-nasm.txt"; \
	     echo "write $(NASM_SRC)/LICENSE /usr/share/licenses/LICENSE-nasm.txt"; echo "mkdir /usr/share/doc"; echo "mkdir /usr/share/doc/nasm"; \
	     for f in $(NASM_EXAMPLES); do echo "rm /usr/share/doc/nasm/$$(basename $$f)"; echo "write $$f /usr/share/doc/nasm/$$(basename $$f)"; done;) \
	   $(if $(HAVE_XORRISO),echo "mkdir /usr/share/licenses"; echo "rm /usr/share/licenses/LICENSE-xorriso.txt"; \
	     echo "write $(XORRISO_SRC)/COPYING /usr/share/licenses/LICENSE-xorriso.txt";) \
	   $(if $(HAVE_DOSFS),echo "mkdir /usr/share/licenses"; echo "rm /usr/share/licenses/LICENSE-dosfstools.txt"; \
	     echo "write $(DOSFS_SRC)/COPYING /usr/share/licenses/LICENSE-dosfstools.txt";) \
	   $(if $(HAVE_MTOOLS),echo "mkdir /usr/share/licenses"; echo "rm /usr/share/licenses/LICENSE-mtools.txt"; \
	     echo "write $(MTOOLS_SRC)/COPYING /usr/share/licenses/LICENSE-mtools.txt";) \
	   echo "mkdir /usr/share/limine"; for f in $(LIMINE_SHARE); do echo "rm /usr/share/limine/$$(basename $$f)"; \
	     echo "write $$f /usr/share/limine/$$(basename $$f)"; done; \
	   echo "mkdir /usr/share/rozos"; echo "rm /usr/share/rozos/bundled.txt"; echo "write $(BUNDLED_TXT) /usr/share/rozos/bundled.txt"; \
	   $(if $(HAVE_BUNDLED),echo "mkdir /var"; echo "mkdir /var/cache"; echo "mkdir /var/cache/rozpkg"; \
	     for f in $(BUNDLED_FILES); do echo "rm /var/cache/rozpkg/$$(basename $$f)"; echo "write $$f /var/cache/rozpkg/$$(basename $$f)"; done;) \
	   for f in $(IMAGE_FILES); do echo "rm /usr/share/images/$$(basename $$f)"; echo "write $$f /usr/share/images/$$(basename $$f)"; done; \
	   echo "mkdir /usr/share/icons"; \
	   echo "mkdir /lib"; echo "mkdir /lib/modules"; echo "mkdir /usr/src/modules"; \
	   echo "mkdir /mnt"; \
	   for f in $(MOD_KOS); do echo "rm /lib/modules/$$(basename $$f)"; echo "write $$f /lib/modules/$$(basename $$f)"; done; \
	   for f in $(MOD_SRCS); do echo "rm /usr/src/modules/$$(basename $$f)"; echo "write $$f /usr/src/modules/$$(basename $$f)"; done; \
	   for f in $(ICON_FILES); do echo "rm /usr/share/icons/$$(basename $$f)"; echo "write $$f /usr/share/icons/$$(basename $$f)"; done; \
	   echo "mkdir /usr/share/icons/modern"; \
	   for f in $(MODERN_ICON_FILES); do echo "rm /usr/share/icons/modern/$$(basename $$f)"; echo "write $$f /usr/share/icons/modern/$$(basename $$f)"; done; \
	   echo "mkdir /usr/src"; echo "mkdir /usr/src/gfx"; \
	   for f in $(GFX_SRC_FILES); do echo "rm /usr/src/gfx/$$(basename $$f)"; echo "write $$f /usr/src/gfx/$$(basename $$f)"; done; \
	   echo "mkdir /usr/share/hwinfo"; \
	   for f in $(HWINFO_FILES); do echo "rm /usr/share/hwinfo/$$(basename $$f)"; echo "write $$f /usr/share/hwinfo/$$(basename $$f)"; done; \
	   echo "mkdir /usr/src/games"; echo "mkdir /usr/share/games"; \
	   for f in $(GAME_SRC_FILES); do echo "rm /usr/src/games/$$(basename $$f)"; echo "write $$f /usr/src/games/$$(basename $$f)"; done; \
	   for f in $(GAME_DATA_FILES); do echo "rm /usr/share/games/$$(basename $$f)"; echo "write $$f /usr/share/games/$$(basename $$f)"; done; \
	   echo "mkdir /usr/share/cref"; \
	   for f in $(CREF_FILES); do echo "rm /usr/share/cref/$$(basename $$f)"; echo "write $$f /usr/share/cref/$$(basename $$f)"; done; \
	   echo "mkdir /usr/share/cref/bn"; \
	   for f in $(CREF_BN_FILES); do echo "rm /usr/share/cref/bn/$$(basename $$f)"; echo "write $$f /usr/share/cref/bn/$$(basename $$f)"; done; \
	   echo "mkdir /usr/share/doc"; echo "mkdir /usr/share/doc/rozos"; echo "mkdir /usr/share/doc/rozos/cref"; \
	   echo "rm /usr/share/doc/rozos/rozos-for-ai.txt"; \
	   for f in $(AI_DOC); do echo "rm /usr/share/doc/rozos/$$(basename $$f)"; echo "write $$f /usr/share/doc/rozos/$$(basename $$f)"; done; \
	   echo "rm /usr/share/doc/rozos/README.md"; echo "write README.md /usr/share/doc/rozos/README.md"; \
	   for f in $(CREF_FILES); do echo "rm /usr/share/doc/rozos/cref/$$(basename $$f)"; echo "write $$f /usr/share/doc/rozos/cref/$$(basename $$f)"; done; \
	   echo "mkdir /usr/share/rozinstall"; \
	   echo "rm /usr/share/rozinstall/rozos-factory.elf"; echo "write $(KERNEL) /usr/share/rozinstall/rozos-factory.elf"; \
	   echo "rm /usr/share/rozinstall/initrd-rescue.tar"; echo "write $(RESCUE_INITRD) /usr/share/rozinstall/initrd-rescue.tar"; \
	   echo "rm /usr/share/rozinstall/BOOTX64.EFI"; echo "write $(LIMINE_DIR)/BOOTX64.EFI /usr/share/rozinstall/BOOTX64.EFI"; \
	   echo "rm /usr/share/rozinstall/limine-bios.sys"; echo "write $(LIMINE_DIR)/limine-bios.sys /usr/share/rozinstall/limine-bios.sys"; \
	   echo "rm /usr/share/rozinstall/limine.conf"; echo "write limine-disk.conf /usr/share/rozinstall/limine.conf"; \
	   echo "mkdir /usr/src/examples"; \
	   for f in $(EXAMPLE_SRC_FILES); do echo "rm /usr/src/examples/$$(basename $$f)"; echo "write $$f /usr/src/examples/$$(basename $$f)"; done; \
	   echo "mkdir /usr/src"; echo "mkdir /usr/src/rozos"; \
	   for d in $(KSRC_DIRS); do echo "mkdir /usr/src/rozos/$$d"; done; \
	   for f in $(KSRC_FILES); do echo "rm /usr/src/rozos/$$f"; echo "write $$f /usr/src/rozos/$$f"; done; \
	   echo "rm /usr/src/rozos/Makefile"; echo "write $(KSRC_MK) /usr/src/rozos/Makefile"; \
	   echo "rm /usr/src/rozos/objs.list"; echo "write $(KSRC_OBJS) /usr/src/rozos/objs.list"; \
	   echo "mkdir /usr/share"; echo "mkdir /usr/share/help"; \
	   for f in $(HELP_FILES); do echo "rm /usr/share/help/$$(basename $$f)"; \
	   echo "write $$f /usr/share/help/$$(basename $$f)"; done; \
	   echo "mkdir /usr/share/help/bn"; \
	   for f in $(HELP_BN_FILES); do echo "rm /usr/share/help/bn/$$(basename $$f)"; echo "write $$f /usr/share/help/bn/$$(basename $$f)"; done; \
	   $(if $(HAVE_TCC),echo "mkdir /usr/lib/tcc"; echo "mkdir /usr/lib/tcc/include"; \
	   echo "rm /usr/lib/tcc/libtcc1.a"; echo "write $(TCC_LIB1) /usr/lib/tcc/libtcc1.a"; \
	   echo "rm /usr/lib/tcc/runmain.o"; echo "write $(TCC_RUNMAIN) /usr/lib/tcc/runmain.o"; \
	   for f in $(notdir $(wildcard $(TCC_SRC)/include/*.h)); do echo "rm /usr/lib/tcc/include/$$f"; \
	   echo "write $(TCC_SRC)/include/$$f /usr/lib/tcc/include/$$f"; done; \
	   echo "mkdir /usr/src"; echo "mkdir /usr/src/tcc"; echo "mkdir /usr/src/tcc/include"; echo "mkdir /usr/src/tcc/lib"; \
	   for f in $(TCC_SRC_FILES) ports/tcc/config.h ports/tcc/build-in-rozos.sh; do echo "rm /usr/src/tcc/$$(basename $$f)"; \
	   echo "write $$f /usr/src/tcc/$$(basename $$f)"; done; \
	   for f in $(wildcard $(TCC_SRC)/include/* $(TCC_SRC)/lib/*); do echo "rm /usr/src/tcc/$${f#$(TCC_SRC)/}"; \
	   echo "write $$f /usr/src/tcc/$${f#$(TCC_SRC)/}"; done;) \
	   cd libc/include && for d in $$(find . -mindepth 1 -type d | sed 's|^\./||'); do echo "mkdir /usr/include/$$d"; done; \
	   for f in $$(find . -type f | sed 's|^\./||'); do echo "rm /usr/include/$$f"; \
	   echo "write libc/include/$$f /usr/include/$$f"; done; } > $(BUILD)/disk-update.cmd
	@set -- $$(./toolchain/disk-offsets.sh $(DISK)); \
	 { cat $(BUILD)/disk-update.cmd; echo "rm /usr/src/rozos/.build-base"; \
	   echo "write $(BUILD_NUMBER_FILE) /usr/src/rozos/.build-base"; } > $(BUILD)/disk-update.cmd2; \
	 e2fsck -p "$(DISK)?offset=$$2" >/dev/null 2>&1; r=$$?; \
	 if [ $$r -ge 4 ] && dumpe2fs -h "$(DISK)?offset=$$2" 2>/dev/null | grep -q needs_recovery; then \
	   echo "  UPDATE  থামল: ডিস্কের অসমাপ্ত journal বসানো গেল না (QEMU চলছে? নইলে e2fsck -f \"$(DISK)?offset=$$2\")"; exit 1; fi; \
	 sed -n 's/^mkdir /stat /p' $(BUILD)/disk-update.cmd2 > $(BUILD)/disk-update.dirs; \
	 debugfs -f $(BUILD)/disk-update.dirs "$(DISK)?offset=$$2" 2>&1 | sed -n 's/^\(.*\): File not found by ext2_lookup.*/mkdir \1/p' > $(BUILD)/disk-update.new; \
	 awk 'FILENAME == ARGV[1] { want[$$0] = 1; next } !/^mkdir / || ($$0 in want)' $(BUILD)/disk-update.new $(BUILD)/disk-update.cmd2 > $(BUILD)/disk-update.cmd3; \
	 debugfs -w -f $(BUILD)/disk-update.cmd3 "$(DISK)?offset=$$2" >/dev/null 2>&1; \
	 e2fsck -fy "$(DISK)?offset=$$2" >/dev/null 2>&1; [ $$? -lt 4 ] || echo "  UPDATE  সাবধান: root-এর ফাইলসিস্টেমে ভুল আছে — make disk-check দেখুন"; \
	 echo "  UPDATE  boot partition: factory kernel (build $$(cat $(BUILD_NUMBER_FILE) 2>/dev/null)), rescue initrd ($$(( $$(stat -c %s $(RESCUE_INITRD)) / 1024 )) KiB), Limine"; \
	 M="$(DISK)@@$$1"; \
	 mcopy -o -i "$$M" $(KERNEL) ::/rozos-factory.elf && \
	 mcopy -o -i "$$M" $(RESCUE_INITRD) ::/initrd.tar && \
	 mcopy -o -i "$$M" $(LIMINE_DIR)/limine-bios.sys ::/limine-bios.sys && \
	 { ! mdir -i "$$M" ::/boot-wallpaper.jpg >/dev/null 2>&1 || mdel -i "$$M" ::/boot-wallpaper.jpg; } && \
	 mcopy -o -i "$$M" $(LIMINE_DIR)/BOOTX64.EFI $(LIMINE_DIR)/BOOTIA32.EFI ::/EFI/BOOT/ && \
	 { mdir -i "$$M" ::/limine.conf >/dev/null 2>&1 || mcopy -i "$$M" limine-disk.conf ::/limine.conf; } && \
	 { mdir -i "$$M" ::/kernels >/dev/null 2>&1 || mmd -i "$$M" ::/kernels; } && \
	 ./toolchain/disk-menu.sh $(DISK) $$1 </dev/null && \
	 $(LIMINE_DIR)/limine bios-install $(DISK) 3 >/dev/null 2>&1
	@touch $@

# ---------- ISO ----------
LIMINE_FILES := $(LIMINE_DIR)/limine-bios.sys $(LIMINE_DIR)/limine-bios-cd.bin \
                $(LIMINE_DIR)/limine-uefi-cd.bin $(LIMINE_DIR)/BOOTX64.EFI \
                $(LIMINE_DIR)/BOOTIA32.EFI

$(LIMINE_DIR)/limine:
	@echo "Limine পাওয়া যায়নি — আগে ./toolchain/get-limine.sh চালান" && exit 1

iso: $(ISO)

# ধাপ ৩৮চ: নতুন ISO GitHub রিলিজ "os-update"-এ — rozOS পিসিগুলোর rozupdate নিজে থেকে পায় (gh auth login লাগে)
#   make CROSS= publish-update NOTES="what is new"
.PHONY: publish-update
publish-update: $(ISO)
	sh tools/publish-update.sh "$(NOTES)"

# $(1) = kernel ELF, $(2) = ISO ফাইল, $(3) = অস্থায়ী ডিরেক্টরি (ধাপ ১১: self-iso-ও এটা ব্যবহার করে)
define make_iso
	@echo "  ISO     $(2)"
	@rm -rf $(3)
	@mkdir -p $(3)/boot/limine $(3)/EFI/BOOT
	@cp $(1) $(3)/boot/rozos.elf
	@cp $(INITRD) $(3)/boot/initrd.tar
	@cp limine.conf $(LIMINE_DIR)/limine-bios.sys $(LIMINE_DIR)/limine-bios-cd.bin \
	    $(LIMINE_DIR)/limine-uefi-cd.bin $(3)/boot/limine/
	@cp $(LIMINE_DIR)/BOOTX64.EFI $(LIMINE_DIR)/BOOTIA32.EFI $(3)/EFI/BOOT/
	$(if $(HAVE_BUNDLED),@mkdir -p $(3)/boot/bundle && cp $(BUNDLED_TXT) $(3)/boot/bundle/bundled.txt && \
	    i=0; for f in $(BUNDLED_FILES); do i=$$((i+1)); cp $$f $(3)/boot/bundle/PKG$$i.DAT; done)
	@xorriso -as mkisofs -V ROZOS -R -r -J \
	    -b boot/limine/limine-bios-cd.bin -no-emul-boot -boot-load-size 4 -boot-info-table \
	    -hfsplus -apm-block-size 2048 \
	    --efi-boot boot/limine/limine-uefi-cd.bin -efi-boot-part --efi-boot-image \
	    --protective-msdos-label $(3) -o $(2) 2>/dev/null
	@./$(LIMINE_DIR)/limine bios-install $(2) >/dev/null 2>&1
	@echo "  DONE    $(2)"
endef

$(ISO): $(KERNEL) $(INITRD) limine.conf $(LIMINE_DIR)/limine $(LIMINE_FILES) $(if $(HAVE_BUNDLED),$(BUNDLED_FILES))
	$(call make_iso,$(KERNEL),$@,$(ISO_ROOT))

# ধাপ ১৯ঝ: আসল কম্পিউটারে পরীক্ষা — Rufus ছাড়াই। পেন ড্রাইভ একবার FAT32 করে build/usb-এর সব
# কিছু কপি; পরে শুধু boot/rozos.elf আর boot/initrd.tar বদলালেই হয়। UEFI-তে চলে (Secure Boot
# বন্ধ)। limine.conf ISO-রটাই (debug এন্ট্রিসহ)। help real-hardware
USB_DIR := $(BUILD)/usb
usb: $(KERNEL) $(INITRD) limine.conf $(LIMINE_FILES)
	@rm -rf $(USB_DIR) && mkdir -p $(USB_DIR)/EFI/BOOT $(USB_DIR)/boot/limine
	@cp $(LIMINE_DIR)/BOOTX64.EFI $(LIMINE_DIR)/BOOTIA32.EFI $(USB_DIR)/EFI/BOOT/
	@cp limine.conf $(USB_DIR)/boot/limine/
	@cp $(KERNEL) $(USB_DIR)/boot/rozos.elf
	@cp $(INITRD) $(USB_DIR)/boot/initrd.tar
	@echo "  USB     $(USB_DIR)/ ($$(du -sm $(USB_DIR) | cut -f1) MB) - copy everything in it to a FAT32 pen drive (help real-hardware)"
.PHONY: usb

# ধাপ ১১: rozOS-এর ভেতরে `cd /usr/src/rozos && make` দিয়ে বানানো kernel ডিস্ক থেকে বের করে
# আলাদা ISO (initrd একই)। QEMU চলার সময় চালাবেন না। তারপর: make run-self
self-iso: $(INITRD) limine.conf $(LIMINE_DIR)/limine $(LIMINE_FILES) | $(DISK)
	@command -v debugfs >/dev/null || { echo "debugfs নেই — sudo apt install e2fsprogs"; exit 1; }
	@mkdir -p $(dir $(SELF_KERNEL))
	@rm -f $(SELF_KERNEL)
	@o=$$(./toolchain/disk-offsets.sh $(DISK)); if [ "$$o" = old ]; then img="$(DISK)"; else set -- $$o; img="$(DISK)?offset=$$2"; fi; \
	 debugfs -R "dump /usr/src/rozos/build/rozos.elf $(SELF_KERNEL)" "$$img" >/dev/null 2>&1 || true
	@test -s $(SELF_KERNEL) || { echo "ডিস্কে /usr/src/rozos/build/rozos.elf নেই — আগে rozOS-এ: cd /usr/src/rozos && make"; exit 1; }
	@echo "  KERNEL  $(SELF_KERNEL) ($$(stat -c %s $(SELF_KERNEL)) bytes, built inside rozOS)"
	$(call make_iso,$(SELF_KERNEL),$(SELF_ISO),$(BUILD)/iso_root_self)

run-self: self-iso $(DISK_BIN_STAMP)
	$(QEMU) $(QEMU_FLAGS) $(QEMU_NET) $(QEMU_DISK) -cdrom $(SELF_ISO) -boot d -display none $(QEMU_SERIAL)

comma := ,

# ধাপ ৯: নেটওয়ার্ক — QEMU-র user-mode (slirp): rozOS = 10.0.2.15, হোস্ট/গেটওয়ে = 10.0.2.2,
# DNS = 10.0.2.3। কার্ড e1000e (82574L), q35-এর ডিফল্টই, এখানে স্পষ্ট করে লেখা।
QEMU_NET ?= -nic user,model=e1000e

# ধাপ ৭: serial টার্মিনাল — Ctrl+C আর QEMU বন্ধ করে না, rozOS-এ যায় (shell/এডিটরে লাগে)।
# QEMU থেকে বের হওয়া: Ctrl+A তারপর X  (Ctrl+A দুবার = rozOS-এ একটা Ctrl+A)
QEMU_SERIAL = -chardev stdio,id=con0,mux=on,signal=off -serial chardev:con0

# ---------- QEMU ----------
# ধাপ ১১খ: ডিস্ক থেকেই boot (Limine ডিস্কে, মেনুতে kinstall-এর kernel-গুলো)।
# ISO থেকে আগের মতো: make run-iso / run-iso-serial (rescue)।
run: $(DISK_BIN_STAMP) | $(DISK) $(NVME_DEP) $(USB_DEP)
	@echo "  QEMU    $(QEMU_MEM) RAM, $(if $(filter 1,$(KVM)),KVM (fast),TCG emulation - no KVM: help qemu)"
	$(QEMU) $(QEMU_FLAGS) $(QEMU_NET) $(QEMU_DISK) -boot c $(QEMU_SERIAL)

run-serial: $(DISK_BIN_STAMP) | $(DISK) $(NVME_DEP) $(USB_DEP)
	@echo "  QEMU    $(QEMU_MEM) RAM, $(if $(filter 1,$(KVM)),KVM (fast),TCG emulation - no KVM: help qemu)"
	$(QEMU) $(QEMU_FLAGS) $(QEMU_NET) $(QEMU_DISK) -boot c -display none $(QEMU_SERIAL)

run-iso: $(ISO) $(DISK_BIN_STAMP) | $(DISK)
	$(QEMU) $(QEMU_FLAGS) $(QEMU_NET) $(QEMU_DISK) -cdrom $(ISO) -boot d $(QEMU_SERIAL)

run-iso-serial: $(ISO) $(DISK_BIN_STAMP) | $(DISK)
	$(QEMU) $(QEMU_FLAGS) $(QEMU_NET) $(QEMU_DISK) -cdrom $(ISO) -boot d -display none $(QEMU_SERIAL)

$(BUILD)/ovmf_vars.fd:
	@mkdir -p $(BUILD)
	@cp $(OVMF_VARS) $@

run-uefi: $(BUILD)/ovmf_vars.fd $(DISK_BIN_STAMP) | $(DISK) $(NVME_DEP) $(USB_DEP)
	@echo "  QEMU    $(QEMU_MEM) RAM, $(if $(filter 1,$(KVM)),KVM (fast),TCG emulation - no KVM: help qemu)"
	$(QEMU) $(QEMU_FLAGS) $(QEMU_NET) $(QEMU_DISK) \
	    -drive if=pflash,format=raw,readonly=on,file=$(OVMF_CODE) \
	    -drive if=pflash,format=raw,file=$(BUILD)/ovmf_vars.fd \
	    -boot c $(QEMU_SERIAL)

run-uefi-iso: $(ISO) $(BUILD)/ovmf_vars.fd $(DISK_BIN_STAMP) | $(DISK)
	$(QEMU) $(QEMU_FLAGS) $(QEMU_NET) $(QEMU_DISK) \
	    -drive if=pflash,format=raw,readonly=on,file=$(OVMF_CODE) \
	    -drive if=pflash,format=raw,file=$(BUILD)/ovmf_vars.fd \
	    -cdrom $(ISO) -boot d $(QEMU_SERIAL)

debug: $(ISO) $(DISK_BIN_STAMP) | $(DISK)
	@echo "QEMU থেমে আছে — অন্য টার্মিনালে 'make gdb' চালান, আর বুট মেনুতে '(safe: ...)' বাছুন (KASLR ছাড়া, ঠিকানা মেলে)"
	$(QEMU) $(QEMU_BASE_FLAGS) $(QEMU_DEBUG_FLAGS) $(QEMU_NET) $(QEMU_DISK) -cdrom $(ISO) -boot d $(QEMU_SERIAL) -s -S -d int,cpu_reset -D $(BUILD)/qemu.log

gdb: $(KERNEL)
	gdb $(KERNEL) -ex "target remote localhost:1234" -ex "break kmain" -ex "continue"

# ---------- সহায়ক ----------
check-tools:
	@for t in $(CC) xorriso $(QEMU) mke2fs e2fsck debugfs sgdisk mkfs.fat mcopy; do \
	    command -v $$t >/dev/null && echo "  ok      $$t" || echo "  MISSING $$t"; \
	done
	@test -x $(LIMINE_DIR)/limine && echo "  ok      $(LIMINE_DIR)/limine" || echo "  MISSING $(LIMINE_DIR)/limine"
	@test -f kernel/boot/limine.h && echo "  ok      kernel/boot/limine.h" || echo "  MISSING kernel/boot/limine.h"
ifeq ($(ENABLE_KCXX),1)
	@command -v $(CXX) >/dev/null && echo "  ok      $(CXX)" || echo "  MISSING $(CXX)"
endif

info:
	@echo "TOOLCHAIN   = $(TOOLCHAIN)"
	@echo "CC          = $(CC)"
	@echo "CXX         = $(CXX)"
	@echo "ENABLE_KCXX = $(ENABLE_KCXX)"
	@echo "C sources   = $(words $(C_SRCS)), asm = $(words $(S_SRCS)), C++ = $(words $(CXX_SRCS))"
	@echo "user progs  = $(USER_PROGS)"

clean:
	rm -rf $(BUILD) $(ISO) $(SELF_ISO)

# ধাপ ১৯ক: C সহায়িকা যাচাই — ফরম্যাট, সব ফাংশন আছে কিনা, প্রতিটা উদাহরণ কম্পাইল করে চালানো।
# CREF_TCC="tcc ..." দিলে উদাহরণ tcc দিয়েও কম্পাইল হয় (rozOS-এর ভেতরের মতো)।
# ধাপ ১৯খ: POSIX হেডারগুলোও (unistd, fcntl, sys/*, signal, pthread, socket, termios, regex, wchar ...)
CREF_COVER ?= stdio.h stdlib.h string.h strings.h ctype.h math.h time.h \
  unistd.h fcntl.h sys/stat.h sys/wait.h sys/mman.h sys/ioctl.h sys/time.h sys/select.h sys/uio.h \
  sys/socket.h sys/utsname.h sys/resource.h sys/times.h sys/file.h sys/random.h sys/mount.h sys/reboot.h sys/epoll.h sys/eventfd.h \
  netinet/in.h arpa/inet.h netdb.h dirent.h signal.h setjmp.h pthread.h semaphore.h sched.h poll.h \
  termios.h pty.h regex.h wchar.h wctype.h locale.h langinfo.h iconv.h getopt.h fnmatch.h glob.h libgen.h \
  pwd.h grp.h syslog.h search.h utime.h dlfcn.h err.h fenv.h inttypes.h \
  rozgfx.h rozui.h rozbn.h rozgame.h rozhttp.h rozos.h rozcref.h sys/statvfs.h sys/statfs.h sys/sysinfo.h \
  rozlock.h sys/sysmacros.h memory.h rozglyph.h rozthumb.h mntent.h resolv.h libintl.h
# ধাপ ১৯গ: rozOS-এর লাইব্রেরি (rozgfx, rozui, rozgame, rozhttp, rozcref) আর Lua/zlib-এর পাতাও;
# উদাহরণে যে হেডার আছে সেই অনুযায়ী লাইব্রেরি যোগ হয় (--autolib)
# ধাপ ১৯ছ: SQLite প্যাকেজ (./ports/packages/build-sqlite.sh) বানানো থাকলে তার পাতার উদাহরণও চলে
SQLITE_PKG   := $(BUILD)/packages/sqlite/root
CREF_INCLUDE := libc/include userland/lib $(if $(wildcard ports/lua/src/lua.h),ports/lua/src) $(if $(wildcard ports/zlib/src/zlib.h),ports/zlib/src) \
  $(if $(wildcard $(SQLITE_PKG)/usr/include/sqlite3.h),$(SQLITE_PKG)/usr/include)
DL := $(BUILD)/devlib
CREF_AUTOLIB := rozui.h=$(DL)/librozui.a,$(DL)/librozgame.a,$(DL)/librozgfx.a rozbn.h=$(DL)/librozui.a,$(DL)/librozgfx.a \
  rozglyph.h=$(DL)/librozui.a,$(DL)/librozgfx.a rozthumb.h=$(DL)/librozui.a,$(DL)/librozgfx.a \
  rozgame.h=$(DL)/librozgame.a,$(DL)/librozgfx.a rozgfx.h=$(DL)/librozgfx.a rozcref.h=$(DL)/librozcref.a \
  rozhttp.h=$(DL)/librozhttp.a$(if $(HAVE_BEARSSL),$(comma)$(DL)/libbearssl.a) \
  lua.h=$(DL)/liblua.a lauxlib.h=$(DL)/liblua.a zlib.h=$(DL)/libz.a \
  rozlock.h=$(DL)/librozlock.a$(if $(HAVE_BEARSSL),$(comma)$(DL)/libbearssl.a) sqlite3.h=$(SQLITE_PKG)/usr/lib/libsqlite3.a
# ধাপ ১৭গ: C++-এর পাতার উদাহরণ — rozOS-এর ক্রস g++ থাকলে (build-rozos-toolchain.sh cross), নইলে বাদ
CREF_CXX     ?= $(shell command -v x86_64-rozos-g++ 2>/dev/null)
cref-check: $(LIBC_A) $(LIBC_CRT0) $(DEV_LIBS)
	@python3 toolchain/cref-check.py --dir docs/cref --include "$(CREF_INCLUDE)" --cover "$(CREF_COVER)" \
	  $(if $(CREF_CXX),--cxx "$(CREF_CXX)") \
	  --cc "$(CC)" --cflags "$(USER_CFLAGS)" --ldflags "$(USER_LDFLAGS) $(LIBC_CRT0)" --libs "$(LIBC_A) -lgcc" \
	  --autolib "$(CREF_AUTOLIB)" \
	  $(if $(wildcard $(SQLITE_PKG)/usr/include/sqlite3.h),,--skip-header sqlite3.h) \
	  $(if $(CREF_TCC),--tcc "$(CREF_TCC)") $(if $(CREF_ONLY),--only "$(CREF_ONLY)")
.PHONY: cref-check

# ধাপ ৪০ড: বাংলা help পাতা ইংরেজির সাথে মেলে কিনা (লিংক, `code`, অংশ, #en-sha — ইংরেজি পরে বদলালে জানায়)
help-check:
	@python3 toolchain/help-check.py --dir docs/help
.PHONY: help-check
