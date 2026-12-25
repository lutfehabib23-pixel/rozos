rozOS icons (phase 14b)

Put a picture here and the desktop uses it instead of the drawn symbol.
Formats: .png (with transparency), .bmp, .jpg, .gif, .tga, .ppm - any size,
it is scaled (32x32 on the desktop, 16x16 in menus, lists and toolbars;
phase 40f: 96x96 / 64x64 in Files' Large / Medium icons - 256x256 is best).
Pictures not in your pack are drawn by toolchain/mk-icons.py (help icons).
After adding a file, restart the program (or the desktop) to see it.

Desktop:      terminal  files  code  calculator  paint  images  help
Files:        folder  file  c-file  image-file  program  locked-folder
Kinds (28f-3): text-file  pdf-file  doc-file  sheet-file  archive-file  app-file
              script-file  web-file  audio-file  video-file  font-file
              (no picture = "file" is used)
Toolbars:     back  up  home  new-folder  rename  delete  copy  paste  terminal
              new  open  save  compile  run  find
Start menu:   the name in the "icon:" line of a .app file
              (/usr/share/apps/*.app), e.g.  icon: code

Example:  cp /home/me/folder.png /usr/share/icons/folder.png
In your own program:  ui_draw_icon(s, x, y, 32, "myicon", 'p');   (help rozui)
Names: small letters, digits, - _ . only (no spaces, no "(1)").
Full list and how to install a whole pack: help icons
