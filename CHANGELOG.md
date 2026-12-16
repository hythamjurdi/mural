# Changelog

User-facing changes. Technical notes on the scene and video renderer live in
[`third_party/scene-renderer/MURAL-CHANGES.md`](third_party/scene-renderer/MURAL-CHANGES.md).

## 0.9.16

### Fixed
- **Clicking now works on wallpapers.** With "Scenes and web wallpapers react to the mouse" on,
  web wallpapers and scenes used to see the mouse move but never a click, because Plasma's
  desktop keeps button presses for its icons. Clicks, long presses and drags on empty desktop
  now reach the wallpaper. The desktop still gets every click, and clicks on icons stay with
  the icons.

## 0.9.15

### Improved
- **Web wallpapers use much less memory.** Memory freed by the browser engine is now handed back
  to the system instead of being kept around. A heavy 3D web wallpaper went from 2.1 GiB to
  1.3 GiB of RAM.
- **Render resolution applies to web wallpapers too** (Settings → Performance). Pages keep
  their normal layout but are drawn smaller and scaled up, which saves GPU time and video
  memory.

### Fixed
- Under some Wayland setups, clicking in a web wallpaper could crash it.
- `scripts/mural-mem-breakdown.sh` now includes the web page's own process.

## 0.9.14

### Fixed
- Web wallpapers that load their data with `fetch()` work again.
- A wallpaper turned off after crashing can be turned back on and plays again.
- Web wallpapers get the mouse button going down and up separately, so long presses and drags
  work.

## 0.9.13

### Improved
- **Browse filters combine sensibly.** Picking several types, age ratings or resolutions now
  means "any of these" (Everyone + Mature shows both). "Match all" applies to genres and
  features only.

## 0.9.12

### Improved
- A wallpaper turned off after crashing says so when you select it. It offers "Reset its options
  and turn it back on" or "Turn it back on", and the library's right-click menu can turn it
  back on too.

## 0.9.11

### Fixed
- **Browse showed only the first page of results** (about 30) for some searches. Every page now
  loads.

## 0.9.10

### Fixed
- Browse kept stopping early on searches where Steam reported zero total results.
- Media covers (album art) that weren't ready yet are retried instead of being dropped. The
  YouTube thumbnail from Firefox now shows.

## 0.9.9

### New
- **Media integration for web wallpapers.** Pages that show what's playing (title, artist,
  album art, playback state, progress) get it from your desktop's media players, as in
  Wallpaper Engine.
- Web wallpapers react to the mouse when the option is on.
- Subscribing in Workshop details while Steam isn't running tells you so, with a "Start Steam"
  button. Before, nothing seemed to happen.
- Browse: "Show all time" button when "Most popular" has few results.

### Fixed
- Web wallpapers' default settings from their project files weren't applied (0.9.7 regression).
- Album art for scenes works with the renderer lockdown on.

## 0.9.8

### Security
- **Steam Web API key stored in your keyring** (KDE Wallet, GNOME Keyring, ...) instead of
  plain text in `mural.conf`. It moves there automatically the first time it's used.
- **Scene renderer lockdown.** The scene renderer is sandboxed with Landlock before it reads a
  wallpaper. It can read only what it needs and can't reach your personal files or the network.
  You can turn it off under Settings → Advanced → Renderer lockdown.

## 0.9.7

### Security
- **Web wallpapers can no longer read your files.** Pages are served from their own folder
  instead of with access to everything on disk. Note: each wallpaper now has its own storage,
  so settings a page saved itself reset once.

## 0.9.6

### Security
- The Steam Web API key no longer appears in error messages or logs. Mural's config folder and
  file are readable by you only.

## 0.9.5

### New
- **"Live stats" entry** in the desktop right-click menu, opening the live memory monitor.

## 0.9.3 – 0.9.4

### Fixed
- **Video wallpapers no longer slowly grow in memory on NVIDIA.** Video is decoded on a small
  separate GPU device that is renewed every 30 minutes. This works around memory that NVIDIA's
  video decoder keeps per device. A video wallpaper now stays around 140 MB after hours instead
  of creeping upward.

## 0.9.2

### Improved
- Videos too large for the GPU's decoder (e.g. 5K H.264) play with software decoding inside
  Mural instead of falling back to mpv (about half the memory).
- Presets whose base wallpaper was removed from Steam play their own video or picture.
- Browse can hide presets and applications. My Wallpapers can filter by resolution and hide
  Wallpaper Engine's built-in wallpapers.
- Applying a wallpaper by hand resumes it if it was paused or stopped.

## 0.9.0

### New
- AMD and Intel GPU support; packaging for Fedora, Debian and CachyOS; CI builds.
