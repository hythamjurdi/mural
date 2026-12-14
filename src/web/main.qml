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

    WebEngineView {
        id: web
        x: win.spanned ? -ctl.span[0] * win.spanK : 0
        y: win.spanned ? -ctl.span[1] * win.spanK : 0
        width: win.spanned ? ctl.span[4] * win.spanK : win.width
        height: win.spanned ? ctl.span[5] * win.spanK : win.height
        backgroundColor: "black"
        audioMuted: ctl.muted
        url: ctl.url

        profile: WebEngineProfile {
            storageName: "mural-web"            // localStorage persists (many wallpapers save settings)
            httpCacheType: WebEngineProfile.DiskHttpCache
            httpCacheMaximumSize: 32 * 1024 * 1024
            persistentCookiesPolicy: WebEngineProfile.AllowPersistentCookies
            spellCheckEnabled: false
        }

        settings.localContentCanAccessFileUrls: true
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
            s.runsOnSubFrames = false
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

        onLoadingChanged: (info) => {
            if (info.status === WebEngineView.LoadSucceededStatus) {
                // some wallpapers register their listener a little after load
                applyAll()
                lateApply.start()
            }
        }
        Timer { id: lateApply; interval: 1200; onTriggered: web.applyAll() }

        onJavaScriptConsoleMessage: (level, message, line, source) => {
            if (message === "__MURAL_AUDIO__") ctl.startAudio()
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
