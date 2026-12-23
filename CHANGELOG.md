# Changelog

User-facing changes, one section per public release. Technical notes on the scene and video
renderer live in [`third_party/scene-renderer/MURAL-CHANGES.md`](third_party/scene-renderer/MURAL-CHANGES.md).

## Next release

### Fixed
- **Black desktop after booting when wallpapers live on a second drive.** If the drive (or a Steam
  library on it) was mounted a moment after Plasma started, Mural found no wallpaper and stayed
  black until it was applied again. It now keeps checking and starts the wallpaper as soon as the
  drive is there.

## 0.9.18

### Fixed
- **AMD and Intel GPUs: wallpapers now play instead of showing only their still picture**
  (Mesa 25.2 or newer). Mesa now learns which GPU to use only through "dma-buf feedback", which
  the small compositor Mural runs inside Plasma didn't send, so wallpapers fell back to CPU
  rendering and couldn't show their frames. Mural now ships its own version of that part with
  the feedback added. Nothing to set up; NVIDIA is unchanged. (Wallpaper settings → Advanced →
  Buffer sharing, Automatic.)
- Maximized windows on a screen without a panel (they cover the whole screen) were treated as
  fullscreen, so the wallpaper stopped. They now count as maximized, as intended.
- **Lyrics and progress bars in web wallpapers are in step with the song.** The song position
  was passed on in whole seconds and only once a second, so lyrics ran a second or two behind.
  It's now exact, kept moving between readings, and updated right away when you skip within a
  song.
- Changing Scaling now takes effect as soon as you click Apply, instead of only after switching
  to another wallpaper and back.
- In scenes spanning several screens, layers that blend with what's behind them could be drawn
  shifted, leaving a visible band.

### New
- **Anchor for Fill scaling** (Display & audio → Anchor): choose which part stays on screen when
  Fill crops a wallpaper: Center, Top, Bottom, Left or Right. Top keeps the top of a 16:9 scene
  (a clock, say) visible on an ultrawide screen and crops the bottom instead. Works for scenes
  and videos.
- **Right-click a wallpaper to subscribe or unsubscribe** in Browse (along with details, Steam
  and browser links and copy ID), in the app's My wallpapers, and in the desktop's wallpaper
  settings, which hands the unsubscribe to the Mural app to confirm.

## 0.9.17

### New
- **Update notice.** The Mural app checks GitHub for a newer release (at most every 12 hours,
  only while the app is open) and shows "Update available" at the top. Click it for what's new
  and how to update for the way you installed Mural (pacman package, AUR, deb/rpm repository or
  source). Mural never downloads or installs anything itself. Turn it off, or check by hand,
  under Settings → Updates. Nothing about you or your PC is sent.

### Improved
- The Subscribe button in Workshop details is easier to read: blue to subscribe, green once
  you're subscribed and Steam is downloading, amber while it waits for Steam to start.

### Fixed
- The Workshop details panel in Browse could turn blurry and doubled after subscribing. Panels
  and dialogs are now drawn inside the Mural window instead of as separate popup windows, which
  Plasma's "Morphing popups" effect blurred whenever their content changed size.

## 0.9.16

### New
- **Wallpapers react to the mouse.** With "Scenes and web wallpapers react to the mouse" on,
  moving, clicking, long presses and drags on empty desktop reach the wallpaper. The desktop
  still gets every click, and clicks on icons stay with the icons.
- **Media integration for web wallpapers.** Pages that show what's playing (title, artist,
  album art, playback state, progress) get it from your desktop's media players, as in
  Wallpaper Engine.
- **"Live stats"** entry in the desktop right-click menu, opening the live memory monitor.
- Subscribing in Workshop details while Steam isn't running tells you so, with a "Start Steam"
  button.
- AMD and Intel GPU support; packaging for Fedora, Debian and CachyOS; CI builds.

### Improved
- **Web wallpapers use much less memory.** Memory freed by the browser engine is handed back to
  the system. A heavy 3D web wallpaper went from 2.1 GiB to 1.3 GiB of RAM.
- **Render resolution applies to web wallpapers too** (Settings → Performance), saving GPU time
  and video memory.
- **Browse filters combine sensibly.** Several types, age ratings or resolutions mean "any of
  these" (Everyone + Mature shows both). "Match all" applies to genres and features only.
- Browse can hide presets and applications, and has a "Show all time" button when "Most popular"
  has few results. My Wallpapers can filter by resolution and hide Wallpaper Engine's built-in
  wallpapers.
- A wallpaper turned off after crashing says so when you select it, with "Reset its options and
  turn it back on" or "Turn it back on" (also in the library's right-click menu).
- Videos too large for the GPU's decoder (e.g. 5K H.264) play with software decoding inside
  Mural instead of falling back to mpv (about half the memory).
- Presets whose base wallpaper was removed from Steam play their own video or picture.
- Applying a wallpaper by hand resumes it if it was paused or stopped.

### Fixed
- **Video wallpapers no longer slowly grow in memory on NVIDIA.** Video is decoded on a small
  separate GPU device that is renewed every 30 minutes; a video wallpaper stays around 140 MB
  after hours.
- **Browse showed only the first page of results** (about 30) for some searches, or stopped
  early when Steam reported zero total results. Every page now loads.
- Media covers (album art) that weren't ready yet are retried instead of being dropped.

### Security
- **Steam Web API key stored in your keyring** (KDE Wallet, GNOME Keyring, ...) instead of plain
  text in `mural.conf`; it moves there automatically. It no longer appears in error messages or
  logs, and Mural's config folder is readable by you only.
- **Web wallpapers can no longer read your files.** Pages are served from their own folder
  instead of with access to everything on disk. Each wallpaper now has its own storage, so
  settings a page saved itself reset once.
- **Scene renderer lockdown.** The scene renderer is sandboxed with Landlock before it reads a
  wallpaper: it can read only what it needs and can't reach your personal files or the network.
  Settings → Advanced → Renderer lockdown turns it off.
