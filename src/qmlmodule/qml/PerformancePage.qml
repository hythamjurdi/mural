import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import io.github.hythamjurdi.mural

ColumnLayout {
    id: page
    property var cfgRoot
    signal openMemoryMonitor()
    spacing: 8

    FormSection { title: "Frame rate" }
    FormRow {
        label: "Maximum FPS"
        help: "Wallpapers never need your monitor's full refresh rate. 30 looks smooth for most wallpapers and halves GPU work compared to 60."
        Repeater {
            model: [15, 24, 30, 45, 60, 90, 120, 144]
            Button {
                required property int modelData
                text: modelData
                checkable: true
                checked: page.cfgRoot.cfg_Fps === modelData
                highlighted: checked
                implicitWidth: 52
                onClicked: page.cfgRoot.cfg_Fps = modelData
            }
        }
        Label { text: "or"; opacity: 0.7; Layout.leftMargin: 8 }
        SpinBox {
            from: 1; to: 240; editable: true
            value: page.cfgRoot.cfg_Fps
            onValueModified: page.cfgRoot.cfg_Fps = value
        }
        Label { text: "fps" }
        Item { Layout.fillWidth: true }
    }

    FormSection { title: "Memory"; description: "Every wallpaper runs in its own process, so its memory is fully released when it stops." }
    FormRow {
        label: "Web wallpaper memory mode"
        help: "Lean: one browser process, GPU work in-process, capped JS heap (recommended). Minimal: everything in one process, lowest RAM but a bad page can take the whole wallpaper down (it restarts automatically), and pages run without Chromium's sandbox: use it only with web wallpapers you trust."
        ComboBox {
            implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
            model: ["Normal (most compatible)", "Lean (recommended)", "Minimal (lowest RAM, single process, no sandbox)"]
            currentIndex: page.cfgRoot.cfg_WebMemoryMode
            onActivated: (i) => page.cfgRoot.cfg_WebMemoryMode = i
        }
    }
    FormRow {
        label: "Restart a wallpaper if it uses more than"
        help: "Protects against leaky web wallpapers. 0 = no limit."
        SpinBox { from: 0; to: 8192; stepSize: 64; value: page.cfgRoot.cfg_MemoryLimitMb; editable: true; onValueModified: page.cfgRoot.cfg_MemoryLimitMb = value }
        Label { text: page.cfgRoot.cfg_MemoryLimitMb === 0 ? "MB (no limit)" : "MB" }
    }
    FormRow {
        label: "Stop a wallpaper that uses more than"
        help: "A healthy wallpaper renders on the GPU and uses a few % CPU. Several cores means it fell back to CPU rendering; Mural stops it instead of letting it heat up your PC. 0 = never."
        SpinBox { from: 0; to: 3200; stepSize: 50; value: page.cfgRoot.cfg_CpuLimitPercent; editable: true; onValueModified: page.cfgRoot.cfg_CpuLimitPercent = value }
        Label { text: page.cfgRoot.cfg_CpuLimitPercent === 0 ? "% CPU (off)" : "% CPU  (100% = one core)" }
    }
    FormRow {
        label: ""
        Button { text: "Show live memory use…"; icon.name: "utilities-system-monitor"; onClicked: page.openMemoryMonitor() }
    }

    FormSection { title: "Scene wallpapers" }
    FormRow {
        label: "Scene renderer"
        help: "Scenes are drawn by Mural's own scene renderer. linux-wallpaperengine is only offered if you have it installed, and Mural never switches to it by itself."
        ComboBox {
            implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
            readonly property bool lweInstalled: Mural.environment().sceneRenderer !== ""
            model: lweInstalled ? ["Mural", "linux-wallpaperengine"] : ["Mural"]
            currentIndex: lweInstalled && page.cfgRoot.cfg_SceneEngine === 1 ? 1 : 0
            onActivated: (i) => page.cfgRoot.cfg_SceneEngine = i === 1 ? 1 : 0
        }
        Label {
            visible: !Mural.environment().kdeSceneRenderer
            text: "mural-scene is missing: reinstall Mural"
            color: "#f67400"
        }
    }
    FormRow {
        label: "Render resolution"
        help: "Draws scene and web wallpapers at a lower resolution and scales them up to the screen. 75% uses roughly half the GPU of 100% and is hard to tell apart on a 3440x1440 screen; web wallpapers also use less video memory. Restarts the wallpaper."
        ComboBox {
            implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
            readonly property var values: [1.0, 0.85, 0.75, 0.66, 0.5]
            model: ["100% (sharpest)", "85%", "75% (balanced)", "66%", "50% (lightest)"]
            currentIndex: {
                const v = page.cfgRoot.cfg_SceneRenderScale || 1.0
                let best = 0
                for (let i = 0; i < values.length; i++)
                    if (Math.abs(values[i] - v) < Math.abs(values[best] - v)) best = i
                return best
            }
            onActivated: (i) => page.cfgRoot.cfg_SceneRenderScale = values[i]
        }
    }
    FormRow {
        label: "Video memory"
        help: "Saving mode renders each scene layer's effects only as large as your screen shows it and loads pictures no larger than your screen needs. The picture looks the same; a 4K or 8K scene can use half the video memory or less on a 1080p screen. Automatic turns it on for graphics cards with 8 GB or less and for integrated graphics. Restarts the scene."
        ColumnLayout {
            spacing: 2
            ComboBox {
                implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
                model: ["Automatic", "Normal", "Saving mode"]
                currentIndex: page.cfgRoot.cfg_VramMode || 0
                onActivated: (i) => page.cfgRoot.cfg_VramMode = i
            }
            Label {
                readonly property real vram: Mural.cardVram()
                readonly property bool small: vram > 0 ? vram <= 8.5 * 1073741824 : !Mural.isNvidia()
                visible: (page.cfgRoot.cfg_VramMode || 0) === 0
                text: (vram > 0 ? "Your graphics card has " + Mural.formatBytes(vram) : "Integrated or unknown graphics")
                      + (small ? ": saving mode is on." : ": normal mode.")
                opacity: 0.6
                font.pixelSize: 11
            }
        }
    }
    FormRow {
        label: "Texture size"
        help: "Loads scene pictures no larger than this (using the smaller copies the wallpaper ships with). Saves video memory on 4K/8K wallpapers; most pictures are smaller anyway. Restarts the scene."
        ComboBox {
            implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
            readonly property var values: [0, 4096, 2048, 1024]
            model: ["Full (as made)", "Up to 4096 px", "Up to 2048 px (lighter)", "Up to 1024 px (lightest)"]
            currentIndex: Math.max(0, values.indexOf(page.cfgRoot.cfg_SceneTextureLimit || 0))
            onActivated: (i) => page.cfgRoot.cfg_SceneTextureLimit = values[i]
        }
    }
    FormRow {
        label: "3D shadows"
        help: "Shadows from the sun and torches in 3D scenes. Turning them off saves some video memory and GPU time. Restarts the scene."
        Switch { checked: page.cfgRoot.cfg_SceneShadows; onToggled: page.cfgRoot.cfg_SceneShadows = checked }
    }
    FormRow {
        label: "Mouse"
        help: "Lets scenes and web wallpapers follow the mouse over empty desktop: parallax, hover, and clicks on buttons in web wallpapers. Off by default; it only sees the pointer where no window or desktop icon covers the wallpaper."
        CheckBox { text: "Scenes and web wallpapers react to the mouse"; checked: page.cfgRoot.cfg_SceneMouse; onToggled: page.cfgRoot.cfg_SceneMouse = checked }
    }
    FormRow {
        label: ""
        visible: Mural.environment().sceneRenderer !== ""
        CheckBox { text: "Disable particle effects (linux-wallpaperengine only)"; checked: page.cfgRoot.cfg_SceneDisableParticles; onToggled: page.cfgRoot.cfg_SceneDisableParticles = checked }
    }

    FormSection { title: "Video wallpapers" }
    FormRow {
        label: "Video player"
        help: "Mural's own player decodes on the graphics card and needs far less memory than mpv. It plays videos with their sound off; a video with sound turned on always uses mpv. If it fails, Mural switches to mpv by itself."
        ComboBox {
            implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
            model: ["Mural (lighter)", "mpv"]
            currentIndex: page.cfgRoot.cfg_VideoEngine
            onActivated: (i) => page.cfgRoot.cfg_VideoEngine = i
        }
    }
    FormRow {
        label: "Hardware decoding"
        help: "For mpv."
        ComboBox {
            implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
            readonly property var values: ["auto-safe", "nvdec", "nvdec-copy", "vaapi", "vulkan", "no"]
            model: ["Automatic (recommended)", "NVIDIA NVDEC", "NVIDIA NVDEC (copy back)", "VA-API (AMD / Intel)", "Vulkan video", "Off (CPU decoding)"]
            currentIndex: Math.max(0, values.indexOf(page.cfgRoot.cfg_Hwdec))
            onActivated: (i) => page.cfgRoot.cfg_Hwdec = values[i]
        }
    }
    FormRow {
        label: "Video output"
        help: "For mpv."
        ComboBox {
            implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
            model: ["Automatic (OpenGL on NVIDIA, else gpu-next)", "OpenGL", "Vulkan (not on NVIDIA)", "Software (compatibility)"]
            currentIndex: page.cfgRoot.cfg_VideoOutput
            onActivated: (i) => page.cfgRoot.cfg_VideoOutput = i
        }
    }
}
