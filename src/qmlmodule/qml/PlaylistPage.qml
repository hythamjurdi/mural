import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import io.github.hythamjurdi.mural

// Rotate through wallpapers on a timer, shuffled, or by time of day.
ColumnLayout {
    id: page
    property var cfgRoot
    spacing: 8

    readonly property var items: Array.isArray(cfgRoot.cfg_Playlist) ? cfgRoot.cfg_Playlist : []
    function setItems(a) { cfgRoot.cfg_Playlist = a }
    property var schedule: {
        try { return JSON.parse(cfgRoot.cfg_PlaylistSchedule || "[]") } catch (e) { return [] }
    }
    function setSchedule(s) { cfgRoot.cfg_PlaylistSchedule = JSON.stringify(s) }

    CheckBox {
        text: "Use a playlist on this screen"
        checked: page.cfgRoot.cfg_PlaylistEnabled
        onToggled: page.cfgRoot.cfg_PlaylistEnabled = checked
    }

    FormRow {
        label: "Change wallpaper"
        enabled: page.cfgRoot.cfg_PlaylistEnabled
        ComboBox {
            implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
            model: ["Every few minutes", "By time of day"]
            currentIndex: page.cfgRoot.cfg_PlaylistMode
            onActivated: (i) => page.cfgRoot.cfg_PlaylistMode = i
        }
    }
    FormRow {
        label: "Interval"
        visible: page.cfgRoot.cfg_PlaylistMode === 0
        enabled: page.cfgRoot.cfg_PlaylistEnabled
        SpinBox { from: 1; to: 1440; value: page.cfgRoot.cfg_PlaylistIntervalMin; editable: true; onValueModified: page.cfgRoot.cfg_PlaylistIntervalMin = value }
        Label { text: "minutes" }
        CheckBox { text: "Shuffle"; checked: page.cfgRoot.cfg_PlaylistShuffle; onToggled: page.cfgRoot.cfg_PlaylistShuffle = checked }
        CheckBox {
            text: "Don't advance while paused/stopped"
            checked: page.cfgRoot.cfg_PlaylistPauseWhenHidden
            onToggled: page.cfgRoot.cfg_PlaylistPauseWhenHidden = checked
        }
    }

    FormSection {
        title: page.cfgRoot.cfg_PlaylistMode === 1 ? "Schedule" : "Wallpapers in this playlist"
        description: page.cfgRoot.cfg_PlaylistMode === 1
                     ? "Each wallpaper starts at its time and plays until the next entry."
                     : "Add wallpapers from the Wallpaper tab (right-click → Add to playlist)."
    }

    ListView {
        id: list
        visible: page.cfgRoot.cfg_PlaylistMode === 0
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.minimumHeight: 220
        clip: true
        model: page.items
        delegate: ItemDelegate {
            id: d
            required property string modelData
            required property int index
            width: list.width
            readonly property var info: Mural.readProject(modelData)
            contentItem: RowLayout {
                Image { source: d.info.preview || ""; sourceSize: Qt.size(96, 54); Layout.preferredWidth: 96; Layout.preferredHeight: 54; fillMode: Image.PreserveAspectCrop; asynchronous: true }
                Label { text: (d.index + 1) + ".  " + (d.info.title || d.modelData); Layout.fillWidth: true; elide: Text.ElideRight }
                ToolButton { icon.name: "go-up"; enabled: d.index > 0; onClicked: { const a = page.items.slice(); a.splice(d.index - 1, 0, a.splice(d.index, 1)[0]); page.setItems(a) } }
                ToolButton { icon.name: "go-down"; enabled: d.index < page.items.length - 1; onClicked: { const a = page.items.slice(); a.splice(d.index + 1, 0, a.splice(d.index, 1)[0]); page.setItems(a) } }
                ToolButton { icon.name: "list-remove"; onClicked: { const a = page.items.slice(); a.splice(d.index, 1); page.setItems(a) } }
            }
        }
        Label { anchors.centerIn: parent; visible: list.count === 0; text: "Playlist is empty"; opacity: 0.6 }
    }

    ColumnLayout {
        visible: page.cfgRoot.cfg_PlaylistMode === 1
        Layout.fillWidth: true
        Repeater {
            model: page.schedule
            delegate: RowLayout {
                id: srow
                required property var modelData
                required property int index
                TextField {
                    text: srow.modelData.time || "08:00"
                    inputMask: "99:99"
                    Layout.preferredWidth: 80
                    onEditingFinished: { const s = page.schedule.slice(); s[srow.index] = { time: text, path: srow.modelData.path }; page.setSchedule(s) }
                }
                ComboBox {
                    implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
                    Layout.fillWidth: true
                    model: page.items.map(p => Mural.readProject(p).title || p)
                    currentIndex: Math.max(0, page.items.indexOf(srow.modelData.path))
                    onActivated: (i) => { const s = page.schedule.slice(); s[srow.index] = { time: srow.modelData.time, path: page.items[i] }; page.setSchedule(s) }
                }
                ToolButton { icon.name: "list-remove"; onClicked: { const s = page.schedule.slice(); s.splice(srow.index, 1); page.setSchedule(s) } }
            }
        }
        Button {
            text: "Add time slot"
            enabled: page.items.length > 0
            onClicked: { const s = page.schedule.slice(); s.push({ time: "08:00", path: page.items[0] }); page.setSchedule(s) }
        }
        Label { visible: page.items.length === 0; text: "Add wallpapers to the playlist first (Wallpaper tab → right-click → Add to playlist)."; opacity: 0.7 }
    }
}
