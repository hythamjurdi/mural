import QtQuick
import QtQuick.Controls
import QtQuick.Window

// Standalone window for the live RAM monitor (opened from the KDE wallpaper settings).
Window {
    id: w
    title: "Mural — live memory use"
    width: 820
    height: 560
    color: palette.window
    ScrollView {
        anchors.fill: parent
        anchors.margins: 16
        contentWidth: availableWidth
        MemoryMonitor {
            width: parent.width
            active: w.visible
        }
    }
}
