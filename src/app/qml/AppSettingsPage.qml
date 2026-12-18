import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import io.github.hythamjurdi.mural

// Global settings (shared by every screen). Per-screen settings live in Plasma's wallpaper settings.
ScrollView {
    id: page
    property Library library
    property MuralRemote remote
    property var steam
    property var updates
    contentWidth: availableWidth
    readonly property var env: Mural.environment()
    // Only rebuild the monitor rows when the set of screens changes, never on every status refresh
    property var screenNames: []
    function _syncScreens() {
        const n = remote ? remote.screens.map(s => s.screen) : []
        if (JSON.stringify(n) !== JSON.stringify(screenNames)) screenNames = n
    }
    Connections { target: page.remote; function onStatusChanged() { page._syncScreens() } }
    Component.onCompleted: _syncScreens()
    // only start the (lazy) Steam browser profile when this page is actually looked at
    onVisibleChanged: if (visible && steam && !steam.checked && !steam.busy) steam.checkSignIn()

    ColumnLayout {
        width: Math.min(page.availableWidth - 48, 900)
        x: 24
        spacing: 8
        Item { height: 8 }

        FormSection { title: "Steam Web API key"; description: "Needed to browse the Workshop. It's free, takes a minute, and stays on this PC (saved in " + MuralConfig.configFile + ")." }
        Label {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            textFormat: Text.StyledText
            text: "1. Open <b>steamcommunity.com/dev/apikey</b> and sign in.<br>"
                + "2. For “Domain Name” type anything, e.g. <b>localhost</b>, tick the agreement and click <b>Register</b>.<br>"
                + "3. Copy the key shown and paste it below.<br>"
                + "<i>Steam only gives keys to accounts that have spent at least $5 (yours has if you bought Wallpaper Engine) and have Steam Guard enabled.</i>"
        }
        RowLayout {
            Layout.fillWidth: true
            TextField {
                id: keyField
                Layout.fillWidth: true
                placeholderText: "Paste your 32-character key"
                text: MuralConfig.steamApiKey
                echoMode: showKey.checked ? TextInput.Normal : TextInput.Password
                onEditingFinished: MuralConfig.steamApiKey = text.trim()
            }
            CheckBox { id: showKey; text: "Show" }
            Button { text: "Save"; highlighted: true; onClicked: MuralConfig.steamApiKey = keyField.text.trim() }
            Button { text: "Get a key…"; icon.name: "internet-web-browser"; onClicked: WorkshopApi.openSteamApiKeyPage() }
        }
        Label {
            visible: MuralConfig.steamApiKey !== ""
            opacity: 0.7
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
            text: MuralConfig.steamApiKeyInKeyring
                  ? "🔒 Stored in your keyring (KDE Wallet), not in a file."
                  : "Stored in Mural's settings file, readable only by your user. (Open KDE Wallet and save the key again to keep it there instead.)"
        }

        FormSection {
            title: "Steam account (subscribe directly from Mural)"
            description: "Sign in once and the Subscribe / Unsubscribe buttons work right inside Mural. Your login stays in Mural's own browser profile on this PC and is only used on steamcommunity.com."
        }
        RowLayout {
            Label {
                text: !page.steam || !page.steam.checked ? "Checking…" : page.steam.signedIn ? "Signed in (SteamID " + page.steam.steamId + ")" : "Not signed in"
                font.bold: true
                Layout.fillWidth: true
            }
            Button { visible: page.steam && !page.steam.signedIn; text: "Sign in to Steam…"; highlighted: true; onClicked: page.steam.openSignIn() }
            Button { visible: page.steam && page.steam.signedIn; text: "Sign out"; onClicked: page.steam.signOut() }
        }

        FormSection { title: "Monitors"; description: "Give your screens names you'll recognise. They're used everywhere in Mural and in muralctl." }
        Repeater {
            model: page.screenNames
            delegate: RowLayout {
                id: nickRow
                required property string modelData
                required property int index
                Layout.fillWidth: true
                Label { text: nickRow.modelData; Layout.preferredWidth: 120; font.bold: true }
                TextField {
                    id: nickField
                    Layout.fillWidth: true
                    placeholderText: "Nickname, e.g. Main ultrawide"
                    Component.onCompleted: text = MuralConfig.screenNicknames[nickRow.modelData] || ""   // no binding: typing is never overwritten
                    onTextEdited: saveTimer.restart()
                    onEditingFinished: { saveTimer.stop(); MuralConfig.setNickname(nickRow.modelData, text) }
                    Timer { id: saveTimer; interval: 700; onTriggered: MuralConfig.setNickname(nickRow.modelData, nickField.text) }
                }
                Button { text: "Identify"; icon.name: "video-display"; onClicked: page.remote.identify(index) }
            }
        }
        Label {
            visible: page.screenNames.length === 0
            text: "Your screens appear here once Mural is your wallpaper."
            opacity: 0.7
        }
        Button { visible: page.screenNames.length > 1; text: "Identify all screens"; onClicked: page.remote.identify(-1) }

        FormSection { title: "Content" }
        CheckBox { text: "Show “Questionable” wallpapers"; checked: MuralConfig.showQuestionable; onToggled: MuralConfig.showQuestionable = checked }
        CheckBox { text: "Show “Mature” wallpapers"; checked: MuralConfig.showMature; onToggled: MuralConfig.showMature = checked }
        CheckBox { text: "Play animated previews when hovering"; checked: MuralConfig.animatedPreviews; onToggled: MuralConfig.animatedPreviews = checked }
        FormRow {
            label: "Results per page"
            SpinBox { from: 10; to: 100; stepSize: 10; value: MuralConfig.workshopPageSize; onValueModified: MuralConfig.workshopPageSize = value }
        }

        FormSection { title: "Wallpaper folders" }
        Label { Layout.fillWidth: true; wrapMode: Text.WordWrap; text: "Mural reads every wallpaper you're subscribed to through Steam, plus Wallpaper Engine's own projects. Folders being scanned:" }
        Repeater {
            model: page.library ? page.library.roots : []
            Label { required property string modelData; text: "•  " + modelData; opacity: 0.8 }
        }

        FormSection { title: "Status" }
        GridLayout {
            columns: 2
            columnSpacing: 14
            Label { text: "Wallpaper Engine in Steam"; opacity: 0.7 }
            Label { text: page.env.wallpaperEngineDir || "Not found — install it in Steam (Proton) so the Workshop can download wallpapers"; color: page.env.wallpaperEngineDir ? palette.text : "#da4453"; wrapMode: Text.WordWrap; Layout.fillWidth: true }
            Label { text: "Scene renderer"; opacity: 0.7 }
            Label { text: page.env.kdeSceneRenderer ? "Mural (built in)" : "mural-scene is missing: reinstall Mural"; color: page.env.kdeSceneRenderer ? palette.text : "#da4453" }
            Label { text: "Video player"; opacity: 0.7 }
            Label { text: page.env.mpv || "mpv not installed"; color: page.env.mpv ? palette.text : "#da4453" }
            Label { text: "Web helper"; opacity: 0.7 }
            Label { text: page.env.webHelper || "not found"; color: page.env.webHelper ? palette.text : "#da4453" }
        }

        FormSection { title: "Updates"; description: "Mural asks GitHub for its newest version at most every 12 hours while this window is open, and shows “Update available” at the top when there is one. Nothing about you or your PC is sent, and nothing is downloaded: you update the way you installed Mural." }
        Switch {
            visible: !!page.updates
            text: "Check for new versions"
            checked: page.updates ? page.updates.enabled : false
            onToggled: page.updates.setEnabled(checked)
        }
        RowLayout {
            visible: !!page.updates && page.updates.enabled
            spacing: 12
            Button {
                text: page.updates && page.updates.checking ? "Checking…" : "Check now"
                enabled: page.updates && !page.updates.checking
                onClicked: page.updates.check(true)
            }
            Label {
                opacity: 0.8
                text: !page.updates ? "" : page.updates.error ? page.updates.error
                    : page.updates.available ? "Mural " + page.updates.latest + " is available"
                    : page.updates.latest ? "You have the newest version (" + page.updates.current + ")"
                    : page.updates.store.lastCheck > 0 ? "No releases published yet" : ""
            }
        }

        FormSection { title: "Safety" }
        Switch {
            text: "Safe mode (every screen shows a still image; no renderers start)"
            checked: MuralConfig.safeMode
            onToggled: MuralConfig.safeMode = checked
        }
        Label {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            opacity: 0.7
            text: "If your desktop ever misbehaves, run  mural-rescue  in a terminal: it turns on safe mode and switches the desktop back to a normal image wallpaper (after backing up your Plasma config)."
        }
        Item { height: 24 }
        Label { text: "Mural " + Mural.version + " — wallpapers run inside Plasma; this window can be closed at any time."; opacity: 0.5 }
    }
}
