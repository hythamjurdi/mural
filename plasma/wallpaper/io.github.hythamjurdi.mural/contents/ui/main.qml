import QtQuick
import QtQuick.Window
import org.kde.plasma.plasmoid
import org.kde.plasma.core as PlasmaCore
import io.github.hythamjurdi.mural as Mural

WallpaperItem {
    id: root

    function writeConfig(key, value) {
        root.configuration[key] = value
        if (typeof root.configuration.writeConfig === "function")
            root.configuration.writeConfig()
    }

    WindowMonitor {
        id: monitor
        cfg: root.configuration
        screenRect: Qt.rect(Screen.virtualX, Screen.virtualY, Screen.width, Screen.height)
    }

    Mural.WallpaperView {
        id: view
        anchors.fill: parent
        cfg: root.configuration
        screenName: Screen.name || ("screen-" + Screen.virtualX)
        policyAction: monitor.action
        policyReason: monitor.reason
        onWriteConfig: (key, value) => root.writeConfig(key, value)
    }

    // ---- Mouse for scenes (option, off by default) ----
    // Wallpapers sit below the desktop's icon grid, so they never see the mouse. When the option
    // is on, a passive listener is placed inside that grid: it watches the pointer over empty
    // desktop and clicks without taking them from the desktop (icons, selection still work).
    readonly property bool sceneMouse: !!root.configuration.SceneMouse
    property Item mouseHook: null

    function findItem(item, prefix) {
        if (!item) return null
        if (String(item).startsWith(prefix)) return item
        const kids = item.children || []
        for (let i = 0; i < kids.length; i++) {
            const hit = findItem(kids[i], prefix)
            if (hit) return hit
        }
        return null
    }
    function installMouseHook() {
        removeMouseHook()
        if (!sceneMouse || !root.Window.window) return false
        const area = findItem(root.Window.window.contentItem, "MouseEventListener")
        const grid = area ? findItem(area, "QQuickGridView") : null
        if (!grid) return false
        mouseHook = mouseHookComponent.createObject(grid)
        return mouseHook !== null
    }
    function removeMouseHook() {
        if (mouseHook) mouseHook.destroy()
        mouseHook = null
    }
    onSceneMouseChanged: sceneMouse ? hookRetry.restart() : removeMouseHook()
    Component.onCompleted: if (sceneMouse) hookRetry.restart()
    Component.onDestruction: removeMouseHook()
    Timer {
        // the desktop's icon grid is created after the wallpaper
        id: hookRetry
        interval: 1000
        repeat: true
        property int tries: 0
        onTriggered: if (root.installMouseHook() || ++tries > 30) { stop(); tries = 0 }
    }
    Component {
        id: mouseHookComponent
        Item {
            z: -1
            anchors.fill: parent
            HoverHandler {
                onPointChanged: if (hovered) {
                    const p = point.scenePosition
                    view.pointerAt(p.x, p.y)
                }
            }
            TapHandler {
                acceptedButtons: Qt.LeftButton
                gesturePolicy: TapHandler.DragThreshold   // passive: the desktop keeps the click
                grabPermissions: PointerHandler.ApprovesTakeOverByAnything
                onTapped: (eventPoint) => view.clickAt(eventPoint.scenePosition.x, eventPoint.scenePosition.y)
            }
        }
    }

    // Accent colour from the wallpaper's scheme colour (Plasma's "accent colour from wallpaper")
    accentColor: root.configuration.AccentFromWallpaper && view.accentColor.a > 0 ? view.accentColor : "transparent"

    // ---- Desktop right-click menu (which entries and their order: settings → Right-click menu) ----
    readonly property var defaultMenuItems: ["pause", "next", "random", "mute", "stats", "workshop", "browse"]
    readonly property var menuItems: {
        const v = root.configuration.MenuItems
        return v === undefined || v === null ? defaultMenuItems : Array.from(v)
    }
    readonly property var menuActions: ({
        pause: pauseAction, next: nextAction, previous: previousAction, random: randomAction,
        mute: muteAction, stats: statsAction, ram: ramAction, reload: reloadAction, folder: folderAction,
        workshop: workshopAction, browse: browseAction
    })
    contextualActions: menuItems.map(id => menuActions[id]).filter(a => !!a)

    // RAM entry: kept fresh (every 5 s, a quick read of /proc) only while it is in the menu
    readonly property bool showRam: menuItems.indexOf("ram") >= 0
    Timer {
        interval: 5000
        repeat: true
        running: root.showRam
        triggeredOnStart: true
        onTriggered: view.refreshMemory()
    }
    readonly property string ramText: {
        const m = view.memory
        if (!m || m.pss === undefined) return "Wallpaper RAM: nothing running"
        const all = Mural.Mural.wallpaperMemory()
        let t = "Wallpaper RAM: " + Mural.Mural.formatBytes(m.pss)
        if (m.gpu !== undefined && m.gpu >= 0) t += " · VRAM " + Mural.Mural.formatBytes(m.gpu)
        if (all.screens > 1) t += "  (all screens: " + Mural.Mural.formatBytes(all.pss) + ")"
        return t
    }
    property var memWindow: null
    Component { id: memComponent; Mural.MemoryWindow {} }
    function openMemory() {
        if (!memWindow) memWindow = memComponent.createObject(root)
        memWindow.show()
        memWindow.raise()
        memWindow.requestActivate()
    }

    PlasmaCore.Action {
        id: pauseAction
        text: view.effectiveAction === 0 ? "Pause wallpaper" : "Resume wallpaper"
        icon.name: view.effectiveAction === 0 ? "media-playback-pause" : "media-playback-start"
        onTriggered: view.controller.togglePauseRequested()
    }
    PlasmaCore.Action {
        id: nextAction
        text: "Next wallpaper"
        icon.name: "go-next"
        onTriggered: view.next()
    }
    PlasmaCore.Action {
        id: previousAction
        text: "Previous wallpaper"
        icon.name: "go-previous"
        onTriggered: view.previous()
    }
    PlasmaCore.Action {
        id: randomAction
        text: "Random wallpaper"
        icon.name: "randomize"
        onTriggered: view.random()
    }
    PlasmaCore.Action {
        id: muteAction
        text: view.userMuted ? "Unmute wallpaper" : "Mute wallpaper"
        icon.name: view.userMuted ? "audio-volume-high" : "audio-volume-muted"
        visible: !!root.configuration.AudioEnabled
        onTriggered: view.userMuted = !view.userMuted
    }
    PlasmaCore.Action {
        id: statsAction
        text: "Live stats"
        icon.name: "utilities-system-monitor"
        onTriggered: root.openMemory()
    }
    PlasmaCore.Action {
        id: ramAction
        text: root.ramText
        icon.name: "utilities-system-monitor"
        onTriggered: root.openMemory()
    }
    PlasmaCore.Action {
        id: reloadAction
        text: "Reload wallpaper"
        icon.name: "view-refresh"
        onTriggered: view.reload()
    }
    PlasmaCore.Action {
        id: folderAction
        text: "Open wallpaper folder"
        icon.name: "folder-open"
        visible: !!(view.project && view.project.path)
        onTriggered: view.openFolder()
    }
    PlasmaCore.Action {
        id: workshopAction
        text: "Open in Workshop"
        icon.name: "internet-services"
        visible: !!(view.project && view.project.workshopId && view.project.workshopId !== "0")
        onTriggered: Mural.WorkshopApi.openInSteam(view.project.workshopId)
    }
    PlasmaCore.Action {
        id: browseAction
        text: "Browse wallpapers…"
        icon.name: "preferences-desktop-wallpaper"
        onTriggered: Mural.Mural.launchApp("browse")
    }
}
