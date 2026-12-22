import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import io.github.hythamjurdi.mural

// Everything installed locally; apply to any screen.
Item {
    id: page
    property MuralRemote remote
    property Library library
    property var steam
    signal apply(int screen, string path)
    readonly property bool isWorkshopItem: /^[0-9]+$/.test(info.workshopId || "") && info.workshopId !== "0"
        && WorkshopApi.installedPath(info.workshopId) !== ""

    UnsubscribeDialog { id: unsubDialog; steam: page.steam; remote: page.remote }
    // test hook: `mural --page test-unsub`
    Timer { running: typeof startPage !== "undefined" && startPage === "test-unsub"; interval: 1500; onTriggered: unsubDialog.ask("123", "Mercy & Pharah test", "/tmp/x") }
    // `mural --page unsubscribe:<id>` (from Plasma's wallpaper settings): ask once the library knows it
    Timer {
        id: unsubFromPlasma
        readonly property string wid: typeof startPage !== "undefined" && String(startPage).startsWith("unsubscribe:") ? String(startPage).slice(12) : ""
        property int tries: 0
        running: wid !== ""
        interval: 300; repeat: true
        onTriggered: {
            if (page.library && page.library.hasId(wid)) {
                running = false
                const path = page.library.pathForId(wid)
                const row = page.library.indexOfPath(path)
                const it = row >= 0 ? page.library.get(row) : ({})
                page.selected = path
                unsubDialog.ask(wid, it.title || wid, path)
            } else if (++tries > 40) {
                running = false
                unsubDialog.ask(wid, wid, "")
            }
        }
    }
    property string selected: ""
    readonly property var info: selected ? Mural.readProject(selected) : ({})

    RowLayout {
        anchors.fill: parent
        anchors.margins: 10
        spacing: 12

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            LibraryFilterBar {
                library: page.library
                Layout.fillWidth: true
                displayFilters: true
                // "My screen" means the largest connected screen
                screenSize: {
                    let best = Qt.size(0, 0)
                    const list = Qt.application.screens
                    for (let i = 0; i < list.length; i++) {
                        const sc = list[i]
                        const w = Math.round(sc.width * sc.devicePixelRatio), h = Math.round(sc.height * sc.devicePixelRatio)
                        if (w * h > best.width * best.height) best = Qt.size(w, h)
                    }
                    return best
                }
            }
            LibraryGrid {
                Layout.fillWidth: true
                Layout.fillHeight: true
                library: page.library
                currentPath: page.selected
                onPicked: (path) => page.selected = path
                onActivated: (path) => { page.selected = path; page.apply(0, path) }
                allowUnsubscribe: true
                onUnsubscribe: (workshopId, title, path) => unsubDialog.ask(workshopId, title, path)
            }
        }

        ColumnLayout {
            Layout.preferredWidth: 340
            Layout.fillHeight: true
            visible: page.info.valid === true
            spacing: 8
            AnimatedImage {
                Layout.fillWidth: true
                Layout.preferredHeight: width * 9 / 16
                source: page.info.preview || ""
                fillMode: Image.PreserveAspectCrop
                asynchronous: true
                cache: false
            }
            Label { text: page.info.title || ""; font.bold: true; font.pixelSize: 17; wrapMode: Text.WordWrap; Layout.fillWidth: true }
            Label { text: (page.info.type || "") + "  ·  " + (page.info.contentRating || ""); opacity: 0.7 }
            Label {
                visible: !!(page.info.valid && !page.info.supported) && !page.info.note
                text: "Can't run on Linux"
                color: "#da4453"
            }
            Label {
                visible: !!page.info.note
                text: page.info.note || ""
                color: page.info.supported ? palette.windowText : "#da4453"
                opacity: page.info.supported ? 0.75 : 1
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Repeater {
                model: page.info.supported ? page.remote.screens : []
                Button {
                    required property var modelData
                    required property int index
                    Layout.fillWidth: true
                    text: "Apply to " + MuralConfig.displayName(modelData.screen)
                    highlighted: index === 0
                    onClicked: page.apply(index, page.selected)
                }
            }
            Button {
                Layout.fillWidth: true
                visible: !!page.info.supported && page.remote.screens.length > 1
                text: "Apply to all screens"
                onClicked: page.apply(-1, page.selected)
            }
            Label {
                visible: !page.remote.available
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                opacity: 0.7
                text: "Set “Mural (Wallpaper Engine)” as the wallpaper type in Desktop and Wallpaper settings to apply wallpapers from here."
            }
            RowLayout {
                Button { text: MuralConfig.isFavorite(page.info.id || "") ? "★ Favourite" : "☆ Favourite"; onClicked: MuralConfig.toggleFavorite(page.info.id) }
                Button { text: "Open folder"; onClicked: Mural.openFolder(page.selected) }
                Button {
                    visible: page.isWorkshopItem
                    text: "Workshop page"
                    onClicked: WorkshopApi.openInSteam(page.info.workshopId)
                }
            }
            Button {
                visible: page.isWorkshopItem
                Layout.fillWidth: true
                text: "Unsubscribe"
                icon.name: "list-remove"
                enabled: !(page.steam && page.steam.busy)
                onClicked: unsubDialog.ask(page.info.workshopId, page.info.title, page.selected)
            }
            Label {
                Layout.fillWidth: true
                Layout.fillHeight: true
                wrapMode: Text.WordWrap
                textFormat: Text.RichText
                text: WorkshopApi.bbcodeToHtml(page.info.description || "")
                verticalAlignment: Text.AlignTop
                clip: true
            }
        }
    }
}
