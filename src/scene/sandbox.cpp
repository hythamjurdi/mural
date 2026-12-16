#include "sandbox.h"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

#include <cerrno>
#include <cstdint>
#include <fcntl.h>
#if __has_include(<linux/landlock.h>)
#include <linux/landlock.h>
#define MURAL_HAVE_LANDLOCK 1
#else
#define MURAL_HAVE_LANDLOCK 0
#endif
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#if MURAL_HAVE_LANDLOCK
#ifndef LANDLOCK_ACCESS_FS_REFER
#define LANDLOCK_ACCESS_FS_REFER (1ULL << 13)
#endif
#ifndef LANDLOCK_ACCESS_FS_TRUNCATE
#define LANDLOCK_ACCESS_FS_TRUNCATE (1ULL << 14)
#endif
#ifndef LANDLOCK_ACCESS_NET_BIND_TCP
#define LANDLOCK_ACCESS_NET_BIND_TCP (1ULL << 0)
#define LANDLOCK_ACCESS_NET_CONNECT_TCP (1ULL << 1)
#endif

namespace
{
// own struct for the ruleset attributes: the headers of older systems lack the net field
struct RulesetAttr {
    uint64_t handled_access_fs;
    uint64_t handled_access_net;
};

constexpr uint64_t kRead = LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR;
constexpr uint64_t kExec = LANDLOCK_ACCESS_FS_EXECUTE;
constexpr uint64_t kWrite = LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_REMOVE_DIR | LANDLOCK_ACCESS_FS_REMOVE_FILE
    | LANDLOCK_ACCESS_FS_MAKE_CHAR | LANDLOCK_ACCESS_FS_MAKE_DIR | LANDLOCK_ACCESS_FS_MAKE_REG | LANDLOCK_ACCESS_FS_MAKE_SOCK
    | LANDLOCK_ACCESS_FS_MAKE_FIFO | LANDLOCK_ACCESS_FS_MAKE_BLOCK | LANDLOCK_ACCESS_FS_MAKE_SYM | LANDLOCK_ACCESS_FS_REFER
    | LANDLOCK_ACCESS_FS_TRUNCATE;
constexpr uint64_t kFileOnly = LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_EXECUTE
    | LANDLOCK_ACCESS_FS_TRUNCATE;

uint64_t g_handled = 0;

void allow(int ruleset, const QString &path, uint64_t access)
{
    if (path.isEmpty())
        return;
    const int fd = open(QFile::encodeName(path).constData(), O_PATH | O_CLOEXEC);
    if (fd < 0)
        return; // not there: nothing to allow
    struct stat st {};
    if (fstat(fd, &st) == 0 && !S_ISDIR(st.st_mode))
        access &= kFileOnly;
    struct landlock_path_beneath_attr pb {};
    pb.allowed_access = access & g_handled;
    pb.parent_fd = fd;
    if (pb.allowed_access)
        syscall(SYS_landlock_add_rule, ruleset, LANDLOCK_RULE_PATH_BENEATH, &pb, 0);
    close(fd);
}
} // namespace

int ApplyRendererSandbox(const QStringList &extraReadPaths, bool webPorts)
{
    const long abi = syscall(SYS_landlock_create_ruleset, nullptr, 0, LANDLOCK_CREATE_RULESET_VERSION);
    if (abi < 1)
        return 0;

    g_handled = kRead | kExec | kWrite;
    if (abi < 2)
        g_handled &= ~LANDLOCK_ACCESS_FS_REFER;
    if (abi < 3)
        g_handled &= ~LANDLOCK_ACCESS_FS_TRUNCATE;
    RulesetAttr attr {g_handled, abi >= 4 ? (LANDLOCK_ACCESS_NET_BIND_TCP | LANDLOCK_ACCESS_NET_CONNECT_TCP) : 0};
    const int rs = (int)syscall(SYS_landlock_create_ruleset, &attr, abi >= 4 ? sizeof(RulesetAttr) : sizeof(uint64_t), 0);
    if (rs < 0)
        return -1;

    const QString home = QDir::homePath();
    const QString cache = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
    const QString config = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    const QString data = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);

    // the system: programs, libraries, drivers, settings, devices
    for (const char *p : {"/usr", "/opt", "/nix", "/gnu", "/lib", "/lib64", "/bin", "/sbin", "/app"})
        allow(rs, QString::fromLatin1(p), kRead | kExec);
    for (const char *p : {"/etc", "/sys", "/var/lib/flatpak/exports", "/var/cache/fontconfig", "/var/lib/dbus", "/run"})
        allow(rs, QString::fromLatin1(p), kRead);
    for (const char *p : {"/dev", "/tmp", "/dev/shm", "/var/tmp", "/proc/self", "/proc/thread-self"})
        allow(rs, QString::fromLatin1(p), kRead | kWrite);
    // system-wide /proc entries, but not other programs' (their environment variables and
    // command lines can hold secrets)
    for (const char *p : {"/proc/cpuinfo", "/proc/meminfo", "/proc/stat", "/proc/sys", "/proc/driver", "/proc/filesystems",
                          "/proc/version", "/proc/loadavg", "/proc/uptime", "/proc/devices", "/proc/modules", "/proc/bus",
                          "/proc/interrupts", "/proc/pressure", "/proc/mounts", "/proc/cgroups", "/proc/swaps", "/proc/zoneinfo",
                          "/proc/vmstat", "/proc/sysvipc"})
        allow(rs, QString::fromLatin1(p), kRead);
    allow(rs, runtime, kRead | kWrite); // Wayland, PipeWire/Pulse sockets, the video scene folder

    // what a Qt/KDE app reads from home: themes, fonts, icons, GPU layers, sound settings
    for (const QString &f : {QStringLiteral("kdeglobals"), QStringLiteral("kdedefaults"), QStringLiteral("fontconfig"),
                             QStringLiteral("Trolltech.conf"), QStringLiteral("QtProject.conf"), QStringLiteral("qt6ct"),
                             QStringLiteral("gtk-3.0"), QStringLiteral("pulse"), QStringLiteral("kcminputrc"),
                             QStringLiteral("plasma-localerc"), QStringLiteral("breezerc"),
                             QStringLiteral("vulkan"), QStringLiteral("MangoHud")})
        allow(rs, config + QLatin1Char('/') + f, kRead);
    for (const QString &d : {QStringLiteral("fonts"), QStringLiteral("icons"), QStringLiteral("vulkan"), QStringLiteral("color-schemes"),
                             QStringLiteral("mime"), QStringLiteral("flatpak/exports"), QStringLiteral("themes")})
        allow(rs, data + QLatin1Char('/') + d, kRead);
    for (const QString &d : {QStringLiteral(".fonts"), QStringLiteral(".icons"), QStringLiteral(".Xauthority")})
        allow(rs, home + QLatin1Char('/') + d, kRead);

    // caches the renderer, Qt and the GPU drivers write (made first, so the rules can name them)
    for (const QString &d : {QStringLiteral("wescene-renderer"), QStringLiteral("mural-scene"), QStringLiteral("nvidia"),
                             QStringLiteral("mesa_shader_cache"), QStringLiteral("mesa_shader_cache_db"),
                             QStringLiteral("radv_builtin_shaders"), QStringLiteral("fontconfig"), QStringLiteral("qtshadercache"),
                             QStringLiteral("AMD"), QStringLiteral("Intel")}) {
        const QString p = cache + QLatin1Char('/') + d;
        if (d == QLatin1String("wescene-renderer") || d == QLatin1String("mural-scene"))
            QDir().mkpath(p);
        allow(rs, p, kRead | kWrite);
    }
    for (const QString &f : QDir(cache).entryList({QStringLiteral("qtshadercache*"), QStringLiteral("mesa*")}, QDir::Dirs | QDir::NoDotAndDotDot))
        allow(rs, cache + QLatin1Char('/') + f, kRead | kWrite);
    allow(rs, home + QStringLiteral("/.nv"), kRead | kWrite);

    // the wallpaper itself, Wallpaper Engine's assets, other workshop items it uses
    for (const QString &p : extraReadPaths)
        allow(rs, p, kRead);

    if (webPorts && abi >= 4) {
        for (uint64_t port : {80u, 443u, 53u}) {
            struct {
                uint64_t allowed_access;
                uint64_t port;
            } __attribute__((packed)) np {LANDLOCK_ACCESS_NET_CONNECT_TCP, port};
            syscall(SYS_landlock_add_rule, rs, 2 /* LANDLOCK_RULE_NET_PORT */, &np, 0);
        }
    }

    prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
    const int r = (int)syscall(SYS_landlock_restrict_self, rs, 0);
    close(rs);
    return r == 0 ? (int)abi : -1;
}
#else
int ApplyRendererSandbox(const QStringList &, bool)
{
    return 0; // built without Landlock headers
}
#endif
