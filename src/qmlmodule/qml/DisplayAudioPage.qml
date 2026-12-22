import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import io.github.hythamjurdi.mural

ColumnLayout {
    id: page
    property var cfgRoot
    spacing: 8

    FormSection { title: "Audio" }
    FormRow {
        label: "Wallpaper audio"
        help: "Off by default. When off, video wallpapers don't even decode their audio track (lowest CPU/RAM)."
        Switch {
            text: checked ? "Enabled" : "Disabled"
            checked: page.cfgRoot.cfg_AudioEnabled
            onToggled: page.cfgRoot.cfg_AudioEnabled = checked
        }
    }
    FormRow {
        label: "Volume"
        enabled: page.cfgRoot.cfg_AudioEnabled
        Slider { from: 0; to: 100; stepSize: 1; value: page.cfgRoot.cfg_Volume; onMoved: page.cfgRoot.cfg_Volume = value; Layout.fillWidth: true }
        Label { text: page.cfgRoot.cfg_Volume + "%"; Layout.minimumWidth: 40 }
    }
    FormRow {
        label: ""
        enabled: page.cfgRoot.cfg_AudioEnabled
        CheckBox {
            text: "Mute while other apps play sound"
            checked: page.cfgRoot.cfg_AutoMuteOtherAudio
            onToggled: page.cfgRoot.cfg_AutoMuteOtherAudio = checked
        }
    }
    FormRow {
        label: ""
        CheckBox {
            text: "Audio-reactive wallpapers (visualisers react to what your PC is playing)"
            checked: page.cfgRoot.cfg_AudioReactive
            onToggled: page.cfgRoot.cfg_AudioReactive = checked
        }
    }
    FormRow {
        label: "Listen to"
        help: "Which sound audio-reactive wallpapers follow: your default output, another output, or an input such as a microphone."
        enabled: page.cfgRoot.cfg_AudioReactive
        ComboBox {
            id: sourceBox
            Layout.fillWidth: true
            textRole: "label"
            valueRole: "name"
            property var sources: []
            function reload() {
                const list = [{ name: "", label: "Default output" }]
                for (const s of SystemState.audioSources())
                    list.push({ name: s.name, label: (s.monitor ? "Output: " : "Input: ") + s.description })
                const cur = page.cfgRoot.cfg_AudioDevice || ""
                if (cur && !list.some(s => s.name === cur))
                    list.push({ name: cur, label: cur + " (not connected)" })
                sources = list
            }
            model: sources
            Component.onCompleted: { reload(); currentIndex = Math.max(0, indexOfValue(page.cfgRoot.cfg_AudioDevice || "")) }
            onActivated: page.cfgRoot.cfg_AudioDevice = currentValue
        }
        ToolButton { icon.name: "view-refresh"; ToolTip.text: "Refresh"; ToolTip.visible: hovered
            onClicked: { sourceBox.reload(); sourceBox.currentIndex = Math.max(0, sourceBox.indexOfValue(page.cfgRoot.cfg_AudioDevice || "")) } }
    }

    FormSection { title: "Picture" }
    FormRow {
        label: "Scaling"
        ComboBox {
            implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
            model: ["Fill (crop to fit the screen)", "Fit (show everything, letterbox)", "Stretch"]
            currentIndex: page.cfgRoot.cfg_Scaling
            onActivated: (i) => page.cfgRoot.cfg_Scaling = i
        }
    }
    FormRow {
        label: "Anchor"
        help: "Which part stays on screen when Fill crops the wallpaper. Top keeps the top edge (a clock at the top stays visible) and crops the bottom instead. Top and Bottom apply when the wallpaper is taller than the screen, Left and Right when it's wider."
        enabled: page.cfgRoot.cfg_Scaling === 0
        ComboBox {
            implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
            model: ["Center", "Top", "Bottom", "Left", "Right"]
            currentIndex: page.cfgRoot.cfg_ScalingAnchor
            onActivated: (i) => page.cfgRoot.cfg_ScalingAnchor = i
        }
    }
    FormRow {
        label: "Playback speed (video)"
        Slider { from: 0.25; to: 2.0; stepSize: 0.05; value: page.cfgRoot.cfg_Speed; onMoved: page.cfgRoot.cfg_Speed = Math.round(value * 100) / 100; Layout.fillWidth: true }
        Label { text: Number(page.cfgRoot.cfg_Speed).toFixed(2) + "×"; Layout.minimumWidth: 50 }
    }
    FormRow {
        label: "Span across monitors"
        help: "Turn this on, with the same wallpaper, on each monitor: together they show one picture across all of them. Videos, scenes and web wallpapers."
        Switch {
            text: checked ? "On" : "Off"
            checked: !!page.cfgRoot.cfg_SpanScreens
            onToggled: page.cfgRoot.cfg_SpanScreens = checked
        }
    }
    FormRow {
        label: ""
        CheckBox { text: "Crossfade when the wallpaper changes"; checked: page.cfgRoot.cfg_Crossfade; onToggled: page.cfgRoot.cfg_Crossfade = checked }
    }
    FormRow {
        label: ""
        CheckBox {
            text: "Use the wallpaper's scheme colour as Plasma's accent colour (when the wallpaper has one)"
            checked: page.cfgRoot.cfg_AccentFromWallpaper
            onToggled: page.cfgRoot.cfg_AccentFromWallpaper = checked
        }
    }
    FormRow {
        label: ""
        CheckBox {
            text: "Also use a still of this wallpaper on the lock screen"
            checked: page.cfgRoot.cfg_LockScreenSync
            onToggled: page.cfgRoot.cfg_LockScreenSync = checked
            ToolTip.visible: hovered
            ToolTip.text: "Your current lock screen settings are backed up first to ~/.config/kscreenlockerrc.mural-backup"
        }
    }

    FormSection { title: "OLED care"; description: "Helps avoid burn-in on OLED monitors." }
    FormRow {
        label: ""
        CheckBox { text: "Pixel shift: move the wallpaper by a couple of pixels every"; checked: page.cfgRoot.cfg_PixelShift; onToggled: page.cfgRoot.cfg_PixelShift = checked }
        SpinBox { from: 1; to: 60; value: page.cfgRoot.cfg_PixelShiftMinutes; enabled: page.cfgRoot.cfg_PixelShift; onValueModified: page.cfgRoot.cfg_PixelShiftMinutes = value }
        Label { text: "min" }
    }
    FormRow {
        label: "Dim when idle"
        help: "Uses the idle time set on the “When to pause” tab."
        Slider { from: 0; to: 90; stepSize: 5; value: page.cfgRoot.cfg_IdleDimPercent; onMoved: page.cfgRoot.cfg_IdleDimPercent = value; Layout.fillWidth: true }
        Label { text: page.cfgRoot.cfg_IdleDimPercent === 0 ? "Off" : page.cfgRoot.cfg_IdleDimPercent + "%"; Layout.minimumWidth: 40 }
    }
}
