import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import io.github.hythamjurdi.mural

// Which Mural entries the desktop's right-click menu shows, and in what order.
// Stored as the ordered list of shown entry ids in cfg_MenuItems.
ColumnLayout {
    id: page
    property var cfgRoot
    spacing: 8

    readonly property var catalog: [
        { id: "pause",    label: "Pause / resume wallpaper", icon: "media-playback-pause" },
        { id: "next",     label: "Next wallpaper", icon: "go-next", help: "From the playlist, or the next one in your library" },
        { id: "previous", label: "Previous wallpaper", icon: "go-previous" },
        { id: "random",   label: "Random wallpaper", icon: "randomize" },
        { id: "mute",     label: "Mute / unmute", icon: "audio-volume-muted", help: "Only shown while wallpaper sound is on" },
        { id: "stats",    label: "Live stats", icon: "utilities-system-monitor", help: "Opens the live monitor: RAM, VRAM and CPU for each wallpaper" },
        { id: "ram",      label: "RAM usage in the menu", icon: "utilities-system-monitor", help: "Shows this screen's wallpaper RAM and VRAM right in the menu (makes it wider); click it for the live monitor" },
        { id: "reload",   label: "Reload wallpaper", icon: "view-refresh", help: "Restarts the wallpaper's renderer" },
        { id: "folder",   label: "Open wallpaper folder", icon: "folder-open" },
        { id: "workshop", label: "Open in Workshop", icon: "internet-services", help: "Only shown for Workshop wallpapers" },
        { id: "browse",   label: "Browse wallpapers…", icon: "preferences-desktop-wallpaper", help: "Opens the Mural app" }
    ]
    readonly property var defaults: ["pause", "next", "random", "mute", "stats", "workshop", "browse"]

    function info(id) {
        for (const c of catalog) if (c.id === id) return c
        return null
    }
    function shownList() {
        const v = page.cfgRoot ? page.cfgRoot.cfg_MenuItems : undefined
        return v === undefined || v === null ? defaults.slice() : Array.from(v).filter(id => info(id) !== null)
    }
    // rows: shown entries in their order, then hidden ones
    property var rows: []
    function rebuild() {
        const shown = shownList()
        const r = shown.map(id => ({ id: id, shown: true }))
        for (const c of catalog) if (shown.indexOf(c.id) < 0) r.push({ id: c.id, shown: false })
        rows = r
    }
    function store(r) {
        rows = r
        page.cfgRoot.cfg_MenuItems = r.filter(x => x.shown).map(x => x.id)
    }
    function toggle(i, on) {
        const r = rows.slice()
        r[i] = { id: r[i].id, shown: on }
        store(r)
    }
    function move(i, d) {
        const j = i + d
        if (j < 0 || j >= rows.length) return
        const r = rows.slice()
        const t = r[i]; r[i] = r[j]; r[j] = t
        store(r)
    }
    Component.onCompleted: rebuild()

    FormSection {
        title: "Desktop right-click menu"
        description: "Choose which Mural entries appear when you right-click the desktop, and their order (top to bottom). Plasma's own entries are not affected. Changes apply when you press Apply."
    }

    Repeater {
        model: page.rows
        delegate: RowLayout {
            required property var modelData
            required property int index
            readonly property var meta: page.info(modelData.id)
            Layout.fillWidth: true
            Layout.leftMargin: 12
            spacing: 6
            ToolButton {
                text: "▲"
                enabled: index > 0
                onClicked: page.move(index, -1)
                ToolTip.visible: hovered; ToolTip.text: "Move up"
            }
            ToolButton {
                text: "▼"
                enabled: index < page.rows.length - 1
                onClicked: page.move(index, 1)
                ToolTip.visible: hovered; ToolTip.text: "Move down"
            }
            CheckBox {
                checked: modelData.shown
                icon.name: meta ? meta.icon : ""
                text: meta ? meta.label : modelData.id
                onToggled: page.toggle(index, checked)
            }
            Label {
                visible: !!(meta && meta.help)
                text: meta && meta.help ? meta.help : ""
                opacity: 0.6
                font.pixelSize: 11
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
        }
    }

    RowLayout {
        Layout.topMargin: 8
        Layout.leftMargin: 12
        Button {
            text: "Reset to default"
            icon.name: "edit-undo"
            onClicked: {
                page.cfgRoot.cfg_MenuItems = page.defaults.slice()
                page.rebuild()
            }
        }
        Button {
            text: "Hide all Mural entries"
            onClicked: page.store(page.rows.map(x => ({ id: x.id, shown: false })))
        }
    }
}
