import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import io.github.hythamjurdi.mural

// When this screen's wallpaper keeps playing, pauses or fully stops.
ColumnLayout {
    id: page
    property var cfgRoot
    spacing: 8

    Label {
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
        opacity: 0.8
        text: "“Pause” freezes the wallpaper but keeps it loaded so it comes back instantly. “Stop” closes the renderer completely: its RAM, GPU memory and CPU are given back, and a still image is shown instead."
    }

    FormSection { title: "Fullscreen apps and games" }
    FormRow { label: "Fullscreen app on this screen"; ActionSelector { cfgRoot: page.cfgRoot; key: "ActionFullscreenThis" } }
    FormRow { label: "Fullscreen app on another screen"; ActionSelector { cfgRoot: page.cfgRoot; key: "ActionFullscreenOther" } }
    FormRow {
        label: ""
        CheckBox {
            text: "Count borderless windows that cover the whole screen as fullscreen"
            checked: page.cfgRoot.cfg_BorderlessCountsAsFullscreen
            onToggled: page.cfgRoot.cfg_BorderlessCountsAsFullscreen = checked
        }
    }
    FormRow {
        label: ""
        CheckBox {
            text: "Only when the fullscreen window is focused"
            checked: page.cfgRoot.cfg_OnlyActiveFullscreen
            onToggled: page.cfgRoot.cfg_OnlyActiveFullscreen = checked
        }
    }
    FormRow { label: "Game running (even windowed)"; ActionSelector { cfgRoot: page.cfgRoot; key: "ActionGameRunning" } }
    FormRow {
        label: "Games are windows whose app id contains"
        help: "Comma separated. Proton/Steam games use steam_app_<id>; gamescope sessions use gamescope."
        TextField {
            Layout.fillWidth: true
            text: (Array.isArray(page.cfgRoot.cfg_GameAppIds) ? page.cfgRoot.cfg_GameAppIds : []).join(", ")
            onEditingFinished: page.cfgRoot.cfg_GameAppIds = text.split(",").map(s => s.trim()).filter(s => s.length)
        }
    }

    FormSection { title: "Other windows" }
    FormRow { label: "Maximized window on this screen"; ActionSelector { cfgRoot: page.cfgRoot; key: "ActionMaximizedThis" } }
    FormRow { label: "Maximized window on another screen"; ActionSelector { cfgRoot: page.cfgRoot; key: "ActionMaximizedOther" } }
    FormRow {
        label: "Ignore these apps"
        help: "Comma separated app ids or names (e.g. a fullscreen video player you want the wallpaper to keep running behind). KDE overlays like Spectacle, KRunner and the logout screen are always ignored."
        TextField {
            Layout.fillWidth: true
            placeholderText: "e.g. org.kde.krunner, obs"
            text: (Array.isArray(page.cfgRoot.cfg_IgnoredApps) ? page.cfgRoot.cfg_IgnoredApps : []).join(", ")
            onEditingFinished: page.cfgRoot.cfg_IgnoredApps = text.split(",").map(s => s.trim()).filter(s => s.length)
        }
    }

    FormSection { title: "Per-app rules"; description: "Pause or stop whenever a specific app is open (on any desktop), optionally only while it's focused." }
    property var rules: { try { return JSON.parse(page.cfgRoot.cfg_AppRules || "[]") } catch (e) { return [] } }
    function setRules(r) { page.cfgRoot.cfg_AppRules = JSON.stringify(r) }
    Repeater {
        model: page.rules
        delegate: RowLayout {
            id: rr
            required property var modelData
            required property int index
            Layout.fillWidth: true
            TextField {
                Layout.preferredWidth: 220
                placeholderText: "app id or name contains…"
                text: rr.modelData.match || ""
                onEditingFinished: { const r = page.rules.slice(); r[rr.index] = Object.assign({}, rr.modelData, { match: text }); page.setRules(r) }
            }
            ComboBox {
                implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
                model: ["Keep playing", "Pause", "Stop"]
                currentIndex: rr.modelData.action || 1
                onActivated: (i) => { const r = page.rules.slice(); r[rr.index] = Object.assign({}, rr.modelData, { action: i }); page.setRules(r) }
            }
            CheckBox {
                text: "only when focused"
                checked: !!rr.modelData.onlyWhenFocused
                onToggled: { const r = page.rules.slice(); r[rr.index] = Object.assign({}, rr.modelData, { onlyWhenFocused: checked }); page.setRules(r) }
            }
            ToolButton { icon.name: "list-remove"; onClicked: { const r = page.rules.slice(); r.splice(rr.index, 1); page.setRules(r) } }
        }
    }
    Button { text: "Add rule"; icon.name: "list-add"; onClicked: { const r = page.rules.slice(); r.push({ match: "", action: 1, onlyWhenFocused: false }); page.setRules(r) } }

    FormSection { title: "Session" }
    FormRow { label: "Screen locked"; ActionSelector { cfgRoot: page.cfgRoot; key: "ActionLocked" } }
    FormRow { label: "When idle"; ActionSelector { cfgRoot: page.cfgRoot; key: "ActionIdle" } }
    FormRow { label: "On battery"; ActionSelector { cfgRoot: page.cfgRoot; key: "ActionBattery" } }
    FormRow {
        label: "Idle after"
        SpinBox { from: 1; to: 240; value: page.cfgRoot.cfg_IdleMinutes; editable: true; onValueModified: page.cfgRoot.cfg_IdleMinutes = value }
        Label { text: "minutes without input" }
    }
    FormRow {
        label: "Resume delay"
        help: "Waiting a moment before resuming avoids restarting the wallpaper when you alt-tab out of a game for a second."
        SpinBox { from: 0; to: 30000; stepSize: 250; value: page.cfgRoot.cfg_ResumeDelayMs; editable: true; onValueModified: page.cfgRoot.cfg_ResumeDelayMs = value }
        Label { text: "ms" }
    }
    FormRow {
        label: "Stop delay"
        help: "How long a window must stay fullscreen before the wallpaper is fully stopped. Until then it's only paused, so short-lived overlays (screenshots, launchers) don't cause a restart."
        SpinBox { from: 0; to: 30000; stepSize: 250; value: page.cfgRoot.cfg_StopDelayMs; editable: true; onValueModified: page.cfgRoot.cfg_StopDelayMs = value }
        Label { text: "ms" }
    }
    FormRow {
        label: "While stopped, show"
        ComboBox {
            implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
            model: ["The last frame", "The wallpaper's preview image", "A solid colour"]
            currentIndex: page.cfgRoot.cfg_StoppedDisplay
            onActivated: (i) => page.cfgRoot.cfg_StoppedDisplay = i
        }
        TextField {
            visible: page.cfgRoot.cfg_StoppedDisplay === 2
            text: page.cfgRoot.cfg_BackgroundColor
            Layout.preferredWidth: 100
            onEditingFinished: page.cfgRoot.cfg_BackgroundColor = text
        }
    }
}
