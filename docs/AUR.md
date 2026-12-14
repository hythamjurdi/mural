# AUR package (Arch, CachyOS and other Arch-based distros)

`packaging/aur/PKGBUILD` is the `mural-git` package: it builds the newest commit from
github.com/hythamjurdi/mural, so every push is an update (`yay -Syu --devel`).

## One-time setup

1. Create an account at https://aur.archlinux.org and add your SSH **public** key in
   *My Account* (`cat ~/.ssh/id_ed25519.pub`; make one with `ssh-keygen -t ed25519` if needed).
2. Test the package builds and installs (it replaces a `mural` built from `packaging/arch`;
   your settings are kept, but back them up first with `muralctl backup`):
   ```bash
   cd ~/Projects/new-wallpaper-engine-linux/packaging/aur && makepkg -si
   ```
3. Publish it:
   ```bash
   git clone ssh://aur@aur.archlinux.org/mural-git.git ~/aur/mural-git
   cp ~/Projects/new-wallpaper-engine-linux/packaging/aur/PKGBUILD ~/aur/mural-git/
   cd ~/aur/mural-git
   makepkg --printsrcinfo > .SRCINFO
   git add PKGBUILD .SRCINFO && git commit -m "Initial upload: mural-git" && git push
   ```

Code changes need nothing more: they reach users through GitHub. Push the AUR repo again only
when the PKGBUILD itself changes (dependencies, build steps): copy it, regenerate `.SRCINFO`,
commit, push.

Users then install with `yay -S mural-git` (CachyOS: `paru -S mural-git` works too).
