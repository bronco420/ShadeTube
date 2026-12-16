#pragma once
// Which graphics backend the gfx headers describe (the .cpp files that are compiled are chosen by CMake).
//
//   ST_GFX_D2D    Windows: Direct2D / DirectWrite / WIC / D3D11 swap chains (Canvas_d2d, Text_dwrite, ...).
//   ST_GFX_CAIRO  cairo on image surfaces in process memory: Linux, and Windows XP (ST_XP), where none of D2D,
//                 DirectWrite, WIC or D3D11 exist. The text engine differs: Pango on Linux, HarfBuzz + FreeType
//                 (Text_hb.cpp) on XP, since Pango and fontconfig are not available there.
//   ST_GFX_SKIA   Android (Canvas_skia over the window's GPU frames, bitmaps/text/icons as on Linux).
#if defined(ST_SKIA)
#define ST_GFX_SKIA 1
#elif defined(_WIN32) && !defined(ST_XP)
#define ST_GFX_D2D 1
#else
#define ST_GFX_CAIRO 1
#endif

#ifdef ST_GFX_CAIRO
#ifdef _WIN32
#define ST_TEXT_HB 1   // our own HarfBuzz + FreeType layout engine
#else
#define ST_TEXT_PANGO 1
#endif
#endif
