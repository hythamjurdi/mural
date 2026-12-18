import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import io.github.hythamjurdi.mural

// Slide-in panel with everything about one Workshop item.
Drawer {
    // inside the window, not a popup window of its own: KWin's "Morphing popups" effect cross-fades
    // popup windows when their content changes size, which left this panel blurry and doubled
    Component.onCompleted: if (typeof Popup.Item !== "undefined") popupType = Popup.Item
    id: drawer
    edge: Qt.RightEdge
    property MuralRemote remote
    property Library library
    property var steam
    readonly property bool subscribedRemotely: !!(steam && item.id && steam.subscribedIds[item.id])
    readonly property bool working: !!(steam && steam.busy)
    property var item: ({})
    property bool waitingForDownload: false
    // Mural: the Steam client does the downloading; say so when it isn't running
    property bool steamUp: true
    Timer {
        interval: 3000; repeat: true; triggeredOnStart: true
        running: drawer.visible && (drawer.waitingForDownload || drawer.subscribedRemotely) && !drawer.localPath
        onTriggered: drawer.steamUp = WorkshopApi.steamRunning()
    }
    readonly property string localPath: item.id ? (WorkshopApi.installedPath(item.id) || library.pathForId(item.id)) : ""
    signal apply(int screen, string path)
    signal showAuthor(string steamId, string name)
    signal filterTag(string tag)

    // Solid panel so the grid behind never shows through
    background: Rectangle {
        color: palette.window
        Rectangle { width: 1; height: parent.height; color: palette.mid }
    }
    Overlay.modal: Rectangle { color: "#99000000" }
    modal: true

    function openFor(it) {
        item = it
        waitingForDownload = false
        open()
        WorkshopApi.fetchDetails(it.id)
        if (steam && !steam.checked && !steam.busy) steam.checkSignIn()
    }
    function refreshInstalled() { item = Object.assign({}, item) }

    Connections {
        target: WorkshopApi
        function onDetailsReady(id, d) { if (id === drawer.item.id) drawer.item = Object.assign({}, drawer.item, d) }
    }
    Connections {
        target: drawer.library
        function onItemAdded(id, title, path) { if (id === drawer.item.id) { drawer.waitingForDownload = false; drawer.refreshInstalled() } }
    }

    UnsubscribeDialog { id: unsubDialog; steam: drawer.steam; remote: drawer.remote }

    ScrollView {
        anchors.fill: parent
        contentWidth: availableWidth
        ColumnLayout {
            width: parent.width - 32
            x: 16
            spacing: 10
            Item { height: 6 }
            AnimatedImage {
                Layout.fillWidth: true
                Layout.preferredHeight: width * 9 / 16
                source: drawer.opened ? (drawer.item.preview || "") : ""
                fillMode: Image.PreserveAspectFit
                asynchronous: true
                cache: false
                BusyIndicator { anchors.centerIn: parent; running: parent.status === AnimatedImage.Loading }
            }
            Label { text: drawer.item.title || ""; font.pixelSize: 22; font.bold: true; wrapMode: Text.WordWrap; Layout.fillWidth: true }
            RowLayout {
                Label { text: "by"; opacity: 0.7 }
                Button {
                    flat: true
                    text: drawer.item.creatorName || "author"
                    onClicked: drawer.showAuthor(drawer.item.creator, drawer.item.creatorName || "")
                    ToolTip.visible: hovered; ToolTip.text: "Show all wallpapers by this author"
                }
            }

            // actions
            RowLayout {
                Layout.fillWidth: true
                Button {
                    id: subBtn
                    visible: !drawer.localPath
                    enabled: !drawer.working && !drawer.subscribedRemotely
                    // own colours so it stays readable in every state (the style greys out a
                    // disabled button): blue to subscribe, green once subscribed and Steam is
                    // downloading, amber while it waits for Steam to start
                    readonly property color tone: drawer.subscribedRemotely ? (drawer.steamUp ? "#2e9d5b" : "#c7841c") : "#2b7fd6"
                    readonly property string mark: drawer.subscribedRemotely ? "✓" : drawer.working ? "…" : "⬇"
                    leftPadding: 16; rightPadding: 16; topPadding: 8; bottomPadding: 8
                    background: Rectangle {
                        implicitHeight: 36
                        radius: 6
                        color: subBtn.down ? Qt.darker(subBtn.tone, 1.2)
                             : (subBtn.hovered && subBtn.enabled) ? Qt.lighter(subBtn.tone, 1.12) : subBtn.tone
                        opacity: drawer.working ? 0.75 : 1
                        Behavior on color { ColorAnimation { duration: 150 } }
                    }
                    contentItem: Label {
                        text: subBtn.mark + "  " + subBtn.text
                        color: "white"
                        font.bold: true
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    text: drawer.subscribedRemotely ? (drawer.steamUp ? "Subscribed — Steam is downloading…" : "Subscribed — waiting for Steam")
                          : drawer.working ? "Subscribing…"
                          : drawer.steam && drawer.steam.signedIn ? "Subscribe" : "Sign in to Steam and subscribe"
                    onClicked: {
                        drawer.waitingForDownload = true
                        if (drawer.steam && drawer.steam.signedIn) drawer.steam.subscribe(drawer.item.id)
                        else if (drawer.steam) { drawer.steam.openSignIn(); subBtn.pendingSubscribe = drawer.item.id }
                    }
                    property string pendingSubscribe: ""
                    Connections {
                        target: drawer.steam
                        function onSignedInChanged() {
                            if (drawer.steam.signedIn && subBtn.pendingSubscribe) {
                                drawer.steam.subscribe(subBtn.pendingSubscribe)
                                subBtn.pendingSubscribe = ""
                            }
                        }
                    }
                }
                Repeater {
                    model: drawer.localPath ? drawer.remote.screens : []
                    Button {
                        required property var modelData
                        required property int index
                        text: "Apply to " + MuralConfig.displayName(modelData.screen)
                        highlighted: index === 0
                        onClicked: drawer.apply(index, drawer.localPath)
                    }
                }
                Button {
                    visible: !!drawer.localPath && drawer.remote.screens.length > 1
                    text: "Apply to all"
                    onClicked: drawer.apply(-1, drawer.localPath)
                }
                Item { Layout.fillWidth: true }
                Button {
                    visible: !!drawer.localPath || drawer.subscribedRemotely
                    text: "Unsubscribe"
                    icon.name: "list-remove"
                    enabled: !drawer.working
                    onClicked: unsubDialog.ask(drawer.item.id, drawer.item.title, drawer.localPath)
                }
                ToolButton { icon.name: "steam"; ToolTip.visible: hovered; ToolTip.text: "Open in the Steam client"; onClicked: WorkshopApi.openInSteam(drawer.item.id) }
                ToolButton { icon.name: "internet-web-browser"; ToolTip.visible: hovered; ToolTip.text: "Open in browser"; onClicked: WorkshopApi.openInBrowser(drawer.item.id) }
                ToolButton { icon.name: "edit-copy"; ToolTip.visible: hovered; ToolTip.text: "Copy Workshop ID"; onClicked: Mural.copyToClipboard(drawer.item.id) }
            }
            RowLayout {
                visible: (drawer.waitingForDownload || drawer.subscribedRemotely) && !drawer.localPath && !drawer.steamUp
                Layout.fillWidth: true
                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    color: "#f67400"
                    text: "⚠ Steam isn't running, so nothing downloads yet. The subscription is saved: it downloads as soon as Steam starts."
                }
                Button {
                    text: "Start Steam"
                    icon.name: "steam"
                    onClicked: { WorkshopApi.startSteam(); drawer.steamUp = true }
                }
            }
            Label {
                visible: drawer.waitingForDownload && !drawer.localPath && drawer.steamUp
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                opacity: 0.8
                text: "Steam downloads subscribed wallpapers in the background (the Steam client must be running and Wallpaper Engine installed in it). It appears here automatically when it's ready, with Apply buttons."
            }
            Label {
                visible: drawer.item.type === "Application"
                text: "Application wallpapers are Windows programs and can't run on Linux."
                color: "#da4453"
            }

            // stats
            GridLayout {
                columns: 4
                columnSpacing: 24
                rowSpacing: 4
                Label { text: "Subscribers"; opacity: 0.7 }
                Label { text: WorkshopApi.formatCount(drawer.item.subscriptions || 0) }
                Label { text: "Rating"; opacity: 0.7 }
                Label { text: "★ " + ((drawer.item.score || 0) * 5).toFixed(1) + "  (" + WorkshopApi.formatCount(drawer.item.votesUp || 0) + " 👍 / " + WorkshopApi.formatCount(drawer.item.votesDown || 0) + " 👎)" }
                Label { text: "Views"; opacity: 0.7 }
                Label { text: WorkshopApi.formatCount(drawer.item.views || 0) }
                Label { text: "Favourites"; opacity: 0.7 }
                Label { text: WorkshopApi.formatCount(drawer.item.favorited || 0) }
                Label { text: "Size"; opacity: 0.7 }
                Label { text: WorkshopApi.formatBytes(drawer.item.fileSize || 0) }
                Label { text: "Type"; opacity: 0.7 }
                Label { text: (drawer.item.type || "—") + "  ·  " + (drawer.item.contentRating || "") }
                Label { text: "Resolution"; opacity: 0.7 }
                Label { text: drawer.item.resolution || "—" }
                Label { text: "Updated"; opacity: 0.7 }
                Label { text: drawer.item.updated ? Qt.formatDate(drawer.item.updated, Locale.ShortFormat) : "—" }
            }

            Flow {
                Layout.fillWidth: true
                spacing: 4
                Repeater {
                    model: drawer.item.tags || []
                    Button {
                        required property string modelData
                        text: modelData
                        flat: true
                        onClicked: drawer.filterTag(modelData)
                        ToolTip.visible: hovered; ToolTip.text: "Filter by this tag"
                    }
                }
            }

            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                textFormat: Text.RichText
                text: WorkshopApi.bbcodeToHtml(drawer.item.description || "")
                onLinkActivated: (link) => Mural.openUrl(link)
            }
            Item { height: 20 }
        }
    }
}
