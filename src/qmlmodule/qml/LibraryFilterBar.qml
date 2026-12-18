import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import io.github.hythamjurdi.mural

// Search, filter and sort controls for a Library model.
ColumnLayout {
    id: bar
    property Library library
    // the "built-in wallpapers" and resolution filters (shown in Plasma's wallpaper settings)
    property bool displayFilters: false
    // the screen the settings are for, so "my screen" can fill in its size
    property size screenSize: Qt.size(0, 0)
    spacing: 6

    RowLayout {
        Layout.fillWidth: true
        TextField {
            Layout.fillWidth: true
            placeholderText: "Search title or tag…"
            Component.onCompleted: text = bar.library ? bar.library.searchText : ""
            onTextChanged: searchDelay.restart()
            Timer { id: searchDelay; interval: 250; onTriggered: bar.library.searchText = parent.text }
        }
        ComboBox {
            implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
            id: typeBox
            model: ["All types", "Video", "Scene", "Web", "Image"]
            currentIndex: bar.library && bar.library.typeFilter.length ? Math.max(0, model.indexOf(bar.library.typeFilter[0].charAt(0).toUpperCase() + bar.library.typeFilter[0].slice(1))) : 0
            onActivated: bar.library.typeFilter = currentIndex === 0 ? [] : [currentText.toLowerCase()]
        }
        ComboBox {
            implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
            model: ["Any rating", "Everyone", "Questionable", "Mature"]
            currentIndex: bar.library && bar.library.ratingFilter.length ? Math.max(0, model.indexOf(bar.library.ratingFilter[0])) : 0
            onActivated: bar.library.ratingFilter = currentIndex === 0 ? [] : [currentText]
        }
        ComboBox {
            implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
            model: ["Name", "Newest", "Oldest", "Type"]
            currentIndex: bar.library ? bar.library.sortMode : 0
            onActivated: bar.library.sortMode = currentIndex
        }
    }
    RowLayout {
        Layout.fillWidth: true
        CheckBox { text: "Favourites"; checked: bar.library && bar.library.favoritesOnly; onToggled: bar.library.favoritesOnly = checked }
        CheckBox {
            text: "Hide ones that can't play" + (bar.library.unusableCount > 0 ? " (" + bar.library.unusableCount + ")" : " (none)")
            checked: bar.library.hideUnsupported
            onToggled: bar.library.hideUnsupported = checked
            ToolTip.visible: hovered
            ToolTip.delay: 400
            ToolTip.text: "Hides Windows-only “application” wallpapers, wallpapers with missing files, ones Mural disabled after they crashed, and types whose renderer isn't installed. Video, scene and web wallpapers that can play are never hidden."
        }
        Button {
            text: bar.library.tagFilter.length ? "Tags (" + bar.library.tagFilter.length + ")" : "Tags…"
            onClicked: tagPopup.open()
            Popup {
                // inside the window, not a popup window of its own: KWin's "Morphing popups" effect cross-fades
                // popup windows when their content changes size, which left this panel blurry and doubled
                Component.onCompleted: if (typeof Popup.Item !== "undefined") popupType = Popup.Item
                id: tagPopup
                y: parent.height
                width: 320; height: 360
                ColumnLayout {
                    anchors.fill: parent
                    Label { text: "Show wallpapers with all of these tags"; font.bold: true }
                    ListView {
                        Layout.fillWidth: true; Layout.fillHeight: true
                        clip: true
                        model: bar.library.allTags
                        delegate: CheckBox {
                            required property string modelData
                            text: modelData
                            checked: bar.library.tagFilter.indexOf(modelData) >= 0
                            onToggled: {
                                const t = bar.library.tagFilter.slice()
                                const i = t.indexOf(modelData)
                                if (checked && i < 0) t.push(modelData)
                                if (!checked && i >= 0) t.splice(i, 1)
                                bar.library.tagFilter = t
                            }
                        }
                    }
                    Button { text: "Clear"; onClicked: bar.library.tagFilter = [] }
                }
            }
        }
        Item { Layout.fillWidth: true }
        Label {
            opacity: 0.7
            text: bar.library.loading ? "Scanning…" : bar.library.count + " of " + bar.library.totalCount
        }
        ToolButton { icon.name: "view-refresh"; text: "Rescan"; display: AbstractButton.IconOnly; onClicked: bar.library.rescan() }
    }
    RowLayout {
        Layout.fillWidth: true
        visible: bar.displayFilters
        CheckBox {
            text: "Hide Wallpaper Engine's built-in wallpapers" + (bar.library.builtInCount > 0 ? " (" + bar.library.builtInCount + ")" : "")
            checked: bar.library.hideBuiltIn
            onToggled: bar.library.hideBuiltIn = checked
            ToolTip.visible: hovered
            ToolTip.delay: 400
            ToolTip.text: "The example wallpapers that come with Wallpaper Engine itself. Your subscriptions and your own projects stay."
        }
        Label { text: "Smallest size:"; Layout.leftMargin: 12 }
        ComboBox {
            id: resBox
            implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
            readonly property bool haveScreen: bar.screenSize.width > 0 && bar.screenSize.height > 0
            readonly property var sizes: [Qt.size(0, 0), bar.screenSize, Qt.size(1920, 1080), Qt.size(2560, 1080), Qt.size(2560, 1440), Qt.size(3440, 1440), Qt.size(3840, 2160)]
            model: ["Any", haveScreen ? "My screen (" + bar.screenSize.width + "×" + bar.screenSize.height + ")" : "My screen",
                    "1920×1080", "2560×1080 (ultrawide)", "2560×1440", "3440×1440 (ultrawide)", "3840×2160 (4K)"]
            currentIndex: {
                const r = bar.library ? bar.library.minResolution : Qt.size(0, 0)
                if (!(r.width > 0)) return 0
                if (haveScreen && r.width === bar.screenSize.width && r.height === bar.screenSize.height) return 1
                for (let i = 2; i < sizes.length; i++)
                    if (sizes[i].width === r.width && sizes[i].height === r.height) return i
                return 0
            }
            onActivated: (i) => bar.library.minResolution = sizes[i]
            ToolTip.visible: hovered
            ToolTip.delay: 400
            ToolTip.text: "Hides wallpapers made smaller than this (wider and taller both count). Web wallpapers and 3D or auto-sized scenes fit any screen, so they always stay."
        }
        Item { Layout.fillWidth: true }
    }
}
