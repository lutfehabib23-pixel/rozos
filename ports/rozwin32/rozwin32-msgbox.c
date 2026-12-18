/*
  rozOS — rozwin32-msgbox: Win32 MessageBox-এর জানালা (ধাপ ৩৭ঞ)। zlib লাইসেন্স।
  rozwin32-এর MessageBoxA এটাকে আলাদা প্রক্রিয়া হিসেবে চালায় (এক প্রোগ্রামে একটাই জানালা):
      rozwin32-msgbox CAPTION TEXT TYPE
  ফেরত কোড = Windows-এর উত্তর: IDOK 1, IDCANCEL 2, IDYES 6, IDNO 7
*/
#include <rozui.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    unsigned type = argc > 3 ? (unsigned)strtoul(argv[3], NULL, 10) : 0;
    int buttons = UI_MB_OK, icon = 0, r;

    if (argc < 3) return 1;
    switch (type & 0xF) {
    case 1: buttons = UI_MB_OKCANCEL; break;        /* MB_OKCANCEL */
    case 3: buttons = UI_MB_YESNOCANCEL; break;     /* MB_YESNOCANCEL */
    case 4: buttons = UI_MB_YESNO; break;           /* MB_YESNO */
    default: buttons = UI_MB_OK; break;
    }
    switch (type & 0xF0) {
    case 0x10: icon = UI_MB_ERROR; break;
    case 0x20: icon = UI_MB_QUESTION; break;
    case 0x30: icon = UI_MB_WARN; break;
    case 0x40: icon = UI_MB_INFO; break;
    default: break;
    }
    r = ui_msgbox_window(argv[1], argv[2], buttons | icon);
    switch (r) {
    case UI_OK: return 1;
    case UI_YES: return 6;
    case UI_NO: return 7;
    default: return buttons == UI_MB_OK ? 1 : buttons == UI_MB_YESNO ? 7 : 2;   /* [X] = Cancel/No */
    }
}
