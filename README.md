<p align="center">
  <img src="assets/logo/vitanuvio-icon-1024.png" width="128" alt="VitaNuvio logo">
</p>

<h1 align="center">VitaNuvio</h1>

<p align="center">
  A native streaming app for the PlayStation Vita, built around Stremio-compatible add-ons,<br>
  with Nuvio account sync and a modern, touch-friendly interface.
</p>

<p align="center">
  <a href="../../releases/latest"><b>Download the latest VPK</b></a> ·
  <a href="#install">Install</a> ·
  <a href="#features">Features</a> ·
  <a href="#building">Build</a> ·
  <a href="#support-the-project">Support</a>
</p>

<p align="center">
  <img src="docs/screenshots/01_home.png" width="720" alt="VitaNuvio home screen">
</p>

> **Unofficial project.** VitaNuvio is a fan-made homebrew app. It is not affiliated with or
> endorsed by Nuvio, Stremio or Sony. It does not host, provide or link to any content: everything
> you watch comes from the add-ons you choose to install.

## Features

- **Runs natively on the Vita:** written in C, with hardware video decoding (SceAvPlayer)
  and no web views.
- **Stremio add-ons:** install any add-on by its `manifest.json` or `stremio://` link. Catalogs,
  details, streams and subtitles all come from your add-ons. Cinemeta is installed by default.
- **Nuvio account sync:** sign in by scanning a QR code with your phone, just like Nuvio on TV
  (or with email and password), to sync watch progress, your Library,
  watched history, collections and add-ons with Nuvio on your other devices. Profiles are supported.
- **Home:** the focused title's artwork fills the screen behind its synopsis, with rows for your
  collections, Continue Watching, Library and every catalog, in the order you choose.
  - **Type tabs:** All, Movies and Series (plus any other type your add-ons have) filter every row,
    including Continue Watching and Library. Press △ to switch from anywhere on Home.
  - **Five layouts** to choose from in Settings › Home screen › Layout:
    - **Cinema:** the art and synopsis above rows of posters.
    - **Showcase:** full-screen artwork with one row along the bottom.
    - **Wide:** landscape backdrop cards, like a TV streaming app.
    - **Compact:** small posters and a slim title bar, so more rows fit on screen.
    - **Poster wall:** pick a row, then browse all of it as a poster grid.
- **Discover:** under Search, browse any catalog by type, catalog and genre in an endless poster
  grid, just like the Nuvio app. Or search every add-on at once.
- **Collections:** Nuvio collections appear as rows of folders on Home. Create, rename, pin and
  delete collections and folders, and pick which catalogs each folder mixes, right on the Vita.
- **Details:** synopsis, facts and cast, Play or Resume, a season picker and an episode shelf with
  progress and watched marks.
- **Smart stream picker:** streams are grouped by add-on, and every stream gets a badge:
  <img src="https://img.shields.io/badge/-Plays-2ea043?style=flat-square" alt="Plays">
  <img src="https://img.shields.io/badge/-May%20not%20play-d29922?style=flat-square" alt="May not play">
  <img src="https://img.shields.io/badge/-Won't%20play-cf222e?style=flat-square" alt="Won't play">.
  The ones most likely to play on the Vita are listed first.
- **Player:**
  - Seek bar, skip buttons and double-tap seeking, with the skip interval of your choice.
  - **Right stick:** up / down for volume, left / right for screen brightness (restored when you
    leave the player).
  - Audio boost up to 300% for the Vita's small speakers.
  - Subtitles from subtitle add-ons, with your language and size remembered.
  - Audio track selection for videos with more than one audio track.
  - Source switching that keeps your place, and an episode picker.
  - Picture size: Fit, Fill, Stretch, 16:9 or 4:3.
- **Next episode:** an "Up next" card near the end, then auto-play of the next episode from the
  same add-on (can be turned off).
- **Library:** everything you've saved, synced with your Nuvio library, in tabs by type (All,
  Movies, Series) with sorting and a watched filter, like the Nuvio app.
- **Settings:** account, add-ons, collections, Home rows, player defaults, appearance (theme,
  accent colour, clock) and an About page with the version and download count.
- **Stream quality:** limit streams to 480p or 360p for smooth playback on slow Wi-Fi.
- **In-app updates:** VitaNuvio checks GitHub at start-up (or when you ask) and offers new versions
  in a pop-up. It downloads and checks the new VPK, then opens VitaShell so you can install it
  with one press.
- **Support page:** donate with PayPal by scanning a QR code with your phone, or open
  paypal.me/IsraelSQlr in the browser.
- **Full touch and button support:** every action works with either, and tapping a button hint
  presses that button. The battery percentage is always in the top bar.

## Screenshots

| | |
|---|---|
| ![Home rows](docs/screenshots/02_home_rows.png) | ![Collection folder](docs/screenshots/04_collection_folder.png) |
| ![Discover](docs/screenshots/08_discover.png) | ![Genre picker](docs/screenshots/09_discover_genre.png) |
| ![Details](docs/screenshots/03_details_movie.png) | ![Series](docs/screenshots/05_details_series.png) |
| ![Episodes](docs/screenshots/06_details_episodes.png) | ![Streams grouped by add-on](docs/screenshots/07_streams.png) |
| ![Player](docs/screenshots/24_player.png) | ![Volume on the right stick](docs/screenshots/25_player_volume.png) |
| ![Search](docs/screenshots/12_search_results.png) | ![Library](docs/screenshots/13_library.png) |
| ![Settings](docs/screenshots/14_settings.png) | ![Collections](docs/screenshots/17_settings_collections.png) |
| ![Folder editor](docs/screenshots/19_settings_folder.png) | ![Home screen rows](docs/screenshots/20_settings_home.png) |
| ![Player settings](docs/screenshots/21_settings_player.png) | ![About](docs/screenshots/23_settings_about.png) |
| ![Updates](docs/screenshots/27_settings_updates.png) | ![Support with PayPal](docs/screenshots/28_settings_support.png) |
| ![Streams limited to 480p](docs/screenshots/29_streams_480p.png) | ![Sign in with a QR code](docs/screenshots/30_sign_in_qr.png) |
| ![Update pop-up](docs/screenshots/32_update_popup.png) | ![Sign out](docs/screenshots/31_sign_out.png) |
| ![Home filtered to Series](docs/screenshots/33_home_series.png) | ![Choosing a Home layout](docs/screenshots/34_settings_layout.png) |
| ![Showcase layout](docs/screenshots/35_layout_showcase.png) | ![Wide layout](docs/screenshots/36_layout_wide.png) |
| ![Compact layout](docs/screenshots/37_layout_compact.png) | ![Poster wall layout](docs/screenshots/38_layout_wall.png) |

<sub>Screenshots are rendered by the app itself at the Vita's 960 × 544 resolution. The stream
add-ons shown are local test fixtures.</sub>

## Install

You need a PS Vita or PS TV running homebrew-enabled firmware (HENkaku / Ensō) with
[VitaShell](https://github.com/TheOfficialFloW/VitaShell).

1. Download `VitaNuvio.vpk` from [Releases](../../releases/latest).
2. Copy it to your memory card (for example over USB or FTP in VitaShell).
3. In VitaShell, select the VPK and press ✕ to install. If asked, allow unsafe homebrew in
   HENkaku settings.
4. Launch **VitaNuvio** from the LiveArea.

**Updating:** open Settings › Updates, download the new version and choose Install update, or
install the new VPK over the old one yourself. Your add-ons, sign-in, Library, collections,
settings and history are kept in `ux0:data/NuvioVita`. Settings › About tells you when a newer
release is out.

### What plays on a Vita

The Vita's hardware decoder handles **H.264 video with AAC audio in MP4**, comfortably up to 720p.
Streams in MKV, HEVC / x265, 4K or HDR usually won't play, which is what the badges tell you.
Torrent and external-link streams are hidden because the Vita can't play them.

### Subtitles

Install a subtitles add-on, such as OpenSubtitles v3:

```
https://opensubtitles-v3.strem.io/manifest.json
```

Then choose **Subtitles** in the player's options row. SRT and WebVTT are supported, including
files that aren't UTF-8.

## Controls

| | Browsing | Player |
|---|---|---|
| ✕ | Open / select | Show controls, press the focused control |
| ○ | Back | Hide controls, then exit |
| Right stick | | Up / down: volume · left / right: brightness |
| □ | Save to / remove from Library | Play / pause |
| △ | Options (on Home: switch All / Movies / Series) | Audio boost (or play the next episode near the end) |
| L / R | Switch tabs, add-ons or seasons | Skip back / forward (10 s by default) |
| D-pad / stick | Move | Move between seek bar, controls and options |
| Touch | Tap, swipe, drag to scroll | Tap to show or hide, double-tap a side to seek |

## Building

You need [VitaSDK](https://vitasdk.org) (with its default packages: SDL2, SDL2_ttf, FreeType,
HarfBuzz, libpng, libjpeg-turbo).

```sh
git clone --recursive https://github.com/Israel-SQlr/vitanuvio.git
cd vitanuvio
./build.sh            # writes dist/VitaNuvio.vpk
```

If you cloned without `--recursive`, run `git submodule update --init` first.

### Desktop preview

The same interface code builds on macOS and Linux with SDL2, SDL2_ttf and libcurl. It's used for
development and the screenshots above (video playback is a stand-in on desktop).

```sh
cmake -S . -B build-desktop -DASTRO_DESKTOP=ON
cmake --build build-desktop
ASTRO_ASSETS=deps/astro ./build-desktop/vitanuvio
tools/shoot.sh build-desktop out/   # regenerate the screenshots
```

### Tests

The engine (JSON, add-on protocol, storage, sync, stream reader, subtitles) has host-side tests
that run with AddressSanitizer and UBSan:

```sh
sh tests/run_tests.sh
```

## Project layout

```
src/            app shell, screens (scr_*.c), image cache, video player
src/core/       platform-independent engine: add-ons, sync, storage, reader, subtitles
src/platform/   networking for the Vita (libcurl + mbedTLS, SceHttp fallback) and desktop (libcurl)
deps/           Astro UI kit and libwebp (git submodules)
sce_sys/        LiveArea assets
tests/          host-side engine tests and fixtures
tools/          screenshot script, test add-on server, logo generator
```

## Support the project

VitaNuvio is free and always will be. If it brings your Vita back to life and you'd like to help,
you can donate through PayPal:

<p align="center">
  <a href="https://paypal.me/IsraelSQlr"><img src="https://img.shields.io/badge/Donate-PayPal-0070ba?style=for-the-badge&logo=paypal&logoColor=white" alt="Donate with PayPal"></a><br>
  <a href="https://paypal.me/IsraelSQlr">paypal.me/IsraelSQlr</a>
</p>

Donations help support my family and fund new features, bug fixes and testing on real hardware.
Thank you, every contribution genuinely makes a difference.

Bug reports and ideas are welcome in [Issues](../../issues). Starring the repository helps others
find it too.

## Credits

VitaNuvio stands on the work of many people:

- **[dadcapgamer](https://github.com/dadcapgamer)**: the [Astro](https://github.com/dadcapgamer/astro)
  UI kit that VitaNuvio's interface is built on. Their video player
  [Cutscene](https://github.com/dadcapgamer/Cutscene) supplied key SceAvPlayer findings:
  physically contiguous frame buffers, the NV12 frame layout and the `sceLibcHeapSize` requirement.
  Their apps Mixtape and EmuStation inspired the design.
- **[Nuvio](https://nuvio.tv)**: the app that inspired VitaNuvio. Account sync uses Nuvio's public
  [server API](https://nuvio.tv/docs/server-api).
- **[Stremio](https://www.stremio.com)**: the add-on protocol, and the Cinemeta add-on used for
  catalogs and metadata.
- **[OpenSubtitles](https://www.opensubtitles.org)**: subtitles through the OpenSubtitles v3 add-on.
- **[VitaSDK](https://vitasdk.org)** and its contributors: the toolchain and libraries that make
  Vita homebrew possible.
- **[TheFloW](https://github.com/TheOfficialFloW)**: VitaShell, HENkaku and the Vita homebrew
  scene's foundations.
- **[SDL2](https://www.libsdl.org)** (with the Vita port by its contributors), **SDL2_ttf**,
  **FreeType**, **HarfBuzz**, **libpng**, **libjpeg-turbo** and **zlib**.
- **[libwebp](https://chromium.googlesource.com/webm/libwebp)** by Google: WebP artwork decoding.
- **[curl](https://curl.se)** and **[Mbed TLS](https://www.trustedfirmware.org/projects/mbed-tls/)**: secure connections
  to Nuvio and add-ons on every firmware, plus **[Zstandard](https://facebook.github.io/zstd/)**.
- **[stb_image](https://github.com/nothings/stb)** by Sean Barrett, and
  **[NanoSVG](https://github.com/memononen/nanosvg)** by Mikko Mononen.
- **[QR Code generator library](https://www.nayuki.io/page/qr-code-generator-library)** by Project Nayuki.
- **[Figtree](https://github.com/erikdkennedy/figtree)** typeface by Erik Kennedy, and
  **[Mage Icons](https://mageicons.com)**.

Licences for everything above are listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) and
[deps/astro/THIRD_PARTY_NOTICES.md](https://github.com/dadcapgamer/astro/blob/main/THIRD_PARTY_NOTICES.md),
and they ship inside the VPK.

## Licence

VitaNuvio is released under the [MIT Licence](LICENSE).
