import QtQuick
import QtQuick.Window
import MuralScene

Window {
    id: win
    visible: true
    width: ctl.width
    height: ctl.height
    color: "black"
    flags: Qt.FramelessWindowHint
    title: "mural-scene"

    property var player: null

    Component {
        id: sceneComponent
        SceneViewer { anchors.fill: parent; onFirstFrame: ctl.reportFirstFrame() }
    }

    Component.onCompleted: {
        player = sceneComponent.createObject(win.contentItem)
        player.renderScale = ctl.renderScale // before the first frame fixes the render size
        player.assets = ctl.assets      // must be set before the source
        player.fps = ctl.fps
        player.fillMode = ctl.fill
        player.speed = ctl.speed
        player.muted = ctl.muted
        player.volume = ctl.volume / 100.0
        if (ctl.userProps) player.userProperties = ctl.userProps
        player.source = ctl.source
        if (!ctl.paused) player.play()
    }

    Connections {
        target: ctl
        function onPointer(x, y) { if (win.player) win.player.pointer(x, y) }
        function onClick(x, y) { if (win.player) win.player.click(x, y) }
        function onPausedChanged() { if (win.player) ctl.paused ? win.player.pause() : win.player.play() }
        function onPropsChanged() { if (win.player) win.player.userProperties = ctl.userProps }
        function onAudioChanged() {
            if (!win.player) return
            win.player.muted = ctl.muted
            win.player.volume = ctl.volume / 100.0
        }
    }
}
