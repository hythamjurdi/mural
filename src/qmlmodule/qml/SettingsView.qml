import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import io.github.hythamjurdi.mural

// The whole settings UI shown in Desktop and Wallpaper → Wallpaper type “Mural”.
// `cfgRoot` is Plasma's config page object exposing cfg_<Key> properties.
ColumnLayout {
    id: settings
    property var cfgRoot
    spacing: 8

    RowLayout {
        Layout.fillWidth: true
        Label {
            text: "Mural " + Mural.version
            opacity: 0.6
        }
        Label {
            visible: MuralConfig.safeMode
            text: "Safe mode is ON — wallpapers are not running"
            color: "#f67400"
            font.bold: true
        }
        Item { Layout.fillWidth: true }
        Button { text: "Live RAM usage"; icon.name: "utilities-system-monitor"; onClicked: settings.openMemory() }
        Button { text: "Browse Workshop"; icon.name: "internet-services"; onClicked: Mural.launchApp("browse") }
    }

    function openMemory() {
        if (!memWindow) memWindow = memComponent.createObject(settings)
        memWindow.show()
        memWindow.raise()
        memWindow.requestActivate()
    }
    property var memWindow: null
    Component { id: memComponent; MemoryWindow {} }

    TabBar {
        id: tabs
        Layout.fillWidth: true
        TabButton { text: "Wallpaper" }
        TabButton { text: "Customize" }
        TabButton { text: "Playlist" }
        TabButton { text: "When to pause" }
        TabButton { text: "Display && audio" }
        TabButton { text: "Performance" }
        TabButton { text: "Right-click menu" }
        TabButton { text: "Advanced" }
    }

    StackLayout {
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.minimumHeight: 520
        currentIndex: tabs.currentIndex

        LibraryPage { cfgRoot: settings.cfgRoot }
        ScrollView {
            contentWidth: availableWidth
            PropertyEditor { width: parent.width; path: settings.cfgRoot.cfg_WallpaperPath || "" }
        }
        PlaylistPage { cfgRoot: settings.cfgRoot }
        ScrollView {
            contentWidth: availableWidth
            PlaybackPage { width: parent.width; cfgRoot: settings.cfgRoot }
        }
        ScrollView {
            contentWidth: availableWidth
            DisplayAudioPage { width: parent.width; cfgRoot: settings.cfgRoot }
        }
        ScrollView {
            contentWidth: availableWidth
            PerformancePage { width: parent.width; cfgRoot: settings.cfgRoot; onOpenMemoryMonitor: settings.openMemory() }
        }
        ScrollView {
            contentWidth: availableWidth
            MenuPage { width: parent.width; cfgRoot: settings.cfgRoot }
        }
        ScrollView {
            contentWidth: availableWidth
            AdvancedPage { width: parent.width; cfgRoot: settings.cfgRoot }
        }
    }
}
