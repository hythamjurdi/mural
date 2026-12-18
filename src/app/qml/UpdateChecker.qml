import QtQuick
import QtCore
import io.github.hythamjurdi.mural

// Asks GitHub for Mural's newest release (at most every 12 hours, only while this window is
// open; Plasma itself never goes online for this). Nothing is downloaded or installed: the
// header shows "Update available" and the user updates the way their distro does it.
QtObject {
    id: upd
    readonly property string repo: "hythamjurdi/mural"
    readonly property string current: Mural.version

    property bool enabled: store.enabled
    property bool checking: false
    property string error: ""
    readonly property string latest: store.latest
    readonly property string latestUrl: store.latestUrl
    readonly property string latestNotes: store.latestNotes
    readonly property bool available: enabled && latest !== "" && newer(latest, current) && latest !== store.skipped
    readonly property var install: Mural.installInfo()

    property Settings store: Settings {
        location: StandardPaths.writableLocation(StandardPaths.GenericConfigLocation) + "/mural/app.conf"
        category: "updates"
        property bool enabled: true
        property double lastCheck: 0
        property string latest: ""
        property string latestUrl: ""
        property string latestNotes: ""
        property string skipped: ""
    }

    function setEnabled(on) { store.enabled = on; if (on) check(true) }
    function skip() { store.skipped = latest }

    // "v0.9.16" / "0.9.16" -> [0, 9, 16]; a is newer than b?
    function parts(v) { return String(v).replace(/^v/, "").split(/[.-]/).map(x => parseInt(x, 10) || 0) }
    function newer(a, b) {
        const x = parts(a), y = parts(b)
        for (let i = 0; i < Math.max(x.length, y.length); i++) {
            const d = (x[i] || 0) - (y[i] || 0)
            if (d !== 0) return d > 0
        }
        return false
    }

    function check(force) {
        if (!store.enabled || checking) return
        if (!force && Date.now() - store.lastCheck < 12 * 3600 * 1000) return
        checking = true
        error = ""
        const xhr = new XMLHttpRequest()
        xhr.onreadystatechange = function () {
            if (xhr.readyState !== XMLHttpRequest.DONE) return
            upd.checking = false
            if (xhr.status === 200) {
                try {
                    const r = JSON.parse(xhr.responseText)
                    store.latest = String(r.tag_name || "").replace(/^v/, "")
                    store.latestUrl = r.html_url || ("https://github.com/" + upd.repo + "/releases")
                    store.latestNotes = String(r.body || "").slice(0, 4000)
                    store.lastCheck = Date.now()
                } catch (e) {
                    upd.error = "Couldn't read GitHub's answer"
                }
            } else if (xhr.status === 404) {
                store.latest = ""          // no releases yet
                store.lastCheck = Date.now()
            } else {
                upd.error = xhr.status ? "GitHub answered " + xhr.status : "No connection to GitHub"
            }
        }
        xhr.open("GET", "https://api.github.com/repos/" + repo + "/releases/latest")
        xhr.setRequestHeader("Accept", "application/vnd.github+json")
        xhr.send()
    }

    property Timer timer: Timer {
        interval: 60 * 60 * 1000    // the window can stay open for days
        repeat: true
        running: store.enabled
        onTriggered: upd.check(false)
    }

    Component.onCompleted: check(false)
}
