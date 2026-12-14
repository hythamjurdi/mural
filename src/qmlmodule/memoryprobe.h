#pragma once
#include <QList>
#include <QVariantMap>
#include <sys/types.h>

// Measures real memory use of a renderer process *including every child it spawned*
// (e.g. QtWebEngine's renderer / GPU processes). Uses PSS so shared libraries are split fairly.
namespace MemoryProbe {
struct Usage {
    qint64 pssBytes = 0;
    qint64 rssBytes = 0;
    qint64 gpuBytes = -1; // -1 = unknown
    int processes = 0;
};

QList<pid_t> processTree(pid_t root);
Usage measureTree(pid_t root);
Usage measureSelf();
QVariantMap toMap(const Usage &u);
qint64 gpuBytesFor(const QList<pid_t> &pids); // NVIDIA (NVML) or DRM fdinfo; -1 if unknown
QVariantMap gpuDevice();                       // whole-card {used, total} in bytes (NVIDIA, AMD), empty if unknown
}
