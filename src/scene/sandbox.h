#pragma once
#include <QStringList>

// Mural: locks this renderer process down with Landlock (Linux 5.13+), so a wallpaper that
// exploited a bug in the scene/video code still could not read your personal files or reach
// the internet. Reading is limited to the system, the wallpaper's own folders and what a
// desktop app needs (fonts, themes, GPU drivers); writing to caches and runtime folders; TCP
// is closed. Costs nothing at run time (the kernel checks paths when files are opened).
// Returns the Landlock ABI applied, 0 when the kernel has no Landlock (then nothing changes),
// or -1 on an error (nothing changes either).
// webPorts: allow TCP connections to ports 80, 443 (and DNS over TCP) for album art from players
// that hand out web addresses; everything else stays closed.
int ApplyRendererSandbox(const QStringList &extraReadPaths, bool webPorts = false);
