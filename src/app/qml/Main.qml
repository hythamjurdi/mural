import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import io.github.hythamjurdi.mural

ApplicationWindow {
    id: app
    title: "Mural"
    width: 1400
    height: 900
    minimumWidth: 960
    minimumHeight: 600
    visible: true

    readonly property var pages: ["browse", "library", "monitor", "settings"]
    property int pageIndex: startPage === "test-unsub" || String(startPage).startsWith("unsubscribe:") ? 1 : Math.max(0, pages.indexOf(startPage))

    // Shared between pages
    MuralRemote { id: remote }
    UpdateChecker { id: updates }
    SteamSession {
        id: steam
        onResult: (id, action, ok, message) => {
            if (ok) toast.show(action === "subscribe" ? (WorkshopApi.steamRunning() ? "Subscribed — Steam is downloading it"
                                                                                    : "Subscribed — start Steam to download it")
                               : action === "unsubscribe" ? "Unsubscribed" : "Done")
            else if (message === "signed-out") steam.openSignIn()
            else toast.show("Couldn't " + action + ": " + message)
        }
    }
    function screenLabel(s) { return MuralConfig.displayName(s) }
    Library {
        id: library
        hideUnsupported: false
        persistKey: "app"
        onItemAdded: (id, title, path) => {
            downloadBanner.show(title, path)
            browse.refreshInstalled()
        }
    }

    function applyTo(screen, path) {
        if (!remote.available) {
            noPlasmaDialog.open()
            return
        }
        remote.setWallpaper(screen, path)
        toast.show(screen < 0 ? "Applied to all screens" : "Applied to " + (remote.screens[screen] ? MuralConfig.displayName(remote.screens[screen].screen) : "screen"))
    }

    header: ToolBar {
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 8
            anchors.rightMargin: 8
            spacing: 4
            Repeater {
                model: [["Browse Workshop", "internet-services"], ["My wallpapers", "folder-pictures"], ["Live monitor", "utilities-system-monitor"], ["Settings", "configure"]]
                ToolButton {
                    required property var modelData
                    required property int index
                    text: modelData[0]
                    icon.name: modelData[1]
                    checkable: true
                    checked: app.pageIndex === index
                    onClicked: app.pageIndex = index
                }
            }
            Item { Layout.fillWidth: true }
            // Now playing / quick controls for every screen
            Repeater {
                model: remote.screens
                delegate: RowLayout {
                    required property var modelData
                    required property int index
                    spacing: 2
                    Label {
                        text: MuralConfig.displayName(modelData.screen) + ": " + (modelData.title || "—")
                        elide: Text.ElideRight
                        Layout.maximumWidth: 220
                        opacity: 0.8
                    }
                    ToolButton {
                        icon.name: modelData.state === "running" ? "media-playback-pause" : "media-playback-start"
                        display: AbstractButton.IconOnly
                        ToolTip.visible: hovered; ToolTip.text: modelData.state + (modelData.reason ? " — " + modelData.reason : "")
                        onClicked: remote.togglePause(index)
                    }
                    ToolButton { icon.name: "media-skip-forward"; display: AbstractButton.IconOnly; ToolTip.visible: hovered; ToolTip.text: "Next wallpaper"; onClicked: remote.next(index) }
                    ToolSeparator {}
                }
            }
            ToolButton {
                visible: updates.available
                text: "Update available: " + updates.latest
                icon.name: "system-software-update"
                icon.color: "#3daee9"
                font.bold: true
                ToolTip.visible: hovered; ToolTip.text: "Mural " + updates.latest + " is out (you have " + updates.current + "). Click for what's new and how to update."
                onClicked: updateDialog.open()
            }
            Label {
                visible: !remote.available
                text: "Mural isn't set as your wallpaper yet"
                color: "#f67400"
            }
        }
    }

    StackLayout {
        anchors.fill: parent
        currentIndex: app.pageIndex
        BrowsePage { id: browse; remote: remote; library: library; steam: steam; onApply: (screen, path) => app.applyTo(screen, path); onNeedSettings: app.pageIndex = 3 }
        AppLibraryPage { remote: remote; library: library; steam: steam; onApply: (screen, path) => app.applyTo(screen, path) }
        ScrollView {
            contentWidth: availableWidth
            MemoryMonitor { width: parent.width - 32; x: 16; y: 16; active: app.pageIndex === 2 && app.visible }
        }
        AppSettingsPage { library: library; remote: remote; steam: steam; updates: updates }
    }

    // "Your subscription finished downloading"
    Rectangle {
        id: downloadBanner
        property string title
        property string path
        function show(t, p) { title = t; path = p; visible = true; hideTimer.restart() }
        visible: false
        anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 24 }
        width: bannerRow.implicitWidth + 32
        height: bannerRow.implicitHeight + 20
        radius: 8
        color: palette.highlight
        Timer { id: hideTimer; interval: 20000; onTriggered: downloadBanner.visible = false }
        RowLayout {
            id: bannerRow
            anchors.centerIn: parent
            Label { text: "Downloaded: " + downloadBanner.title; color: palette.highlightedText; font.bold: true }
            Repeater {
                model: remote.screens
                Button {
                    required property var modelData
                    required property int index
                    text: "Apply to " + MuralConfig.displayName(modelData.screen)
                    onClicked: { app.applyTo(index, downloadBanner.path); downloadBanner.visible = false }
                }
            }
            ToolButton { icon.name: "window-close"; onClicked: downloadBanner.visible = false }
        }
    }

    // Small transient message
    Rectangle {
        id: toast
        property alias text: toastLabel.text
        function show(t) { text = t; opacity = 1; toastTimer.restart() }
        opacity: 0
        Behavior on opacity { NumberAnimation { duration: 200 } }
        anchors { horizontalCenter: parent.horizontalCenter; top: parent.top; topMargin: 16 }
        width: toastLabel.implicitWidth + 28; height: toastLabel.implicitHeight + 14
        radius: height / 2
        color: "#e0202020"
        Label { id: toastLabel; anchors.centerIn: parent; color: "white" }
        Timer { id: toastTimer; interval: 2500; onTriggered: toast.opacity = 0 }
    }

    Dialog {
        // inside the window, not a popup window of its own: KWin's "Morphing popups" effect cross-fades
        // popup windows when their content changes size, which left this panel blurry and doubled
        Component.onCompleted: if (typeof Popup.Item !== "undefined") popupType = Popup.Item
        id: noPlasmaDialog
        title: "Set Mural as your wallpaper first"
        anchors.centerIn: parent
        modal: true
        standardButtons: Dialog.Ok
        Label {
            width: 460
            wrapMode: Text.WordWrap
            text: "Right-click the desktop → Desktop and Wallpaper… → Wallpaper type → “Mural (Wallpaper Engine)”, then Apply. After that you can apply wallpapers from here to any screen.\n\nBefore switching, back up your desktop config (mural-rescue --backup does it for you)."
        }
    }

    Dialog {
        // inside the window, not a popup window of its own: KWin's "Morphing popups" effect cross-fades
        // popup windows when their content changes size, which left this panel blurry and doubled
        Component.onCompleted: if (typeof Popup.Item !== "undefined") popupType = Popup.Item
        id: updateDialog
        title: "Mural " + updates.latest + " is available"
        modal: true
        anchors.centerIn: parent
        width: Math.min(app.width - 80, 720)
        height: Math.min(app.height - 80, 620)
        standardButtons: Dialog.Close
        ColumnLayout {
            anchors.fill: parent
            spacing: 10
            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                text: "You have " + updates.current + ". Mural doesn't update itself: update it the way you installed it.\n\n" + updates.install.how
            }
            ScrollView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                Label {
                    width: updateDialog.availableWidth - 16
                    wrapMode: Text.WordWrap
                    textFormat: Text.MarkdownText
                    text: updates.latestNotes || "See the release page for what's new."
                    onLinkActivated: (link) => Mural.openUrl(link)
                }
            }
            RowLayout {
                Button { text: "Open the release page"; icon.name: "internet-services"; onClicked: Mural.openUrl(updates.latestUrl) }
                Button { text: "Skip this version"; onClicked: { updates.skip(); updateDialog.close() } }
            }
        }
    }
}
