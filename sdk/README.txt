rozOS SDK @VER@ - build rozOS programs on Windows or Linux
==========================================================

This folder is a complete compiler kit: GCC @GCC@ (C and C++) and GNU binutils
that make programs for rozOS, plus everything rozOS programs link with:

  sysroot/usr/include, sysroot/usr/lib
      rozlibc (C library, POSIX, pthreads), libm
      librozgfx (windows, drawing, pictures, fonts), librozui (buttons, lists ...),
      librozhttp (HTTPS), librozai (local AI), librozgame, librozcref, librozlock,
      zlib, Lua, BearSSL
      SDL3 and SDL2 (sdl2-compat) - libSDL3.a, libSDL2.a
      TinyGL - OpenGL 1.x for SDL programs (libGL.a, GL/gl.h, GL/glu.h)

The folder can live anywhere (no installer, no admin rights). Nothing here
runs rozOS code on your PC - it only BUILDS the programs. Run them on rozOS.

1. Get started
--------------
  Linux / WSL:   tar xf rozos-sdk-@VER@-linux-x86_64.tar.xz
                 source rozos-sdk-@VER@-linux-x86_64/rozos-env.sh
  Windows:       unzip rozos-sdk-@VER@-windows-x86_64.zip (e.g. to C:\rozos-sdk)
                 double-click rozos-env.bat - a Command Prompt opens with the
                 compiler on PATH (PowerShell: add the bin folder to PATH).

  x86_64-rozos-gcc --version

2. Build
--------
  C:         x86_64-rozos-gcc hello.c -o hello
  C++:       x86_64-rozos-g++ hello.cpp -o hello_cpp
  window:    x86_64-rozos-gcc window.c -lrozgfx -lm -o window
  SDL3:      x86_64-rozos-gcc game.c -lSDL3 -lrozgfx -lm -o game
  SDL2:      x86_64-rozos-gcc old.c -I<kit>/sysroot/usr/include/SDL2 -lSDL2 -lrozgfx -lm -o old
             (or with the sysroot set:  `x86_64-rozos-pkg-config --cflags sdl2`)
  OpenGL:    x86_64-rozos-gcc glgears.c -lSDL3 -lGL -lrozgfx -lm -o glgears
  threads:   add -pthread

  The examples folder has hello.c, hello.cpp, window.c, glgears.c and a
  Makefile (make, or mingw32-make on Windows).
  CMake:     cmake -DCMAKE_TOOLCHAIN_FILE=<kit>/cmake/rozos-toolchain.cmake -B build
  pkg-config (Linux): x86_64-rozos-pkg-config --cflags --libs sdl3 gl

  Programs are static ELF files (everything inside one file), the same kind
  rozOS's own gcc makes. The file name needs no extension.

3. Take the program to rozOS
----------------------------
  1. Copy the program onto a USB stick (FAT32 or exFAT).
  2. Plug the stick into the rozOS PC - it shows up as /mnt/usb
     (Files: "Disks /mnt" on the left).
  3. In a rozOS terminal:
        cp /mnt/usb/hello ~/hello
        chmod +x ~/hello
        ~/hello
     (Programs can also run straight from the stick: /mnt/usb/hello)
  4. umount /mnt/usb before pulling the stick out.
  rozOS's own help: help sdk

4. Good to know
---------------
  - rozOS has no shared libraries (.so/.dll) - link everything statically
    (the compiler does it by itself).
  - Use the kit's headers, not your PC's: no <windows.h>, no X11. For
    windows and graphics use librozgfx or SDL.
  - OpenGL is TinyGL: OpenGL 1.x only, no shaders (help opengl on rozOS).
  - The kit matches rozOS @VER@. With a newer rozOS, get the newer kit
    (old programs keep working).

Licences: GCC and binutils GPLv3 with the GCC Runtime Library Exception for
what ends up in your program (licenses/), SDL zlib, TinyGL zlib-style,
rozOS's libraries: see rozOS's README.
