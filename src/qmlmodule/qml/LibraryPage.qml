import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import QtQuick.Window
import io.github.hythamjurdi.mural

// Pick this screen's wallpaper from everything installed locally.
ColumnLayout {
    id: page
    property var cfgRoot
    spacing: 8

    readonly property string selected: cfgRoot.cfg_WallpaperPath || ""
    readonly property var selectedInfo: selected ? Mural.readProject(selected) : ({})
    readonly property var playlist: Array.isArray(cfgRoot.cfg_Playlist) ? cfgRoot.cfg_Playlist : []

    function addToPlaylist(path) {
        const p = playlist.slice()
        if (p.indexOf(path) < 0) p.push(path)
        cfgRoot.cfg_Playlist = p
    }

    Library { id: lib; hideUnsupported: false; persistKey: "settings" }

    RowLayout {
        Layout.fillWidth: true
        spacing: 12
        Image {
            Layout.preferredWidth: 192
            Layout.preferredHeight: 108
            source: page.selectedInfo.preview || ""
            sourceSize: Qt.size(384, 216)
            fillMode: Image.PreserveAspectCrop
            asynchronous: true
            Rectangle { anchors.fill: parent; color: "transparent"; border.color: palette.mid; radius: 4 }
        }
        ColumnLayout {
            Layout.fillWidth: true
            Label { text: page.selectedInfo.title || "No wallpaper selected"; font.bold: true; font.pixelSize: 16; elide: Text.ElideRight; Layout.fillWidth: true }
            Label {
                text: page.selectedInfo.valid
                      ? (page.selectedInfo.type + "  ·  " + page.selectedInfo.contentRating + (page.selectedInfo.tags.length ? "  ·  " + page.selectedInfo.tags.join(", ") : ""))
                      : "Click a wallpaper below, then press Apply."
                opacity: 0.7; elide: Text.ElideRight; Layout.fillWidth: true
            }
            // Mural: turned off after crashing; the usual cause is a setting typed into it
            ColumnLayout {
                readonly property bool broken: !!page.selectedInfo.id && MuralConfig.brokenWallpapers.indexOf(page.selectedInfo.id) >= 0
                visible: broken
                Layout.fillWidth: true
                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    color: "#da4453"
                    text: "Turned off: it crashed 3 times in a row. If that started after you changed its options (Customize tab), reset them and turn it back on."
                }
                RowLayout {
                    Button {
                        text: "Reset its options and turn it back on"
                        icon.name: "edit-undo"
                        onClicked: { Mural.resetUserProperties(page.selectedInfo.id); MuralConfig.clearBroken(page.selectedInfo.id) }
                    }
                    Button {
                        text: "Turn it back on"
                        onClicked: MuralConfig.clearBroken(page.selectedInfo.id)
                    }
                }
            }
            Label {
                visible: !!(page.selectedInfo.valid && !page.selectedInfo.supported)
                text: page.selectedInfo.note || "This wallpaper type can't run on Linux (application wallpapers need Windows)."
                wrapMode: Text.WordWrap; Layout.fillWidth: true
                color: "#da4453"
            }
            RowLayout {
                Button { text: "Browse Workshop…"; icon.name: "internet-services"; onClicked: Mural.launchApp("browse") }
                Button { text: "Import video / image…"; icon.name: "document-import"; onClicked: importDialog.open() }
                Button { text: "Add folder…"; icon.name: "folder-add"; onClicked: folderDialog.open() }
            }
        }
    }

    LibraryFilterBar {
        library: lib
        Layout.fillWidth: true
        displayFilters: true
        screenSize: Qt.size(Math.round(Screen.width * Screen.devicePixelRatio), Math.round(Screen.height * Screen.devicePixelRatio))
    }

    LibraryGrid {
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.minimumHeight: 360
        library: lib
        currentPath: page.selected
        playlist: page.playlist
        onPicked: (path) => page.cfgRoot.cfg_WallpaperPath = path
        onActivated: (path) => page.cfgRoot.cfg_WallpaperPath = path
        onAddToPlaylist: (path) => page.addToPlaylist(path)
        // Plasma has no Steam sign-in (no browser engine in plasmashell): the Mural app opens on
        // My wallpapers and asks to confirm there
        allowUnsubscribe: true
        onUnsubscribe: (workshopId, title, path) => Mural.launchApp("unsubscribe:" + workshopId)
    }

    FileDialog {
        id: importDialog
        title: "Import a video or image as a wallpaper"
        nameFilters: ["Media (*.mp4 *.webm *.mkv *.mov *.gif *.jpg *.jpeg *.png *.webp)"]
        onAccepted: {
            const dest = lib.importFile(selectedFile.toString())
            if (dest) page.cfgRoot.cfg_WallpaperPath = dest
        }
    }
    FolderDialog {
        id: folderDialog
        title: "Add a folder that contains wallpapers"
        onAccepted: {
            const f = MuralConfig.extraFolders.slice()
            const p = Mural.toLocalFile(selectedFolder.toString())
            if (f.indexOf(p) < 0) f.push(p)
            MuralConfig.extraFolders = f
            lib.rescan()
        }
    }
}
