QEMU 11.2.0 for rozOS (rozpkg package "qemu", phase 42aw; window since 42az) - a PC emulator inside rozOS
License: GPL-2.0-only (COPYING.txt; some parts GPL-2.0-or-later, LGPL, BSD, MIT - LICENSE.txt).
Source: https://download.qemu.org/qemu-11.2.0.tar.xz, unchanged except one small rozOS patch
(ports/qemu/rozos.patch in the rozOS source: configure knows the host OS "rozos"). Built with
  ./toolchain/build-qemu.sh   (in the rozOS source tree; needs ./toolchain/build-qemu-deps.sh first)

  qemu-system-x86_64 -nographic -cdrom myos.iso          your own OS (help osdev), output on the serial port
  qemu-system-x86_64 -nographic -drive file=disk.img,format=raw
  qemu-img create -f qcow2 disk.qcow2 1G                  disk images
  qemu-system-x86_64 -cdrom myos.iso -serial stdio      a window with the guest's screen (42az)
Quit with Ctrl+A then X (in a window: Alt+F4). Firmware (SeaBIOS, VGA and network ROMs) is in /usr/share/qemu.

This build: x86_64 guests only, TCG (the CPU in software; rozOS has no KVM), a window through
SDL2 (rozOS's sdl3 package, linked in) or -nographic (the guest's serial port is this terminal),
no network yet. See: help qemu
