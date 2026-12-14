import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import io.github.hythamjurdi.mural

// Live RAM / VRAM use of every screen's wallpaper renderer (refreshed every second while open).
ColumnLayout {
    id: mon
    property bool active: visible
    spacing: 10

    MuralRemote {
        id: remote
        monitoring: mon.active
        onStatusChanged: mon.record()
    }

    property var history: ({})   // screen -> [pss MB...]
    function record() {
        const h = history
        for (const s of remote.screens) {
            const arr = h[s.screen] || []
            arr.push(s.memory && s.memory.pss ? s.memory.pss / 1048576 : 0)
            while (arr.length > 90) arr.shift()
            h[s.screen] = arr
        }
        history = h
        historyChanged()
    }
    readonly property real totalPss: {
        let t = 0
        for (const s of remote.screens) if (s.memory && s.memory.pss) t += s.memory.pss
        return t
    }
    readonly property real totalGpu: {
        let t = 0, any = false
        for (const s of remote.screens) if (s.memory && s.memory.gpu >= 0) { t += s.memory.gpu; any = true }
        return any ? t : -1
    }

    Label {
        visible: !remote.available
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
        text: "No Mural wallpaper is running. Set the desktop wallpaper type to “Mural (Wallpaper Engine)” in Desktop and Wallpaper settings."
    }

    RowLayout {
        visible: remote.available
        Layout.fillWidth: true
        spacing: 24
        ColumnLayout {
            Label { text: "System RAM used by your wallpapers"; opacity: 0.7 }
            Label { text: Mural.formatBytes(mon.totalPss); font.pixelSize: 28; font.bold: true }
            Label { text: "all screens together, excluding Plasma itself"; opacity: 0.55; font.pixelSize: 11 }
        }
        ColumnLayout {
            Label { text: "Graphics card memory (VRAM) used by your wallpapers"; opacity: 0.7 }
            Label { text: mon.totalGpu >= 0 ? Mural.formatBytes(mon.totalGpu) : "n/a"; font.pixelSize: 28; font.bold: true }
            Label {
                visible: remote.gpuDevice && remote.gpuDevice.total > 0
                text: remote.gpuDevice && remote.gpuDevice.total > 0
                      ? "whole card: " + Mural.formatBytes(remote.gpuDevice.used) + " of " + Mural.formatBytes(remote.gpuDevice.total) + " in use"
                      : ""
                opacity: 0.55; font.pixelSize: 11
            }
        }
        Item { Layout.fillWidth: true }
        ColumnLayout {
            Label { text: "Plasma desktop process (whole)"; opacity: 0.7 }
            Label {
                text: remote.host && remote.host.pss ? Mural.formatBytes(remote.host.pss) : "—"
                font.pixelSize: 18
                ToolTip.visible: hostMa.containsMouse
                ToolTip.text: "plasmashell itself (panels, desktop icons, widgets). Not part of the wallpaper numbers; shown for context."
                MouseArea { id: hostMa; anchors.fill: parent; hoverEnabled: true }
            }
        }
    }

    Repeater {
        model: remote.screens
        delegate: Frame {
            id: card
            required property var modelData
            required property int index
            readonly property var s: modelData
            Layout.fillWidth: true
            ColumnLayout {
                anchors.fill: parent
                RowLayout {
                    Layout.fillWidth: true
                    Label { text: card.s.nickname && card.s.nickname !== card.s.screen ? card.s.nickname + " (" + card.s.screen + ")" : card.s.screen; font.bold: true }
                    Label { text: "·  " + (card.s.title || "No wallpaper"); elide: Text.ElideRight; Layout.fillWidth: true }
                    Label {
                        text: card.s.state + (card.s.reason ? " — " + card.s.reason : "")
                        color: card.s.state === "running" ? "#3daee9" : card.s.state === "crashed" || card.s.state === "broken" ? "#da4453" : palette.text
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 20
                    ColumnLayout {
                        Label { text: "System RAM"; opacity: 0.7; font.pixelSize: 11 }
                        Label { text: card.s.memory && card.s.memory.pss ? Mural.formatBytes(card.s.memory.pss) : "0 (not running)"; font.pixelSize: 20; font.bold: true }
                    }
                    ColumnLayout {
                        Label { text: "RSS"; opacity: 0.7; font.pixelSize: 11 }
                        Label { text: card.s.memory && card.s.memory.rss ? Mural.formatBytes(card.s.memory.rss) : "—" }
                    }
                    ColumnLayout {
                        Label { text: "VRAM"; opacity: 0.7; font.pixelSize: 11 }
                        Label { text: card.s.memory && card.s.memory.gpu >= 0 ? Mural.formatBytes(card.s.memory.gpu) : "n/a" }
                    }
                    ColumnLayout {
                        Label { text: "CPU"; opacity: 0.7; font.pixelSize: 11 }
                        Label {
                            readonly property real cpu: card.s.memory && card.s.memory.cpu !== undefined ? card.s.memory.cpu : -1
                            text: cpu >= 0 ? Math.round(cpu) + "%" : "—"
                            color: cpu > 150 ? "#da4453" : palette.text
                        }
                    }
                    ColumnLayout {
                        Label { text: "Processes"; opacity: 0.7; font.pixelSize: 11 }
                        Label { text: card.s.memory ? (card.s.memory.processes || 0) : 0 }
                    }
                    ColumnLayout {
                        Label { text: "Type / mode"; opacity: 0.7; font.pixelSize: 11 }
                        Label { text: (card.s.type || "—") + " / " + (card.s.renderMode || "") }
                    }
                    Canvas {
                        id: spark
                        Layout.fillWidth: true
                        Layout.preferredHeight: 44
                        property var points: mon.history[card.s.screen] || []
                        onPointsChanged: requestPaint()
                        Connections { target: mon; function onHistoryChanged() { spark.points = mon.history[card.s.screen] || []; spark.requestPaint() } }
                        onPaint: {
                            const ctx = getContext("2d")
                            ctx.reset()
                            const d = points
                            if (d.length < 2) return
                            const max = Math.max(64, ...d) * 1.15
                            ctx.strokeStyle = "#3daee9"
                            ctx.lineWidth = 2
                            ctx.beginPath()
                            for (let i = 0; i < d.length; ++i) {
                                const x = width * i / 89, y = height - height * d[i] / max
                                i === 0 ? ctx.moveTo(x, y) : ctx.lineTo(x, y)
                            }
                            ctx.stroke()
                        }
                    }
                }
                Label {
                    visible: !!card.s.lastError
                    text: card.s.lastError || ""
                    color: "#da4453"
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                    font.pixelSize: 11
                }
                RowLayout {
                    Button { text: card.s.state === "paused" || card.s.state === "stopped" ? "Resume" : "Pause"; onClicked: remote.togglePause(card.index) }
                    Button { text: "Stop (free memory)"; onClicked: remote.stop(card.index) }
                    Button { text: "Restart renderer"; onClicked: remote.reload(card.index) }
                    Button { text: card.s.muted ? "Unmute" : "Mute"; visible: card.s.audioEnabled; onClicked: remote.toggleMute(card.index) }
                }
            }
        }
    }

    Label {
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
        opacity: 0.6
        font.pixelSize: 11
        text: "System RAM is PSS (proportional set size), summed over each wallpaper's renderer and every process it started, so shared libraries are counted fairly. VRAM is what the graphics driver reports for those same processes (NVIDIA through NVML, AMD and Intel through the kernel's per-client counters; integrated GPUs show the shared memory they use). Stopped wallpapers use neither."
    }
}
