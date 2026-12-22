import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import io.github.hythamjurdi.mural

ColumnLayout {
    id: page
    property var cfgRoot
    spacing: 8
    readonly property var env: Mural.environment()

    FormSection { title: "Rendering" }
    FormRow {
        label: "Rendering mode"
        help: "Isolated: each wallpaper is its own process drawn through a private compositor; a crash can't affect your desktop. In-process: video plays inside Plasma itself (slightly cheaper, but no crash protection)."
        ComboBox {
            implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
            model: ["Isolated, GPU (recommended)", "Isolated, software (CPU rendering, last resort)", "In-process video (fallback)"]
            currentIndex: page.cfgRoot.cfg_RenderMode
            onActivated: (i) => page.cfgRoot.cfg_RenderMode = i
        }
    }
    FormRow {
        label: "Buffer sharing"
        help: "How wallpaper processes hand frames to Plasma. Takes effect after restarting Plasma (or logging out and in)."
        ComboBox {
            implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
            readonly property var values: ["auto", "mural-linux-dmabuf;wayland-egl", "linux-dmabuf-unstable-v1;wayland-egl", "linux-dmabuf-unstable-v1", "wayland-egl"]
            model: ["Automatic (recommended)", "Mural's dmabuf with GPU feedback", "Qt's dmabuf, then EGL", "Qt's dmabuf only", "EGL only"]
            currentIndex: Math.max(0, values.indexOf(MuralConfig.bufferIntegration))
            onActivated: (i) => MuralConfig.bufferIntegration = values[i]
        }
    }
    FormRow {
        label: "Announce the GPU to wallpapers"
        help: "Lets the graphics libraries in the wallpaper processes find your GPU. Without it they fall back to CPU rendering and scenes stay on their still picture. Automatic turns it on for NVIDIA, and for AMD/Intel when Mesa no longer provides it itself. Takes effect after restarting Plasma."
        ComboBox {
            implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
            readonly property var values: ["auto", "always", "never"]
            model: ["Automatic (recommended)", "Always", "Never"]
            currentIndex: Math.max(0, values.indexOf(MuralConfig.advertiseDrm))
            onActivated: (i) => MuralConfig.advertiseDrm = values[i]
        }
    }
    FormRow {
        label: ""
        CheckBox { text: "Show debug overlay on the wallpaper (state, RAM, errors)"; checked: page.cfgRoot.cfg_DebugOverlay; onToggled: page.cfgRoot.cfg_DebugOverlay = checked }
    }
    FormRow {
        label: "Safe mode"
        help: "Applies to every screen immediately: shows static previews only, never starts a renderer. Use it if something misbehaves."
        Switch { checked: MuralConfig.safeMode; onToggled: MuralConfig.safeMode = checked; text: checked ? "On" : "Off" }
    }
    FormRow {
        label: "Renderer lockdown"
        help: "Scene and video wallpapers run locked down: they can read only the system, Wallpaper Engine's files and desktop settings, write only caches, and can't reach the internet, so a malicious wallpaper file couldn't get at your personal files. No effect on speed or memory. Turn off only if a scene wallpaper misses pictures or effects; applies to wallpapers started afterwards (Restart renderer)."
        Switch { checked: MuralConfig.lockdown; onToggled: MuralConfig.lockdown = checked; text: checked ? "On" : "Off" }
    }

    FormSection {
        title: "Disabled wallpapers"
        description: "Wallpapers that crashed 3 times within 2 minutes are disabled so they can't keep crashing. Re-enable them here."
    }
    Repeater {
        model: MuralConfig.brokenWallpapers
        delegate: RowLayout {
            required property string modelData
            Label { text: modelData; Layout.fillWidth: true }
            Button { text: "Re-enable"; onClicked: MuralConfig.clearBroken(modelData) }
        }
    }
    Label { visible: MuralConfig.brokenWallpapers.length === 0; text: "None"; opacity: 0.6 }

    FormSection { title: "Detected setup" }
    GridLayout {
        columns: 2
        columnSpacing: 14
        Layout.fillWidth: true
        Label { text: "Steam"; opacity: 0.7 }
        Label { text: page.env.steamRoots.length ? page.env.steamRoots.join("\n") : "Not found"; color: page.env.steamRoots.length ? palette.text : "#da4453" }
        Label { text: "Workshop folders"; opacity: 0.7 }
        Label { text: page.env.workshopDirs.length ? page.env.workshopDirs.join("\n") : "None yet — subscribe to a wallpaper, or install Wallpaper Engine in Steam"; wrapMode: Text.WordWrap; Layout.fillWidth: true }
        Label { text: "Wallpaper Engine"; opacity: 0.7 }
        Label { text: page.env.wallpaperEngineDir || "Not installed in Steam (needed for scene assets)"; wrapMode: Text.WordWrap; Layout.fillWidth: true }
        Label { text: "Scene assets"; opacity: 0.7 }
        Label { text: page.env.assetsDir || "Not found"; color: page.env.assetsDir ? palette.text : "#da4453" }
        Label { text: "mpv (video)"; opacity: 0.7 }
        Label { text: page.env.mpv || "Not installed"; color: page.env.mpv ? palette.text : "#da4453" }
        Label { text: "Scene renderer"; opacity: 0.7 }
        Label {
            text: page.env.kdeSceneRenderer ? "Mural scene renderer (built in)" : "mural-scene is missing: reinstall Mural"
            color: page.env.kdeSceneRenderer ? palette.text : "#da4453"
        }
        Label { text: "mural-web (web)"; opacity: 0.7 }
        Label { text: page.env.webHelper || "Not installed"; color: page.env.webHelper ? palette.text : "#da4453" }
        Label { text: "parec (audio-reactive)"; opacity: 0.7 }
        Label { text: page.env.parec || "Not installed (pacman -S libpulse)" }
        Label { text: "GPU"; opacity: 0.7 }
        Label {
            text: page.env.gpu ? ((page.env.gpu.driver || "unknown driver") + "  " + (page.env.gpu.renderNode || "") + "\nwl_drm: " + page.env.gpu.wlDrm) : "—"
            wrapMode: Text.WordWrap; Layout.fillWidth: true
        }
        Label { text: "Buffer sharing in use"; opacity: 0.7 }
        Label { text: page.env.bufferIntegration || "(set when the first wallpaper starts)" }
        Label { text: "Settings file"; opacity: 0.7 }
        Label { text: page.env.configFile }
    }
    FormRow {
        label: "Steam folder override"
        TextField { Layout.fillWidth: true; placeholderText: "auto-detect"; text: MuralConfig.steamRootOverride; onEditingFinished: MuralConfig.steamRootOverride = text }
    }
    FormRow {
        label: "Extra wallpaper folders"
        TextField {
            Layout.fillWidth: true
            placeholderText: "comma separated"
            text: MuralConfig.extraFolders.join(", ")
            onEditingFinished: MuralConfig.extraFolders = text.split(",").map(s => s.trim()).filter(s => s.length)
        }
    }
}
