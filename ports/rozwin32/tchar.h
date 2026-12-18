/*
  rozOS — tchar.h (rozwin32, ধাপ ৩৭ঞ)। zlib লাইসেন্স।
  _T("..."), _TCHAR আর কয়েকটা সাধারণ _tcs…/_t… নাম — UNICODE/_UNICODE অনুযায়ী char বা wchar_t।
*/
#ifndef ROZOS_TCHAR_H
#define ROZOS_TCHAR_H
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#if defined(_UNICODE) || defined(UNICODE)
typedef wchar_t _TCHAR;
#define _T(x) L##x
#define _tcslen wcslen
#define _tcscpy wcscpy
#define _tcsncpy wcsncpy
#define _tcscat wcscat
#define _tcscmp wcscmp
#define _tcsncmp wcsncmp
#define _tcschr wcschr
#define _tcsrchr wcsrchr
#define _tcsstr wcsstr
#define _tprintf wprintf
#define _ftprintf fwprintf
#define _stprintf swprintf
#define _tmain wmain
#else
typedef char _TCHAR;
#define _T(x) x
#define _tcslen strlen
#define _tcscpy strcpy
#define _tcsncpy strncpy
#define _tcscat strcat
#define _tcscmp strcmp
#define _tcsncmp strncmp
#define _tcschr strchr
#define _tcsrchr strrchr
#define _tcsstr strstr
#define _tprintf printf
#define _ftprintf fprintf
#define _stprintf sprintf
#define _tmain main
#endif
#define _TEXT(x) _T(x)

#endif /* ROZOS_TCHAR_H */
