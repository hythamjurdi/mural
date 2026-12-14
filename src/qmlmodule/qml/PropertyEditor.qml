import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import io.github.hythamjurdi.mural

// Edits a wallpaper's own customisation options (colours, sliders, toggles, lists…).
// Values are saved per wallpaper and applied live to every screen showing it.
ColumnLayout {
    id: editor
    property string path: ""
    readonly property var project: path ? Mural.readProject(path) : ({})
    readonly property string wallpaperId: project.id || ""
    property var values: ({})
    spacing: 8

    function reload() { values = wallpaperId ? Mural.userProperties(wallpaperId) : ({}) }
    onWallpaperIdChanged: reload()
    Connections { target: Mural; function onUserPropertiesChanged(id) { if (!id || id === editor.wallpaperId) editor.reload() } }

    function valueOf(p) { return values[p.key] !== undefined ? values[p.key] : p.value }
    function set(key, v) { Mural.setUserProperty(wallpaperId, key, v) }

    // Wallpaper Engine conditions look like "showclock.value == true && mode.value == 2"
    function visibleFor(p) {
        if (!p.condition) return true
        try {
            const props = project.properties || []
            const keys = [], args = []
            for (const q of props) {
                if (!/^[A-Za-z_$][A-Za-z0-9_$]*$/.test(q.key)) continue
                keys.push(q.key); args.push({ value: valueOf(q) })
            }
            const fn = new Function(...keys, "return (" + p.condition + ");")
            return !!fn(...args)
        } catch (e) { return true }
    }

    RowLayout {
        visible: editor.project.type === "scene" && Mural.environment().sceneRenderer !== ""   // only if linux-wallpaperengine is installed
        spacing: 16
        Label { text: "Render this scene with"; Layout.preferredWidth: 220; horizontalAlignment: Text.AlignRight }
        ComboBox {
            implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
            model: ["This screen's default", "linux-wallpaperengine", "Mural"]
            currentIndex: editor.values["__mural_sceneEngine"] !== undefined ? Number(editor.values["__mural_sceneEngine"]) : 0
            onActivated: (i) => editor.set("__mural_sceneEngine", i)
        }
    }

    Label {
        visible: !editor.project.valid
        text: "Select a wallpaper in the Wallpaper tab first."
        opacity: 0.7
    }
    Label {
        visible: !!(editor.project.valid && editor.project.type !== "scene" && (!editor.project.properties || editor.project.properties.length === 0))
        text: "“" + (editor.project.title || "") + "” has no customisation options."
        opacity: 0.7
    }

    RowLayout {
        visible: !!(editor.project.valid && editor.project.properties && editor.project.properties.length > 0)
        Label { text: editor.project.title || ""; font.bold: true; font.pixelSize: 16; Layout.fillWidth: true; elide: Text.ElideRight }
        Button { text: "Reset to defaults"; icon.name: "edit-undo"; onClicked: Mural.resetUserProperties(editor.wallpaperId) }
    }

    Repeater {
        model: editor.project.properties || []
        delegate: RowLayout {
            id: row
            required property var modelData
            readonly property var prop: modelData
            Layout.fillWidth: true
            visible: editor.visibleFor(prop) && prop.type !== "file" && prop.type !== "directory" && prop.type !== "usershortcut"
            spacing: 16
            Label {
                visible: row.prop.type !== "text"
                text: row.prop.label
                Layout.preferredWidth: 220
                horizontalAlignment: Text.AlignRight
                elide: Text.ElideRight
            }
            Loader {
                Layout.fillWidth: true
                readonly property var prop: row.prop
                sourceComponent: {
                    switch (row.prop.type) {
                    case "slider": return sliderC
                    case "bool": return boolC
                    case "color": return colorC
                    case "combo": return comboC
                    case "textinput": return textC
                    default: return labelC
                    }
                }
            }
        }
    }

    Component {
        id: sliderC
        RowLayout {
            readonly property var prop: parent ? parent.prop : ({})
            Slider {
                id: sl
                Layout.fillWidth: true
                from: prop.min !== undefined ? prop.min : 0
                to: prop.max !== undefined ? prop.max : 100
                stepSize: prop.fraction ? 0 : (prop.step || 1)
                value: Number(editor.valueOf(prop))
                onMoved: commit.restart()
                Timer { id: commit; interval: 200; onTriggered: editor.set(prop.key, prop.fraction ? Math.round(sl.value * 1000) / 1000 : Math.round(sl.value)) }
            }
            Label { text: prop.fraction ? sl.value.toFixed(2) : Math.round(sl.value); Layout.minimumWidth: 40 }
        }
    }
    Component {
        id: boolC
        CheckBox {
            readonly property var prop: parent ? parent.prop : ({})
            checked: editor.valueOf(prop) === true || editor.valueOf(prop) === "true" || editor.valueOf(prop) === 1
            onToggled: editor.set(prop.key, checked)
        }
    }
    Component {
        id: colorC
        RowLayout {
            readonly property var prop: parent ? parent.prop : ({})
            Rectangle {
                width: 48; height: 24; radius: 4
                border.color: palette.mid
                color: Mural.weColor(editor.valueOf(prop))
                MouseArea { anchors.fill: parent; onClicked: dlg.open() }
            }
            Button { text: "Choose…"; onClicked: dlg.open() }
            Item { Layout.fillWidth: true }
            ColorDialog {
                id: dlg
                selectedColor: Mural.weColor(editor.valueOf(prop))
                onAccepted: editor.set(prop.key, Mural.toWeColor(selectedColor))
            }
        }
    }
    Component {
        id: comboC
        ComboBox {
            implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
            readonly property var prop: parent ? parent.prop : ({})
            model: (prop.options || []).map(o => o.label)
            currentIndex: {
                const v = String(editor.valueOf(prop))
                const opts = prop.options || []
                for (let i = 0; i < opts.length; ++i) if (String(opts[i].value) === v) return i
                return 0
            }
            onActivated: (i) => editor.set(prop.key, prop.options[i].value)
        }
    }
    Component {
        id: textC
        TextField {
            readonly property var prop: parent ? parent.prop : ({})
            text: String(editor.valueOf(prop) ?? "")
            onEditingFinished: editor.set(prop.key, text)
        }
    }
    Component {
        id: labelC
        Label {
            readonly property var prop: parent ? parent.prop : ({})
            text: prop.label || ""
            wrapMode: Text.WordWrap
            opacity: 0.8
        }
    }
}
