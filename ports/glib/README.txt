GLib 2.90.3 for rozOS (rozpkg package "glib", phase 42at) - with PCRE2 10.48 and libffi 3.5.2
Licenses (in this folder): GLib LGPL-2.1-or-later (COPYING-glib.txt), PCRE2 BSD-3-Clause
(LICENCE-pcre2.md), libffi MIT (LICENSE-libffi.txt). Sources:
  https://download.gnome.org/sources/glib/2.90/glib-2.90.3.tar.xz
  https://github.com/PCRE2Project/pcre2/releases (pcre2-10.48), https://github.com/libffi/libffi/releases (v3.5.2)
unchanged except one small rozOS patch (ports/glib/rozos.patch in the rozOS source:
g_unix_fd_query_path() says "not supported"). Built with
  ./toolchain/build-qemu-deps.sh   (in the rozOS source tree)

Static libraries (no pkg-config in rozOS yet - write the flags):
  gcc t.c -o t -I/usr/include/glib-2.0 -I/usr/lib/glib-2.0/include \
      -lglib-2.0 -lpcre2-8 -pthread                       (GLib only)
  gcc t.c -o t -I/usr/include/glib-2.0 -I/usr/lib/glib-2.0/include \
      -lgio-2.0 -lgobject-2.0 -lgmodule-2.0 -lglib-2.0 -lpcre2-8 -lffi -lz -pthread   (GObject, GIO)

Programs: gio, gdbus, gsettings, gresource, glib-compile-resources, glib-compile-schemas,
pcre2grep, pcre2test. Not here: glib-mkenums, glib-genmarshal, gdbus-codegen (Python scripts).
rozOS limits: no translations (English), no file-change notification from the kernel
(GFileMonitor polls), g_unix_fd_query_path() not supported. See: help glib
