import QtQuick
import QtQuick.Window
import QtWayland.Compositor
import QtWayland.Compositor.XdgShell
import io.github.hythamjurdi.mural

// Hosts the wallpaper renderer processes for ONE screen.
// Each renderer is a normal Wayland client connected to a private compositor that lives inside
// this item; its window is drawn here, below the desktop icons. Process crash = no harm done.
Item {
    id: host

    // ---- inputs ----
    property string source: ""          // project folder / media file
    property string screenName: "screen"
    property int action: 0              // 0 play, 1 pause, 2 stop
    property int fps: 30
    property bool audioEnabled: false
    property bool muted: true
    property int volume: 50
    property bool engineAutoMute: true
    property real speed: 1.0
    property int scaling: 0
    property int anchor: 0      // crop anchor when scaling is Fill: 0 centre, 1 top, 2 bottom, 3 left, 4 right
    property string hwdec: "auto-safe"
    property int videoOutput: 0
    property int webMemoryMode: 1
    property int renderMode: 0          // 0 isolated GPU, 1 isolated software, 2 in-process video
    property bool sceneDisableParticles: false
    property bool sceneDisableParallax: false
    property bool audioReactive: true
    property int memoryLimitMb: 0
    property int cpuLimitPercent: 300
    property real sceneRenderScale: 1.0
    property int sceneTextureLimit: 0
    property bool sceneShadows: true
    property int vramMode: 0
    property int videoEngine: 0
    property bool sceneMouse: false
    property string audioDevice: ""
    property var span: []
    property int sceneEngine: 0
    property bool monitorMemory: false
    property bool crossfade: true
    property var userProperties: ({})

    // ---- outputs ----
    readonly property Renderer renderer: current ? current.renderer : null
    readonly property bool hasLiveContent: current !== null && current.item !== null && current.shown
    readonly property string compositorError: _compositorError
    readonly property string socketName: _socket
    readonly property bool inProcess: _inProcess
    readonly property var liveItem: _inProcess ? mpvItem : (current ? current.item : null)
    signal firstFrame()

    // ---- internals ----
    readonly property real dpr: (Window.window && Window.window.devicePixelRatio) ? Window.window.devicePixelRatio : Screen.devicePixelRatio
    readonly property size physicalSize: Qt.size(Math.max(64, Math.round(width * dpr)), Math.max(64, Math.round(height * dpr)))
    property var compositor: null
    property QtObject current: null     // Slot: { renderer, item, toplevel, shown }
    property var retiring: []           // slots fading out
    property string _socket: ""
    property string _compositorError: ""
    property string _type: ""
    readonly property bool _inProcess: renderMode === 2 && _type === "video"

    function _ensureCompositor() {
        if (compositor || !Window.window)
            return
        Mural.prepareCompositor()
        _socket = Mural.newSocketName(screenName)
        compositor = compositorComponent.createObject(host, { socketName: _socket, outputWindow: Window.window })
        Mural.finishCompositor()
        if (compositor) Mural.installDrmGlobal(compositor)   // lets NVIDIA/Mesa clients find the GPU
        if (!compositor)
            _compositorError = "Could not create the wallpaper compositor"
    }

    onWindowChanged: { _ensureCompositor(); _applyAction() }
    property var window: Window.window
    Component.onCompleted: { _ensureCompositor(); _reload() }
    Component.onDestruction: {
        if (current && current.renderer) current.renderer.stop()
        for (let s of retiring) if (s.renderer) s.renderer.stop()
    }

    onSourceChanged: Qt.callLater(_reload)
    onRenderModeChanged: Qt.callLater(_reload)
    onPhysicalSizeChanged: { resizeTimer.restart(); Qt.callLater(_applyAction) }
    onActionChanged: Qt.callLater(_applyAction)

    Timer {
        id: resizeTimer
        interval: 400
        onTriggered: {
            if (!host.current || !host.current.renderer) return
            host.current.renderer.size = host.physicalSize
            if (host.current.toplevel)
                host.current.toplevel.sendFullscreen(host.physicalSize)
        }
    }

    function reload() { _reload(true) }

    function _reload(force) {
        const info = source ? Mural.readProject(source) : null
        _type = info && info.valid ? info.type : ""
        if (!force && current && current.renderer && current.renderer.source === source && !_inProcess)
            return
        _retireCurrent()
        Qt.callLater(_syncMpv)
        if (!source || !info || !info.valid || _inProcess || _type === "image") {
            current = null
            return
        }
        _ensureCompositor()
        const r = rendererComponent.createObject(host, { source: source })
        current = slotComponent.createObject(host, { renderer: r })
        _applyAction()
    }

    function _retireCurrent() {
        if (!current) return
        const slot = current
        current = null
        if (slot.renderer) {
            // keep the old picture until the new wallpaper has drawn its first frame
            retiring.push(slot)
            retireTimer.restart()
        }
    }

    Timer {
        // Safety net: never keep an old renderer around for long
        id: retireTimer
        interval: 6000
        onTriggered: host._finishRetire()
    }

    function _finishRetire() {
        for (let s of retiring) {
            if (s.renderer) { s.renderer.stop(); s.renderer.destroy(2500) }
            if (s.item) s.item.destroy(2600)
            s.destroy(3000)
        }
        retiring = []
    }

    function _applyAction() {
        if (!current || !current.renderer) return
        if (!compositor) return            // started once the private compositor exists (onWindowChanged)
        if (width < 2 || height < 2) return // started once we know the real screen size
        const r = current.renderer
        if (action === 2) {
            r.stop()
        } else if (action === 1) {
            if (r.state === Renderer.Idle || r.state === Renderer.Stopped) r.start()
            r.pause()
        } else {
            if (r.state === Renderer.Paused) r.resume()
            else if (r.state !== Renderer.Running && r.state !== Renderer.Starting
                     && r.state !== Renderer.Broken && r.state !== Renderer.Unsupported) r.start()
        }
    }

    function _slotForClient(pid) {
        if (current && current.renderer && current.renderer.pid === pid) return current
        for (let s of retiring) if (s.renderer && s.renderer.pid === pid) return s
        // Unknown pid (wrapper scripts etc.): give it to the current renderer if it has no window yet
        if (current && !current.item) return current
        return null
    }

    function _onToplevel(toplevel, xdgSurface) {
        const pid = xdgSurface.surface.client.processId
        const slot = _slotForClient(pid)
        if (!slot) {
            // A stray client on our socket: refuse it.
            xdgSurface.surface.client.close()
            return
        }
        if (slot.item) slot.item.destroy()
        toplevel.sendFullscreen(physicalSize)
        slot.toplevel = toplevel
        slot.item = surfaceComponent.createObject(surfaceLayer, { shellSurface: xdgSurface, slot: slot })
    }

    function _onShown(slot) {
        slot.shown = true
        if (slot === current) {
            host.firstFrame()
            _finishRetireSoon.restart()
        }
    }
    Timer { id: _finishRetireSoon; interval: host.crossfade ? 500 : 0; onTriggered: host._finishRetire() }

    // ---- clients are drawn here ----
    Item {
        id: surfaceLayer
        anchors.fill: parent
        clip: true
    }

    Component {
        id: surfaceComponent
        ShellSurfaceItem {
            id: surf
            property var slot
            inputEventsEnabled: false
            autoCreatePopupItems: false
            transformOrigin: Item.TopLeft
            scale: 1 / host.dpr
            opacity: 0
            z: slot === host.current ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: host.crossfade ? 450 : 0; easing.type: Easing.InOutQuad } }
            readonly property bool ready: surface !== null && surface.hasContent
                                          && (!slot || !slot.renderer || slot.renderer.contentReady)
            onReadyChanged: if (ready) { opacity = 1; host._onShown(slot) }
            onSurfaceDestroyed: {
                if (slot) { slot.item = null; slot.shown = false; slot.toplevel = null }
                destroy()
            }
        }
    }

    // ---- in-process fallback for video (module loaded only when used) ----
    property var mpvItem: null
    readonly property bool _wantMpv: _inProcess && action !== 2 && source !== ""
    on_WantMpvChanged: Qt.callLater(_syncMpv)
    function _syncMpv() {
        if (_wantMpv && !mpvItem) {
            try {
                mpvItem = Qt.createQmlObject('import io.github.hythamjurdi.mural.mpv; MpvItem { anchors.fill: parent }', host, "mpv")
            } catch (e) {
                _compositorError = "In-process video unavailable: " + e
                return
            }
            mpvItem.audioEnabled = Qt.binding(() => host.audioEnabled)
            mpvItem.muted = Qt.binding(() => host.muted)
            mpvItem.volume = Qt.binding(() => host.volume)
            mpvItem.speed = Qt.binding(() => host.speed)
            mpvItem.scaling = Qt.binding(() => host.scaling)
            mpvItem.hwdec = host.hwdec
            mpvItem.paused = Qt.binding(() => host.action !== 0)
            mpvItem.source = Mural.toLocalFile(Mural.readProject(host.source).entryFile || host.source)
            host.firstFrame()
        } else if (_wantMpv && mpvItem) {
            mpvItem.source = Mural.toLocalFile(Mural.readProject(host.source).entryFile || host.source)
        } else if (!_wantMpv && mpvItem) {
            mpvItem.destroy()
            mpvItem = null
        }
    }

    // ---- per-renderer process ----
    Component {
        id: rendererComponent
        Renderer {
            waylandSocket: host._socket
            size: host.physicalSize
            fps: host.fps
            audioEnabled: host.audioEnabled
            muted: host.muted
            volume: host.volume
            autoMuteByEngine: host.engineAutoMute
            speed: host.speed
            scaling: host.scaling
            anchor: host.anchor
            hwdec: host.hwdec
            videoOutput: host.videoOutput
            webMemoryMode: host.webMemoryMode
            softwareRendering: host.renderMode === 1
            sceneDisableParticles: host.sceneDisableParticles
            sceneDisableParallax: host.sceneDisableParallax
            audioReactive: host.audioReactive
            memoryLimitMb: host.memoryLimitMb
            cpuLimitPercent: host.cpuLimitPercent
            sceneRenderScale: host.sceneRenderScale
            sceneTextureLimit: host.sceneTextureLimit
            sceneShadows: host.sceneShadows
            vramMode: host.vramMode
            videoEngine: host.videoEngine
            sceneMouse: host.sceneMouse
            audioDevice: host.audioDevice
            span: host.span
            sceneEngine: host.sceneEngine
            monitorMemory: host.monitorMemory
            userProperties: host.userProperties
        }
    }

    Component {
        id: slotComponent
        QtObject {
            property Renderer renderer: null
            property Item item: null
            property var toplevel: null
            property bool shown: false
        }
    }

    // ---- private compositor ----
    Component {
        id: compositorComponent
        WaylandCompositor {
            id: comp
            property var outputWindow
            property alias output: out
            useHardwareIntegrationExtension: true
            WaylandOutput {
                id: out
                window: comp.outputWindow
                sizeFollowsWindow: true
                automaticFrameCallback: false   // FrameClock paces clients at the configured FPS
            }
            XdgShell {
                onToplevelCreated: (toplevel, xdgSurface) => host._onToplevel(toplevel, xdgSurface)
            }
            XdgDecorationManagerV1 { preferredMode: XdgToplevel.ServerSideDecoration }
        }
    }

    FrameClock {
        id: clock
        output: host.compositor ? host.compositor.output : null
        fps: host.fps
        running: host.action === 0
    }
}
