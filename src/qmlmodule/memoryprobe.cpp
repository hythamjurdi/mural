#include "memoryprobe.h"

#include <QDir>
#include <QFile>
#include <QHash>
#include <QSet>
#include <QString>

#include <dlfcn.h>
#include <unistd.h>

namespace MemoryProbe {

static QList<pid_t> childrenOf(pid_t pid)
{
    QList<pid_t> out;
    QDir taskDir(QStringLiteral("/proc/%1/task").arg(pid));
    for (const QString &tid : taskDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        QFile f(taskDir.absoluteFilePath(tid + "/children"));
        if (!f.open(QIODevice::ReadOnly))
            continue;
        for (const QByteArray &c : f.readAll().split(' ')) {
            bool ok = false;
            const pid_t child = c.trimmed().toInt(&ok);
            if (ok && child > 0)
                out << child;
        }
    }
    return out;
}

QList<pid_t> processTree(pid_t root)
{
    QList<pid_t> all;
    if (root <= 0)
        return all;
    QList<pid_t> queue{root};
    QSet<pid_t> seen;
    while (!queue.isEmpty()) {
        const pid_t p = queue.takeFirst();
        if (seen.contains(p))
            continue;
        seen.insert(p);
        all << p;
        queue << childrenOf(p);
    }
    return all;
}

static void addProcess(pid_t pid, Usage &u)
{
    QFile f(QStringLiteral("/proc/%1/smaps_rollup").arg(pid));
    if (f.open(QIODevice::ReadOnly)) {
        bool any = false;
        for (const QByteArray &line : f.readAll().split('\n')) {
            if (line.startsWith("Pss:")) {
                u.pssBytes += line.mid(4).trimmed().split(' ').value(0).toLongLong() * 1024;
                any = true;
            } else if (line.startsWith("Rss:")) {
                u.rssBytes += line.mid(4).trimmed().split(' ').value(0).toLongLong() * 1024;
            }
        }
        if (any) {
            u.processes++;
            return;
        }
    }
    // Fallback: /proc/<pid>/status VmRSS
    QFile s(QStringLiteral("/proc/%1/status").arg(pid));
    if (s.open(QIODevice::ReadOnly)) {
        for (const QByteArray &line : s.readAll().split('\n'))
            if (line.startsWith("VmRSS:")) {
                const qint64 v = line.mid(6).trimmed().split(' ').value(0).toLongLong() * 1024;
                u.rssBytes += v;
                u.pssBytes += v;
                u.processes++;
            }
    }
}

// ---- GPU memory -----------------------------------------------------------------------
// NVIDIA: NVML is loaded at runtime (no build dependency). Other GPUs: DRM fdinfo.
namespace {
struct NvProc {
    unsigned int pid;
    unsigned long long usedGpuMemory;
    unsigned int gpuInstanceId;
    unsigned int computeInstanceId;
};
using nvmlInit_t = int (*)();
using nvmlCount_t = int (*)(unsigned int *);
using nvmlHandle_t = int (*)(unsigned int, void **);
using nvmlProcs_t = int (*)(void *, unsigned int *, NvProc *);
struct NvMem { unsigned long long total, free, used; };
using nvmlMem_t = int (*)(void *, NvMem *);

struct Nvml {
    bool tried = false, ok = false;
    nvmlCount_t count = nullptr;
    nvmlHandle_t handle = nullptr;
    nvmlProcs_t procs = nullptr;
    nvmlMem_t mem = nullptr;
    void init()
    {
        if (tried)
            return;
        tried = true;
        void *lib = dlopen("libnvidia-ml.so.1", RTLD_LAZY | RTLD_LOCAL);
        if (!lib)
            return;
        auto initFn = reinterpret_cast<nvmlInit_t>(dlsym(lib, "nvmlInit_v2"));
        count = reinterpret_cast<nvmlCount_t>(dlsym(lib, "nvmlDeviceGetCount_v2"));
        handle = reinterpret_cast<nvmlHandle_t>(dlsym(lib, "nvmlDeviceGetHandleByIndex_v2"));
        procs = reinterpret_cast<nvmlProcs_t>(dlsym(lib, "nvmlDeviceGetGraphicsRunningProcesses_v3"));
        if (!procs)
            procs = reinterpret_cast<nvmlProcs_t>(dlsym(lib, "nvmlDeviceGetGraphicsRunningProcesses_v2"));
        mem = reinterpret_cast<nvmlMem_t>(dlsym(lib, "nvmlDeviceGetMemoryInfo"));
        ok = initFn && count && handle && procs && initFn() == 0;
    }
};
Nvml g_nvml;
} // namespace

static qint64 nvidiaBytes(const QSet<pid_t> &pids, bool *known)
{
    g_nvml.init();
    *known = false;
    if (!g_nvml.ok)
        return 0;
    unsigned int devices = 0;
    if (g_nvml.count(&devices) != 0)
        return 0;
    qint64 total = 0;
    for (unsigned int d = 0; d < devices; ++d) {
        void *dev = nullptr;
        if (g_nvml.handle(d, &dev) != 0)
            continue;
        NvProc list[256];
        unsigned int n = 256;
        if (g_nvml.procs(dev, &n, list) != 0)
            continue;
        *known = true;
        for (unsigned int i = 0; i < n; ++i)
            if (pids.contains(pid_t(list[i].pid)) && list[i].usedGpuMemory != ~0ULL)
                total += qint64(list[i].usedGpuMemory);
    }
    return total;
}

static qint64 fdinfoBytes(const QList<pid_t> &pids, bool *known)
{
    *known = false;
    qint64 total = 0;
    QSet<QByteArray> clients;
    for (pid_t pid : pids) {
        QDir d(QStringLiteral("/proc/%1/fdinfo").arg(pid));
        for (const QString &fd : d.entryList(QDir::Files)) {
            QFile f(d.absoluteFilePath(fd));
            if (!f.open(QIODevice::ReadOnly))
                continue;
            const QByteArray content = f.read(4096);
            if (!content.contains("drm-client-id"))
                continue;
            QByteArray clientId;
            // Dedicated memory first (amdgpu "vram", Intel discrete "local0"/"vram0"); integrated
            // GPUs (Intel iGPU, AMD APU) only have system memory regions, used when nothing else is.
            qint64 dedicated = 0, shared = 0;
            auto value = [](const QByteArray &line) {
                const QList<QByteArray> parts = line.mid(line.indexOf(':') + 1).trimmed().split(' ');
                qint64 v = parts.value(0).toLongLong();
                const QByteArray unit = parts.value(1);
                if (unit == "KiB") v *= 1024;
                else if (unit == "MiB") v *= 1024 * 1024;
                else if (unit == "GiB") v *= 1024LL * 1024 * 1024;
                return v;
            };
            for (const QByteArray &line : content.split('\n')) {
                if (line.startsWith("drm-client-id:"))
                    clientId = line.mid(14).trimmed();
                else if (line.startsWith("drm-memory-vram:") || line.startsWith("drm-total-vram:")
                         || line.startsWith("drm-total-vram0:") || line.startsWith("drm-total-local0:"))
                    dedicated = qMax(dedicated, value(line));
                else if (line.startsWith("drm-total-system0:") || line.startsWith("drm-total-gtt:")
                         || line.startsWith("drm-memory-gtt:"))
                    shared = qMax(shared, value(line));
            }
            const qint64 bytes = dedicated > 0 ? dedicated : shared;
            if (!clientId.isEmpty() && !clients.contains(clientId)) {
                clients.insert(clientId);
                total += bytes;
                *known = true;
            }
        }
    }
    return total;
}

qint64 gpuBytesFor(const QList<pid_t> &pids)
{
    bool known = false;
    const QSet<pid_t> set(pids.begin(), pids.end());
    const qint64 nv = nvidiaBytes(set, &known);
    if (known && nv > 0)
        return nv;
    bool known2 = false;
    const qint64 fd = fdinfoBytes(pids, &known2);
    if (known2)
        return fd;
    return known ? nv : -1;
}

// AMD (amdgpu) reports whole-card VRAM in sysfs; summed over every card that has it.
static QVariantMap sysfsVram()
{
    double used = 0, total = 0;
    const QDir drm(QStringLiteral("/sys/class/drm"));
    for (const QString &card : drm.entryList({QStringLiteral("card*")}, QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (card.contains('-'))
            continue; // connectors (card0-DP-1)
        QFile u(drm.absoluteFilePath(card + "/device/mem_info_vram_used"));
        QFile t(drm.absoluteFilePath(card + "/device/mem_info_vram_total"));
        if (!u.open(QIODevice::ReadOnly) || !t.open(QIODevice::ReadOnly))
            continue;
        used += u.readAll().trimmed().toDouble();
        total += t.readAll().trimmed().toDouble();
    }
    if (total <= 0)
        return {};
    return {{"used", used}, {"total", total}};
}

QVariantMap gpuDevice()
{
    g_nvml.init();
    if (!g_nvml.ok || !g_nvml.mem)
        return sysfsVram();
    unsigned int devices = 0;
    if (g_nvml.count(&devices) != 0)
        return {};
    double used = 0, total = 0;
    for (unsigned int d = 0; d < devices; ++d) {
        void *dev = nullptr;
        NvMem m{};
        if (g_nvml.handle(d, &dev) == 0 && g_nvml.mem(dev, &m) == 0) {
            used += double(m.used);
            total += double(m.total);
        }
    }
    return {{"used", used}, {"total", total}};
}

Usage measureTree(pid_t root)
{
    Usage u;
    const QList<pid_t> pids = processTree(root);
    for (pid_t p : pids)
        addProcess(p, u);
    u.gpuBytes = gpuBytesFor(pids);
    return u;
}

Usage measureSelf()
{
    Usage u;
    addProcess(getpid(), u);
    u.gpuBytes = gpuBytesFor({getpid()});
    return u;
}

QVariantMap toMap(const Usage &u)
{
    return {{"pss", double(u.pssBytes)}, {"rss", double(u.rssBytes)}, {"gpu", double(u.gpuBytes)},
            {"processes", u.processes}};
}

} // namespace MemoryProbe
