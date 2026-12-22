import QtQuick
import org.kde.taskmanager as TaskManager

// Watches windows to decide whether this screen's wallpaper should keep playing, pause or stop.
// Covers true fullscreen, borderless "fake" fullscreen (window covering the whole screen),
// maximized windows, running games and user-defined per-app rules.
Item {
    id: mon

    property var cfg
    property rect screenRect: Qt.rect(0, 0, 0, 0)

    readonly property int action: _action      // 0 play, 1 pause, 2 stop
    readonly property string reason: _reason
    property int _action: 0
    property string _reason: ""

    function c(key, def) {
        const v = cfg ? cfg[key] : undefined
        return (v === undefined || v === null || v === "") ? def : v
    }
    function list(key, def) {
        const v = c(key, def)
        if (Array.isArray(v)) return v
        return String(v).split(",").map(s => s.trim()).filter(s => s.length > 0)
    }

    TaskManager.VirtualDesktopInfo { id: desktops }
    TaskManager.ActivityInfo { id: activities }

    // Windows on the current desktop + activity (what can actually cover the wallpaper)
    TaskManager.TasksModel {
        id: visibleTasks
        sortMode: TaskManager.TasksModel.SortDisabled
        groupMode: TaskManager.TasksModel.GroupDisabled
        virtualDesktop: desktops.currentDesktop
        activity: activities.currentActivity
        filterByVirtualDesktop: true
        filterByActivity: true
        filterByScreen: false
        onDataChanged: mon.schedule()
        onCountChanged: mon.schedule()
        onRowsInserted: mon.schedule()
        onRowsRemoved: mon.schedule()
    }
    // Every window anywhere (for "a game is running" and per-app rules)
    TaskManager.TasksModel {
        id: allTasks
        sortMode: TaskManager.TasksModel.SortDisabled
        groupMode: TaskManager.TasksModel.GroupDisabled
        filterByVirtualDesktop: false
        filterByActivity: false
        filterByScreen: false
        onDataChanged: mon.schedule()
        onCountChanged: mon.schedule()
    }

    Timer { id: debounce; interval: 120; onTriggered: mon.evaluate() }
    function schedule() { debounce.restart() }
    onCfgChanged: schedule()
    onScreenRectChanged: schedule()
    Component.onCompleted: schedule()
    // configuration edits don't always notify: re-evaluate occasionally
    Timer { interval: 3000; running: true; repeat: true; onTriggered: mon.evaluate() }


    function sameScreen(a, b) {
        return a && b && Math.abs(a.x - b.x) < 2 && Math.abs(a.y - b.y) < 2 && Math.abs(a.width - b.width) < 2 && Math.abs(a.height - b.height) < 2
    }
    function covers(g, s) {
        const tol = 3
        return g && s && g.width > 0 && g.x <= s.x + tol && g.y <= s.y + tol
            && g.x + g.width >= s.x + s.width - tol && g.y + g.height >= s.y + s.height - tol
    }
    function matches(appId, appName, patterns) {
        const a = (appId || "").toLowerCase(), n = (appName || "").toLowerCase()
        for (const p of patterns) {
            const q = String(p).toLowerCase().trim()
            if (q && (a.startsWith(q) || a.indexOf(q) >= 0 || n.indexOf(q) >= 0)) return true
        }
        return false
    }

    // KDE overlays that cover the screen for a moment and are never "fullscreen apps":
    // screenshot overlay, KRunner, logout screen, portal pickers, polkit prompts, emoji picker…
    readonly property var builtinIgnored: [
        "org.kde.spectacle", "spectacle", "org.kde.krunner", "krunner", "org.kde.plasmashell",
        "ksmserver-logout-greeter", "org.kde.ksmserver", "org.kde.kwin", "kwin_wayland",
        "xdg-desktop-portal-kde", "org.freedesktop.impl.portal", "org.kde.polkit-kde-authentication-agent-1",
        "org.kde.plasma.emojier", "org.kde.kscreen", "org.kde.kscreenlocker_greet", "kscreenlocker_greet",
        "org.kde.plasma-systemmonitor.overlay", "org.kde.plasma.screenshot"
    ]

    function evaluate() {
        const ignored = builtinIgnored.concat(list("IgnoredApps", []))
        const borderless = c("BorderlessCountsAsFullscreen", true)
        const onlyActive = c("OnlyActiveFullscreen", false)
        let fsHere = false, fsElse = false, maxHere = false, maxElse = false
        let fsName = ""

        for (let i = 0; i < visibleTasks.count; ++i) {
            const idx = visibleTasks.index(i, 0)
            if (!visibleTasks.data(idx, TaskManager.AbstractTasksModel.IsWindow)) continue
            if (visibleTasks.data(idx, TaskManager.AbstractTasksModel.IsMinimized) || visibleTasks.data(idx, TaskManager.AbstractTasksModel.IsHidden)) continue
            const appId = visibleTasks.data(idx, TaskManager.AbstractTasksModel.AppId) || ""
            const appName = visibleTasks.data(idx, TaskManager.AbstractTasksModel.AppName) || ""
            if (appId === "org.kde.plasmashell" || matches(appId, appName, ignored)) continue
            const active = visibleTasks.data(idx, TaskManager.AbstractTasksModel.IsActive)
            const geo = visibleTasks.data(idx, TaskManager.AbstractTasksModel.Geometry)
            const scr = visibleTasks.data(idx, TaskManager.AbstractTasksModel.ScreenGeometry)
            const here = sameScreen(scr, screenRect)
            const maximized = visibleTasks.data(idx, TaskManager.AbstractTasksModel.IsMaximized)
            // a maximized window covers the whole screen too when that screen has no panel; it is
            // still just maximized (handled below), not borderless "fake" fullscreen
            const realFs = visibleTasks.data(idx, TaskManager.AbstractTasksModel.IsFullScreen)
            const isFs = realFs || (borderless && !maximized && covers(geo, scr))
            if (isFs && (!onlyActive || active)) {
                if (here) {
                    fsHere = true
                    // say which check matched, so a wrong match can be told apart in muralctl diag
                    fsName = (appName || appId) + (realFs ? "" : " (borderless window covering the screen, "
                        + Math.round(geo.width) + "x" + Math.round(geo.height) + " at " + Math.round(geo.x) + "," + Math.round(geo.y) + ")")
                } else fsElse = true
            } else if (maximized) {
                if (here) maxHere = true; else maxElse = true
            }
        }

        // Games / app rules (any desktop)
        const games = list("GameAppIds", ["steam_app_", "gamescope"])
        let rules = []
        try { rules = JSON.parse(c("AppRules", "[]")) } catch (e) { rules = [] }
        let gameRunning = false, gameName = "", ruleAction = 0, ruleName = ""
        for (let i = 0; i < allTasks.count; ++i) {
            const idx = allTasks.index(i, 0)
            if (!allTasks.data(idx, TaskManager.AbstractTasksModel.IsWindow)) continue
            const appId = allTasks.data(idx, TaskManager.AbstractTasksModel.AppId) || ""
            const appName = allTasks.data(idx, TaskManager.AbstractTasksModel.AppName) || ""
            if (matches(appId, appName, games)) { gameRunning = true; gameName = appName || appId }
            for (const r of rules) {
                if (!r || !r.match) continue
                if (r.onlyWhenFocused && !allTasks.data(idx, TaskManager.AbstractTasksModel.IsActive)) continue
                if (matches(appId, appName, [r.match]) && (r.action || 0) > ruleAction) {
                    ruleAction = r.action || 0
                    ruleName = appName || appId
                }
            }
        }

        let a = 0, why = ""
        const take = (act, text) => { if (act > a) { a = act; why = text } }
        if (fsHere) take(c("ActionFullscreenThis", 2), "Fullscreen: " + fsName)
        if (fsElse) take(c("ActionFullscreenOther", 2), "Fullscreen app on another screen")
        if (maxHere) take(c("ActionMaximizedThis", 0), "Maximized window")
        if (maxElse) take(c("ActionMaximizedOther", 0), "Maximized window on another screen")
        if (gameRunning) take(c("ActionGameRunning", 0), "Game running: " + gameName)
        if (ruleAction > 0) take(ruleAction, "Rule: " + ruleName)
        _action = a
        _reason = why
    }
}
