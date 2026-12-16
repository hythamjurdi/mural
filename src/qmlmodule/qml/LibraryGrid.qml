import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import io.github.hythamjurdi.mural

// Grid of local wallpapers with thumbnail, type badge, favourite star and context menu.
GridView {
    id: grid

    property Library library
    property string currentPath: ""
    property var playlist: []                 // paths, for the "in playlist" badge
    property bool animatedHover: true
    signal picked(string path)
    signal activated(string path)
    signal addToPlaylist(string path)
    property bool allowUnsubscribe: false   // only the app (which has a Steam session) turns this on
    signal unsubscribe(string workshopId, string title, string path)

    model: library
    clip: true
    cellWidth: Math.max(150, Math.floor(width / Math.max(1, Math.floor(width / 200))))
    cellHeight: Math.round(cellWidth * 9 / 16) + 34
    boundsBehavior: Flickable.StopAtBounds
    ScrollBar.vertical: ScrollBar {}
    reuseItems: true
    cacheBuffer: 0

    delegate: Item {
        id: cell
        width: grid.cellWidth
        height: grid.cellHeight
        required property int index
        required property string path
        required property string title
        required property string type
        required property string resolution
        required property string preview
        required property string wallpaperId
        required property string workshopId
        required property bool favorite
        required property bool broken
        required property bool supported
        readonly property bool isCurrent: Mural.toLocalFile(grid.currentPath) === path
        readonly property bool hovered: mouse.containsMouse

        Rectangle {
            anchors.fill: parent
            anchors.margins: 4
            radius: 6
            color: cell.isCurrent ? Qt.rgba(palette.highlight.r, palette.highlight.g, palette.highlight.b, 0.35) : (cell.hovered ? Qt.rgba(palette.highlight.r, palette.highlight.g, palette.highlight.b, 0.15) : "transparent")
            border.width: cell.isCurrent ? 2 : 0
            border.color: palette.highlight

            Item {
                id: thumb
                anchors { left: parent.left; right: parent.right; top: parent.top; margins: 5 }
                height: Math.round(width * 9 / 16)
                clip: true

                Rectangle { anchors.fill: parent; color: "#202020"; radius: 4 }
                Image {
                    anchors.fill: parent
                    source: cell.preview
                    sourceSize: Qt.size(320, 180)
                    fillMode: Image.PreserveAspectCrop
                    asynchronous: true
                    cache: true
                    visible: !anim.visible
                }
                // Animated preview only for the hovered tile (keeps memory low)
                AnimatedImage {
                    id: anim
                    anchors.fill: parent
                    fillMode: Image.PreserveAspectCrop
                    asynchronous: true
                    cache: false
                    visible: status === AnimatedImage.Ready
                    source: grid.animatedHover && cell.hovered && cell.preview.toLowerCase().endsWith(".gif") ? cell.preview : ""
                }
                Rectangle {
                    anchors { left: parent.left; top: parent.top; margins: 4 }
                    radius: 3; color: "#b0000000"
                    width: typeLabel.implicitWidth + 8; height: typeLabel.implicitHeight + 2
                    Label { id: typeLabel; anchors.centerIn: parent; text: cell.type + (cell.resolution ? " · " + cell.resolution : ""); color: "white"; font.pixelSize: 10 }
                }
                Label {
                    anchors { right: parent.right; top: parent.top; margins: 4 }
                    text: (cell.favorite ? "★" : "") + (grid.playlist.indexOf(cell.path) >= 0 ? " ▶" : "")
                    color: "gold"; font.pixelSize: 14
                    style: Text.Outline; styleColor: "black"
                }
                Rectangle {
                    visible: cell.broken || !cell.supported
                    anchors.fill: parent
                    color: "#a0000000"
                    Label {
                        anchors.centerIn: parent
                        text: cell.broken ? "Disabled (crashed)" : "Not supported"
                        color: "white"
                    }
                }
            }
            Label {
                anchors { left: parent.left; right: parent.right; top: thumb.bottom; margins: 5; topMargin: 4 }
                text: cell.title
                elide: Text.ElideRight
                font.bold: cell.isCurrent
            }
        }

        MouseArea {
            id: mouse
            anchors.fill: parent
            hoverEnabled: true
            acceptedButtons: Qt.LeftButton | Qt.RightButton
            onClicked: (e) => {
                if (e.button === Qt.RightButton) menu.popup()
                else grid.picked(cell.path)
            }
            onDoubleClicked: grid.activated(cell.path)
        }

        Menu {
            id: menu
            MenuItem { text: "Use this wallpaper"; onTriggered: grid.activated(cell.path) }
            MenuItem { text: cell.favorite ? "Remove from favourites" : "Add to favourites"; onTriggered: MuralConfig.toggleFavorite(cell.wallpaperId) }
            MenuItem { text: "Add to playlist"; onTriggered: grid.addToPlaylist(cell.path) }
            MenuSeparator {}
            MenuItem { text: "Open folder"; onTriggered: Mural.openFolder(cell.path) }
            MenuItem {
                text: "Open in Steam Workshop"
                enabled: cell.workshopId !== "0" && /^[0-9]+$/.test(cell.workshopId)
                onTriggered: WorkshopApi.openInSteam(cell.workshopId)
            }
            MenuItem { text: "Reset customisation"; onTriggered: Mural.resetUserProperties(cell.wallpaperId) }
            MenuItem {
                text: "Turn back on (was disabled after crashing)"
                visible: cell.broken
                height: visible ? implicitHeight : 0
                onTriggered: MuralConfig.clearBroken(cell.wallpaperId)
            }
            MenuItem {
                text: "Unsubscribe…"
                visible: grid.allowUnsubscribe && /^[0-9]+$/.test(cell.workshopId) && cell.workshopId !== "0" && cell.path.indexOf("/workshop/content/") >= 0
                height: visible ? implicitHeight : 0
                onTriggered: grid.unsubscribe(cell.workshopId, cell.title, cell.path)
            }
            MenuItem { text: "Re-enable (was disabled after crashing)"; visible: cell.broken; height: visible ? implicitHeight : 0; onTriggered: MuralConfig.clearBroken(cell.wallpaperId) }
        }
    }

    Label {
        anchors.centerIn: parent
        width: parent.width * 0.8
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.WordWrap
        visible: grid.count === 0
        opacity: 0.7
        text: grid.library && grid.library.loading ? "Scanning your wallpapers…"
            : grid.library && grid.library.totalCount > 0 ? "No wallpapers match these filters."
            : "No wallpapers found.\nSubscribe to wallpapers in the Workshop (Mural app → Browse), or check that Wallpaper Engine is installed in Steam."
    }
}
