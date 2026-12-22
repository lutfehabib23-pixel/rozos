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
      rozwin32 - windows.h: files, folders, time, threads, MessageBox ...
                 (librozwin32.a - the same win32 code runs on rozOS)

The Windows kit also has a compiler FOR Windows (windows\w64devkit: MinGW-w64
GCC 15.2) and SDL3 for Windows (windows\SDL3), so one command makes both:

  rozos-build game.c        ->  game.exe (try it on Windows now)
                                game     (the same program for rozOS)

The folder can live anywhere (no installer, no admin rights). The rozOS
program itself runs only on rozOS - test the .exe on Windows, then take the
rozOS file to rozOS.

1. Get started
--------------
  Linux / WSL:   tar xf rozos-sdk-@VER@-linux-x86_64.tar.xz
                 source rozos-sdk-@VER@-linux-x86_64/rozos-env.sh
  Windows:       unzip rozos-sdk-@VER@-windows-x86_64.zip (e.g. to C:\rozos-sdk)
                 double-click rozos-env.bat - a Command Prompt opens with the
                 compiler on PATH (PowerShell: add the bin folder to PATH).

  x86_64-rozos-gcc --version

2. Build both: rozos-build (Windows kit)
---------------------------------------
  rozos-build game.c                 game.exe + game (libraries chosen from the #includes)
  rozos-build -o mygame a.c b.c -O2  your own name; extra flags go to both compilers
  rozos-build game.c --run           build, then start game.exe
  rozos-build game.c --gui           Windows: no black console window
  rozos-build game.c --rozos-only    only the rozOS program (--win-only: only the .exe)
  SDL3.dll is copied next to the .exe (give both to other Windows users).

  Write the program with: standard C/C++, SDL3 (window, keys, mouse, sound),
  OpenGL 1.x (glBegin/glEnd, glOrtho, textures - no shaders), and windows.h
  for files, folders, time, threads and MessageBox. rozos-build warns about
  OpenGL functions rozOS does not have.
  Only on rozOS: librozgfx/librozui (the .exe is skipped for those).
  Only on Windows: put such code inside #ifdef _WIN32 ... #endif
  (on rozOS _WIN32 is not defined; ROZOS_WIN32 is).
  Examples: wingame.c (SDL3 + OpenGL + win32), wintool.c (files), w32test.c.

  On Linux/WSL rozos-build makes the rozOS program only.

3. Write code in VS Code
------------------------
  Install VS Code (code.visualstudio.com) and its "C/C++" extension (Microsoft).
  New project (in the rozos-env.bat window, in the folder where you keep projects):
     rozos-new mygame              mygame\mygame.c - an SDL3 + OpenGL start
     rozos-new mytool --console    a console tool (windows.h: files, folders, time)
     rozos-new mygame --cpp        C++
  It makes the folder with .vscode settings and opens it in VS Code.
  Then:  Ctrl+Shift+B  = build mygame.exe + mygame (rozOS) and start the .exe.
  Every .c/.cpp in the project folder is part of the program. Errors are
  underlined; click one in the Problems list to jump to the line.
  Terminal > Run Task... : "build only", "rozOS program only".
  IntelliSense (the box at the bottom right): "rozOS" underlines what rozOS
  does not have - keep it on; "Windows" shows Windows' own headers.
  The examples folder is ready too: File > Open Folder > <kit>\examples, open
  a file (e.g. wingame.c), Ctrl+Shift+B builds and runs that file.
  On Linux/WSL the same works (rozOS program only, no .exe).
  Without VS Code: any editor + rozos-build in the rozos-env.bat window.

4. Build by hand
----------------
  C:         x86_64-rozos-gcc hello.c -o hello
  C++:       x86_64-rozos-g++ hello.cpp -o hello_cpp
  window:    x86_64-rozos-gcc window.c -lrozgfx -lm -o window
  SDL3:      x86_64-rozos-gcc game.c -lSDL3 -lrozgfx -lm -o game
  SDL2:      x86_64-rozos-gcc old.c -I<kit>/sysroot/usr/include/SDL2 -lSDL2 -lrozgfx -lm -o old
             (or with the sysroot set:  `x86_64-rozos-pkg-config --cflags sdl2`)
  OpenGL:    x86_64-rozos-gcc glgears.c -lSDL3 -lGL -lrozgfx -lm -o glgears
  win32:     x86_64-rozos-gcc tool.c -lrozwin32 -o tool
  threads:   add -pthread
  Windows .exe by hand (Windows kit): windows\w64devkit\bin\gcc.exe game.c
             -Iwindows\SDL3\include -Lwindows\SDL3\lib -lSDL3 -lopengl32 -o game.exe

  The examples folder has hello.c, hello.cpp, window.c, glgears.c and a
  Makefile (make, or mingw32-make on Windows).
  CMake:     cmake -DCMAKE_TOOLCHAIN_FILE=<kit>/cmake/rozos-toolchain.cmake -B build
  pkg-config (Linux): x86_64-rozos-pkg-config --cflags --libs sdl3 gl

  Programs are static ELF files (everything inside one file), the same kind
  rozOS's own gcc makes. The file name needs no extension.

5. Take the program to rozOS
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

6. Good to know
---------------
  - Programs are static by default (the compiler does it by itself).
    Since rozOS 0.38.17 shared libraries (.so) work too (help ld-rozos):
      x86_64-rozos-gcc -specs=<kit>/sysroot/usr/lib/rozos-dynamic.specs -shared -fPIC lib.c -o libfoo.so
      x86_64-rozos-gcc -specs=<kit>/sysroot/usr/lib/rozos-dynamic.specs main.c -L. -lfoo -o main
    (a kit built from 0.38.17 on also knows -dynamic and -shared by itself).
    Put libfoo.so next to the program and link with -Wl,-rpath,'$ORIGIN',
    or into /usr/lib on rozOS.
  - For rozOS, windows.h is rozwin32: files, folders, time, threads,
    MessageBox - no CreateWindowEx/GDI (use SDL3 + OpenGL for windows and
    drawing). WCHAR is 4 bytes on rozOS. rozOS help: help win32
  - OpenGL is TinyGL: OpenGL 1.x only, no shaders (help opengl on rozOS).
  - The kit matches rozOS @VER@. With a newer rozOS, get the newer kit
    (old programs keep working).

Licences: GCC and binutils GPLv3 with the GCC Runtime Library Exception for
what ends up in your program (licenses/), SDL zlib, TinyGL zlib-style,
rozwin32 and rozOS's libraries: see rozOS's README. Where the sources are:
licenses/SOURCES.txt (Windows kit).
