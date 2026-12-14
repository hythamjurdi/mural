# Packages for Fedora and Debian (openSUSE Build Service)

The [openSUSE Build Service](https://build.opensuse.org) (OBS) builds Mural's `.rpm` and `.deb`
packages and hosts repositories users add once and update from. It's free. The recipe lives in
`packaging/obs/`; `scripts/obs-update.sh` uploads a new version.

## One-time setup

1. **Account:** sign up at https://build.opensuse.org (an openSUSE account). Your project is
   `home:YOUR-NAME`.
2. **Package:** on your home project page click **Create Package**, name it `mural`.
3. **Distros:** in the project's **Repositories** tab click **Add from a Distribution** and tick:
   - Fedora: the current releases (e.g. `Fedora_44`, `Fedora_45`)
   - Debian: `Debian_13`
4. **osc** (the command-line client): `sudo pacman -S osc`, then check out the package:
   ```bash
   mkdir -p ~/obs && cd ~/obs
   osc checkout home:YOUR-NAME/mural     # asks for your OBS password the first time
   ```

## Publishing a version

```bash
cd ~/Projects/new-wallpaper-engine-linux
scripts/obs-update.sh ~/obs/home:YOUR-NAME/mural
```

It builds the release tarball (with the scene renderer's third-party sources, since OBS builds
have no internet), fills the version into the spec and Debian files and commits them. OBS then
builds every distro (10–30 minutes). Watch with `osc results` in the checkout folder or on the
package page; a failed build shows its log there.

## What users run

OBS shows install commands on the package page (**Download package** button). They come out as:

**Fedora KDE**
```bash
sudo dnf config-manager addrepo --from-repofile=https://download.opensuse.org/repositories/home:/YOUR-NAME/Fedora_$(rpm -E %fedora)/home:YOUR-NAME.repo
sudo dnf install mural
```
For H.264/HEVC video wallpapers Fedora needs RPM Fusion's FFmpeg (Fedora's own leaves those
codecs out), plus the "freeworld" video drivers on AMD/Intel:
```bash
sudo dnf swap ffmpeg-free ffmpeg --allowerasing          # needs RPM Fusion enabled
sudo dnf swap mesa-va-drivers mesa-va-drivers-freeworld  # AMD / Intel only
```

**Debian 13**
```bash
echo 'deb http://download.opensuse.org/repositories/home:/YOUR-NAME/Debian_13/ /' | sudo tee /etc/apt/sources.list.d/mural.list
curl -fsSL https://download.opensuse.org/repositories/home:/YOUR-NAME/Debian_13/Release.key | gpg --dearmor | sudo tee /etc/apt/trusted.gpg.d/mural.gpg >/dev/null
sudo apt update && sudo apt install mural
```

Arch and CachyOS use the AUR package instead (`packaging/aur`, see docs/AUR.md).
