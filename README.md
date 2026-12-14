# Mural: Wallpaper Engine for KDE Plasma (Wayland)

Mural plays your Wallpaper Engine wallpapers (**video, scene and web**) as your KDE Plasma desktop wallpaper. It keeps desktop icons, selection and the right-click menu working, browses the Steam Workshop with Wallpaper Engine's filters and sort orders, and stops completely when a game goes fullscreen.

Mural reads the wallpapers you subscribe to through Steam (Wallpaper Engine installed with Proton). You don't need to run Wallpaper Engine itself.

---

## How it works (and why it's stable and light)

```
plasmashell ─ Mural wallpaper plugin (one per screen)
     │   ├─ private Wayland compositor (in-process, tiny)
     │   │     └─ renderer process ── mpv                    (video)
     │   │                         ── mural-scene            (scene, Mural's scene renderer)
     │   │                         ── mural-web              (web, QtWebEngine)
     │   ├─ window monitor: fullscreen / borderless / maximized / games / app rules
     │   └─ D-Bus API  io.github.hythamjurdi.Mural   (app, muralctl, OpenDeck…)
     └─ desktop icons, selection and menus are drawn by Plasma on top, as usual

mural (app): Workshop browser · My wallpapers · Live monitor · Settings
```

- **Every wallpaper is its own process.** It draws into a small Wayland compositor that lives inside the wallpaper, and Plasma shows that output under your icons. If a wallpaper crashes, only that process dies. Mural restarts it, and after 3 crashes in 2 minutes it disables that wallpaper and shows a still image. Your desktop never goes down.
- **"Stop" really frees everything.** The process exits, so its RAM, GPU memory and CPU are all given back, and a still frame stays on screen. "Pause" freezes it instantly but keeps it loaded.
- **Wallpapers render on your GPU.** Mural's compositor tells the wallpaper processes which GPU to use, which NVIDIA's driver requires. If a wallpaper still ends up using several CPU cores (a sign it isn't on the GPU), Mural stops it rather than letting it run your CPU hot. It never quietly switches to CPU rendering.
- **Frames are paced by Mural**, not by your 240 Hz monitor (30 fps by default). Paused wallpapers get no frames at all.
- **Memory measures:** video plays with `--cache=no` and an 8 MiB demuxer buffer (mpv's default is 150 MiB). With audio disabled (the default), the audio track isn't even decoded. Web wallpapers run in "lean" Chromium mode: one renderer process, GPU work in-process and a capped JS heap. There's an optional per-wallpaper memory cap that restarts leaky wallpapers.

As rough expectations: video is about 80–150 MB per screen, scenes are usually 150–400 MB, and web wallpapers are the heaviest at roughly 150–350 MB each. Use **Live RAM usage** to see your real numbers.

---

## Install (Arch)

```bash
cd ~/Projects/new-wallpaper-engine-linux/packaging/arch
makepkg -si
```

`makepkg` pulls the official dependencies. The first build also downloads the scene renderer's third-party sources (glslang, SPIRV-Reflect, miniaudio, nlohmann-json, QuickJS; about 100 MB, pinned versions) into `packaging/arch/scene-deps`, and takes a few minutes longer. Mural no longer needs `wallpaper-engine-kde-plugin-git`.

**Updating with yay:** push this folder to `github.com/hythamjurdi/mural`, then either publish `packaging/aur/PKGBUILD` as `mural-git` on the AUR or keep it in a local repo. After that, `yay -Syu --devel` rebuilds whenever there are new commits. Until then, re-run `makepkg -si` in `packaging/arch` to update.

### First-time setup

1. **Back up your desktop config first:** `muralctl backup` (`muralctl enable` and `mural-rescue` also back it up before changing anything).
2. Wallpaper Engine must be installed in **Steam** (Proton), so Steam downloads Workshop items and provides the scene assets.
3. Switch the desktop to Mural, using either:
   - right-click desktop → *Desktop and Wallpaper…* → **Wallpaper type: Mural (Wallpaper Engine)** → Apply, or
   - `muralctl enable` (backs up `~/.config/plasma-org.kde.plasma.desktop-appletsrc` first).
4. Pick a wallpaper on each screen (settings page, or the **Mural** app → *My wallpapers* → *Apply to DP-1*).
5. For Workshop browsing, add a Steam Web API key: see [docs/STEAM_API_KEY.md](docs/STEAM_API_KEY.md).

---

## Features

**Wallpapers**
- Video, scene and web wallpapers, read straight from your Steam Workshop subscriptions, Wallpaper Engine's own projects and any extra folders.
- Import your own videos, GIFs and images.
- Its own scene renderer (`third_party/scene-renderer`), based on the one in wallpaper-engine-kde-plugin, with fixes for things Windows handles and that renderer didn't: layers composited into other layers (eyes, faces), shader inputs Windows accepts, conditional shader includes (particle soft blending), and passes with a missing texture. See `third_party/scene-renderer/MURAL-CHANGES.md`.
- 3D scenes: models (static and animated, with bones and attachments), lights, the scene's camera and its camera paths, normal-mapped PBR materials, shadows from the sun (three cascades) and from torches/lamps (point lights), soft particle edges, mirror-like floors (planar reflections), and the scene's own camera options (fixed views, free camera). Older 3D scenes work too, including Wallpaper Engine's own examples (Arsenal, Demon Core, DNA Fragment, Neon Sunset).
- Bloom (the glow scenes turn on in their settings, Windows' "HDR"/bloom checkboxes included).
- Animated properties (timelines): blinking, fades, light changes, timed events like a character changing pose every 30 seconds.
- Layers scripts create (audio visualiser circles, flipping panels) are drawn.
- Font choices in a wallpaper's settings (scripts that set a text layer's font).
- Text layers with effects, and text that other layers read (watch faces, glowing clocks).
- Scene scripts: the JavaScript many scenes use for motion (swaying, blinking, things flying across), clocks and text runs as on Windows (QuickJS).
- Media integration: scenes that show the current song or react to playback get it from your media players over MPRIS (Spotify, browsers, mpv, Elisa…), album-art colours included. Nothing leaves your computer except the cover download when the player gives a web address for it.
- Per-wallpaper customization (colors, sliders, toggles, lists). Changes apply live: instantly for web wallpapers, and with a quick restart for scenes.
- Separate wallpaper and settings per monitor; a crossfade on change.
- While a scene loads, its preview stays up with a "Loading wallpaper…" badge. The first load of a scene compiles its new shaders on all CPU cores; later loads come from the cache.
- Library and Workshop filters are remembered between sessions.
- In Plasma's wallpaper settings the library can hide Wallpaper Engine's built-in example wallpapers and anything made smaller than a size you pick ("My screen" fills in yours). Each tile shows the wallpaper's own size; web, 3D and auto-sized scenes fit any screen and always stay.
- Performance → "3D shadows" turns scene shadows off (less video memory and GPU time).
- Video wallpapers play in Mural's own player by default (Performance → Video player): `mural-scene --video` wraps the file in a one-layer scene, FFmpeg decodes it on the graphics card through Vulkan Video (software if the card can't), frames travel as NV12 (a third of RGBA) and a shader turns them into RGB. No OpenGL video output, no CUDA, no player scripts, so far less memory than a separate mpv. It has no sound: a video with its sound turned on uses mpv, and if Mural's player fails, Mural switches to mpv by itself.
  - Since 0.8.0 FFmpeg decodes on the renderer's own Vulkan device (one device instead of two) and decoded frames are copied into the texture on the GPU, so no frame ever passes through system memory. If that fails, Mural retries with FFmpeg on a device of its own (the 0.7 way), then mpv.
- With mpv on NVIDIA, "Automatic" output is mpv's classic OpenGL renderer (`--vo=gpu`) with NVDEC: mpv's newer gpu-next OpenGL output leaks about 0.3 MiB/s there whatever the decoder, and its Vulkan output shows nothing inside Mural's compositor (`scripts/mpv-leak-check*.sh` measure this on your machine).
- Playlists: every N minutes (in order or shuffled), or by time of day.

**When to pause / stop** (per screen, each one Keep playing / Pause / Stop)
- Fullscreen app on this screen; fullscreen app on another screen (defaults: **Stop** for both).
- Borderless windows covering the screen count as fullscreen.
- Optionally only when the fullscreen window is focused.
- Any game running, even windowed (`steam_app_*`, gamescope; configurable).
- Maximized windows (this screen or another one).
- Per-app rules ("pause while OBS is open", "stop while X is focused").
- Screen locked, idle for N minutes, system going to sleep, laptop on battery (Pause by default).
- A resume delay so alt-tabbing for a second doesn't restart anything.
- While stopped, show the last frame, the preview image or a solid color.

**Audio**
- Disabled by default; volume; auto-mute while other apps play sound.
- Audio-reactive wallpapers: the spectrum of what your PC is playing is fed to visualizers. Pick which sound they follow: the default output, another output, or an input such as a microphone.

**Display**
- Fill, fit or stretch; video speed; FPS cap.
- Span one wallpaper across monitors (turn on "Span across monitors" on each screen, with the same wallpaper): videos, scenes and web wallpapers.
- Lighter options: render resolution, and a texture size limit for 4K/8K scenes.
- OLED care: pixel shift and dim-when-idle.
- Plasma accent color taken from the wallpaper's scheme color.
- Optional still of the wallpaper on the lock screen (your `kscreenlockerrc` is backed up first).

**Workshop browser** (Mural app)
- Sort: most popular (today / week / month / 3 / 6 months / year / all time), most subscribed (top downloads), highest rated, most recent, last updated, most viewed, relevance.
- Filter by type, age rating, resolution, genre and miscellaneous tags (Approved, Audio responsive, Customizable, HDR…), with "match all / any".
- Text search, author pages, animated previews on hover, full details (stats, size, tags, description).
- **Subscribe / Unsubscribe directly in Mural:** sign in to Steam once in the app (Settings → Steam account; QR login works too). The Steam client then downloads the item as usual, and Mural shows "Downloaded — Apply to <screen>".
- Resolution filters include ultrawide sizes (3440×1440, 2560×1080, 5120×1440).
- Mature and Questionable content are hidden unless you allow them.

**Monitors**
- Nicknames for your screens (app → Settings → Monitors), used everywhere, with an **Identify** button that shows each screen's name on it.

**Monitoring and control**
- **Live RAM usage** window in the KDE wallpaper settings and in the app: RAM (PSS), RSS, GPU memory, CPU %, process count and history for each screen, plus pause/stop/restart buttons.
- `muralctl diag` prints everything needed to debug a problem: GPU detection, each renderer's command line and log, and Plasma's compositor messages.
- Debug overlay on the wallpaper (state, RAM, errors).
- `muralctl status | diag | identify | pause | resume | toggle | stop | next | prev | random | mute | reload | set | enable | disable | backup`, and D-Bus for OpenDeck / KDE shortcuts.
- Right-click desktop: Pause, Next, Random, Mute, RAM usage (this screen's RAM and VRAM, plus all screens together; click it for the live monitor), Open in Workshop, Browse wallpapers. Settings → **Right-click menu** chooses which entries appear and their order, with Previous wallpaper, Reload wallpaper and Open wallpaper folder also available.

**Safety**
- Isolated renderers, a crash budget and a runaway-CPU guard. Automatic fallbacks stay on the GPU: gpu-next → OpenGL output, then NVIDIA render-offload mode; lean → normal web mode. CPU rendering only happens if you choose it.
- **Safe mode** (one switch shows still images on every screen).
- `mural-rescue` backs up your config, turns on safe mode and switches every screen back to a normal image wallpaper.

---

## D-Bus / OpenDeck

```bash
busctl --user call io.github.hythamjurdi.Mural /Mural io.github.hythamjurdi.Mural TogglePause i -1   # -1 = all screens
busctl --user call io.github.hythamjurdi.Mural /Mural io.github.hythamjurdi.Mural Next i 0
busctl --user call io.github.hythamjurdi.Mural /Mural io.github.hythamjurdi.Mural Status          # JSON
```
Methods: `Status, Diagnostics, Pause, Resume, TogglePause, Stop, Next, Previous, Random, ToggleMute, Reload, Identify, SetWallpaper(i,s), SetMonitoring(b)`. Signal: `StatusChanged`.

---

## Troubleshooting

| Symptom | Fix |
|---|---|
| Black or still wallpaper, or "Stopped: it used N% CPU" | Run `muralctl diag` and check the GPU line and the renderer log. The debug overlay (Advanced) shows the same on the wallpaper. |
| Scenes look wrong or don't start | Scenes need the `assets` folder from the Steam install of Wallpaper Engine. Run `muralctl diag`: `ERROR` lines in a scene's log show what the renderer couldn't load. |
| A wallpaper is "Disabled (crashed)" | Advanced → Disabled wallpapers → Re-enable, or `muralctl reload` |
| Video falls back to software output | Advanced → Buffer sharing → try "EGL only", then restart Plasma (`systemctl --user restart plasma-plasmashell`). As a last resort, Rendering mode → In-process video. |
| Anything goes really wrong | `mural-rescue` |

Config files: `~/.config/mural/mural.conf` (global), per-screen settings in Plasma's `plasma-org.kde.plasma.desktop-appletsrc`, per-wallpaper customization in `~/.config/mural/properties/`. Backups go to `~/.config/mural/backups/`.

## Building by hand

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib
cmake --build build && sudo cmake --install build
```

License: GPL-3.0-or-later, except `mural-scene` (`src/scene`) and `third_party/scene-renderer`, which are GPL-2.0 (the renderer comes from [wallpaper-engine-kde-plugin](https://github.com/RainyPixel/wallpaper-engine-kde-plugin) by catsout and contributors, with Mural's changes). Mural isn't affiliated with Wallpaper Engine or Valve.
