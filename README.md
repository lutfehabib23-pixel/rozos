# rozOS

[![License: MIT](https://img.shields.io/badge/License-MIT-green.svg)](LICENSE) [![CI](https://github.com/lutfehabib23-pixel/rozos/actions/workflows/ci.yml/badge.svg)](https://github.com/lutfehabib23-pixel/rozos/actions/workflows/ci.yml)

**A 64-bit, self-hosting operating system for x86_64, written from scratch in C and assembly.**

rozOS boots with Limine (BIOS and UEFI) into its own kernel and a graphical desktop. It has its own C library, window manager and apps, C and C++ compilers, `make`, a TCP/IP stack with HTTPS, a package manager with signed packages, and a port of the **Ladybird** web engine that runs modern sites, YouTube included. You can write, compile and even rebuild the rozOS kernel **from inside rozOS itself**.

> **Current version: 0.42.50-phase42az** (December 2026), under active development.
> It runs in QEMU (with KVM) and on a real PC (AMD Ryzen 7 5700X, 16 threads, Gigabyte B550M, NVIDIA RTX 5050, Realtek RTL8168 network) - live from a USB pen drive with persistent storage, or installed on its own disk with the built-in installer.
> It is not ready for everyday use yet: user accounts and the login screen are new, and the ext2 journal is new - on by default only on disks made since 0.42 (see [Roadmap](#roadmap)).

| Files | Code | Browser |
|---|---|---|
| ![Files in the Modern dark theme](docs/screenshots/files.png) | ![Code, the C/C++ editor](docs/screenshots/code.png) | ![The browser (Ladybird engine)](docs/screenshots/browser.png) |

*Modern dark theme, in QEMU. The browser shows this README as a local page.*

---

## Recent progress (since December 15, 2026)

- **Security:** SMEP/SMAP, **ASLR** and static-pie programs, the stack protector in the kernel, `/bin`, libc and packages, **seccomp** filters, **Ed25519-signed** package lists and updates, and a **firewall** with per-program rules and "Allow this program?" windows.
- **Updates that undo themselves:** if a new version does not keep running, rozOS goes back to the previous one by itself.
- **KVM** is on by default; a bug on AMD CPUs (`sysret`) that used to stop it is fixed.
- **Web:** the **Ladybird** engine with JavaScript, tabs in separate locked processes, video and sound (YouTube), WebGL, service workers and saved passwords.
- **Multi-core:** demand paging; `poll`/`epoll` wake only the threads that wait for that file, socket or pipe; more than 60 system calls and `fork`/`exit` page work run without the big kernel lock.
- **Bengali:** all **152** help pages and all **508** C reference pages are in Bangla too.
- **Disks and devices:** an **ext3 journal** on new disks by default, `growfs`, **USB CD/DVD drives** (ISO 9660 with Rock Ridge and Joliet, `eject`), **Android phones** in Files (MTP), **internet from a phone** over its USB cable (tethering), and USB devices that can be pulled out at any time.
- **Faster with several disks:** every mounted file system has its own lock, so a slow pen drive no longer holds up `/`.
- **Continuous integration:** every push is built and tested in QEMU on GitHub (`systest`, help and C reference checks, filesystem fuzzing).

The full history, phase by phase, is in [CHANGELOG.md](CHANGELOG.md).

---

## Features

| Area | What exists today |
|---|---|
| **Boot & install** | Limine, BIOS + UEFI, ISO and GPT disk image, a boot menu with several kernels; **Install rozOS** onto a whole disk (GPT, FAT32 boot, ext2 root, exFAT data that Windows can read) with **Upgrade** that keeps `/home`, settings and packages; the installer makes your account; a live USB stick keeps your files (persistence) and signs in the user `live`; **automatic updates** checked with sha256 and an Ed25519 signature, shown on the top bar, and **automatic rollback** to the previous version |
| **Kernel** | x86_64 long mode, I/O APIC/LAPIC, PMM + VMM (4-level paging), a kernel heap with size classes, **demand paging**, a shared page cache for program and library code, copy-on-write `fork`, preemptive multitasking with threads (`clone`, `futex`, TLS), AVX/AVX2 state per thread, **SMP** (programs and kernel work on all cores; more than 60 system calls without the big kernel lock), up to 256 processes, MSI/MSI-X, loadable modules, a hang watchdog, `kmon` kernel monitor |
| **Security** | **SMEP/SMAP**, **ASLR** (programs, libraries and static-pie `/bin`), **stack protector** (kernel, libc, `/bin`, packages), **seccomp** with classic BPF (same ABI as Linux), **signed packages and updates** (Ed25519), a **firewall** (incoming blocked by default, per-program rules, "Allow this program?" windows), encrypted folder locks (ChaCha20-Poly1305), other disks read-only until you allow writing |
| **Processes** | Linux-like syscall ABI, `fork`/`exec`/`wait`, signals with handlers and masks, process groups and sessions, priorities (`nice`, per-thread `PR_ROZ_THREAD_NICE`), Task Manager, per-core CPU and memory graphs, `ptrace` |
| **Filesystems** | VFS with a lock per mount, ext2 (read/write, files over 4 GiB) with an ext3 **journal** (on by default on new disks; `journal add`, `growfs`), ISO 9660 CD/DVD (Rock Ridge, Joliet, read-only), FAT16/32, exFAT (read/write), NTFS (read-only), devfs, tmpfs, initrd; automatic mounting of internal and USB disks; a 16 MB write-back cache; damaged disks refused with a reason (fuzzed with AddressSanitizer) |
| **IPC** | pipes, `poll`/`select`/`epoll`, `eventfd`, shared memory and `memfd`, PTYs, Unix sockets with `SCM_RIGHTS` and `SO_PEERCRED` |
| **Drivers** | PCI, ACPI, PS/2, AHCI and NVMe, virtio disk, network and screen (virtual machines; the screen size changes while it runs), USB xHCI (pen drives, UAS disks, hubs, keyboards, mice, gamepads, internet from a phone with USB tethering), e1000/e1000e, igb/igc (I210, I350, I225, I226) and I219, RTL8168 and RTL8125 network, **Intel HD Audio** (several programs at once, microphone, headphone jack), **Bluetooth** (speakers and headphones with A2DP/AVRCP, keyboards and mice, files to phones, internet over PAN), **USB WiFi** RTL8188EU and RTL8188FU (WPA2, WPA3, WPA2-Enterprise), **Android phones and cameras** (MTP: `phone`), **USB CD/DVD drives** (reading, `eject`), **USB webcams** (UVC, `/dev/video0`: `camera`) |
| **Network** | lwIP TCP/IP, DHCP, DNS, **IPv6** (SLAAC, DHCPv6), BSD sockets, TLS 1.3/1.2 (Mbed TLS), HTTP library with cookies and gzip, SNTP clock sync |
| **Web** | **browser** package: the **Ladybird** engine (LibWeb, LibJS, Skia on the CPU) - modern sites with JavaScript, **tabs** each in its own locked process (seccomp sandbox; a crash leaves the others running), every site in its own process, **video and sound** (H.264, VP8/VP9, AV1; YouTube plays), WebGL 1 and 2, Web Workers, service workers and Cache API, HTTP/3, bookmarks, history and encrypted saved passwords; needs SSE4.2 and 1 GB RAM (`help browser`). The older **NetSurf** package is still there |
| **E-mail** | **rozmail** package: IMAP/SMTP over TLS, HTML and Bengali mail, attachments |
| **Multimedia** | **FFmpeg** and **rozplay** video player, **rozmusic**, **rozTube**, **SDL 3** with the SDL2 API, OpenGL 1.x (TinyGL) and OpenGL 3.3 with GLSL (Mesa softpipe), gamepads |
| **libc** | own C library, *rozlibc*: most of POSIX 2008 + C99, pthreads, wchar/UTF-8, locale, iconv, regex, time zones, full libm, `posix_spawn`, `epoll`, `memfd`, file `MAP_SHARED`, 1024 descriptors per process, shared libraries with `/lib/ld-rozos.so` and `dlopen` |
| **Toolchain in the OS** | TinyCC, `make`, the **NASM 3.02** assembler (`nasm`, `ndisasm`), **GNU xorriso 1.5.6** (bootable ISO images with Limine, BIOS and UEFI), **dosfstools 4.2** and **GNU mtools 4.0.50** (FAT disks and images: `mkfs.fat`, `fsck.fat`, `mcopy`, `mdir` ... without mounting), **GCC 15.3 / G++ and binutils 2.46** (come with an installed rozOS: the ISO carries them, the first start installs them without the internet), **GLib 2.90 and pixman 0.46** for gcc programs (packages `glib`, `pixman`; `./toolchain/build-qemu-deps.sh` builds them - the first step towards QEMU in rozOS), **QEMU 11.2** (package `qemu`: `qemu-system-x86_64 -nographic -cdrom myos.iso` boots your own OS inside rozOS, TCG; without `-nographic` in a window on the desktop (SDL, since 0.42.50); no network yet; `./toolchain/build-qemu.sh`), Lua 5.4, zlib; **rozdbg** debugger and debugging in Code (breakpoints, step, locals, call stack) |
| **SDK for Windows and Linux** | `x86_64-rozos-gcc` that runs on Windows 10/11 or Linux, with a sysroot of the rozOS libraries; `rozos-build game.c` makes a Windows `.exe` and a rozOS program from the same source; VS Code projects (`help sdk`) |
| **Packages** | `rozpkg` (`install`, `remove`, `upgrade` ...) over HTTPS from a GitHub release, with **signed** lists: browser, GCC, SQLite, rozword, rozpdf, rozsheets, rozpaint, rozmail, ffmpeg, rozplay, rozmusic, roztube, netsurf, sdl3, mesa, whisper, llama, rozocr, gemini, rozclaude and more |
| **Local AI** | **llama** package: language models on your own PC (Gemma 3/4), the **rozAI** window, *librozai* for C programs, **search by meaning** in Files, **OCR** (rozocr), **Face Swap**, speech to text and the **Rozy** voice assistant (whisper) |
| **Desktop** | **rozwm** compositing window manager, themes **Classic**, **Modern dark** and **Modern light** (round corners, Mica, centred taskbar, big Start with the rozOS logo), the rozOS wallpaper by default, drag and drop, Print Screen, **rozterm** terminal, keyboard use everywhere, safe shut down, the update state on the top bar |
| **Desktop apps** | **Code** (C/C++ editor with compile, run and debug), **Files** (like Windows 11: tabs, Home, Gallery, This PC, Details pane), **Notepad**, **Paint**, **Images**, **Settings**, **Hardware Information**, **Print**, calculator, calendar; Office packages: rozword (`.docx`), rozpdf, rozsheets (`.xlsx`) |
| **Graphics & UI** | *librozgfx* (FreeType text, Bengali shaping, PNG/JPEG/GIF/WebP incl. animated, pointer shapes), *librozui* widgets, *rozglyph* (Windows 11-style drawing), *librozgame* with multi-core `game_parallel_for` and six games |
| **Bengali (বাংলা)** | Avro phonetic typing everywhere (Ctrl+Space), joined letters in windows, the terminal and `edit`; help pages and the C reference in Bangla |
| **Docs** | **160** built-in help pages and a Turbo C-style **C reference** of **508** pages (every example compiled by `make cref-check`), both in English and Bangla (`make help-check` keeps them in step); one file for AI helpers in `/usr/share/doc/rozos` |
| **Shell & logs** | `rozsh` (pipes, redirection, jobs), about 60 own programs and 70 tools from sbase; `dmesg`, `/var/log/kernel.log`, `rozlog` |

Each area's full list of features, with the phase that added it, is in [CHANGELOG.md](CHANGELOG.md).

---

## Quick start

A Linux host is needed (Ubuntu/Debian, or WSL2 on Windows).

### 1. Install host tools
```sh
sudo apt install build-essential git python3 xorriso qemu-system-x86 ovmf \
                 e2fsprogs gdisk dosfstools mtools perl autoconf automake
# only to build the FFmpeg/SDL/NetSurf packages yourself: sudo apt install nasm pkg-config perl gperf libpng-dev
```

### 2. Get the sources and third-party code
```sh
git clone https://github.com/lutfehabib23-pixel/rozos.git rozOS
cd rozOS
./toolchain/get-limine.sh      # Limine bootloader + limine.h
./toolchain/get-tcc.sh         # TinyCC   (C compiler inside rozOS)
./toolchain/get-pdpmake.sh     # pdpmake  (make inside rozOS)
./toolchain/get-bearssl.sh     # BearSSL  (folder locks; HTTPS with make TLS=bearssl)
./toolchain/get-mbedtls.sh     # Mbed TLS 3.6 (HTTPS, TLS 1.3)
./toolchain/get-lua.sh         # Lua 5.4  (/bin/lua, liblua)
./toolchain/get-zlib.sh        # zlib     (gzip, gunzip, libz)
./toolchain/get-sbase.sh       # sbase    (grep, sed, sort, head, tail ...)
./toolchain/get-freetype.sh    # FreeType (smooth fonts)
./toolchain/get-kbts.sh        # kb_text_shape (Bengali joined letters)
./toolchain/get-libwebp.sh     # libwebp  (.webp pictures, also animated)
./toolchain/get-nasm.sh        # NASM 3.02 (nasm, ndisasm; needs perl, autoconf, automake)
./toolchain/get-xorriso.sh     # GNU xorriso 1.5.6 (ISO images inside rozOS)
./toolchain/get-dosfstools.sh  # dosfstools 4.2 (mkfs.fat, fsck.fat, fatlabel inside rozOS)
./toolchain/get-mtools.sh      # GNU mtools 4.0.50 (mcopy, mdir, mformat ... inside rozOS)
./toolchain/get-bundled.sh     # GCC and binutils packages for the ISO (from ~/pkg-upload or the package release)
./toolchain/get-fonts.sh       # desktop fonts (OFL)
make check-tools               # every line should say "ok"
```

### 3. Build and run
```sh
make CROSS=          # build with the host gcc (no cross compiler needed)
make run             # QEMU window → the rozOS desktop
```

Other targets:

| Command | Effect |
|---|---|
| `make CROSS= disk-update` | put the new build onto the existing disk image (keeps your files) |
| `make run-uefi` | boot through UEFI (OVMF) |
| `make run-serial` | no window; you get a shell in this terminal |
| `make CROSS= iso` / `make run-iso` | build or boot the live ISO (`rozos.iso`) |
| `make usb` | `build/usb/`: copy it to a FAT32 pen drive to boot a real PC (UEFI, Secure Boot off) - `help real-hardware` |
| `make run USB=1` | also attach USB: a 64 MiB pen drive (mounted on `/mnt/usb`), keyboard, mouse; `USB_DEV=/dev/sdX` = a real pen drive via usbipd |
| `make run NVME=1` | also attach a 64 MiB NVMe SSD (`mount /dev/nvmea /mnt/nvme`) |
| `make run VIRTIO=1` | the disk (`/dev/vda`), the network card and the screen as virtio devices, made for virtual machines (`help qemu`) |
| `make disk-grow DISK_MIB=2048` | make the disk image bigger |
| `make disk JOURNAL=0` | a new disk image without the ext3 journal on `/` |
| `make disk-reset` | recreate the disk image from scratch (**erases** files you made inside rozOS) |
| `make help-check` / `make cref-check` | check the help pages and the C reference (both languages) |
| `python3 tools/qemu-test.py` | boot in QEMU and run the whole self-test (`--smp 4`, `--bench`) |
| `make clean` | remove build output |

KVM is used automatically when `/dev/kvm` can be used (WSL2: `sudo usermod -aG kvm $USER`, then `wsl --shutdown`); `make run KVM=0` turns it off, `KVM=1` forces it. Memory is set with `QEMU_MEM=2G`.

### On a real PC
Write `rozos.iso` to a USB pen drive **as a raw image** (balenaEtcher, or Rufus in "DD image" mode), turn Secure Boot off, and boot from the stick. The first boot prepares the persistence area (this takes a while once); after that your files are kept. See `help real-hardware` and `help persistence`.

**Installing on a disk of its own** (faster, and `kinstall` works): boot the pen drive, open Start > System > **Install rozOS**, choose the disk (e.g. an external USB hard disk), type its name to confirm. Later, a new ISO can **Upgrade** that disk and keep your files. An installed rozOS finds new versions by itself (`help rozupdate`). Rufus hides USB hard disks unless you tick "List USB Hard Drives" (Alt+F). See `help rozinstall`.

### Inside rozOS
```
help            index of all help pages (help -b: in Bangla)
systest         self-test (about 630 checks; all should pass)
rozbench -q      how fast: files, syscalls, fork, memory, TCP (also: python3 tools/qemu-test.py --bench)
rozbench -j 4    the same work in 4 processes at once, and which kernel locks made them wait
kmon locks      which kernel locks were held, and for how long (works in a terminal window)
files           file manager;  notepad, paint, imgview, settings
code hello.c    graphical editor (F5 runs);  edit hello.c in a terminal
tcc hello.c -o hello && ./hello
rozpkg install browser          web browser (Ladybird engine): browser https://... or Start > Network > Browser
rozpkg install binutils gcc     then  g++ hello.cpp -o hello
rozpkg install rozword rozpdf   word processor and PDF reader
rozpkg install rozplay          video player (+ ffmpeg); rozpkg install rozmail  e-mail
rozpkg install rozmusic         music player (MP3, FLAC, OGG, M4A; double-click a song in Files)
rozpkg install roztube rozplay  rozTube: search and watch YouTube videos (Invidious servers)
rozpkg install rozsheets        spreadsheet (.rsh, .csv, Excel .xlsx)
rozpkg install whisper          rozvoice (speech to text) and Rozy ("hello Roz, open files")
version         rozOS and every package's version;  NAME --version  one program
rozpkg install llama            local AI engine; then  rozai pull gemma3-4b  and  rozai "Hello!"  (help rozai)
                                search by meaning: rozai pull embeddinggemma, then rozsearch "QUERY" (help rozsearch)
rozpkg install rozocr           the text in pictures and scanned PDFs, on all cores: rozocr scan.png (help rozocr)
rozpkg install rozfaceswap      Face Swap; then rozfaceswap pull (models, ~1 GB) - help faceswap
rozpkg install rozclaude        rozClaude: Claude reads dmesg/kmon, finds problems, saves a report (API key)
rozpkg install rozsprite        rozsprite: videos of a person → game sprite sheets (help rozsprite)
rozpkg install netsurf          the older, lighter web browser (netsurf https://... or Start > Internet)
settings appearance             Classic / Modern dark / Modern light theme
firewall                        the firewall's rules;  Settings > Firewall
rozpkg install gemini           AI helper (free key from aistudio.google.com)
rozinstall -l   disks;  Start > System > Install rozOS  installs on a disk
cd /usr/src/rozos && make && kinstall   rebuild the kernel inside rozOS
snake, breakout, tetris, platformer, fighter   games (Start > Games); help rozgame to write your own
luagame /usr/share/games/stars.lua    a game in Lua (help luagame)
cref printf     C reference in the terminal (cref -b: in Bangla); crefview, or Ctrl+F1 in Code/edit
lsusb           USB devices; pen drives appear under /mnt
rozntp          set the clock from the internet
textmode        leave the desktop for the text console;  desktop  to go back
```

---

## Source tree

```
kernel/        the kernel
  arch/x86_64/   GDT, IDT, ISRs, paging, APIC, PIT, syscall entry, SMEP/SMAP
  mm/            physical/virtual memory, heap, shared memory, page cache
  proc/          processes, scheduler, threads, futex, signals, seccomp, ELF loader
  fs/            VFS, ext2, FAT, exFAT, NTFS, devfs, tmpfs, pipes, epoll, eventfd
  drivers/       PS/2, serial, framebuffer/console, PTY, AHCI, NVMe, xHCI/USB, Bluetooth, WiFi, sound, network cards
  net/           lwIP port, BSD sockets, Unix sockets, firewall
  lib/           printf, klog, random (ChaCha20), modules, hang watchdog
  syscall/       system calls (Linux x86_64 numbers where possible)
libc/          rozlibc: headers + sources + crt0
userland/      init, shell, coreutils, editor, net tools, gfx apps, games, rozwm, rozterm, libraries, systest
sysroot/       files copied as-is to the root disk (/etc, /usr/share, apps, icons, fonts)
modules/       example kernel modules (built into /lib/modules/*.ko)
docs/help/     the built-in help pages (plain text, [[links]]; docs/help/bn: Bangla)
docs/cref/     the C reference pages (checked with make cref-check; docs/cref/bn: Bangla)
docs/screenshots/  the pictures in this README
ports/         build glue for TinyCC, pdpmake, BearSSL, fonts, SDL3, FFmpeg and the packages
tools/         QEMU test runner, filesystem fuzzer (fsfuzz), package signing, checks
toolchain/     host scripts: disk image, boot menu, fetchers, cross toolchain, SDK, font converter
config.mk      build settings (CROSS, KVM, QEMU flags, memory)
CHANGELOG.md   what changed, phase by phase
```

---

## Roadmap

What rozOS still needs most, in order of importance:

1. **Users and login.** Done since 0.42.12-0.42.36: user and group ids, file owners and permission checks, accounts and passwords (`user`, `login`, `runas`, rozauthd), each user's own folder and look, root services kept by init that a Standard user may ask for a fixed list of jobs, the permission window (`rozconsent`, Run as administrator) on a screen of its own, the login screen with sign out (`user login on`, off by default), and a first-start setup (`rozsetup`) that makes the account and moves the old files into it. The screen locks with Win+L, Start > Lock or by itself (Settings > Accounts). Settings > Accounts changes your picture, shown name and password; Manage accounts (`rozaccounts`) adds, deletes and changes the others. The installer asks for the first account, and the live ISO signs in a user of its own, `live`. The packages that assumed `/home` were rebuilt for 0.42.36 (`rozpkg upgrade`).
2. **SMAP in strict mode and KASLR.** Done in phase 42av (patch 44): a kernel that touches user memory by mistake now stops (boot word `smapwarn`: only warn, as before), and every boot puts the gcc-built kernel and its memory map at a random address. The "safe" entry of the boot menu turns both back.
3. **Writing on one disk in parallel.** Every mounted file system has its own lock (a slow pen drive no longer stops work on `/`), and since 0.42.8 programs on several cores read files on one ext2 disk at the same time. Writing, making and deleting files on one disk still take turns. Next: a lock per file for writing in ext2.
4. **Writing CD/DVDs.** Discs can be read (`/mnt/cd`, `eject`) and ISO images made inside rozOS (`xorriso`, since 0.42.24); burning them and data discs (±R/RW) to a disc is still to come.
5. **Journal on older disks.** New disks get the ext3 journal by default, but disks made before 0.42 stay plain ext2 until you run `journal add`; the installer's Upgrade could offer it.

Later: HDMI sound, more WiFi chips, a weighted scheduler.

---

## Known issues

- **Users:** accounts, passwords, permissions and the login screen work (`help user`). A disk from before 0.42.21 keeps its desktop as `root` until you run Start > System > Set up my account (see Roadmap).
- **Filesystem:** disks made before 0.42 have no journal until you add one (`journal add /dev/sda2`); the boot-time check repairs an ext2 disk after a bad shutdown, but the last seconds of writes can be lost. An ext2 disk made before phase 41 is at most about 62 GiB; `growfs /dev/sda2` makes it fill its partition.
- **CD/DVD:** discs are read-only (no burning yet); multi-session discs and real drives are little tested (QEMU and one USB DVD drive).
- **FAT32:** before 0.42.7, writing to a file that was deleted or replaced while still open could lose the new file's data and leave clusters owned by no file; this is fixed, but clusters lost earlier on a pen drive stay until `fsck.fat -a` or Windows' "Error checking".
- **USB tethering** has been tested in QEMU (RNDIS); CDC ECM phones and adapters are untested. NCM phones (Pixel 6 and later) are tested only with a simulated phone.
- **Untested on real hardware:** the Intel I210, I350, I225, I226 and I217-I219 network drivers (only the 82576 has run, in QEMU) and the RTL8188FU WiFi chip.
- **Locks:** many system calls run without the big kernel lock (more than 60, and the page work of `fork` and `exit`), but the rest still take it, and writing on one disk shares that disk's lock; reading ext2 files runs in parallel (`help smp`, `kmon locks`).
- **Partly unreadable folders:** since 0.42.9 an unreadable part of a disk gives `I/O error` instead of zeros or a missing file, and since 0.42.40 `ls` and Files say when some names of a folder are missing; copying, moving or locking such a folder stops with an error and keeps the original.
- **KASLR:** a kernel built with TCC inside rozOS stays at its fixed address (only its memory map is random).
- The changes of 0.41.1 and 0.41.2 (smoother tabs, sound during `fork`/`exit`) are measured in QEMU; real PCs and Bluetooth sound are still to be tested.
- There is no HDMI sound yet (analog jacks, USB and Bluetooth work).
- Process priority has three classes (high/normal/low, from `nice`, and per thread since 0.41.1); it is not a full weighted scheduler.
- The crash log needs `/var/log` on an ext2 SATA or NVMe disk.
- `kmon` commands that change something work only on the text console or serial line; read-only ones (`kmon locks`, `kmon ps` ...) work in a terminal window too.
- On an ISO pen drive `kinstall` cannot add kernels (the ISO is read-only); use the disk image, or install rozOS on a disk with `rozinstall`.

Fixed problems are listed in [CHANGELOG.md](CHANGELOG.md#fixed-issues).

---

## Contributing

Contributions of all sizes are welcome: bug reports, help pages, drivers, ported programs. Issues and pull requests in Bangla or English are both fine.

**Good places to start**
- **The roadmap above:** SMAP strict, parallel work on one disk, CD/DVD writing.
- **Hardware testing:** boot the ISO on your PC and report what happens (`rozlog` collects the logs onto a USB stick); especially the 2.5G RTL8125 driver, Bluetooth sound and the browser with several tabs.
- **Sound:** HDMI sound.
- **Kernel and network:** IPv6 extras (fixed IPv6 addresses by hand).
- **Install:** BIOS (non-UEFI) boot for `rozinstall` and UAS for faster USB 3 disks already work - test them on more PCs and report.
- **Drivers:** more WiFi chips (5 GHz, PCIe cards), NTFS compressed files.
- **Multimedia:** Xbox (XInput) and Bluetooth gamepads, rumble; a faster OpenGL for SDL programs.
- **Tools:** `rozpkg pack`/`publish` to make and upload packages from inside rozOS.
- **Network apps:** rozTube above 720p and live streams, OAuth for Outlook mail, shared folders on the LAN.
- **Desktop:** your own icon packs (`help icons`).

**How to contribute**
1. Fork, create a branch (`git checkout -b feature/my-thing`).
2. Build with `make CROSS=`. Check that there are **no new warnings**, that `make help-check` and `make cref-check` pass, and that `systest` still passes in both `make run` and `make run-uefi` (or `python3 tools/qemu-test.py`).
3. If you add a user-visible feature, add or update a page in `docs/help/` and its Bangla page in `docs/help/bn/`, and a test in `userland/tests/systest.c` when possible.
4. Open a pull request that explains *what* and *why*.

**Code style**
- C99 (kernel freestanding, `-ffreestanding`), 4-space indent, braces on the same line.
- Keep the kernel self-contained: no host headers, no dynamic allocation in IRQ context.
- Keep sources buildable by the in-OS TinyCC where possible.
- Do not remove existing features; extend them.
- Source comments are mostly in Bengali (বাংলা). English comments are equally welcome.

---

## Safety on real hardware
To protect your data, on a real computer every internal disk without a rozOS partition (for example your Windows SSD) is **read-only**; allow writing per disk in Settings > Disks (or add `diskwrite` to the kernel command line).

## License
rozOS is released under the [MIT License](LICENSE). Third-party components keep their own licenses (below).

## Third-party components
| Component | Use | License |
|---|---|---|
| [Limine](https://github.com/Limine-Bootloader/Limine) | bootloader; its CD files in `/usr/share/limine` for your own bootable ISO | BSD-2-Clause |
| [lwIP](https://savannah.nongnu.org/projects/lwip/) | TCP/IP stack (`kernel/net/lwip`) | BSD-3-Clause |
| Realtek WiFi code from FreeBSD `rtwn` and OpenBSD `urtwn` | USB WiFi (`userland/net/rtw88e*.h`, `rtw88f.h`) | ISC |
| Realtek WiFi firmware | `/lib/firmware/rtlwifi` | Realtek (free to redistribute in binary form) |
| [TinyCC](https://repo.or.cz/tinycc.git) | C compiler (fetched) | LGPL-2.1 |
| [pdpmake](https://frippery.org/make/) | make (fetched) | public domain |
| [BearSSL](https://bearssl.org) | TLS (fetched) | MIT |
| [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) 3.6 | TLS 1.3/1.2 (fetched) | Apache-2.0 |
| [Lua](https://www.lua.org) | scripting, `luagame` (fetched) | MIT |
| [NASM](https://www.nasm.us) 3.02 | the `nasm` assembler and `ndisasm` (fetched) | BSD-2-Clause |
| [GNU xorriso](https://www.gnu.org/software/xorriso/) 1.5.6 (libisofs, libburn, libisoburn) | `xorriso`: ISO images inside rozOS (fetched; source: ftp.gnu.org/gnu/xorriso) | GPL-3.0-or-later |
| [dosfstools](https://github.com/dosfstools/dosfstools) 4.2 | `mkfs.fat`, `fsck.fat`, `fatlabel` (fetched; source: GitHub release) | GPL-3.0-or-later |
| [GNU mtools](https://www.gnu.org/software/mtools/) 4.0.50 | `mtools`, `mcopy`, `mdir`, `mformat` ... (fetched; source: ftp.gnu.org/gnu/mtools) | GPL-3.0-or-later |
| [zlib](https://zlib.net) | gzip, PNG, .docx, packages (fetched) | zlib |
| [sbase](https://core.suckless.org/sbase/) | Unix tools (fetched) | MIT |
| [GCC](https://gcc.gnu.org) / [binutils](https://www.gnu.org/software/binutils/) | C/C++ compilers inside rozOS (packages) | GPL-3.0 (runtime exceptions) |
| [SQLite](https://sqlite.org) | database (package) | public domain |
| [Ladybird](https://ladybird.org) | the **browser** package: LibWeb, LibJS and the rest of the engine | BSD-2-Clause |
| [Skia](https://skia.org), [ANGLE](https://chromium.googlesource.com/angle/angle) | drawing and WebGL inside the browser package | BSD-3-Clause |
| [ICU](https://icu.unicode.org) | Unicode text inside the browser package | Unicode License V3 |
| [curl](https://curl.se), [OpenSSL](https://openssl.org), [nghttp2](https://nghttp2.org) / nghttp3 / ngtcp2, [libpsl](https://github.com/rockdaboot/libpsl), [brotli](https://github.com/google/brotli) | HTTPS, HTTP/2 and HTTP/3 inside the browser package | curl (MIT-style) / Apache-2.0 / MIT |
| [HarfBuzz](https://harfbuzz.github.io), [FreeType](https://freetype.org), [libjpeg-turbo](https://libjpeg-turbo.org), [libpng](http://www.libpng.org), [libwebp](https://chromium.googlesource.com/webm/libwebp), [libavif](https://github.com/AOMediaCodec/libavif), [dav1d](https://code.videolan.org/videolan/dav1d), [Wuffs](https://github.com/google/wuffs), [simdutf](https://github.com/simdutf/simdutf), [fast_float](https://github.com/fastfloat/fast_float), [zmij](https://github.com/vitaut/zmij) | text, pictures and AV1 inside the browser package | MIT-style / BSD / zlib-style / Apache-2.0 (each licence is in `/usr/share/doc/browser`) |
| [LLVM](https://llvm.org) (for Mesa llvmpipe) and LLVM libc parts, Rust crates | WebGL on all CPU cores and small parts inside the browser package | Apache-2.0 with LLVM exception / MIT or Apache-2.0 |
| Noto fonts | the **browser-fonts** package (Chinese, Japanese, Korean, emoji, Arabic and more) | SIL Open Font License 1.1 |
| [SDL](https://libsdl.org) 3 + [sdl2-compat](https://github.com/libsdl-org/sdl2-compat) | games and media apps (package) | zlib |
| [TinyGL](https://github.com/C-Chads/tinygl) (C-Chads, from Fabrice Bellard's TinyGL) | OpenGL 1.x for SDL programs (package `tinygl`) | zlib-style |
| [Mesa](https://mesa3d.org) 25.1.7 (softpipe, OSMesa; Debian/Ubuntu's osmesa patch) and llvmpipe in the browser | OpenGL 2+/GLSL for SDL programs (package `mesa`), WebGL | MIT |
| [NetSurf](https://www.netsurf-browser.org) and its libraries, [expat](https://libexpat.github.io), Duktape (inside NetSurf), [libwebp](https://chromium.googlesource.com/webm/libwebp) | the older web browser (package) | GPL-2.0 / MIT / BSD-3-Clause |
| [FFmpeg](https://ffmpeg.org) | video/audio formats, `ffmpeg`, rozplay, and video in the browser (packages; LGPL build) | LGPL-2.1+ |
| [cJSON](https://github.com/DaveGamble/cJSON) | JSON (package) | MIT |
| [stb_truetype / stb_image](https://github.com/nothings/stb) | fonts, images | MIT / public domain |
| [FreeType](https://freetype.org) | smooth font rendering (`./toolchain/get-freetype.sh`) | FreeType License (BSD-style) |
| [libwebp](https://chromium.googlesource.com/webm/libwebp) 1.5.0 | WebP pictures, decoder only (`./toolchain/get-libwebp.sh`) | BSD-3-Clause |
| [whisper.cpp](https://github.com/ggml-org/whisper.cpp) 1.9.6 | speech to text: `whisper`, Rozy, rozvoice, `rozai_transcribe` (package `whisper`) | MIT |
| [llama.cpp](https://github.com/ggml-org/llama.cpp) b13458 + [sqlite-vec](https://github.com/asg017/sqlite-vec) 0.1.9 | local AI engine `rozaid`, librozai, rozsearch (package `llama`) | MIT / MIT or Apache-2.0 |
| [ncnn](https://github.com/Tencent/ncnn) 20250503 (Tencent) | neural network engine for rozocr and rozsprite (package `ncnn`, linked in) | BSD-3-Clause |
| AI model: [Whisper](https://github.com/openai/whisper) tiny / base / small / large-v3-turbo (OpenAI), ggml form from whisper.cpp | packages `whisper-model-*` | MIT |
| AI models: [Gemma 3](https://ai.google.dev/gemma) 4B / 1B and EmbeddingGemma 300M (Google), GGUF | not in rozOS - `rozai pull` downloads them from Hugging Face | [Gemma Terms of Use](https://ai.google.dev/gemma/terms) |
| AI model: [Gemma 4](https://ai.google.dev/gemma) E2B (Google), GGUF | not in rozOS - `rozai pull gemma4-e2b` downloads it | Apache-2.0 |
| AI model: [PP-OCRv5](https://github.com/PaddlePaddle/PaddleOCR) mobile (PaddleOCR), ncnn form by [nihui](https://github.com/nihui/ncnn-android-ppocrv5) | text detection and recognition (package `rozocr`) | Apache-2.0 |
| AI model: [RobustVideoMatting](https://github.com/PeterL1n/RobustVideoMatting) MobileNetV3 (Lin et al.) | background removal in rozsprite (package `rozsprite`, GPL-3.0 text included) | GPL-3.0 |
| AI models: [InsightFace](https://github.com/deepinsight/insightface) SCRFD, ArcFace, inswapper and [GFPGAN](https://github.com/TencentARC/GFPGAN) 1.4 | Face Swap - not in rozOS or its package: `rozfaceswap pull` downloads them (FaceFusion assets) | InsightFace: **non-commercial research only**; GFPGAN: Apache-2.0 |
| Other GGUF models (`rozai pull URL`) | chosen by you | the model's own licence - read it before use |
| [pci.ids](https://pci-ids.ucw.cz/) (Martin Mares, Albert Pool) and [usb.ids](http://www.linux-usb.org/usb-ids.html) (Stephen J. Gowdy) | device names for Hardware Information (`sysroot/usr/share/hwinfo`, licence text in its LICENSES.txt) | BSD 3-Clause (or GPL-2.0-or-later) |
| [kb_text_shape](https://github.com/JimmyLefevre/kb) | Bengali shaping (`./toolchain/get-kbts.sh`) | zlib |
| [libavrophonetic](https://github.com/mugli/libavrophonetic) | Avro Classic Phonetic rules (`userland/lib/rozbn_rules.h`) | MIT |
| [DejaVu fonts](https://dejavu-fonts.github.io) | UI and console fonts | Bitstream Vera / DejaVu license |
| Inter, JetBrains Mono, Fira Code, Noto Sans/Serif (+ Bengali), Roboto, Open Sans, Source Sans 3 / Serif 4, Hind Siliguri, Tiro Bangla | desktop fonts (`./toolchain/get-fonts.sh`) | SIL Open Font License 1.1 |

---

## বাংলায় সংক্ষেপে

rozOS একটি শূন্য থেকে বানানো ৬৪-বিট অপারেটিং সিস্টেম (C আর assembly)। এর ভেতরেই C/C++ কম্পাইলার, এডিটর, ডিবাগার, নেটওয়ার্ক (TLS 1.3, IPv6) আর সই করা প্যাকেজের প্যাকেজ ম্যানেজার আছে, তাই rozOS-এর ভেতর থেকেই rozOS-এর কোড লেখা ও বিল্ড করা যায়। Ladybird ইঞ্জিনের ব্রাউজারে আধুনিক ওয়েবসাইট, ট্যাব আর YouTube-এর ভিডিও-সাউন্ড চলে; প্রতিটা ট্যাব আলাদা তালাবদ্ধ প্রসেসে। নিরাপত্তায় আছে SMEP/SMAP, ASLR, stack protector, seccomp, Ed25519 সই করা আপডেট আর ফায়ারওয়াল; নতুন আপডেট না চললে rozOS নিজে আগের সংস্করণে ফেরে। প্রোগ্রাম সব CPU কোরে চলে, KVM-এ চলে। ডেস্কটপে Files, Code, Notepad, Paint, Images, Settings, Task Manager; প্যাকেজে rozword, rozpdf, rozsheets, rozmail, rozplay, rozTube, নিজের পিসিতে চলা AI (rozAI, OCR, Rozy) আর আরও অনেক কিছু। Bluetooth, USB WiFi (WPA2/WPA3), বাংলা টাইপ (অভ্র, Ctrl+Space) আর যুক্তাক্ষর সব জায়গায় চলে; ১৫২টা help পাতা আর ৫০৮টা C reference পাতা বাংলাতেও আছে। নতুন ডিস্কে ext3 journal নিজে থেকেই থাকে; USB CD/DVD ড্রাইভ পড়া যায়, Android ফোনের ফাইল Files-এ দেখা যায়, ফোনের USB তার দিয়ে ইন্টারনেট (tethering) চলে, আর প্রতিটা ডিস্কের নিজের lock থাকায় ধীর পেন ড্রাইভ বাকি সিস্টেম আটকায় না। প্রতিটা push GitHub-এ নিজে থেকে build আর পরীক্ষা হয় (CI)। এখনো বাকি: ব্যবহারকারী ও লগইন, SMAP-এর কড়া মোড, একই ডিস্কে সমান্তরাল কাজ, আর CD/DVD-তে লেখা ([Roadmap](#roadmap))। phase ধরে পুরো ইতিহাস [CHANGELOG.md](CHANGELOG.md)-এ। বাংলা বা ইংরেজি যে কোনো ভাষায় issue আর pull request পাঠাতে পারেন। নতুন contributor-দের স্বাগতম!
