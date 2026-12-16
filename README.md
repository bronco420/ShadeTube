<div align="center">

<img src="assets/logo/logo-mark.svg" width="96" alt="ShadeTube logo" />

# ShadeTube **XP**

**The Windows XP SP2 edition of ShadeTube — a native C++ music player for a 2001 operating system.**

[![Platform](https://img.shields.io/badge/platform-Windows%20XP%20SP2%20(32--bit)-DDFF47?style=flat-square&labelColor=0F0D0B)](#-only-for-windows-xp-sp2)
[![Release](https://img.shields.io/github/v/release/bronco420/ShadeTube?style=flat-square&color=DDFF47&labelColor=0F0D0B)](https://github.com/bronco420/ShadeTube/releases/latest)
[![Fork of](https://img.shields.io/badge/fork%20of-shadesofdeath%2FShadeTube-DDFF47?style=flat-square&labelColor=0F0D0B)](https://github.com/shadesofdeath/ShadeTube)
[![License](https://img.shields.io/badge/license-BSD--4--Clause-DDFF47?style=flat-square&labelColor=0F0D0B)](LICENSE)

[**Download**](https://github.com/bronco420/ShadeTube/releases/latest) ·
[Only for Windows XP SP2](#-only-for-windows-xp-sp2) ·
[Screenshots](#-screenshots) ·
[What works](#-what-works-on-xp) ·
[How the port works](docs/WINDOWS_XP.md) ·
[Known limitations](#-known-limitations) ·
[License & credits](#-license--credits)

</div>

---

> [!WARNING]
> **Only for Windows XP SP2 (32-bit).**
> This is a dedicated **Windows XP SP2 32-bit** port. The release binary only runs on 32-bit Windows XP
> (SP2, and SP3 should work). It is **not** a build for Windows 10/11, Linux, macOS or Android — for those systems
> use the original [shadesofdeath/ShadeTube](https://github.com/shadesofdeath/ShadeTube) instead.

## 📌 Only for Windows XP SP2

This repository is an **unofficial fork of [shadesofdeath/ShadeTube](https://github.com/shadesofdeath/ShadeTube)**
(upstream v0.18.0, commit `7d83ced`). Everything in this fork exists for one purpose: making ShadeTube run natively
on **Windows XP SP2 32-bit** — no browser, no Electron, no modern Windows APIs.

| | Requirement |
|---|---|
| **Operating system** | Windows XP **SP2** (32-bit) — SP3 should also work |
| **Architecture** | 32-bit x86 (Pentium 4 instruction set, no SSE3/AVX) |
| **CPU** | Single-core is enough (tested on 1.6 GHz) |
| **RAM** | 768 MB tested; the app uses about **35 MB** while playing |
| **Audio** | DirectSound (WinMM fallback) — any XP sound driver |
| **Internet** | Required for YouTube playback and catalogs |
| **Installer** | Not needed: one self-contained static `ShadeTube.exe` (~127 MB) |

The original project targets Windows 10/11, Linux, macOS and Android with Direct2D/DirectWrite, WASAPI, WinHTTP,
WebView2 and BCrypt. None of that exists on XP, so this fork replaces those layers with XP-compatible ones — see
[docs/WINDOWS_XP.md](docs/WINDOWS_XP.md) for the full technical breakdown.

## 📸 Screenshots

Real screenshots of the app running on Windows XP (960 × 680, dark theme):

| Home | Search |
|---|---|
| ![Home](docs/screenshots/home.png) | ![Search](docs/screenshots/search.png) |

| Now Playing & lyrics | Settings |
|---|---|
| ![Now Playing](docs/screenshots/now-playing.png) | ![Settings](docs/screenshots/settings.png) |

| Listen together (Jam) |
|---|
| ![Listen together](docs/screenshots/listen-together.png) |

## ⬇ Download

Grab the XP executable from the **[latest release](https://github.com/bronco420/ShadeTube/releases/latest)**:

- **`ShadeTube.exe`** — 32-bit Windows XP build (statically linked: cairo, HarfBuzz, FreeType, libcurl, OpenSSL,
  FFmpeg, zlib and the UI assets are all inside the exe).
- **`LICENSE`**, **`NOTICE`** — upstream license and attribution.

### Running it on XP

1. Copy `ShadeTube.exe` to any folder (for example `C:\ShadeTube\`) and double-click it.
2. On the first launch choose **YouTube Music** or **MusicBrainz** as the catalog (MusicBrainz is an open-data catalog;
   audio always streams from YouTube). You can change it later from the title-bar catalog menu or Settings.
3. That's it. Settings, cache, logs and library live in
   `C:\Documents and Settings\<user>\Impostazioni locali\Dati applicazioni\ShadeTube\`
   (the localized "Local Settings\Application Data" folder).

No Spotify account is needed or supported: upstream 0.18 removed Spotify sign-in and this fork keeps that. You can
still **import your Spotify library** from Spotify's `my_spotify_data.zip` data export, and **paste Spotify links**
(tracks, albums, playlists) — see below.

## ✨ What works on XP

Verified on real Windows XP SP2 hardware (1.6 GHz single core, 768 MB RAM, DirectSound):

- **Catalogs**: YouTube Music and MusicBrainz (open data), no account needed.
- **Playback**: YouTube streams (Opus/AAC) decoded with FFmpeg, output through DirectSound 48 kHz, gapless/crossfade/
  equalizer/normalization/crossfeed from upstream, audio cache on disk.
- **Interface**: the full upstream UI drawn with software cairo + HarfBuzz/FreeType, dark/light theme, search, artist/
  album/playlist pages, library, queue, Now Playing with synced word-by-word lyrics, mini player.
- **Spotify**
  - **Link pasting**: `open.spotify.com` and `spotify:` links for **tracks, albums and playlists** are read from
    Spotify's public embed page (no login, no token) and matched to the active catalog; songs play from YouTube and
    playlists can be imported into your local library.
  - **Library import**: Spotify's data export (`my_spotify_data.zip`: liked songs, playlists, albums, artists) is
    supported through the XP file dialog and matched in the active catalog.
- **Listen together (Jam)**: MQTT-over-WebSocket sessions over WSS (libcurl + OpenSSL + bundled CA bundle).
- **Windows XP integration**: tray icon with menu and balloon notifications, drag & drop from Explorer, single
  instance, `shadetube://` URL protocol registration, system tray restore.
- **Other features ported from upstream**: local files, radio, podcasts, audiobooks, downloads, stats, playlists,
  BPM/key analysis, SponsorBlock, scrobbling, Cast/remote (where the network stack allows it).
- **Audio tuned for single-core XP**: 250 ms output ring buffer, realtime DirectSound device thread, raised audio
  engine priority, and UI repaint pacing so the interface never starves the music (~39 % of one core while playing,
  ~0 % when paused).

## 🔧 How the port works

In short (details and the full table are in [docs/WINDOWS_XP.md](docs/WINDOWS_XP.md)):

| Upstream | Windows XP fork |
|---|---|
| Direct2D + DirectWrite + WIC | cairo software surface + HarfBuzz + FreeType, GDI blit |
| WASAPI | miniaudio DirectSound (WinMM fallback) |
| WinHTTP (incl. Jam WebSocket) | libcurl 8.11.1 + OpenSSL 3.4 + embedded CA bundle |
| BCrypt | OpenSSL EVP/RAND |
| WebView2 login | informative window + "paste cookies" path (YouTube Music) |
| TaskDialog / modern dialogs | XP MessageBox and XP file dialog |
| RCDATA assets + PNG `.ico` | assets embedded with `.incbin`; classic BMP-frame icon frames |
| Vista+ Win32 APIs | hand-written shims (`src/core/XpCompat.h`, `src/core/xp_shims*.c`) |

Requires `_WIN32_WINNT=0x0501`, `WINVER=0x0501`, an i686 LLVM-MinGW (msvcrt) toolchain and an XP sysroot with static
cairo, HarfBuzz, FreeType, libcurl, OpenSSL, zlib, FFmpeg and lunasvg (`-DST_XP=ON -DST_XP_SYSROOT=<prefix>`).

## ⚠️ Known limitations

- **Audio always comes from YouTube** — there is no Spotify audio streaming or Spotify sign-in (upstream 0.18 has
  none either, and XP has no usable DRM stack).
- Spotify **artist, profile and podcast links** still show "cannot be opened"; track/album/playlist links work.
- Spotify's public embed data has no ISRC, so imported songs are matched by title and artist.
- The Spotify library import from `my_spotify_data.zip` is present but has not been exercised on XP with a real
  export yet.
- Song notifications use the classic XP tray balloon (no cover art, no previous/next buttons).
- Windows 10/11-only features are no-ops on XP: Mica/acrylic backdrop, jump lists, taskbar thumbnails, SMTC media
  controls, AppUserModelID.
- The standalone installer (`st_install`) has not been tested on XP; running the portable exe works.
- Performance is bounded by single-core XP hardware: the UI intentionally redraws slower while music plays.
- Building from source requires a prebuilt XP sysroot (the exact library set above); it is not bundled in this
  repository.

## 🧾 License & credits

This is a **fork of [shadesofdeath/ShadeTube](https://github.com/shadesofdeath/ShadeTube)** (v0.18.0, commit
`7d83ced`). The original project, its name and its code are by **shadesofdeath**.

- License: **BSD 4-Clause** — see [LICENSE](LICENSE) and [NOTICE](NOTICE).
- Acknowledgement required by the license: *This product includes software developed by shadesofdeath.*
- The upstream README (v0.18.0) is preserved at [docs/README_UPSTREAM.md](docs/README_UPSTREAM.md); the original
  project lives at <https://github.com/shadesofdeath/ShadeTube>.
- Windows XP port and fork changes are distributed under the same BSD 4-Clause License.

ShadeTube is an independent project and is not affiliated with, endorsed by or sponsored by Spotify, YouTube,
Google or Microsoft.
