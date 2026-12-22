# Mural: Wallpaper Engine for KDE Plasma (Wayland)

Mural plays your Wallpaper Engine wallpapers (**video, scene and web**) as your KDE Plasma 6 wallpaper. Desktop icons, selection and the right-click menu keep working, you can browse and subscribe to the Steam Workshop, and wallpapers stop completely when a game goes fullscreen.

![Mural playing a video wallpaper on KDE Plasma](docs/screenshots/desktop.jpg)

It reads the wallpapers you subscribe to through Steam (Wallpaper Engine installed with Proton). Wallpaper Engine itself never runs.

What's new: see the [changelog](CHANGELOG.md).

## Highlights

- **Light:** a 3440×1440 60 fps video wallpaper uses about **170 MB of RAM**, half of what mpv needs. Frames are decoded and drawn on the GPU and never pass through system memory.
- **Stable:** every wallpaper runs in its own process. A crash restarts that wallpaper only, never your desktop.
- **Gets out of the way:** pauses or fully stops (freeing RAM, VRAM and CPU) for fullscreen apps, games, maximized windows, lock screen, idle and battery.
- **Configurable:** per-screen settings, per-wallpaper customization, playlists, app rules and a configurable right-click menu.

| Workshop browser | Your library |
|---|---|
| ![Workshop browser](docs/screenshots/app-browse.jpg) | ![Library](docs/screenshots/app-library.jpg) |
| **Live RAM monitor** | **Plasma wallpaper settings** |
| ![Live monitor](docs/screenshots/app-monitor.jpg) | ![Plasma settings](docs/screenshots/plasma-settings.jpg) |

## Requirements

- KDE Plasma 6 on **Wayland**, with Wallpaper Engine installed through **Steam** (Proton).
- **Distros:** Arch (tested), CachyOS, Fedora KDE and Debian 13. Packages for all of them are built automatically on every change.
- **GPUs:** NVIDIA (tested on an RTX 4090). AMD and Intel use the same Vulkan renderer through Mesa and are supported but not yet tested, so reports are welcome (`muralctl diag`). Video wallpapers decode with Vulkan Video, then VA-API, and switch to mpv if neither works.

## Install

**Arch / CachyOS**
```bash
git clone https://github.com/hythamjurdi/mural && cd mural/packaging/arch && makepkg -si
```
An AUR package (`mural-git`, updated with `yay -Syu --devel`) is coming.

**Fedora KDE / Debian 13:** package repositories are coming. Until then, build from source:
```bash
# Fedora
sudo dnf install git cmake ninja-build gcc-c++ python3 'cmake(Qt6Quick)' 'cmake(Qt6WaylandCompositor)' \
  qt6-qtbase-private-devel qt6-qtwayland-devel qt6-qtdeclarative-devel 'pkgconfig(libdrm)' 'pkgconfig(egl)' \
  'cmake(Qt6WebEngineQuick)' 'cmake(Qt6OpenGL)' 'cmake(Eigen3)' 'pkgconfig(mpv)' wayland-devel \
  'pkgconfig(libavformat)' 'pkgconfig(libswscale)' 'pkgconfig(vulkan)' 'pkgconfig(liblz4)' \
  'pkgconfig(freetype2)' 'pkgconfig(gl)' 'pkgconfig(libpulse)'
# Debian 13
sudo apt install git cmake ninja-build pkgconf python3 qt6-base-dev qt6-declarative-dev qt6-wayland-dev \
  qt6-base-private-dev qt6-declarative-private-dev qt6-wayland-private-dev libdrm-dev libegl-dev \
  qt6-webengine-dev libqt6opengl6-dev libmpv-dev libwayland-dev libwayland-bin libavformat-dev \
  libavcodec-dev libswscale-dev libvulkan-dev libeigen3-dev liblz4-dev libfreetype-dev libgl-dev libpulse-dev

git clone https://github.com/hythamjurdi/mural && cd mural
scripts/fetch-scene-deps.sh third_party/scene-deps
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build && sudo cmake --install build
```
Fedora's own FFmpeg leaves out H.264/HEVC. For those video wallpapers, switch to RPM Fusion's: `sudo dnf swap ffmpeg-free ffmpeg --allowerasing`, plus `sudo dnf swap mesa-va-drivers mesa-va-drivers-freeworld` on AMD/Intel.

**First-time setup**
1. Back up your desktop config: `muralctl backup`.
2. Install Wallpaper Engine in **Steam** (Proton). Steam downloads Workshop items and provides the scene assets.
3. Right-click desktop → *Desktop and Wallpaper…* → **Wallpaper type: Mural (Wallpaper Engine)**, or run `muralctl enable`.
4. Pick a wallpaper for each screen in those settings, or in the **Mural** app → *My wallpapers*.
5. To browse the Workshop, add a Steam Web API key: see [docs/STEAM_API_KEY.md](docs/STEAM_API_KEY.md).

## Features

**Wallpapers**
- Video, scene and web wallpapers from your Workshop subscriptions, Wallpaper Engine's own projects and extra folders. You can also import your own videos, GIFs and images.
- Scene renderer based on [wallpaper-engine-kde-plugin](https://github.com/RainyPixel/wallpaper-engine-kde-plugin), with many fixes (see `third_party/scene-renderer/MURAL-CHANGES.md`):
  - Scene features: 3D models with bones, lights and shadows, PBR materials, camera paths, reflections, bloom, particles (including ropes), timelines, layered text and clocks.
  - Wallpaper behaviour: scene scripts (QuickJS), audio visualizers and media integration with album art over MPRIS.
- Mural's own video player: FFmpeg decodes with Vulkan Video on the renderer's GPU device. If that fails, Mural switches to mpv by itself, and mpv also plays videos with sound on.
- Per-wallpaper customization (colours, sliders, toggles) applied live.
- Per-monitor wallpapers, spanning across monitors, crossfades and playlists (by interval, shuffled or by time of day).

**When to pause or stop** (per screen: keep playing / pause / stop)
- Fullscreen or borderless apps on this or another screen, any game (even windowed) and maximized windows.
- Per-app rules (for example "pause while OBS is open"), plus screen lock, idle, sleep and battery.
- A resume delay, so a quick alt-tab doesn't restart anything. While stopped, the last frame, the preview or a solid colour stays on screen.

**Display and audio**
- Fill, fit or stretch, speed and an FPS cap.
- **Video memory saving mode** (automatic on graphics cards with 8 GB or less): scene effects render at the size your screen shows and pictures load no larger than it needs. The picture looks the same, and a 4K scene on a 1080p screen uses less than half the video memory. Lower render resolution and a texture size limit are there too.
- OLED care (pixel shift, dim when idle), accent colour from the wallpaper, and an optional lock-screen still.
- Sound is off by default. When on: volume, auto-mute while other apps play, and audio-reactive wallpapers that follow your output or a microphone.

**Workshop browser** (Mural app)
- Wallpaper Engine's sorts and filters: type, age rating, resolution including ultrawide, genre and tags.
- Search, author pages, animated previews and full details.
- **Subscribe and unsubscribe inside Mural** after a one-time Steam sign-in (QR works). Steam downloads the item, then Mural offers "Apply to <screen>".
- Mature content is hidden unless you allow it.

**Library** (in Plasma's wallpaper settings)
- Filters and sorting that are remembered.
- Hide Wallpaper Engine's built-in examples, and hide anything smaller than your screen.

**Monitoring and control**
- **Live RAM monitor** for each screen: RAM, VRAM, CPU, history, and pause/stop/restart buttons.
- **Right-click the desktop:** pause, next, previous, random, mute, **RAM usage**, reload, open folder, open in Workshop, browse. Choose the entries and their order under Settings → *Right-click menu*.

  <img src="docs/screenshots/menu.jpg" alt="Desktop right-click menu with Mural's entries" width="480">

- Monitor nicknames, with an **Identify** button that shows each screen's name on it.
- `muralctl` (status, diag, pause, next, set, backup and more) and a D-Bus API for OpenDeck or KDE shortcuts.

**Safety**
- Isolated renderers, a crash budget (3 crashes in 2 minutes disables that wallpaper), a runaway-CPU guard and automatic GPU-only fallbacks.
- **Safe mode** shows still images on every screen. `mural-rescue` backs up your config and switches every screen back to a plain image wallpaper.

## How it works

```
plasmashell ─ Mural wallpaper plugin (one per screen)
     ├─ private Wayland compositor ── renderer process: mural-scene (scenes, videos) · mpv · mural-web
     ├─ window monitor: fullscreen / games / maximized / app rules
     └─ D-Bus API io.github.hythamjurdi.Mural  (Mural app, muralctl, OpenDeck…)
```

- Each wallpaper draws into a small compositor inside the wallpaper item, and Plasma shows it under your icons.
- **Stop** ends the process, so all of its memory is given back. **Pause** freezes it but keeps it loaded.
- Frames are paced by Mural (30 fps by default), not by your monitor's refresh rate.

Measured on an RTX 4090 at 3440×1440 (RAM as PSS):

| Wallpaper | RAM |
|---|---|
| 60 fps, 128 Mbit/s video (Mural's player) | ~170 MB |
| Same video in mpv | ~320 MB |
| Typical 2D scene | ~140 MB |
| Web wallpaper | ~150–350 MB |

## D-Bus

```bash
busctl --user call io.github.hythamjurdi.Mural /Mural io.github.hythamjurdi.Mural TogglePause i -1   # -1 = all screens
busctl --user call io.github.hythamjurdi.Mural /Mural io.github.hythamjurdi.Mural Status          # JSON
```
Methods: `Status, Diagnostics, Pause, Resume, TogglePause, Stop, Next, Previous, Random, ToggleMute, Reload, Identify, SetWallpaper(i,s), SetMonitoring(b)`. Signal: `StatusChanged`.

## Troubleshooting

| Symptom | Fix |
|---|---|
| Black or still wallpaper | `muralctl diag` shows the GPU line and each renderer's log. The debug overlay (Advanced) shows the same on the wallpaper. |
| Scene looks wrong | Scenes need Wallpaper Engine's `assets` from Steam. Look for `ERROR` lines in `muralctl diag`. |
| "Disabled (crashed)" | Advanced → Disabled wallpapers → Re-enable, or `muralctl reload`. |
| Anything really wrong | `mural-rescue` |

Global settings are in `~/.config/mural/mural.conf`. Per-screen settings are in Plasma's `plasma-org.kde.plasma.desktop-appletsrc`, wallpaper customizations in `~/.config/mural/properties/`, and backups in `~/.config/mural/backups/`.

License: GPL-3.0-or-later, except `mural-scene` (`src/scene`) and `third_party/scene-renderer`, which are GPL-2.0 (the renderer comes from [wallpaper-engine-kde-plugin](https://github.com/RainyPixel/wallpaper-engine-kde-plugin) by catsout and contributors). Mural isn't affiliated with Wallpaper Engine or Valve.
