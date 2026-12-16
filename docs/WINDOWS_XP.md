# Windows XP SP2 (32-bit) port

This fork adds a Windows XP SP2 (32-bit) target to [ShadeTube](https://github.com/shadesofdeath/ShadeTube)
(v0.18.0). The feature set is the upstream one wherever Windows XP allows it; the audio always comes from YouTube
(as in upstream 0.18: there is no Spotify sign-in or Spotify audio streaming).

## How it works

The target is built with the `ST_XP` CMake option and `_WIN32_WINNT=0x0501` / `WINVER=0x0501` (i686, Pentium 4
instruction set, no SSE3/AVX, static runtime). Windows Vista+ dependencies are swapped for XP-compatible ones:

| Upstream (Vista+ / Windows 10+) | Windows XP port |
|---|---|
| Direct2D + DirectWrite + WIC | cairo software image surface + HarfBuzz + FreeType (`gfx/Device_xp.cpp`, `gfx/Text_hb.cpp`, `gfx/Canvas_cairo.cpp`, `gfx/ImageDecode_xp.cpp`), blitted with GDI |
| WASAPI | miniaudio DirectSound (WinMM fallback) (`audio/MiniaudioOutput.cpp`), 250 ms ring buffer, realtime device thread; audio engine thread raised to `THREAD_PRIORITY_HIGHEST` |
| WinHTTP (including the Jam MQTT WebSocket) | libcurl 8.11.1 + OpenSSL 3.4; MQTT-over-WebSocket in `JamMqtt.cpp`; embedded Mozilla CA bundle (`CaBundle_xp.cpp`) |
| BCrypt (SHA-256, AES-GCM, ECDH, RNG) | OpenSSL EVP/RAND |
| WebView2 login | informative XP login window; YouTube Music cookies can still be pasted (`YtmHistory`) |
| TaskDialog / modern dialogs | MessageBox / XP file dialog (`ui/FileDialog_xp.cpp`) |
| Assets in RCDATA + PNG `.ico` | assets embedded with `.incbin` (`cmake/Assets.cmake`); classic 32-bpp BMP icon frames (`assets/app_xp.ico`) |
| Vista+ APIs (`Dwm*`, `GetDpiForWindow`, `GetSystemMetricsForDpi`, `RegDeleteTreeW`, `NotifyIpInterfaceChange`, `Nt*`, ...) | hand-written shims in `src/core/XpCompat.h` and `src/core/xp_shims*.c`, plus polling `NetworkWatch` and `CallbackConv.h` |
| Spotify sign-in (removed upstream in 0.18) | Not restored; Spotify library import from the data export is kept, and Spotify track/album/playlist links are resolved anonymously from `open.spotify.com/embed/...` (`ServiceImport.cpp`, `LinkOpener.cpp`, `PlaylistTransfer.cpp`) and played through the active catalog (YouTube) |

The XP path also throttles whole-window software repaints while playing (player bar/Now Playing/mini player/visualizer)
and paces continuous animations to ~30 fps so a single-core XP machine keeps the audio thread fed.

## Verified on real hardware (HPPC: 1.6 GHz single core, 768 MB RAM, Windows XP SP2)

- startup, Home/Search/Artist/Settings/Now Playing/Jam views, text wrapping and icons
- real mouse and keyboard input (clicks, typing in search, play/pause, maximise, close)
- playback: YouTube match, opus/AAC stream, FFmpeg decode, DirectSound 48 kHz output, audio cache, lyrics
- Jam ("Listen together"): host session connected to `broker.emqx.io` over MQTT-over-WSS
- tray icon, drag & drop registration, `shadetube:` URL protocol registration
- Spotify links: track plays through the catalog match, album opens, playlist (50/50 songs) imports as a local playlist
- audio tuning: ~39 % of one core during playback, no ring-buffer underruns logged

## Known limitations

- Audio streaming from Spotify itself is not supported (upstream 0.18 has no Spotify sign-in; XP has no usable DRM
  stack and the official Spotify client does not run there). Spotify **links** for tracks, albums and playlists work;
  artist, profile and podcast links still show "cannot be opened".
- Spotify's public embed data has no ISRC: songs match by title and artist (no ISRC-exact matches).
- Spotify library import from `my_spotify_data.zip` is present but was not exercised with a real export on XP.
- Song notifications use the tray balloon (no cover or prev/next buttons); the installer (`st_install`) has not been
  exercised on XP; Windows 11-only features (Mica, jump lists, taskbar thumbnails, SMTC) are no-ops.
- The build needs a 32-bit Windows XP sysroot with cairo, HarfBuzz, FreeType, libcurl, OpenSSL, zlib, FFmpeg and
  lunasvg (built with the same static-build defines used in `CMakeLists.txt` and `src/*/CMakeLists.txt`) and an
  i686 LLVM-MinGW (msvcrt) toolchain; that sysroot is not included in this repository.

## License and attribution

This fork is distributed under the upstream BSD 4-Clause License; see `LICENSE` and `NOTICE`. This product includes
software developed by shadesofdeath.
