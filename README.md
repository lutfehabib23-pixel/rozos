# rozOS

[![License: MIT](https://img.shields.io/badge/License-MIT-green.svg)](LICENSE)

**A 64-bit, self-hosting operating system for x86_64, written from scratch in C and assembly.**

rozOS boots with Limine (BIOS and UEFI) into its own kernel and a graphical desktop. It includes C and C++ compilers, editors, `make`, a TCP/IP stack with HTTPS, and a package manager, so you can write, compile and even rebuild the rozOS kernel **from inside rozOS itself**.

> Status: hobby / educational OS, under active development (current: **0.40.17-phase40p**).
> It runs in QEMU and on a real PC (AMD Ryzen 7 5700X, 16 threads, Gigabyte B550M, NVIDIA RTX 5050, Realtek RTL8168 network) - live from a USB pen drive with persistent storage, or installed on its own disk (a 500 GB USB hard disk) with the built-in installer.

---

## Features

| Area | What exists today |
|---|---|
| **Boot & install** | Limine, BIOS + UEFI, ISO and GPT disk image, boot menu with several kernels (`kinstall`); **Install rozOS** (window or `rozinstall`) puts rozOS on a whole disk - USB hard disk or SSD: GPT with a FAT32 boot part, a 100 GiB ext2 root and an exFAT data part that Windows can use too, its own disk id so two rozOS disks never mix, and **Upgrade** that keeps `/home`, settings and packages (UEFI, and BIOS/legacy through Limine's own installer `/bin/limine`), with one progress bar for the whole job; **automatic updates** (phase 38e, `rozupdate`): an installed rozOS looks for a newer build on GitHub, downloads it in the background, checks its sha256 and asks "New update found for rozOS, install?" - then "Restart your PC" (`make CROSS= publish-update` uploads a new ISO); **going back** (phase 39g): an update keeps the previous version (kernel + replaced files) - when the new one does not keep running twice rozOS goes back by itself, or by hand with `rozupdate --rollback`, Settings > System or the boot menu's "rozOS previous version"; rozOS logo fading in on a black screen before the desktop, quiet boot with a boot log (`bootdebug` shows everything) |
| **Live USB with persistence** | write the ISO to a pen drive; the first boot creates an ext2 "rozOS-persist" area after the first 1 GiB, and from then on your files and settings survive reboots and ISO updates (`nopersist`, `persistreset`, a "live" menu entry) |
| **Kernel** | x86_64 long mode, GDT/IDT, PIC/PIT and I/O APIC/LAPIC, **SMEP/SMAP** when the CPU has them (phase 39h, `kmon smap`), **ASLR** for programs and a **kernel stack protector** (phase 39i), **stack protector for programs** too (libc, `/bin`, system libraries; phase 39k), PMM + VMM (4-level paging), kernel heap (size classes with a separate page map - no per-page header, empty pages given back; phase 39f), preemptive multitasking, threads (`clone`, `futex`, TLS), **AVX/AVX2 for programs** (XSAVE state per thread, signal-safe), **SMP: programs run on all CPU cores** (phase 20; fast syscalls on their own core) and the kernel's own work too (one big kernel lock; files, pipes, sockets and network with their own locks), each core with its own GDT/TSS page (`kmon gdtdump`), up to 256 processes, waits that sleep and MSI/MSI-X interrupts for network, USB, SATA and NVMe, `fork`/`exec`/`wait`, Linux-like syscall ABI, loadable kernel modules, a hang watchdog that shows where the system is stuck; **multi-core tuning (phases 37v-38c)**: lock statistics (`kmon locks`, `rozbench -j N` with a "cores" column), per-core syscall counters, a lock-free kernel mutex fast path with per-mutex wait queues, pipes with their own wait queues, idle cores that no longer queue on the scheduler lock, `pread`/`pwrite` with one VFS lock - lock-free system calls now scale to about 8x on an 8-core/16-thread Ryzen |
| **Processes** | **Task Manager** (Ctrl+Shift+Esc or Ctrl+Alt+Del: end / force end, sort by CPU or memory), CPU/memory graphs per core (Settings > Performance), process groups and sessions, Ctrl+C to the foreground job, real signal handlers (`sigaction`, SA_SIGINFO, SA_RESTART, masks, `sigsuspend`, `sigaltstack`, `alarm`/`setitimer`, SIGCHLD, SIGWINCH, catching SIGSEGV/SIGFPE) |
| **Filesystems** | VFS, ext2 (read/write root; files larger than 4 GiB - a 10 GB AI model too - since phase 37m), FAT16/32, exFAT (read/write), NTFS (read-only), devfs, tmpfs, initrd (the whole system on the ISO, a 5 MB rescue system on the disk); `rename()`, `mount`/`umount`, automatic mounting of internal and USB disks under `/mnt`, immutable files; write-back block cache (16 MB) with `sync`; **damaged disks are refused with a reason** instead of stopping the kernel - all four drivers check the boot sector/superblock and every block, cluster and directory entry, tested against tens of thousands of randomly damaged images with AddressSanitizer (`tools/fsfuzz/run.sh`); every USB disk gets its own folder (`/mnt/usb`, `/mnt/usb2` ... - phase 37y) |
| **IPC** | pipes, `poll`, `select`, shared memory (`shm_open` + `mmap MAP_SHARED`), PTYs, Unix domain sockets |
| **Drivers** | PCI, ACPI (power off, restart), PS/2 keyboard and mouse, serial, VGA/framebuffer console with PSF2 fonts, AHCI (SATA) and NVMe disks, USB xHCI (pen drives with error recovery, UAS disks with USB 3 streams, keyboards, mice with wheel, gamepads and joysticks (HID, `/dev/js0..3`, phase 40b), hot-plug, USB hubs - a hub behind a hub too), e1000/e1000e and Realtek RTL8111/8168 network (since phase 39c also **RTL8125 2.5 Gb/s** cards - RTL8125A/B/BP/D and Killer E3000 - not yet tried on a real card), **Intel HD Audio sound** (`/dev/dsp` and `/dev/mixer` like OSS, `play`, `volume`, the tray speaker; since phase 39d **several programs play at once** - the kernel mixes them, each at its own rate; since phase 39e headphone jack detection - speakers turn off when headphones are plugged in, recording follows the microphone jack; recording from the microphone with `rec` and the Sound recorder - several programs can record at once, USB microphones (UAC1) with volume); **Bluetooth** USB adapters (HCI over USB, `/dev/hci0`; the `rozbtd` service: search for Classic and BLE devices, pairing with Secure Simple Pairing or PIN, saved keys, connecting, L2CAP and SDP; **Bluetooth speakers and headphones** (A2DP with our own SBC encoder - all /dev/dsp sound goes there; their volume, play/pause and next buttons work with AVRCP; since phase 38y AVRCP absolute volume - the speaker's own volume follows rozOS's and its buttons move rozOS's volume); **files to and from phones** (OBEX Object Push over RFCOMM, our own SDP server); **Bluetooth keyboards and mice** (HID boot mode, passkey pairing, reconnect by themselves; media keys and the Caps Lock light through HID report mode since phase 37u); **the phone's internet over Bluetooth** (PAN/BNEP, `bt pan`, the kernel's bnep0); `bt` and Settings > Bluetooth); **USB WiFi** (Realtek RTL8188EU dongles: chip start-up with firmware, `wifi scan` of 2.4 GHz networks, joining open, **WPA2-Personal** and **WPA3-Personal** networks (SAE with protected management frames, since phase 37t; SAE hash-to-element (H2E) since phase 38z; **WPA2-Enterprise** (office/university 802.1X logins: PEAP with MS-CHAPv2 and TTLS with PAP, our own EAP peer over Mbed TLS, optional server-certificate check) since phase 39a; 802.11n MCS rates up to 65 Mb/s with WMM routers, A-MPDU block-ack receive with reordering and A-MSDU since phase 37u) with our own EAPOL handshake and CCMP, IP over `wlan0` with DHCP, saved networks that connect by themselves, hidden networks (probe request), Settings > WiFi and the panel signal icon; wired LAN is preferred when both work) |
| **Network** | lwIP TCP/IP (256 KiB TCP window, 91 KiB send buffer), DHCP, DNS, **IPv6** (since phase 37q: link-local and SLAAC addresses from the router, router DNS, dual-stack `AF_INET6` sockets, `ping6`, AAAA lookups; phase 38x: **DHCPv6** - an address and DNS from a DHCPv6 server when the router asks (M flag), or DNS only (O flag), renew/rebind, rapid commit, release at shutdown), BSD sockets, TLS 1.3 + 1.2 with Mbed TLS (HTTPS; BearSSL as an option), HTTP POST/PUT/DELETE, cookies and gzip in `rozhttp`/`http-get`, TLS sockets for other protocols (`rozhttp_sock_*`), clock sync over the internet (`rozntp`, SNTP), a **firewall** (phase 39l): new connections from outside are blocked by default (answers to your own connections pass, ping answered only from the local network, rozDroplet's port open to the local network), `firewall allow tcp 8080 [lan]`, Settings > Firewall, `/etc/firewall.conf`, `nofirewall` boot word |
| **Web** | **browser** package (December 2026): the engine of the **Ladybird** browser ported to rozOS - LibWeb, LibJS (JavaScript, JIT off) and Skia painting on the CPU in a rozui window, HTTPS (curl + OpenSSL), modern sites with JavaScript, back/forward, find in the page, zoom, downloads to `~/Downloads`, Bengali typing (Ctrl+Space); since 2026.12.25-2 **video and sound** - `<video>`/`<audio>` with H.264, VP8, VP9 and AV1 video and AAC, MP3, Opus, Vorbis, FLAC and WAV sound (FFmpeg 9.1 inside), Media Source Extensions, WebAudio and full-window video - **YouTube plays with picture and sound** (tested on a real PC); one tab, no sandbox, no WebGL or Web Workers yet, needs SSE4.2 and 1 GB RAM (`help browser`, Start > Network > Browser); the older **NetSurf** package: a web browser in a window - HTML, CSS, JPEG/PNG/GIF/SVG pictures, forms, cookies, HTTPS with TLS 1.3 (through rozOS's own HTTP library), opens `.html` files from Files; no JavaScript |
| **E-mail** | **rozmail** package: IMAP/SMTP over TLS (Gmail with an App Password, or any server), folders, reading HTML and Bengali mail, reply/forward, attachments (big ones load part by part), multi-select delete, search, unread count in the top panel at start-up |
| **Multimedia** | **FFmpeg 7.1** package (`ffmpeg`, `ffprobe`, `ffplay` and the libav* C libraries, SSE2-AVX2 assembly) and **rozplay**, a video player (MP4, MKV, WebM, AVI, MOV; H.264, HEVC, VP9, AV1 ...) opened from Files; **SDL 3** with the **SDL2 API** (sdl2-compat, static) so SDL games and apps build unchanged, with **OpenGL 1.x** (TinyGL, on the CPU) for 3D and, since phase 40a, **OpenGL 2+/3.3 core with GLSL shaders** (package `mesa`: Mesa 25.1.7, softpipe, on the CPU, `-lOSMesa`) and gamepads (phase 40b, `sdlgamepad`); sound in rozplay, ffplay and SDL programs; `.srt` subtitles in rozplay |
| **libc** | own C library, *rozlibc*: most of POSIX 2008 + C99, pthread — exact printf, wchar/UTF-8, locale, iconv, regex, getopt_long, time zones (e.g. Asia/Dhaka; `date` follows the desktop clock's time zone from Settings), full libm, select/readv, `clock_settime`, `posix_spawn` with a working `FD_CLOEXEC` (phase 40c), per-thread signal masks and thread-directed signals (phase 40d), 256 descriptors per process, `socketpair` and `sendmsg`/`recvmsg` passing open files with `SCM_RIGHTS` (phase 40g), `memfd_create` with seals, `MAP_SHARED` of ordinary files with `msync`, `epoll`, `eventfd`, `getservbyname`, one `sigaltstack` per thread (phase 40h); C++-ready headers; Lua and zlib build unchanged with the in-OS tcc |
| **Kernel modules** | `insmod`/`lsmod`/`rmmod`: ELF relocatable `.ko` files (gcc or the in-OS tcc), exported-symbol table, example `/lib/modules/hello.ko` |
| **Toolchain in the OS** | TinyCC (`tcc`), `make` (pdpmake), **GCC 15.3 / G++ and binutils 2.46** as packages (`rozpkg install binutils gcc`), Lua 5.4 (`lua`, `liblua.a`), zlib (`gzip`/`gunzip`, `libz.a`); a host cross toolchain `x86_64-rozos` can be built with `toolchain/build-rozos-toolchain.sh` |
| **SDK for Windows and Linux** | a portable compiler kit (phase 37i): GCC 15.3 / G++ + binutils as `x86_64-rozos-gcc` that run on Windows 10/11 (.zip, no installer) or Linux/WSL (.tar.xz), with a sysroot of rozlibc, librozgfx, librozui, librozhttp, librozai, zlib, Lua, BearSSL, SDL3/SDL2, TinyGL and rozwin32; examples, a CMake toolchain file and pkg-config; build on the PC, copy the program to rozOS on a USB stick (`help sdk`, built by `toolchain/build-rozos-sdk.sh`). Since phase 37j the Windows kit also has a compiler for Windows (w64devkit) and SDL3 for Windows: **`rozos-build game.c`** makes `game.exe` to test on Windows right away and `game` for rozOS from the same source (SDL3 + OpenGL 1.x + win32); **`rozos-new NAME`** starts a project (SDL window, `--console` or `--cpp`) that opens in **VS Code** with build tasks (Ctrl+Shift+B) and IntelliSense for rozOS and Windows |
| **Packages** | `rozpkg` (`update`, `search`, `install`, `remove`, `upgrade` …) downloads `.tar`/`.tar.gz` packages over HTTPS from a GitHub release (or from a local folder); since phase 39b the package list and the OS update information (`rozupdate`) carry **Ed25519 signatures** checked against public keys built into rozOS (unsigned lists from rozOS's own repo are refused, old lists cannot be replayed): cJSON, **SQLite 3**, **binutils**, **GCC/G++**, **rozword** (word processor), **rozpdf** (PDF reader), **rozpaint** (pictures, icons, animated GIF/APNG), **rozcomic** (comic books, PDF export), **rozmail** (e-mail), **weather** (forecast + temperature in the panel), **ffmpeg**, **rozplay** (video player), **rozmusic** (music player), **roztube** (YouTube: search, watch while downloading, saved videos), **browser** (the Ladybird web engine: JavaScript, HTTPS, video and sound), **netsurf** (web browser: JavaScript, Bengali text, WebP), **sdl3** (SDL3 + SDL2), **tinygl** (OpenGL 1.x for SDL programs, glgears demo), **rozwin32** (`windows.h`: files, folders, time, threads, MessageBox - Windows-style programs build on rozOS), **gemini** (AI helper), **rozclaude** (Claude checks the logs and writes reports), **knowthyself** (questionnaire game), **ncnn** (neural networks from C), **rozsprite** (game sprite sheets from videos or folders of pictures - one folder per action, 128- or 256-pixel cells - AI background removal), **rozsaver** (screen saver: a game character on the taskbar), **rozsheets** (spreadsheet), **whisper** (speech to text and the Rozy voice assistant), **rozdroplet** (send files and chat between rozOS PCs on the LAN); every installed package's version with `version`, and `NAME --version` in rebuilt packages |
| **Voice** | **whisper** package (whisper.cpp): **rozvoice** turns speech into text (English and Bengali, live or from a file); **Rozy** listens in the background for "hey / hello Roz" and runs what you say - opening apps, desktop actions - with a "listening" reply, a tray icon, Win+V push-to-talk, words it will never act on (delete, rm, ...), no terminal programs by voice, and `rozy --teach` for your own phrases and spellings |
| **Local AI** | **llama** package (llama.cpp): language models that run on your own PC - no internet, no key. `rozai pull gemma3-4b` downloads a model once (Gemma 3 4B by default; Gemma 4 E2B, Gemma 3 1B or any GGUF file by link - Gemma 4 models work since phase 37n, and their hidden "thinking" is not shown: the window says "thinking..." and then the answer appears), `rozai` chats in the terminal and the **rozAI** window (Start > Tools) with streamed answers, Bengali, saved chats, model choice and downloads, and speaking instead of typing; the window loads no model until you choose one (the last used first), and code in an answer is shown in a box with a copy icon; one engine (`rozaid`, AVX2 or SSE build chosen by itself) keeps the model in memory for every program, starts on the first question and stops when idle; **librozai** (`rozai.h`, `-lrozai`): `rozai_ask`, `rozai_chat` with streamed answers, `rozai_embed`, `rozai_transcribe` - usable from any C program, even one built with tcc; **search by meaning** (`rozsearch`, in Files and the taskbar search): EmbeddingGemma + SQLite with sqlite-vec index the home folder (names, kinds and text), so "cat pictures" or "my tax notes" finds files by what they are about; **OCR** (`rozocr` package, PP-OCRv5 + ncnn): the text in pictures and scanned PDFs - a "Copy text" icon in Images, right-click > Copy text from picture in Files, and search by meaning finds it too; **Face Swap** (`rozfaceswap` package): a face (or several - click which goes where) onto a picture or every frame of a sprite folder - its own small ONNX engine in C (AVX2, all cores) runs SCRFD, ArcFace, inswapper and GFPGAN, a window with icons and an Images shortcut; the models (non-commercial InsightFace licence) are downloaded with `rozfaceswap pull`; **attach files** in rozAI (phase 38d: Ctrl+O or the paper icon - text, code, Markdown, CSV ...; the local model reads them with your next question) |
| **AI helper** | **gemini** package: chat with Google Gemini (free API key) in a window or `gemini -p "..."` in a terminal; the chat is remembered, attach a file, copy or save only the code from an answer, open it in Code and run it; `/usr/share/doc/rozos/rozos-for-games-ai.txt` (games) and `rozos-for-system-ai.txt` (other programs) - a ready prompt, the real headers (rozui.h, rozgfx.h ...) and the rozOS C reference in one file - give it to any AI so it writes code for rozOS's own libraries |
| **Security** | folder lock: right-click > Lock... encrypts a folder into one file (ChaCha20-Poly1305, key from PBKDF2-SHA256), undeletable while locked (immutable flag, `chattr`/`lsattr`); hide/unhide without renaming (`.hidden`); `rozlock` command and *librozlock*; internal disks without a rozOS partition are read-only until you allow writing (Settings > Disks); a firewall that blocks incoming connections by default (phase 39l, `help firewall`) |
| **Graphics** | `/dev/fb0`, *librozgfx* (shapes, smooth TrueType text via FreeType with 19 bundled fonts, **Bengali text with joined letters** via kb_text_shape, BMP/PNG/JPEG/GIF loading via stb_image, animated GIFs, PNG, JPEG and multi-page PDF saving); *librozthumb*: fast picture thumbnails (EXIF previews, a DC-only JPEG decoder, RAM and disk cache, background thread) |
| **Bengali (বাংলা)** | Avro phonetic typing everywhere (Ctrl+Space, "বা/EN" in the tray), correct conjuncts in windows, Code, Notepad and rozword; since phase 40e also in the **terminal** (rozterm), the shell and `edit` - UTF-8 with joined letters, Bengali file names, cursor and Delete by whole letter as in Avro |
| **Games** | *librozgame*: fixed-step game loop, real key press/release (`/dev/keyev`), fast image drawing, sprite sheets and animation, scaling, collisions, TrueType text, menus, best scores, camera, text-file tile maps, particles, characters with hit boxes from **rozsprite** (`game_sprite_load`); Lua games with `luagame`; **all CPU cores in one call** (`game_parallel_for`); **Snake**, **Breakout**, **Tetris**, **Platformer**, **Fighter** and **Star catcher** (Lua), with source in `/usr/src/games` and starter templates (`edit --new game`, `edit --new game-smp` = a multi-core example, or Code > File > New multi-core game / New fighter game) |
| **Widgets** | *librozui*: immediate-mode buttons, check boxes, radio buttons, sliders, text boxes, multi-line text areas, lists, scroll bars, menu bars with shortcuts, pop-up menus (open upward or scroll when there is no room), message boxes, input, password and file dialogs, progress bars; icons can be replaced by pictures, with per-file-type icons (`help icons`); *rozglyph.h*: Windows 11-style drawing for modern apps - smooth round rectangles and circles, soft shadows, acrylic (blurred) panels, line icons and menus |
| **Themes** | Settings > Appearance: **Classic** (the rozOS 3D look), **Modern dark** and **Modern light** (like Windows 11): flat controls with round corners, round windows with a soft shadow, Mica (the active title bar, Start and taskbar take a blurred tint of the wallpaper), windows that open with a short zoom, the taskbar in the middle, a big Start panel with every program, search by typing and Ctrl+Esc, a modern icon set (complete since phase 40f, 256-pixel pictures; Files shows 96-pixel Large and 64-pixel Medium icons like Windows 11); Windows 11-style right-click menus (round corners, shadow, blurred background, an icon per row), a Small / Medium / Large taskbar (Medium, 32-pixel icons by default) with smooth tray icons, a Windows 11-style search panel (apps and files under /home as you type) and Alt+F4 to close a window |
| **Desktop** | **rozwm** compositing window manager: flicker-free damage-based drawing, programs can resize their own window, movable/resizable windows with minimise/maximise/close and program icons in title bars, double-click, Start menu with icons, taskbar with pinned apps and a tray (network, Bangla/English, sound), clock with a calendar, panel items from packages (weather, unread mail) started with the desktop; desktop icons for your own files with right-click Open / Cut / Copy / Paste / Rename / Delete / Lock (and the Delete key, Ctrl+C/X/V, F2); **drag and drop** of files between the desktop, Files, Notepad and Images; **Print Screen** screenshots (PNG, also copied to a second USB stick); **rozterm** terminal windows (VT100, scrollback, copy and paste); **keyboard use**: Windows key = Start, Windows+E = Files, Tab / arrows / Enter in the Start menu, on the desktop and in every librozui window (focus ring), a Search box next to Start (modern), USB and microphone icons in the tray; **safe shut down** (windows asked to close and save first, then SIGTERM to the rest, sync, power off); **several icons at once** (phase 38d): Ctrl+click, Shift+click, drag a box with the mouse, Ctrl+A - then open, cut, copy, delete or drag them together; **Properties** of files and folders (type, opens with, location, size, size on disk, how many files and folders inside, dates - since phase 38g also **Created** and the real **Accessed** time) |
| **Desktop apps** | **Code** (C/C++ editor: syntax colours, compile and run with tcc or gcc/g++, clickable errors, Ctrl+F1 help), **Files** (list and thumbnail views, sort by column, multi-select, copy/move with a progress window that runs in the background, Rename all, lock/unlock, hide/unhide), **Notepad** (tabs, files up to 2 GB, find/replace, go to line, word wrap, zoom, fonts, UTF-16, tabs come back after a restart), **Paint** (Windows-11-like: ribbon, layers, 9 brushes with size and opacity, 23 editable shapes, free-form selection with move/copy/paste/crop, text with fonts and styles, zoom 12–800 %, rulers, resize/skew, rotate, remove background, edit colours, export PNG/JPEG/BMP/PDF, follows every theme), **Images** (thumbnails, multi-select, Rename all, fast next/previous, animated GIFs), **Settings** (wallpaper, desktop icons, date & time, fonts, performance graphs, processes, disks, network), **Install rozOS**, calculator, calendar, font viewer, About. Phase 38d: Files shows the **size of every folder** in the list (counted in the background) and selects by **dragging a box** with the mouse; Code has a **C reference panel** on the right (F9, F6 since phase 38r) that follows the word under the cursor; phase 38e: the panel is the whole C reference window (search, icons) pinned beside the code, 50/50 with a bar you drag to resize; phase 38g: Code remembers its View (Output panel, C reference panel, line numbers, text size); phase 38h: **Files looks like Windows 11** - Back/Forward/Up, a clickable path, search that filters names as you type, a command bar with icons (New, Cut, Copy, Paste, Rename, Delete, Sort, View, ...), Large/Medium/Small icons and Details, a left panel with Home, Quick access (Desktop, Downloads, Documents, Pictures, Music, Videos and your own pinned folders), Trash, This PC and Network, and **desktop shortcuts** to any file or folder; phase 38i: **tabs** (+, Ctrl+W, Ctrl+Tab), a **Home** page (Quick access tiles, Recent files from every Open/Save window, Favorites), **Gallery** (all your pictures, newest first) and a **Details pane** (preview, size, created/modified/accessed); phase 38j: Files and Notepad have their **tabs in the title bar**, every window **remembers its size and place**, **Open with...** and **default apps** (Settings > Default apps), a Windows-11-like **copy/delete progress window** (speed graph, pause, time left), Details columns you **resize by dragging**, Home lets you remove many Recent/Favorites at once, and Paint draws straight lines and perfect squares/circles with **Shift**; phase 38k: a **This PC** page with every disk, its free space and a bar (like Windows), disk Properties (used/free/capacity), folder sizes only in Properties (the list no longer counts them, so big disks never freeze the desktop), and sharper icons everywhere; phase 38l: **pulling out or quickly re-plugging a USB drive no longer freezes the computer** (a removed drive is noticed at once, a new one is only set up once its plug is steady, and the keyboard/mouse keep working while a USB device is being set up), a message appears when a USB drive is connected or removed and Files shows it by itself, and hangwatch also reports a busy USB controller or a keyboard/mouse that is not being served; phase 38m: USB drives without a name show their model ("JetFlash Transcend 4GB (USB)"), and the update checker no longer opens a full-screen window in text mode; phase 38n: **Hardware Information** is built in (Start > System; by Abu Hurairah, source in /usr/src/gfx/hwinfo.c): processor, **motherboard and BIOS**, **memory modules** (size, DDR type, speed, maker, slot), graphics with the **card brand**, drives (**SSD or hard disk**), the **monitor** (maker, model, size, native mode), ports with **free USB ports**, network, Bluetooth, audio - from the kernel's new read-only /dev/smbios and /dev/edid; the PCI/USB name lists and their BSD licence are in /usr/share/hwinfo; phase 38o: a pulled USB drive gives its **name back** (plug it in again and it is sdb again, no more sdc, sdd... up to the limit), USB names lose junk at the end, the RTL8168 network driver says **why the link is not 1000 Mb/s** (router port or cable) and follows the chip instead of restarting when receive gets out of step; phase 38p: **ptrace** in the kernel (the base of the coming debugger `rozdbg` and debugging in Code): a parent can stop its child at breakpoints (int3), read and write its memory and registers, step one instruction and go on (`help ptrace`); phase 38q: **rozdbg**, a debugger for C programs (`tcc -g` now writes DWARF 5): breakpoints on functions and lines, next/step/finish, call stack, locals and arguments, print with struct members, array elements and pointers, stops at crashes with the line (`help rozdbg`); phase 38r: **debugging in Code** like Visual Studio - F9 breakpoint (or click a line number), F5 start/continue, F10 next, F11 step into, Shift+F11 out, Shift+F5 stop, the current line in yellow (a crash in red), Locals, Call stack and Watch below the code, the program's output and input in the Output tab; the C reference panel moved to F6; phase 38s: **shared libraries** - the kernel runs PIE and dynamically linked programs, **`/lib/ld-rozos.so`** (rozOS's own dynamic linker: loads the `.so` files a program needs, thread-local storage, constructors/destructors, `dlopen`/`dlsym`), libc, librozgfx, librozui, librozhttp, zlib and Lua also as `.so` in /usr/lib (the `.a` stay), **`tcc -shared`** and **`tcc -dynamic`** (gcc: `-specs=/usr/lib/rozos-dynamic.specs`), **`ldd`**; the system's own programs stay static (`help ld-rozos`); `__thread` now works in static programs too, and rozdbg shows what you type (Up/Down = earlier commands); phase 38t: **taskbar icons all look the same size** (like Windows 11: the transparent border of each picture is cut off and the drawing fitted into the same square, centred with equal space above and below), the Start logo is as tall as the icons, and the search box has a clearer magnifying glass; phase 38u: **the terminal shows what you type** (a line discipline in the kernel: echo, Backspace, Ctrl+U, Ctrl+W, Ctrl+D - `scanf`, `fgets` and `read` see a finished line; the shell, editor, rozdbg and full-screen programs switch to raw mode themselves), **debugging inside your own `.so`** (rozdbg and Code: breakpoints on library functions and lines - set before the library loads, `step` into a library function, library functions in the call stack, Code shows the library's source read-only, `info sharedlibrary`), **libraries share RAM** (the kernel gives every process the same read-only pages of a file - a library's code is in memory once however many programs use it; program code too; `kmon mem` and `sysinfo` show it), and the desktop apps are dynamic (Files, Notepad, Paint, Images, Settings, Code, Hardware Information, calculator, calendar, About, the games and more: 14-140 KB each instead of 1.2-1.4 MB; the shell, coreutils, rescue tools, rozwm, Terminal, updater and installer stay static so rozOS can always be repaired); phase 38v: **printing on a small Bluetooth thermal printer** (58 mm "cat" printers of the WalkPrint app, YHK-...): `print "text"`, `print notes.txt`, `print photo.jpg` - Bangla text shaped correctly, pictures dithered to dots, `-o` to see it first (`help print`); `bt raw` sends bytes to a Bluetooth serial port (SPP); phase 38w: the **Print app** (Start > Graphics > Print: choose or drop a picture, text above and below - Bangla too, rotate, brightness, darkness, copies, a preview of the exact dots, progress while printing) and **printer drivers** (`/etc/printers.conf`, `print --list/--add/--default/--remove`; a driver is a small program - `escpos-bt` now, real printers later need only a new driver; `help rozprint`); phase 38w-2: the Start menu takes up to 256 apps and 24 groups (it stopped at 64, so with packages installed Print was left out) and says so in the log if it is ever full |
| **Office (packages)** | **rozword**: word processor with tables, pictures, headers/footers, Bengali, opening and saving Word `.docx` and exporting PDF; **rozpdf**: PDF reader (embedded fonts, images, search, copy text); **rozsheets**: spreadsheet with formulas, 64 sheets, formatting, sort, find and freeze panes, opening `.rsh`, `.csv` and Excel `.xlsx` (double-click in Files) |
| **Logs** | kernel log in `/var/log/kernel.log` (last 5 boots), `dmesg`, `rozlog` (collects everything into one file, also onto a USB stick), `usbstat` |
| **Shell** | `rozsh`: pipes, redirection, `&&`/`||`, background jobs (`cmd &`, `jobs`, `fg`, `wait`, `$!`), history; about 60 own programs in `/bin` plus about 70 classic Unix tools from **sbase** (grep, sed, sort, head, tail, find, xargs, cut, tr, sha256sum ...) |
| **C reference** | Turbo C-style help: the C language, every function of the standard and POSIX headers, the rozOS libraries, C++ basics, and guides to Lua, zlib and SQLite (505 pages) with syntax, explanation and a runnable example; Ctrl+F1 on a word in Code or `edit`, the `crefview` window (Copy / Try it), and `cref` in a terminal; every example is compiled and run by `make cref-check`; phase 40j: **Bangla pages** for students - the language, stdio, stdlib, string, ctype, math and time (215 pages; phase 40k: all POSIX pages too - files, processes, signals, threads, network, terminal and text, wide characters and the rest, 356 pages in all; phase 40l: every page, 505 of 505 - rozgfx, rozui, rozgame, rozOS libraries, Lua, zlib, SQLite, rozglyph and C++ -, and new pages for ui_caption, ui_assoc_get, ui_disk_name and rozos_tty_raw, so `make cref-check` passes again; explanations and example comments in Bangla, code and names stay English), the "EN/বা" language icon in crefview/Code, `B` in edit, `cref -b` in a terminal |
| **Docs** | 147 built-in help pages (`help`, `help desktop`, `help rozinstall`, `help smp`, …); phase 40m: **help in Bangla** - `help -b`, B or the [EN]/[বা] mark in the help viewer, Settings > Appearance (one language choice for help and the C reference, `~/.config/rozlang.conf`); the first 38 pages (start, desktop, Files, Settings, Notepad, Paint, Images, Code, edit, cref, the shell and the basic commands); phase 40n: 34 more - starting and installing, disks, USB, network, WiFi, Bluetooth, sound, printing, rozpkg and updates, logs (72 of 147); phase 40o: 34 more for programming - tcc, gcc, make, the C library and POSIX, threads, signals, sockets, shared memory, rozgfx, rozui, rozgame, rozhttp, rozdbg, ld-rozos, the SDK (106 of 147); phase 40p: the last 41 - the kernel, kmon, SMP, games, fonts, icons, rozAI, OCR, search and the other apps - so **all 147 pages are in Bangla**, `make help-check` keeps both languages in step; the C reference as plain `.ref` files and as one file for AI helpers in `/usr/share/doc/rozos` (Start > Development > rozOS docs) |

---

## Quick start

A Linux host is needed (Ubuntu/Debian, or WSL2 on Windows).

### 1. Install host tools
```sh
sudo apt install build-essential git python3 xorriso qemu-system-x86 ovmf \
                 e2fsprogs gdisk dosfstools mtools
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
| `make disk-grow DISK_MIB=2048` | make the disk image bigger |
| `make disk-reset` | recreate the disk image from scratch (**erases** files you made inside rozOS) |
| `make clean` | remove build output |

KVM is used automatically when `/dev/kvm` can be used (WSL2: `sudo usermod -aG kvm $USER`, then `wsl --shutdown`); `make run KVM=0` turns it off, `KVM=1` forces it. Memory is set with `QEMU_MEM=2G`.

### On a real PC
Write `rozos.iso` to a USB pen drive **as a raw image** (balenaEtcher, or Rufus in "DD image" mode), turn Secure Boot off, and boot from the stick. The first boot prepares the persistence area (this takes a while once); after that your files are kept. See `help real-hardware` and `help persistence`.

**Installing on a disk of its own** (faster, and `kinstall` works): boot the pen drive, open Start > System > **Install rozOS**, choose the disk (e.g. an external USB hard disk), type its name to confirm. Later, a new ISO can **Upgrade** that disk and keep your files. Since phase 38e an installed rozOS finds new versions by itself (`help rozupdate`). Rufus hides USB hard disks unless you tick "List USB Hard Drives" (Alt+F). See `help rozinstall`.

### Inside rozOS
```
help            index of all help pages
systest         self-test (271 checks should pass)
rozbench -q      how fast: files, syscalls, fork, memory, TCP (also: python3 tools/qemu-test.py --bench)
rozbench -j 4    the same work in 4 processes at once, and which kernel locks made them wait
files           file manager;  notepad, paint, imgview, settings
code hello.c    graphical editor (F5 runs);  edit hello.c in a terminal
tcc hello.c -o hello && ./hello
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
rozpkg install netsurf          web browser with simple JavaScript and Bengali (netsurf https://... or Start > Internet)
settings appearance             Classic / Modern dark / Modern light theme
rozpkg install gemini           AI helper (free key from aistudio.google.com)
rozinstall -l   disks;  Start > System > Install rozOS  installs on a disk
cd /usr/src/rozos && make && kinstall   rebuild the kernel inside rozOS
snake, breakout, tetris, platformer, fighter   games (Start > Games); help rozgame to write your own
luagame /usr/share/games/stars.lua    a game in Lua (help luagame)
cref printf     C reference in the terminal; crefview, or Ctrl+F1 in Code/edit
lsusb           USB devices; pen drives appear under /mnt
rozntp          set the clock from the internet
textmode        leave the desktop for the text console;  desktop  to go back
```

---

## Source tree

```
kernel/        the kernel
  arch/x86_64/   GDT, IDT, ISRs, paging, APIC, PIT, syscall entry
  mm/            physical/virtual memory, heap, shared memory
  proc/          processes, scheduler, threads, signals, ELF loader
  fs/            VFS, ext2, FAT, exFAT, NTFS, devfs, tmpfs, pipes
  drivers/       PS/2, serial, framebuffer/console, PTY, AHCI, NVMe, xHCI/USB, e1000, rtl8168
  net/           lwIP port, BSD sockets, Unix sockets
  lib/           printf, klog, random (ChaCha20), modules, hang watchdog
  syscall/       system calls (Linux x86_64 numbers where possible)
libc/          rozlibc: headers + sources + crt0
userland/      init, shell, coreutils, editor, net tools, gfx apps, games, rozwm, rozterm, libraries
sysroot/       files copied as-is to the root disk (/etc, /usr/share, apps, icons, fonts)
modules/       example kernel modules (built into /lib/modules/*.ko)
docs/help/     the built-in help pages (plain text, [[links]])
docs/cref/     the C reference pages (checked with make cref-check)
ports/         build glue for TinyCC, pdpmake, BearSSL, fonts, SDL3, FFmpeg, rozplay, rozmail, rozword, rozpdf, rozsheets, whisper, packages
tools/fsfuzz/  host test: the filesystem drivers against randomly damaged disk images (AddressSanitizer)
toolchain/     host scripts: disk image, boot menu, fetchers, cross toolchain, font converter, game art
config.mk      build settings (CROSS, KVM, QEMU flags, memory)
```

---

## Contributing

Contributions of all sizes are welcome: bug reports, help pages, drivers, ported programs.

**Good places to start**
- **Sound:** HDMI sound (the HD Audio driver plays and records through analog jacks today, mixes several programs and follows the headphone jack).
- **Kernel:** split the big kernel lock further (`help smp`); IPv6 extras (fixed IPv6 addresses by hand).
- **Install:** BIOS (non-UEFI) boot for `rozinstall` (phase 36g) and UAS for faster USB 3 disks (phase 36f) already work - test them on more PCs and report.
- **Tools:** `rozpkg pack`/`publish` to make and upload packages from inside rozOS (the debugger is done: `rozdbg` and debugging in Code, phases 38p-38r).
- **Network apps:** a fuller JavaScript DOM for the browser (NetSurf has simple JavaScript now), more for rozTube (above 720p and live streams; 720p with separate sound works since rozTube 1.1), OAuth for Outlook mail, shared folders on the LAN (rozdroplet already sends files and chats).
- **Multimedia:** Xbox (XInput) and Bluetooth gamepads, rumble (USB HID gamepads work in SDL since phase 40b); a faster OpenGL (Mesa llvmpipe needs LLVM - OpenGL 2+/3.3 with shaders already works through Mesa softpipe, phase 40a).
- **Drivers:** more Wi-Fi chips (5 GHz, PCIe cards; USB dongles with the RTL8188EU chip work), testing the 2.5G RTL8125 driver (phase 39c) on real cards and Intel 2.5G (I225/I226), NTFS compressed files (USB hubs work since phase 34a).
- **Desktop:** your own icon packs (`/usr/share/icons`, see `help icons`) - since phase 40f every built-in name has a picture in both themes; Bengali in the terminal and `edit` is done (phase 40e).
- **libc:** done for now - shared libraries (`/lib/ld-rozos.so`, phase 38s), `posix_spawn` and a working `FD_CLOEXEC` (phase 40c), per-thread signal masks (phase 40d), `socketpair` and descriptor passing (`SCM_RIGHTS`, phase 40g), memfd, file `MAP_SHARED`, epoll and eventfd (phase 40h) - the base for the Ladybird browser's processes; a real `chmod` on ext2 and tmpfs (phase 40i); file mappings are still read in whole at mmap time (no demand paging); ideas welcome.
- **Hardware testing:** boot the ISO on your PC and report what happens (`rozlog` collects the logs onto a USB stick).

**How to contribute**
1. Fork, create a branch (`git checkout -b feature/my-thing`).
2. Build with `make CROSS=`. Check that there are **no new warnings** and that `systest` still passes in both `make run` and `make run-uefi`.
3. If you add a user-visible feature, add or update a page in `docs/help/` (and a test in `userland/tests/systest.c` when possible).
4. Open a pull request that explains *what* and *why*.

**Code style**
- C99 (kernel freestanding, `-ffreestanding`), 4-space indent, braces on the same line.
- Keep the kernel self-contained: no host headers, no dynamic allocation in IRQ context.
- Keep sources buildable by the in-OS TinyCC where possible.
- Do not remove existing features; extend them.
- Source comments are mostly in Bengali (বাংলা). English comments are equally welcome.

---

## Known issues
- Fixed: the old KVM `iretq` #GP (error 0x18) during the in-OS kernel build came from AMD's `sysret` not setting the RPL of SS (fixed in phase 19k). Five in-OS kernel builds in a row under KVM on a Ryzen (4 cores) passed, so KVM is on by default again. If the fault ever comes back it is still caught and logged with every core's GDT/TSS (phase 36y), and only that program ends.
- Process priority (phase 37u) has three classes (high/normal/low, from `nice`); it is not a full weighted scheduler yet. The boot-time ext2 check after a bad shutdown only fixes free-space counts and marks used blocks; it is not a full e2fsck (it never frees anything). The crash log needs /var/log on an ext2 SATA or NVMe disk.
- Programs run on all CPU cores, and the kernel's own work runs on any core too, but under one Big Kernel Lock (one thread in the kernel at a time, except a few paths with their own locks), so programs that mostly call the kernel (file copy) are not faster with more cores (`help smp`).
- Sound plays and records through the HD Audio driver (also in rozplay, ffplay and SDL programs). Several programs can record at once and, since phase 39d, play at once (mixed in the kernel); there is no HDMI sound yet.
- `kmon` (kernel monitor) works only on the text console or serial line.
- On an ISO pen drive `kinstall` cannot add kernels (the ISO is read-only); use the disk image, or install rozOS on a disk with `rozinstall`.
- Fixed (packages ncnn 20250503-2, rozocr 1.0-2, rozsprite 1.1.1): programs that run neural networks with ncnn (OCR in `rozocr`, background removal in `rozsprite`) gave wrong results with several threads in big pictures. The cause was not in rozOS but in ncnn's own small OpenMP (simpleomp): after an inner one-thread region a thread forgot its number, so threads shared one work buffer. Now they use all CPU cores (`ROZOCR_THREADS=1` = one thread). Programs built with the older ncnn package need to be built again.

---

## Safety on real hardware
To protect your data, on a real computer every internal disk without a rozOS partition (for example your Windows SSD) is **read-only**; allow writing per disk in Settings > Disks (or add `diskwrite` to the kernel command line).

## License
rozOS is released under the [MIT License](LICENSE). Third-party components keep their own licenses (below).

## Third-party components
| Component | Use | License |
|---|---|---|
| [Limine](https://github.com/Limine-Bootloader/Limine) | bootloader | BSD-2-Clause |
| [lwIP](https://savannah.nongnu.org/projects/lwip/) | TCP/IP stack (`kernel/net/lwip`) | BSD-3-Clause |
| [TinyCC](https://repo.or.cz/tinycc.git) | C compiler (fetched) | LGPL-2.1 |
| [pdpmake](https://frippery.org/make/) | make (fetched) | public domain |
| [BearSSL](https://bearssl.org) | TLS (fetched) | MIT |
| [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) 3.6 | TLS 1.3/1.2 (fetched) | Apache-2.0 |
| [Lua](https://www.lua.org) | scripting, `luagame` (fetched) | MIT |
| [zlib](https://zlib.net) | gzip, PNG, .docx, packages (fetched) | zlib |
| [sbase](https://core.suckless.org/sbase/) | Unix tools (fetched) | MIT |
| [GCC](https://gcc.gnu.org) / [binutils](https://www.gnu.org/software/binutils/) | C/C++ compilers inside rozOS (packages) | GPL-3.0 (runtime exceptions) |
| [SQLite](https://sqlite.org) | database (package) | public domain |
| [SDL](https://libsdl.org) 3 + [sdl2-compat](https://github.com/libsdl-org/sdl2-compat) | games and media apps (package) | zlib |
| [TinyGL](https://github.com/C-Chads/tinygl) (C-Chads, from Fabrice Bellard's TinyGL) | OpenGL 1.x for SDL programs (package `tinygl`) | zlib-style |
| [Mesa](https://mesa3d.org) 25.1.7 (softpipe, OSMesa; Debian/Ubuntu's osmesa patch) | OpenGL 2+/GLSL for SDL programs (package `mesa`) | MIT |
| [NetSurf](https://www.netsurf-browser.org) and its libraries, [expat](https://libexpat.github.io), Duktape (inside NetSurf), [libwebp](https://chromium.googlesource.com/webm/libwebp) | web browser (package) | GPL-2.0 / MIT / BSD-3-Clause |
| [FFmpeg](https://ffmpeg.org) 7.1 | video/audio formats, `ffmpeg`, rozplay (packages; LGPL build) | LGPL-2.1+ |
| [cJSON](https://github.com/DaveGamble/cJSON) | JSON (package) | MIT |
| [stb_truetype / stb_image](https://github.com/nothings/stb) | fonts, images | MIT / public domain |
| [FreeType](https://freetype.org) | smooth font rendering (`./toolchain/get-freetype.sh`) | FreeType License (BSD-style) |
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

rozOS একটি শূন্য থেকে বানানো ৬৪-বিট অপারেটিং সিস্টেম। এর ভেতরেই C/C++ কম্পাইলার, এডিটর, নেটওয়ার্ক (TLS 1.3) আর প্যাকেজ ম্যানেজার আছে, তাই rozOS-এর ভেতর থেকেই rozOS-এর কোড লেখা ও বিল্ড করা যায়। Windows বা Linux-এ বসে rozOS-এর প্রোগ্রাম বানানোর জন্য একটা কম্পাইলার কিটও (SDK) আছে — বানিয়ে ইউএসবি দিয়ে rozOS-এ নিয়ে চালানো যায়। প্রোগ্রাম সব CPU কোরে চলে, গেম বানাতে এক লাইনে সব কোর ব্যবহার করা যায়। ডেস্কটপে Files, Notepad, Paint, Images, Settings, Task Manager, আর প্যাকেজ হিসেবে rozword (Word ফাইল খোলা ও সেভ), rozpdf, rozpaint, rozcomic, rozmail (ইমেইল), weather, rozplay (ভিডিও প্লেয়ার, FFmpeg), rozTube (YouTube দেখা), NetSurf (ওয়েব ব্রাউজার), SDL3 (OpenGL 1.x সহ, TinyGL) আর gemini (AI সহকারী) আছে; ইন্টারনেট ছাড়াই নিজের পিসিতে চলা AI (rozAI: Gemma 3/4 মডেলে বাংলায় চ্যাট, অর্থ দিয়ে ফাইল খোঁজা, ছবির লেখা পড়া — OCR, Face Swap), কথা বলে কম্পিউটার চালানো (Rozy, whisper), rozsheets (Excel ফাইল খোলা), Bluetooth (স্পিকার, ফোনে ফাইল, কিবোর্ড/মাউস) আর USB WiFi (WPA2, WPA3) আছে; IPv4-এর পাশাপাশি IPv6-ও চলে; Classic, Modern dark আর Modern light (Windows 11-এর মতো) থিম; বাংলা টাইপ (অভ্র, Ctrl+Space) আর যুক্তাক্ষর সব জানালায় চলে; ফায়ারওয়াল বাইরে থেকে আসা নতুন সংযোগ ডিফল্টে আটকায়। আসল পিসিতে পেন ড্রাইভ থেকে চলে (persistence), অথবা Install rozOS দিয়ে আলাদা ডিস্কে (যেমন USB হার্ড ডিস্ক) বসানো যায়, পরে Upgrade-এ ফাইল থেকে যায়। বাংলা বা ইংরেজি যে কোনো ভাষায় issue আর pull request পাঠাতে পারেন। নতুন contributor-দের স্বাগতম!
