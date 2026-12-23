import QtQuick
import QtQuick.Controls
import QtQuick.Window
import io.github.hythamjurdi.mural

// Everything one screen's wallpaper does, independent of Plasma so it can be tested alone.
// `cfg` is Plasma's per-screen configuration map (or any object with the same keys).
Item {
    id: view

    property var cfg
    property string screenName: Screen.name || "screen"
    property int policyAction: 0           // from the fullscreen / window monitor (Plasma side)
    property string policyReason: ""
    signal writeConfig(string key, var value)

    // ---- outputs ----
    property color accentColor: "transparent"
    readonly property alias host: host
    readonly property alias controller: controller
    readonly property int effectiveAction: _effective
    readonly property string currentPath: _currentPath
    readonly property var project: _project

    // ---- helpers ----
    function c(key, def) {
        if (!cfg) return def
        const v = cfg[key]
        return (v === undefined || v === null || v === "") ? def : v
    }

    // ---- spanning across monitors ----
    // This screen's place in the box around all screens: [x, y, w, h, canvasW, canvasH].
    // Each screen with the same wallpaper and "Span" on shows its own part of it.
    property int _screensRevision: 0
    Connections {
        target: Qt.application
        function onScreensChanged() { view._screensRevision++ }
    }
    readonly property var spanRect: {
        view._screensRevision
        if (!c("SpanScreens", false)) return []
        const screens = Qt.application.screens || []
        if (screens.length < 2) return []
        let x0 = Infinity, y0 = Infinity, x1 = -Infinity, y1 = -Infinity
        for (let i = 0; i < screens.length; i++) {
            const s = screens[i]
            x0 = Math.min(x0, s.virtualX); y0 = Math.min(y0, s.virtualY)
            x1 = Math.max(x1, s.virtualX + s.width); y1 = Math.max(y1, s.virtualY + s.height)
        }
        return [Screen.virtualX - x0, Screen.virtualY - y0, Screen.width, Screen.height, x1 - x0, y1 - y0]
    }

    // ---- what to play ----
    property string _currentPath: ""
    property var _project: ({})
    property int _playlistIndex: 0
    readonly property bool playlistOn: c("PlaylistEnabled", false) && playlistPaths.length > 0
    readonly property var playlistPaths: {
        const p = c("Playlist", [])
        return Array.isArray(p) ? p.filter(x => x && x.length > 0) : (p ? String(p).split(",").filter(x => x.length > 0) : [])
    }

    property string _manualPath: ""   // applied from the app / D-Bus while a playlist runs
    function _resolvePath() {
        let p = c("WallpaperPath", "")
        if (playlistOn && _manualPath) {
            p = _manualPath
        } else if (playlistOn) {
            if (c("PlaylistMode", 0) === 1) {
                const s = _scheduledPath()
                if (s) p = s
            } else {
                _playlistIndex = Math.max(0, Math.min(_playlistIndex, playlistPaths.length - 1))
                p = playlistPaths[_playlistIndex]
            }
        }
        p = Mural.toLocalFile(p)
        if (p !== _currentPath) {
            // Applying a wallpaper by hand (not a playlist moving on) starts it again if this
            // screen was paused or stopped: you want to see what you picked.
            if (_currentPath && (!playlistOn || _manualPath)) { userPaused = false; userStopped = false }
            _currentPath = p
            _snapshotUrl = ""
            _project = p ? Mural.readProject(p) : ({})
            _loadUserProps()
            _updateAccent()
        }
    }

    // The wallpaper's folder can be missing when Plasma starts: a second drive or Steam library
    // that is mounted a moment after login (KDE's automounter, udisks). Keep looking for it
    // instead of staying black until the wallpaper is applied again: every 2 s for the first
    // two minutes, then every 30 s.
    Timer {
        id: projectRetry
        property int tries: 0
        running: !!view._currentPath && !view._project.valid
        interval: tries < 60 ? 2000 : 30000
        repeat: true
        onRunningChanged: if (!running) tries = 0
        onTriggered: {
            tries++
            const p = Mural.readProject(view._currentPath)
            if (p && p.valid) {
                view._project = p
                view._loadUserProps()
                view._updateAccent()
            }
        }
    }

    // Time-of-day schedule: JSON [{ "time": "07:00", "path": "..." }, ...]
    function _scheduledPath() {
        let entries = []
        try { entries = JSON.parse(c("PlaylistSchedule", "[]")) } catch (e) { return "" }
        if (!entries.length) return ""
        const now = new Date()
        const mins = now.getHours() * 60 + now.getMinutes()
        const toMin = t => { const a = String(t).split(":"); return (+a[0]) * 60 + (+a[1] || 0) }
        entries.sort((a, b) => toMin(a.time) - toMin(b.time))
        let pick = entries[entries.length - 1]   // before the first entry -> last entry of "yesterday"
        for (const e of entries) if (toMin(e.time) <= mins) pick = e
        return pick.path || ""
    }

    Connections {
        target: (view.cfg && view.cfg.valueChanged !== undefined) ? view.cfg : null
        ignoreUnknownSignals: true
        function onValueChanged() { view._resolvePath() }
    }
    onCfgChanged: _resolvePath()
    Component.onCompleted: { _resolvePath(); _syncAudioWatch() }
    // KConfigPropertyMap doesn't always emit per-key change signals for JS access; poll cheaply.
    Timer { interval: 1500; running: true; repeat: true; onTriggered: view._resolvePath() }

    Timer {
        id: playlistTimer
        interval: Math.max(1, view.c("PlaylistIntervalMin", 30)) * 60000
        running: view.playlistOn && view.c("PlaylistMode", 0) === 0 && !(view.c("PlaylistPauseWhenHidden", true) && view._effective !== 0)
        repeat: true
        onTriggered: view.next()
    }
    Timer { // schedule mode: re-check every minute
        interval: 60000; repeat: true
        running: view.playlistOn && view.c("PlaylistMode", 0) === 1
        onTriggered: view._resolvePath()
    }

    // Mouse over empty desktop (scene position in window coordinates); only used when the
    // "Scenes react to the mouse" option is on
    function pointerAt(sceneX, sceneY) {
        const r = host.renderer
        if (!r || width <= 0 || height <= 0) return
        const p = view.mapFromItem(null, sceneX, sceneY)
        r.pointer(p.x / width, p.y / height)
    }
    function pressAt(sceneX, sceneY, down) {
        const r = host.renderer
        if (!r || width <= 0 || height <= 0) return
        const p = view.mapFromItem(null, sceneX, sceneY)
        if (down) r.press(p.x / width, p.y / height)
        else r.release(p.x / width, p.y / height)
        view._lastButton = Date.now()
    }
    property double _lastButton: 0
    function clickAt(sceneX, sceneY) {
        const r = host.renderer
        if (!r || width <= 0 || height <= 0) return
        // web pages already got this one as down + up, unless the desktop kept the press to itself
        if (Date.now() - view._lastButton < 1500 && r.engine === "mural-web") return
        const p = view.mapFromItem(null, sceneX, sceneY)
        r.click(p.x / width, p.y / height)
    }

    // ---- for the desktop's right-click menu ----
    readonly property var memory: host.renderer ? host.renderer.memory : ({})
    function refreshMemory() { if (host.renderer) host.renderer.refreshMemory() }
    function reload() { MuralConfig.clearBroken(view._project.id || ""); host.reload() }
    function openFolder() {
        const p = view._project.path || ""
        if (!p) return
        // a plain video/image file opens the folder it is in
        const dir = view._project.entryFile === p ? p.substring(0, p.lastIndexOf("/")) : p
        Qt.openUrlExternally(Mural.toUrl(dir))
    }

    function next() { _step(1) }
    function previous() { _step(-1) }
    function random() {
        _manualPath = ""
        if (playlistOn) { _playlistIndex = Math.floor(Math.random() * playlistPaths.length); _resolvePath(); return }
        _withLibrary("random")
    }
    function _step(dir) {
        _manualPath = ""
        if (playlistOn) {
            if (c("PlaylistShuffle", false) && playlistPaths.length > 2) {
                let i = _playlistIndex
                while (i === _playlistIndex) i = Math.floor(Math.random() * playlistPaths.length)
                _playlistIndex = i
            } else {
                _playlistIndex = (_playlistIndex + dir + playlistPaths.length) % playlistPaths.length
            }
            _resolvePath()
            return
        }
        _withLibrary(dir > 0 ? "next" : "prev")
    }
    function setWallpaper(path) {
        if (playlistOn) _manualPath = Mural.toLocalFile(path)   // show it now; the playlist resumes on its next step
        writeConfig("WallpaperPath", Mural.toLocalFile(path))
        Qt.callLater(_resolvePath)
    }

    // The library is only needed for next/previous/random without a playlist: it is created
    // the first time one of those is used, so plasmashell doesn't scan anything otherwise.
    property Library library: null
    property string _pendingLibraryAction: ""
    function _withLibrary(what) {
        if (!library) library = libComponent.createObject(view)
        if (library.loading || library.totalCount === 0) _pendingLibraryAction = what
        else _libraryStep(what)
    }
    function _libraryStep(what) {
        const p = what === "random" ? library.randomPath(_currentPath)
                                    : library.neighbourPath(_currentPath, what === "prev" ? -1 : 1)
        if (p && p !== _currentPath) setWallpaper(p)
    }
    Component { id: libComponent; Library { hideUnsupported: true } }
    Connections {
        target: view.library
        function onLoadingChanged() {
            if (!view.library.loading && view._pendingLibraryAction) {
                const what = view._pendingLibraryAction
                view._pendingLibraryAction = ""
                view._libraryStep(what)
            }
        }
    }

    // ---- user properties of the current wallpaper ----
    property var _userProps: ({})
    function _loadUserProps() { _userProps = _project && _project.id ? Mural.userProperties(_project.id) : ({}) }
    Connections {
        target: Mural
        function onUserPropertiesChanged(id) { if (!id || (view._project && id === view._project.id)) view._loadUserProps() }
    }

    // ---- when to play / pause / stop ----
    property bool userPaused: false
    property bool userStopped: false
    property bool userMuted: false
    readonly property bool idleTriggered: c("ActionIdle", 0) > 0 && SystemState.idleSeconds >= c("IdleMinutes", 10) * 60
    readonly property int _systemAction: Math.max(
        policyAction,
        SystemState.locked ? c("ActionLocked", 1) : 0,
        idleTriggered ? c("ActionIdle", 0) : 0,
        SystemState.onBattery ? c("ActionBattery", 1) : 0,
        SystemState.sleeping ? 1 : 0)
    readonly property int _wanted: (MuralConfig.safeMode || !_project.valid) ? 2
                                  : userStopped ? 2 : Math.max(_systemAction, userPaused ? 1 : 0)
    property int _effective: 0
    readonly property string reason: {
        if (MuralConfig.safeMode) return "Safe mode is on"
        if (userStopped) return "Stopped by you"
        if (userPaused && _systemAction === 0) return "Paused by you"
        if (SystemState.sleeping) return "System is going to sleep"
        if (SystemState.locked && c("ActionLocked", 1) > 0) return "Screen locked"
        if (idleTriggered) return "Idle"
        if (SystemState.onBattery && c("ActionBattery", 1) > 0) return "On battery"
        if (policyAction > 0) return policyReason
        return ""
    }

    on_WantedChanged: {
        if (_wanted > _effective) {
            resumeTimer.stop()
            if (_wanted === 2 && _project.valid) {
                // Pause right away (invisible, and it captures the current frame). Fully stop only if it
                // lasts: a window that's fullscreen for a moment (screenshot overlay, a game launcher)
                // shouldn't restart the wallpaper. Stops you ask for yourself happen right away.
                if (_effective === 0) _setEffective(1)
                if (userStopped || MuralConfig.safeMode) { stopTimer.stop(); _goStopped() }
                else stopTimer.restart()
            } else {
                stopTimer.stop()
                _setEffective(_wanted)
            }
        } else if (_wanted < _effective || (_wanted < 2 && (stopTimer.running || _stopPending))) {
            stopTimer.stop()
            _stopPending = false
            resumeTimer.restart()              // resuming: after a short delay (avoids flicker on alt-tab)
        }
    }

    // Swap to the still image only once it has loaded, so stopping never flashes black.
    property bool _stopPending: false
    function _goStopped() {
        if (_effective === 2) return
        _stopPending = true
        stopFallback.restart()
        _maybeFinishStop()
    }
    function _maybeFinishStop() {
        if (!_stopPending || _snapshotPending) return
        const mode = c("StoppedDisplay", 0)
        if (mode === 2 || still.source.toString() === "" || still.status === Image.Ready || still.status === Image.Error) {
            _stopPending = false
            stopFallback.stop()
            _setEffective(2)
        }
    }
    Timer { id: stopFallback; interval: 1500; onTriggered: if (view._stopPending) { view._stopPending = false; view._setEffective(2) } }
    Timer { id: resumeTimer; interval: Math.max(0, view.c("ResumeDelayMs", 1500)); onTriggered: view._setEffective(view._wanted) }
    Timer { id: stopTimer; interval: Math.max(0, view.c("StopDelayMs", 2000)); onTriggered: if (view._wanted === 2) view._goStopped() }

    property bool _snapshotPending: false
    function _setEffective(a) {
        // Snapshot when leaving the *playing* state (a paused client may no longer hold a valid frame).
        if (a === 2 && _effective === 0 && host.liveItem && c("StoppedDisplay", 0) === 0 && !_snapshotPending) {
            // Keep a still of the last frame so the desktop doesn't go blank while stopped.
            _snapshotPending = true
            const target = host.liveItem
            const size = Qt.size(Math.min(target.width * target.scale, 3840), Math.min(target.height * target.scale, 2160))
            const ok = target.grabToImage(function(result) {
                result.saveToFile(Mural.snapshotPath(view.screenName))
                view._snapshotUrl = ""
                view._snapshotUrl = Mural.toUrl(Mural.snapshotPath(view.screenName)) + "?" + Date.now()
                view._snapshotPending = false
                view._effective = view._wanted
            }, size)
            if (ok) { snapshotTimeout.restart(); return }
            _snapshotPending = false
        }
        if (a === 1 && _effective === 0 && host.liveItem && c("StoppedDisplay", 0) === 0) {
            // Pausing: remember this frame in case we get stopped later.
            _snapshotPending = true
            const ok = host.liveItem.grabToImage(function(result) {
                result.saveToFile(Mural.snapshotPath(view.screenName))
                view._snapshotUrl = Mural.toUrl(Mural.snapshotPath(view.screenName)) + "?" + Date.now()
                view._snapshotPending = false
                Qt.callLater(view._maybeFinishStop)
            })
            if (!ok) _snapshotPending = false
        }
        _effective = a
    }
    Timer { id: snapshotTimeout; interval: 700; onTriggered: if (view._snapshotPending) { view._snapshotPending = false; view._effective = view._wanted } }
    property string _snapshotUrl: ""

    // ---- audio ----
    readonly property bool autoMute: c("AudioEnabled", false) && c("AutoMuteOtherAudio", true)
    property bool _audioRetained: false
    function _syncAudioWatch() {
        if (autoMute && !_audioRetained) { SystemState.retainAudioWatch(); _audioRetained = true }
        else if (!autoMute && _audioRetained) { SystemState.releaseAudioWatch(); _audioRetained = false }
    }
    onAutoMuteChanged: _syncAudioWatch()
    Component.onDestruction: if (_audioRetained) SystemState.releaseAudioWatch()
    readonly property bool effectiveMuted: userMuted || (autoMute && SystemState.otherAudioPlaying)

    // ---- visuals ----
    Rectangle { anchors.fill: parent; color: view.c("BackgroundColor", "#000000") }

    Item {
        id: content
        anchors.fill: parent
        // OLED care: tiny periodic shift so static parts don't burn in
        property int shiftStep: 0
        readonly property bool shifting: view.c("PixelShift", false)
        transform: Translate {
            x: content.shifting ? [0, 2, 2, 0, -2, -2][content.shiftStep % 6] : 0
            y: content.shifting ? [0, 0, 2, 2, 2, 0][content.shiftStep % 6] : 0
        }
        scale: shifting ? 1.004 : 1
        Timer {
            interval: Math.max(1, view.c("PixelShiftMinutes", 5)) * 60000
            running: content.shifting; repeat: true
            onTriggered: content.shiftStep++
        }

        // Still image: preview while starting, or the frozen frame / preview while stopped.
        Image {
            id: still
            anchors.fill: parent
            fillMode: view.c("Scaling", 0) === 1 ? Image.PreserveAspectFit : view.c("Scaling", 0) === 2 ? Image.Stretch : Image.PreserveAspectCrop
            // crop anchor (0 centre, 1 top, 2 bottom, 3 left, 4 right), as the renderer does it
            verticalAlignment: view.c("ScalingAnchor", 0) === 1 ? Image.AlignTop : view.c("ScalingAnchor", 0) === 2 ? Image.AlignBottom : Image.AlignVCenter
            horizontalAlignment: view.c("ScalingAnchor", 0) === 3 ? Image.AlignLeft : view.c("ScalingAnchor", 0) === 4 ? Image.AlignRight : Image.AlignHCenter
            asynchronous: true
            cache: false
            smooth: true
            sourceSize: Qt.size(Math.min(3840, view.width * 1.0), Math.min(2160, view.height * 1.0))
            readonly property bool stoppedLook: view._effective === 2 || view._stopPending
            readonly property bool needed: !host.hasLiveContent || stoppedLook
            source: {
                if (!needed) return ""   // free the memory once the live wallpaper is up
                if (view._project.type === "image") return Mural.toUrl(view._project.entryFile)
                if (stoppedLook) {
                    const mode = view.c("StoppedDisplay", 0)
                    if (mode === 2) return ""
                    if (mode === 0 && view._snapshotUrl) return view._snapshotUrl
                }
                return view._project.preview || ""
            }
            opacity: host.hasLiveContent && view._effective !== 2 ? 0 : 1
            onStatusChanged: if (status === Image.Ready || status === Image.Error) view._maybeFinishStop()
        }

        // A scene can take a while to load the first time (3D scenes compile their shaders);
        // say so instead of showing an unexplained still.
        Rectangle {
            z: 10
            visible: view._effective === 0 && !host.hasLiveContent && !!host.renderer
                     && host.renderer.state === Renderer.Running && !host.renderer.contentReady
            anchors { right: parent.right; bottom: parent.bottom; margins: 24 }
            width: loadingRow.implicitWidth + 24
            height: loadingRow.implicitHeight + 16
            radius: height / 2
            color: Qt.rgba(0, 0, 0, 0.55)
            Row {
                id: loadingRow
                anchors.centerIn: parent
                spacing: 8
                BusyIndicator { width: 22; height: 22; running: parent.parent.visible }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    color: "white"
                    font.pixelSize: 14
                    text: "Loading wallpaper…"
                }
            }
        }

        RenderHost {
            id: host
            anchors.fill: parent
            visible: view._effective !== 2
            screenName: view.screenName
            source: view._project.valid && view._project.type !== "image" ? view._currentPath : ""
            action: view._effective
            fps: view.c("Fps", 30)
            audioEnabled: view.c("AudioEnabled", false)
            muted: view.effectiveMuted
            volume: view.c("Volume", 50)
            engineAutoMute: view.c("AutoMuteOtherAudio", true)
            speed: view.c("Speed", 1.0)
            scaling: view.c("Scaling", 0)
            anchor: view.c("ScalingAnchor", 0)
            hwdec: view.c("Hwdec", "auto-safe")
            videoOutput: view.c("VideoOutput", 0)
            webMemoryMode: view.c("WebMemoryMode", 1)
            renderMode: view.c("RenderMode", 0)
            sceneDisableParticles: view.c("SceneDisableParticles", false)
            sceneDisableParallax: view.c("SceneDisableParallax", false)
            audioReactive: view.c("AudioReactive", true)
            memoryLimitMb: view.c("MemoryLimitMb", 0)
            sceneEngine: Number(view._userProps["__mural_sceneEngine"] || 0) > 0 ? Number(view._userProps["__mural_sceneEngine"]) : view.c("SceneEngine", 0)
            cpuLimitPercent: view.cfg && view.cfg["CpuLimitPercent"] !== undefined ? view.cfg["CpuLimitPercent"] : 300
            sceneRenderScale: view.c("SceneRenderScale", 1.0)
            sceneTextureLimit: view.c("SceneTextureLimit", 0)
            sceneShadows: view.c("SceneShadows", true)
            vramMode: view.c("VramMode", 0)
            videoEngine: view.c("VideoEngine", 0)
            sceneMouse: view.c("SceneMouse", false)
            audioDevice: view.c("AudioDevice", "")
            span: view.spanRect
            monitorMemory: controller.monitoring || view.c("DebugOverlay", false)
            crossfade: view.c("Crossfade", true)
            userProperties: view._userProps
            onFirstFrame: lockSyncTimer.restart()
        }
    }

    // Idle dimming (OLED friendly)
    Rectangle {
        anchors.fill: parent
        color: "black"
        opacity: view.c("IdleDimPercent", 0) > 0 && SystemState.idleSeconds >= view.c("IdleMinutes", 10) * 60 ? view.c("IdleDimPercent", 0) / 100 : 0
        Behavior on opacity { NumberAnimation { duration: 1500 } }
    }

    // ---- accent colour (for "Accent colour from wallpaper") ----
    function _updateAccent() {
        let col = "transparent"
        if (_project && _project.properties) {
            for (const p of _project.properties)
                if (p.key === "schemecolor") { col = Mural.weColor(_userProps[p.key] !== undefined ? _userProps[p.key] : p.value); break }
        }
        accentColor = col
    }

    // ---- lock screen sync ----
    Timer {
        id: lockSyncTimer
        interval: 2500
        onTriggered: {
            if (!view.c("LockScreenSync", false) || !host.liveItem) return
            const target = host.liveItem
            target.grabToImage(function(result) {
                const path = Mural.snapshotPath(view.screenName + "-lock")
                if (result.saveToFile(path)) Mural.syncLockScreen(path)
            })
        }
    }

    // ---- D-Bus / context menu control ----
    ScreenController {
        id: controller
        screenName: view.screenName
        title: view._project.title || ""
        path: view._currentPath
        type: view._project.type || ""
        state: {
            if (!view._project.valid) return "none"
            if (view._effective === 2) return "stopped"
            if (view._effective === 1) return "paused"
            const r = host.renderer
            if (!r) return host.inProcess || view._project.type === "image" ? "running" : "starting"
            switch (r.state) {
            case Renderer.Starting: return "starting"
            case Renderer.Running: return "running"
            case Renderer.Paused: return "paused"
            case Renderer.Crashed: return "crashed"
            case Renderer.Broken: return "broken"
            case Renderer.Unsupported: return "unsupported"
            case Renderer.Missing: return "missing"
            default: return "stopped"
            }
        }
        reason: view.reason
        muted: view.effectiveMuted
        audioEnabled: view.c("AudioEnabled", false)
        memory: host.renderer ? host.renderer.memory : ({})
        renderMode: (host.inProcess ? "in-process" : (view.c("RenderMode", 0) === 1 ? "software" : "isolated"))
                    + (host.renderer && host.renderer.engine ? ", " + host.renderer.engine : "")
        rendererLog: host.renderer ? host.renderer.log : ""
        commandLine: host.renderer ? host.renderer.commandLine : ""
        lastError: host.renderer ? [host.renderer.lastError, host.renderer.fallbackNote].filter(x => x).join(" — ") : host.compositorError

        onPauseRequested: view.userPaused = true
        onResumeRequested: { view.userPaused = false; view.userStopped = false }
        onTogglePauseRequested: {
            if (view.userPaused || view.userStopped) { view.userPaused = false; view.userStopped = false }
            else view.userPaused = true
        }
        onStopRequested: view.userStopped = true
        onNextRequested: view.next()
        onPreviousRequested: view.previous()
        onRandomRequested: view.random()
        onToggleMuteRequested: view.userMuted = !view.userMuted
        onReloadRequested: { MuralConfig.clearBroken(view._project.id || ""); host.reload() }
        onSetWallpaperRequested: (path) => view.setWallpaper(path)
        onIdentifyRequested: identifyOverlay.flash()
    }

    // ---- "Identify monitors": big label on this screen for a few seconds ----
    Rectangle {
        id: identifyOverlay
        function flash() { opacity = 1; identifyTimer.restart() }
        opacity: 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 300 } }
        anchors.centerIn: parent
        width: idCol.implicitWidth + 80
        height: idCol.implicitHeight + 50
        radius: 18
        color: "#d0101418"
        Column {
            id: idCol
            anchors.centerIn: parent
            spacing: 6
            Text { anchors.horizontalCenter: parent.horizontalCenter; color: "white"; font.pixelSize: 64; font.bold: true; text: MuralConfig.displayName(view.screenName) }
            Text { anchors.horizontalCenter: parent.horizontalCenter; color: "#c0ffffff"; font.pixelSize: 24; text: view.screenName + "  ·  " + Math.round(view.width * Screen.devicePixelRatio) + "×" + Math.round(view.height * Screen.devicePixelRatio) }
        }
        Timer { id: identifyTimer; interval: 3500; onTriggered: identifyOverlay.opacity = 0 }
    }

    // ---- debug overlay ----
    Rectangle {
        visible: view.c("DebugOverlay", false)
        anchors { right: parent.right; bottom: parent.bottom; margins: 60 }
        width: dbg.implicitWidth + 24; height: dbg.implicitHeight + 16
        color: "#c0000000"; radius: 8
        Text {
            id: dbg
            anchors.centerIn: parent
            color: "white"; font.family: "monospace"; font.pixelSize: 13
            text: {
                const r = host.renderer
                const m = r ? r.memory : {}
                return "Mural " + Mural.version + "  [" + MuralConfig.displayName(view.screenName) + " / " + view.screenName + "]\n"
                    + (view._project.title || "-") + " (" + (view._project.type || "-") + ")\n"
                    + "state: " + controller.state + (view.reason ? "  — " + view.reason : "") + "\n"
                    + "mode: " + controller.renderMode + "  fps cap: " + view.c("Fps", 30) + "\n"
                    + "RAM (PSS): " + (m.pss !== undefined ? Mural.formatBytes(m.pss) : "-")
                    + "  GPU: " + (m.gpu !== undefined ? Mural.formatBytes(m.gpu) : "-")
                    + "  procs: " + (m.processes || 0)
                    + (r && r.lastError ? "\nerror: " + r.lastError : "")
            }
        }
    }
}
