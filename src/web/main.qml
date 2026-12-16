import QtQuick
import QtQuick.Window
import QtWebEngine

Window {
    id: win
    visible: true
    width: ctl.width
    height: ctl.height
    color: "black"
    flags: Qt.FramelessWindowHint
    title: "mural-web"

    // spanning screens: the page is laid out for all of them, this window shows its own part
    readonly property bool spanned: ctl.span.length === 6 && ctl.span[2] > 0
    readonly property real spanK: spanned ? win.width / ctl.span[2] : 1

    // render resolution below 100%: the page is laid out at full size (zoom) but drawn into a
    // smaller surface, which is then scaled up to fill the window (less GPU and memory)
    readonly property real rs: ctl.renderScale > 0 && ctl.renderScale < 0.999 ? ctl.renderScale : 1

    WebEngineView {
        id: web
        x: win.spanned ? -ctl.span[0] * win.spanK : 0
        y: win.spanned ? -ctl.span[1] * win.spanK : 0
        width: (win.spanned ? ctl.span[4] * win.spanK : win.width) * win.rs
        height: (win.spanned ? ctl.span[5] * win.spanK : win.height) * win.rs
        transformOrigin: Item.TopLeft
        scale: 1 / win.rs
        smooth: true
        zoomFactor: win.rs
        backgroundColor: "black"
        audioMuted: ctl.muted
        url: prof.schemeReady ? ctl.url : "about:blank"

        profile: WebEngineProfile {
            id: prof
            property bool schemeReady: false
            Component.onCompleted: { ctl.installScheme(prof); schemeReady = true }
            storageName: "mural-web"            // localStorage persists (many wallpapers save settings)
            httpCacheType: WebEngineProfile.DiskHttpCache
            httpCacheMaximumSize: 32 * 1024 * 1024
            persistentCookiesPolicy: WebEngineProfile.AllowPersistentCookies
            spellCheckEnabled: false
        }

        settings.localContentCanAccessFileUrls: ctl.fileAccess
        settings.localContentCanAccessRemoteUrls: true
        settings.playbackRequiresUserGesture: false
        settings.showScrollBars: false
        settings.javascriptCanOpenWindows: false
        settings.pluginsEnabled: false
        settings.webGLEnabled: true
        settings.accelerated2dCanvasEnabled: true
        settings.errorPageEnabled: false
        settings.focusOnNavigationEnabled: false
        settings.localStorageEnabled: true

        Component.onCompleted: {
            const s = WebEngine.script()
            s.name = "mural-we-shim"
            s.sourceCode = ctl.shim
            s.injectionPoint = WebEngineScript.DocumentCreation
            s.worldId = WebEngineScript.MainWorld
            s.runsOnSubFrames = true // frames get the same fetch / media / pause support
            web.userScripts.insert(s)
        }

        function applyAll() {
            const props = JSON.stringify(ctl.allProperties())
            runJavaScript("(function(){var l=window.wallpaperPropertyListener;"
                + "if(l&&typeof l.applyGeneralProperties==='function'){try{l.applyGeneralProperties({fps:" + ctl.fps + "})}catch(e){}}"
                + "if(l&&typeof l.applyUserProperties==='function'){try{l.applyUserProperties(" + props + ")}catch(e){console.log(e)}}"
                + "})()")
            if (ctl.paused) runJavaScript("window.__muralSetPaused && window.__muralSetPaused(true)")
        }

        Connections {
            target: ctl
            function onMediaScript(js) { web.runJavaScript(js) }
        }
        onLoadingChanged: (info) => {
            if (ctl.consoleLog) console.log("page: load", info.url, info.status, info.errorString)
            if (info.status === WebEngineView.LoadSucceededStatus) {
                if (win.rs < 1 && Math.abs(web.zoomFactor - win.rs) > 0.001) web.zoomFactor = win.rs
                // some wallpapers register their listener a little after load
                applyAll()
                lateApply.start()
            }
        }
        Timer { id: lateApply; interval: 1200; onTriggered: web.applyAll() }

        property int errorsLogged: 0
        onJavaScriptConsoleMessage: (level, message, line, source) => {
            if (message === "__MURAL_AUDIO__") ctl.startAudio()
            else if (message === "__MURAL_MEDIA__") ctl.startMedia()
            else if (ctl.consoleLog) console.log("page:", message)
            else if (level === WebEngineView.ErrorMessageLevel && web.errorsLogged < 40) {
                // page errors go to Mural's log (muralctl diag), the first few of them
                web.errorsLogged++
                console.warn("page error:", message, "(" + String(source).replace(/^.*\//, "") + ":" + line + ")")
            }
        }

        onRenderProcessTerminated: (status, code) => {
            // Renderer died (OOM, crash): reload once in a while instead of staying black.
            reloadTimer.start()
        }
        Timer { id: reloadTimer; interval: 2000; onTriggered: web.reload() }

        onContextMenuRequested: (request) => request.accepted = true
    }

    Connections {
        target: ctl
        function onPropsChanged() { web.applyAll() }
        function onPausedChanged() {
            web.runJavaScript("window.__muralSetPaused && window.__muralSetPaused(" + ctl.paused + ")")
            if (!ctl.paused) ctl.startAudio()
        }
        function onAudioFrame(values) {
            if (!ctl.paused) web.runJavaScript("window.__muralAudio && window.__muralAudio(" + JSON.stringify(values) + ")")
        }
    }
}
