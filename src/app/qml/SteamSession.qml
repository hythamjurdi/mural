import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import QtWebEngine

// Direct subscribe / unsubscribe: you sign in to steamcommunity.com once inside Mural (cookies are
// kept in Mural's own browser profile, ~/.local/share/mural/QtWebEngine/mural-steam). Mural then
// calls the same endpoint the Workshop page's green "Subscribe" button uses, and the Steam client
// downloads the item exactly as if you'd clicked it on the website.
Item {
    id: session

    property bool signedIn: false
    property string steamId: ""
    property bool checked: false
    property bool busy: false
    property var subscribedIds: ({})          // id -> true (known subscribed this session)
    signal result(string id, string action, bool ok, string message)

    readonly property WebEngineProfile profile: WebEngineProfile {
        storageName: "mural-steam"
        offTheRecord: false
        persistentCookiesPolicy: WebEngineProfile.ForcePersistentCookies
        httpCacheType: WebEngineProfile.DiskHttpCache
        httpCacheMaximumSize: 16 * 1024 * 1024
    }

    // --- hidden worker page (created only when needed, so the app stays light) ---
    property var worker: null
    property var queue: []                    // [{ action: "check"|"subscribe"|"unsubscribe"|"logout", id }]
    property var current: null

    function _ensureWorker() {
        if (!worker) worker = workerComponent.createObject(session)
    }
    function _enqueue(job) {
        queue.push(job)
        _next()
    }
    function _next() {
        if (current || queue.length === 0) return
        _ensureWorker()
        current = queue.shift()
        busy = true
        const url = current.action === "check" || current.action === "logout"
            ? "https://steamcommunity.com/my/"
            : "https://steamcommunity.com/sharedfiles/filedetails/?id=" + current.id
        if (worker.url.toString() === url) worker.reload()
        else worker.url = url
        jobTimeout.restart()
    }
    function _finish(ok, message) {
        const job = current
        current = null
        busy = queue.length > 0
        jobTimeout.stop()
        if (job && job.action !== "check")
            result(job.id || "", job.action, ok, message || "")
        Qt.callLater(_next)
    }
    Timer { id: jobTimeout; interval: 25000; onTriggered: session._finish(false, "Steam didn't answer in time") }

    function checkSignIn() { _enqueue({ action: "check" }) }
    function subscribe(id) { _enqueue({ action: "subscribe", id: id }) }
    function unsubscribe(id) { _enqueue({ action: "unsubscribe", id: id }) }
    function signOut() { _enqueue({ action: "logout" }) }
    function openSignIn() {
        if (!signInWindow) signInWindow = signInComponent.createObject(session)
        signInWindow.show()
        signInWindow.raise()
        signInWindow.requestActivate()
    }
    property var signInWindow: null

    readonly property string _stateJs: "JSON.stringify({ sid: (typeof g_steamID !== 'undefined' && g_steamID) ? String(g_steamID) : '',"
        + " sub: !!(document.getElementById('SubscribeItemBtn') && document.getElementById('SubscribeItemBtn').classList.contains('toggled')) })"

    function _actionJs(action, id) {
        return "(function(){var ID='" + id + "';"
            + "if (typeof g_sessionID === 'undefined' || !g_steamID) { console.log('__MURAL__' + JSON.stringify({ok:false, signedOut:true})); return; }"
            + "var b = new URLSearchParams(); b.append('id', ID); b.append('appid', '431960'); b.append('sessionid', g_sessionID);"
            + "fetch('https://steamcommunity.com/sharedfiles/" + action + "', {method:'POST', body:b, credentials:'include'})"
            + ".then(function(r){ return r.text(); })"
            + ".then(function(t){ var j = {}; try { j = JSON.parse(t); } catch(e) {}"
            + "  console.log('__MURAL__' + JSON.stringify({ok: j.success === 1 || t.indexOf('\"success\":1') >= 0, code: j.success})); })"
            + ".catch(function(e){ console.log('__MURAL__' + JSON.stringify({ok:false, error:String(e)})); });})()"
    }

    Component {
        id: workerComponent
        WebEngineView {
            width: 1024; height: 768
            visible: false
            profile: session.profile
            settings.javascriptCanOpenWindows: false
            onLoadingChanged: (info) => {
                if (!session.current) return
                if (info.status === WebEngineView.LoadFailedStatus) { session._finish(false, "Couldn't reach steamcommunity.com"); return }
                if (info.status !== WebEngineView.LoadSucceededStatus) return
                runJavaScript(session._stateJs, function(res) {
                    let st = {}
                    try { st = JSON.parse(res) } catch (e) {}
                    session.signedIn = !!st.sid
                    session.steamId = st.sid || ""
                    session.checked = true
                    const job = session.current
                    if (!job) return
                    if (job.action === "check") { session._finish(true, ""); return }
                    if (!st.sid) { session._finish(false, "signed-out"); return }
                    if (job.action === "logout") {
                        runJavaScript("(function(){var b=new URLSearchParams();b.append('sessionid',g_sessionID);"
                            + "fetch('/login/logout/',{method:'POST',body:b,credentials:'include'}).then(function(){console.log('__MURAL__{\"ok\":true}')});})()")
                        return
                    }
                    if (job.action === "subscribe" && st.sub) {
                        const m = session.subscribedIds; m[job.id] = true; session.subscribedIds = m
                        session._finish(true, "already subscribed")
                        return
                    }
                    runJavaScript(session._actionJs(job.action, job.id))
                })
            }
            onJavaScriptConsoleMessage: (level, message) => {
                if (!message.startsWith("__MURAL__") || !session.current) return
                let r = {}
                try { r = JSON.parse(message.substring(9)) } catch (e) {}
                const job = session.current
                if (job.action === "logout") {
                    session.signedIn = false
                    session.steamId = ""
                    session._finish(true, "")
                    return
                }
                if (r.signedOut) { session.signedIn = false; session._finish(false, "signed-out"); return }
                if (r.ok) {
                    const m = session.subscribedIds
                    if (job.action === "subscribe") m[job.id] = true; else delete m[job.id]
                    session.subscribedIds = m
                }
                session._finish(!!r.ok, r.ok ? "" : ("Steam refused (code " + (r.code !== undefined ? r.code : r.error) + ")"))
            }
        }
    }

    // --- sign-in window (real Steam login page: password, Steam Guard or QR code) ---
    Component {
        id: signInComponent
        Window {
            id: win
            title: "Sign in to Steam — Mural"
            width: 980; height: 760
            color: palette.window
            ColumnLayout {
                anchors.fill: parent
                spacing: 0
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: hint.implicitHeight + 20
                    color: palette.alternateBase
                    Label {
                        id: hint
                        anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter; margins: 12 }
                        wrapMode: Text.WordWrap
                        text: session.signedIn
                              ? "Signed in. You can close this window — Subscribe in Mural now works directly."
                              : "Sign in with your Steam account (QR code from the Steam mobile app works too). Mural only uses this to subscribe/unsubscribe to Workshop items; your login stays in Mural's own browser profile on this PC."
                    }
                }
                WebEngineView {
                    id: loginView
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    profile: session.profile
                    url: "https://steamcommunity.com/login/home/?goto=my%2F"
                    onUrlChanged: {
                        const u = url.toString()
                        if (u.indexOf("steamcommunity.com") >= 0 && u.indexOf("/login") < 0) {
                            session.checkSignIn()
                            closeTimer.start()
                        }
                    }
                }
            }
            Timer { id: closeTimer; interval: 2500; onTriggered: if (session.signedIn) win.close() }
        }
    }
}
