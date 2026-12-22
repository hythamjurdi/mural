# Fedora KDE (openSUSE Build Service). scripts/obs-update.sh fills in the version.
Name:           mural
Version:        @VERSION@
Release:        1%{?dist}
Summary:        Wallpaper Engine wallpapers (video, scene, web) for KDE Plasma 6 on Wayland
License:        GPL-3.0-or-later AND GPL-2.0-only AND MIT AND Apache-2.0 AND BSD-3-Clause
URL:            https://github.com/hythamjurdi/mural
Source0:        mural-%{version}.tar.xz
ExclusiveArch:  x86_64

BuildRequires:  cmake
BuildRequires:  ninja-build
BuildRequires:  gcc-c++
BuildRequires:  pkgconfig
BuildRequires:  python3
BuildRequires:  cmake(Qt6Core)
BuildRequires:  cmake(Qt6Gui)
BuildRequires:  cmake(Qt6Qml)
BuildRequires:  cmake(Qt6Quick)
BuildRequires:  cmake(Qt6DBus)
BuildRequires:  cmake(Qt6Network)
BuildRequires:  cmake(Qt6Concurrent)
BuildRequires:  cmake(Qt6OpenGL)
BuildRequires:  cmake(Qt6WaylandCompositor)
BuildRequires:  cmake(Qt6WebEngineQuick)
BuildRequires:  cmake(Eigen3)
BuildRequires:  pkgconfig(mpv)
BuildRequires:  pkgconfig(wayland-server)
BuildRequires:  wayland-devel
BuildRequires:  pkgconfig(libavformat)
BuildRequires:  pkgconfig(libavcodec)
BuildRequires:  pkgconfig(libavutil)
BuildRequires:  pkgconfig(libswscale)
BuildRequires:  pkgconfig(vulkan)
BuildRequires:  pkgconfig(liblz4)
BuildRequires:  pkgconfig(freetype2)
BuildRequires:  pkgconfig(gl)
BuildRequires:  pkgconfig(libpulse)
BuildRequires:  qt6-qtbase-private-devel
BuildRequires:  qt6-qtwayland-devel
BuildRequires:  qt6-qtdeclarative-devel
BuildRequires:  pkgconfig(libdrm)
BuildRequires:  pkgconfig(egl)

Requires:       plasma-workspace >= 6.0
Requires:       qt6-qtwayland
Requires:       qt6-qtwebengine
Requires:       mpv
Requires:       systemd
Recommends:     vulkan-loader

%description
Mural plays Wallpaper Engine wallpapers (video, scene and web) as the KDE Plasma 6
desktop wallpaper on Wayland. Desktop icons and the right-click menu keep working;
wallpapers pause or stop for fullscreen apps and games. It includes a Steam Workshop
browser and a live RAM monitor. Needs Wallpaper Engine installed through Steam (Proton).
Fedora's own FFmpeg leaves out H.264/HEVC; install RPM Fusion's ffmpeg-libs (and
mesa-va-drivers-freeworld on AMD/Intel) to play those videos.

%prep
%autosetup -n mural-%{version}

%build
%cmake -G Ninja -DCMAKE_BUILD_TYPE=Release
%cmake_build

%install
%cmake_install

%files
%license LICENSE
%doc README.md
%{_bindir}/mural
%{_bindir}/muralctl
%{_bindir}/mural-rescue
%{_libdir}/mural/
%{_libdir}/qt6/qml/io/github/hythamjurdi/mural/
%{_libdir}/qt6/plugins/wayland-graphics-integration-server/mural-linux-dmabuf.so
%{_datadir}/plasma/wallpapers/io.github.hythamjurdi.mural/
%{_datadir}/applications/io.github.hythamjurdi.mural.desktop
%{_datadir}/icons/hicolor/scalable/apps/io.github.hythamjurdi.mural.svg

%changelog
* @DATE@ Hytham Jurdi <hythamjurdi@users.noreply.github.com> - @VERSION@-1
- Mural @VERSION@ (see README.md and third_party/scene-renderer/MURAL-CHANGES.md)
