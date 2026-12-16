#pragma once
// Win32 callbacks (TIMERPROC, EnumWindows' WNDENUMPROC, thread entry points, ...) are __stdcall; a captureless C++
// lambda has the compiler's default convention, which on 32-bit Windows is __cdecl, and the two are not
// interchangeable there. A lambda handed to such an API therefore carries ST_CALLBACK after its parameter list:
//
//   SetTimer(hwnd, 0, 500, [](HWND, UINT, UINT_PTR, DWORD) ST_CALLBACK { ... });
//
// On 64-bit Windows and everywhere else there is a single convention, so the tag expands to nothing.
#if defined(_WIN32) && defined(ST_XP)
#define ST_CALLBACK __attribute__((stdcall))
#else
#define ST_CALLBACK
#endif
