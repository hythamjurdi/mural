import QtQuick
import QtCore
import QtQuick.Controls
import QtQuick.Layouts
import io.github.hythamjurdi.mural

// Steam Workshop browser with Wallpaper Engine's filters and sort orders.
Item {
    id: page
    property MuralRemote remote
    property Library library
    property var steam
    signal apply(int screen, string path)
    signal needSettings()

    function refreshInstalled() { query.refreshInstalled(); if (details.item) details.refreshInstalled() }

    WorkshopQuery {
        id: query
        sort: WorkshopQuery.MostPopular
        days: 7
        Component.onCompleted: {
            // last session's filters
            if (saved.sort >= 0) query.sort = saved.sort
            if (saved.days >= 0) query.days = saved.days
            query.matchAllTags = saved.matchAll
            query.hideUnplayable = saved.hideUnplayable
            const tags = saved.tags ? JSON.parse(saved.tags) : []
            page.selectedTags = tags
            query.requiredTags = tags
            refresh()
            page.filtersRestored = true
        }
        onQueryChanged: {
            if (!page.filtersRestored) return
            saved.sort = sort
            saved.days = days
            saved.matchAll = matchAllTags
            saved.hideUnplayable = hideUnplayable
        }
    }
    property bool filtersRestored: false
    onSelectedTagsChanged: if (filtersRestored) saved.tags = JSON.stringify(selectedTags)

    // Workshop filters are remembered between sessions
    Settings {
        id: saved
        location: StandardPaths.writableLocation(StandardPaths.GenericConfigLocation) + "/mural/filters.conf"
        category: "browse"
        property int sort: -1
        property int days: -1
        property bool matchAll: true
        property bool hideUnplayable: true
        property string tags: ""
    }

    readonly property var categories: WorkshopApi.tagCategories()
    property var selectedTags: []
    function toggleTag(t) {
        const s = selectedTags.slice()
        const i = s.indexOf(t)
        if (i >= 0) s.splice(i, 1); else s.push(t)
        selectedTags = s
        query.requiredTags = s
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        // ---------- filter sidebar ----------
        ScrollView {
            Layout.preferredWidth: 250
            Layout.fillHeight: true
            contentWidth: availableWidth
            ColumnLayout {
                width: parent.width - 12
                x: 12
                spacing: 2
                Item { height: 8 }
                RowLayout {
                    Layout.fillWidth: true
                    Label { text: "Filters"; font.bold: true; font.pixelSize: 16; Layout.fillWidth: true }
                    Button { text: "Clear"; flat: true; visible: page.selectedTags.length > 0; onClicked: { page.selectedTags = []; query.requiredTags = [] } }
                }
                CheckBox {
                    text: "Genres & features: match all"
                    checked: query.matchAllTags
                    onToggled: query.matchAllTags = checked
                    ToolTip.visible: hovered
                    ToolTip.text: "Several types, age ratings or resolutions always mean any of them (Web or Scene, Everyone or Mature). This box is for genres and features: on, a wallpaper needs every one you pick (Anime and Audio responsive); off, any of them."
                }
                CheckBox {
                    text: "Hide ones that can't play on Linux"
                    checked: query.hideUnplayable
                    onToggled: query.hideUnplayable = checked
                    ToolTip.visible: hovered
                    ToolTip.delay: 400
                    ToolTip.text: "Leaves out application wallpapers (Windows programs) and presets: saved settings for another wallpaper, which often has been removed from the Workshop. Mural plays only a preset's own picture or video."
                }
                Repeater {
                    model: page.categories
                    delegate: ColumnLayout {
                        id: catCol
                        required property var modelData
                        Layout.fillWidth: true
                        property bool expanded: modelData.name !== "Genre" && modelData.name !== "Resolution"
                        spacing: 0
                        ItemDelegate {
                            Layout.fillWidth: true
                            text: (catCol.expanded ? "▾  " : "▸  ") + catCol.modelData.name
                            font.bold: true
                            onClicked: catCol.expanded = !catCol.expanded
                        }
                        Repeater {
                            model: catCol.expanded ? catCol.modelData.tags : []
                            delegate: CheckBox {
                                required property string modelData
                                text: modelData
                                checked: page.selectedTags.indexOf(modelData) >= 0
                                onToggled: page.toggleTag(modelData)
                                enabled: !((modelData === "Mature" && !MuralConfig.showMature) || (modelData === "Questionable" && !MuralConfig.showQuestionable))
                                Layout.leftMargin: 8
                            }
                        }
                    }
                }
                Label {
                    Layout.fillWidth: true
                    Layout.topMargin: 10
                    wrapMode: Text.WordWrap
                    opacity: 0.6
                    font.pixelSize: 11
                    text: (MuralConfig.showMature ? "" : "Mature content hidden. ") + (MuralConfig.showQuestionable ? "" : "Questionable content hidden. ") + "Change in Settings."
                }
            }
        }

        ToolSeparator { Layout.fillHeight: true; orientation: Qt.Vertical }

        // ---------- results ----------
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.margins: 8
            spacing: 6

            RowLayout {
                Layout.fillWidth: true
                TextField {
                    id: search
                    Layout.fillWidth: true
                    placeholderText: "Search the Workshop…"
                    onAccepted: query.searchText = text
                    onTextChanged: if (text === "") query.searchText = ""
                }
                ComboBox {
                    id: sortBox
                    implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
                    model: ["Most popular", "Most subscribed (top downloads)", "Highest rated", "Most recent", "Last updated", "Most viewed (loaded results)", "Relevance (search)"]
                    currentIndex: query.sort
                    onActivated: (i) => query.sort = i
                }
                ComboBox {
                    id: daysBox
                    implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
                    visible: query.sort === WorkshopQuery.MostPopular || query.sort === WorkshopQuery.MostViewedLoaded
                    readonly property var values: [1, 7, 30, 90, 180, 365, 0]
                    model: ["Today", "This week", "This month", "Last 3 months", "Last 6 months", "This year", "All time"]
                    currentIndex: values.indexOf(query.days)
                    onActivated: (i) => query.days = values[i]
                }
                ToolButton { icon.name: "view-refresh"; onClicked: query.refresh(); ToolTip.visible: hovered; ToolTip.text: "Refresh" }
            }

            RowLayout {
                Layout.fillWidth: true
                visible: query.creatorSteamId !== ""
                Label { text: "Showing wallpapers by " + (WorkshopApi ? creatorLabel.name : ""); font.bold: true; id: creatorLabel; property string name: "" }
                Button { text: "Back to all wallpapers"; onClicked: query.creatorSteamId = "" }
            }

            Flow {
                Layout.fillWidth: true
                spacing: 4
                visible: page.selectedTags.length > 0
                Repeater {
                    model: page.selectedTags
                    delegate: Button {
                        required property string modelData
                        text: modelData + "  ✕"
                        flat: true
                        onClicked: page.toggleTag(modelData)
                    }
                }
            }

            Label {
                Layout.fillWidth: true
                visible: query.error !== ""
                text: query.error
                color: "#da4453"
                wrapMode: Text.WordWrap
            }
            Button {
                visible: query.error.indexOf("API key") >= 0
                text: "Open Settings"
                onClicked: page.needSettings()
            }

            Label {
                opacity: 0.6
                text: query.loading && query.count === 0 ? "Loading…"
                    : query.total > 0 ? query.total.toLocaleString(Qt.locale(), 'f', 0) + " wallpapers"
                    : query.count > 0 ? query.count.toLocaleString(Qt.locale(), 'f', 0) + " wallpapers loaded (scroll for more)"
                    : query.error === "" ? "No wallpapers match these filters." : ""
            }
            Label {
                readonly property bool hasRes: page.selectedTags.some(t => t.indexOf(" x ") >= 0 || t.indexOf("Definition") >= 0)
                // few results because "Most popular" only counts what's trending in the period
                readonly property bool fewTrending: query.sort === WorkshopQuery.MostPopular && query.days > 0 && query.total > 0 && query.total < 100
                visible: !query.loading && query.error === "" && ((query.total === 0 && query.count === 0) || fewTrending)
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                opacity: 0.75
                text: {
                    const tips = []
                    if (hasRes && page.selectedTags.indexOf("Web") >= 0)
                        tips.push("Web wallpapers resize to any screen, so authors rarely give them a resolution tag. Leave Resolution empty when browsing Web.")
                    if (query.sort === WorkshopQuery.MostPopular && query.days > 0)
                        tips.push("“Most popular” only counts wallpapers trending in the chosen period, and fewer web wallpapers are made, so this list is short. Try “All time”, or sort by Most subscribed.")
                    const single = ["Scene", "Video", "Web", "Application", "Everyone", "Questionable", "Mature"]
                    const multi = page.selectedTags.filter(t => single.indexOf(t) < 0 && t.indexOf(" x ") < 0 && t.indexOf("Definition") < 0 && t.indexOf("resolution") < 0)
                    if (multi.length > 1 && query.matchAllTags)
                        tips.push("“Genres & features: match all” needs every picked genre and feature at once. Untick it to match any of them.")
                    return tips.join("\n")
                }
            }

            Button {
                visible: !query.loading && query.error === "" && query.sort === WorkshopQuery.MostPopular && query.days > 0 && query.total > 0 && query.total < 100
                text: "Show all time"
                icon.name: "view-history"
                onClicked: query.days = 0
            }

            GridView {
                id: grid
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: query
                cellWidth: Math.floor(width / Math.max(1, Math.floor(width / 250)))
                cellHeight: Math.round(cellWidth * 9 / 16) + 62
                ScrollBar.vertical: ScrollBar {}
                boundsBehavior: Flickable.StopAtBounds
                reuseItems: true
                onAtYEndChanged: if (atYEnd && query.hasMore) query.loadMore()
                // a page that doesn't fill the view (or arrives while already at the bottom)
                onCountChanged: Qt.callLater(() => { if (grid.atYEnd && query.hasMore && !query.loading) query.loadMore() })
                footer: Item {
                    width: grid.width; height: query.loading && query.count > 0 ? 48 : 0
                    BusyIndicator { anchors.centerIn: parent; running: query.loading; visible: running }
                }
                delegate: Item {
                    id: tile
                    width: grid.cellWidth
                    height: grid.cellHeight
                    required property int index
                    required property string itemId
                    required property string title
                    required property string preview
                    required property string creatorName
                    required property double subscriptions
                    required property double score
                    required property string type
                    required property string contentRating
                    required property bool installed
                    readonly property bool hovered: ma.containsMouse
                    Rectangle {
                        anchors.fill: parent
                        anchors.margins: 5
                        radius: 6
                        color: tile.hovered ? Qt.rgba(palette.highlight.r, palette.highlight.g, palette.highlight.b, 0.15) : "transparent"
                        Item {
                            id: thumb
                            anchors { left: parent.left; right: parent.right; top: parent.top; margins: 5 }
                            height: Math.round(width * 9 / 16)
                            clip: true
                            Rectangle { anchors.fill: parent; color: "#1b1e20"; radius: 4 }
                            Image {
                                anchors.fill: parent
                                source: tile.preview
                                sourceSize: Qt.size(400, 225)
                                fillMode: Image.PreserveAspectCrop
                                asynchronous: true
                                visible: !anim.visible
                            }
                            AnimatedImage {
                                id: anim
                                anchors.fill: parent
                                fillMode: Image.PreserveAspectCrop
                                asynchronous: true
                                cache: false
                                visible: status === AnimatedImage.Ready
                                source: MuralConfig.animatedPreviews && tile.hovered ? tile.preview : ""
                            }
                            Row {
                                anchors { left: parent.left; top: parent.top; margins: 5 }
                                spacing: 4
                                Repeater {
                                    model: [tile.type, tile.contentRating !== "Everyone" ? tile.contentRating : ""].filter(x => x)
                                    Rectangle {
                                        required property string modelData
                                        radius: 3; color: modelData === "Mature" ? "#c0da4453" : "#b0000000"
                                        width: tl.implicitWidth + 8; height: tl.implicitHeight + 2
                                        Label { id: tl; anchors.centerIn: parent; text: parent.modelData; color: "white"; font.pixelSize: 10 }
                                    }
                                }
                            }
                            Rectangle {
                                visible: tile.installed
                                anchors { right: parent.right; top: parent.top; margins: 5 }
                                radius: 3; color: "#c027ae60"
                                width: il.implicitWidth + 8; height: il.implicitHeight + 2
                                Label { id: il; anchors.centerIn: parent; text: "✓ Installed"; color: "white"; font.pixelSize: 10 }
                            }
                        }
                        ColumnLayout {
                            anchors { left: parent.left; right: parent.right; top: thumb.bottom; margins: 6; topMargin: 4 }
                            spacing: 1
                            Label { text: tile.title; elide: Text.ElideRight; Layout.fillWidth: true; font.bold: true }
                            RowLayout {
                                Layout.fillWidth: true
                                Label { text: tile.creatorName || " "; elide: Text.ElideRight; Layout.fillWidth: true; opacity: 0.7; font.pixelSize: 11 }
                                Label { text: "★ " + (tile.score * 5).toFixed(1); opacity: 0.7; font.pixelSize: 11 }
                                Label { text: "⬇ " + WorkshopApi.formatCount(tile.subscriptions); opacity: 0.7; font.pixelSize: 11 }
                            }
                        }
                    }
                    MouseArea {
                        id: ma
                        anchors.fill: parent
                        hoverEnabled: true
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        onClicked: (e) => {
                            if (e.button === Qt.RightButton) tileMenu.popup()
                            else details.openFor(query.get(tile.index))
                        }
                    }
                    readonly property string localPath: WorkshopApi.installedPath(tile.itemId) || (page.library ? page.library.pathForId(tile.itemId) : "")
                    readonly property bool subscribed: tile.installed || !!(page.steam && page.steam.subscribedIds[tile.itemId])
                    Menu {
                        id: tileMenu
                        MenuItem { text: "Show details"; onTriggered: details.openFor(query.get(tile.index)) }
                        MenuItem {
                            text: page.steam && page.steam.signedIn ? "Subscribe" : "Sign in to Steam and subscribe"
                            visible: !tile.subscribed
                            height: visible ? implicitHeight : 0
                            enabled: !(page.steam && page.steam.busy)
                            onTriggered: {
                                if (!page.steam) return
                                if (page.steam.signedIn) page.steam.subscribe(tile.itemId)
                                else page.steam.openSignIn()
                            }
                        }
                        MenuItem {
                            text: "Unsubscribe…"
                            visible: tile.subscribed
                            height: visible ? implicitHeight : 0
                            enabled: !(page.steam && page.steam.busy)
                            onTriggered: browseUnsub.ask(tile.itemId, tile.title, tile.localPath)
                        }
                        MenuSeparator {}
                        MenuItem { text: "Open in the Steam client"; onTriggered: WorkshopApi.openInSteam(tile.itemId) }
                        MenuItem { text: "Open in browser"; onTriggered: WorkshopApi.openInBrowser(tile.itemId) }
                        MenuItem { text: "Copy Workshop ID"; onTriggered: Mural.copyToClipboard(tile.itemId) }
                    }
                }
            }
        }
    }

    // test hook: `mural --page test-details` opens the first result's details
    Timer { running: typeof startPage !== "undefined" && startPage === "test-details"; interval: 2500; onTriggered: details.openFor(query.get(0)) }

    UnsubscribeDialog { id: browseUnsub; steam: page.steam; remote: page.remote }

    // ---------- details panel ----------
    WorkshopDetails {
        id: details
        remote: page.remote
        library: page.library
        steam: page.steam
        width: Math.min(page.width * 0.55, 760)
        onApply: (screen, path) => page.apply(screen, path)
        onShowAuthor: (steamId, name) => { creatorLabel.name = name; query.creatorSteamId = steamId; close() }
        onFilterTag: (tag) => { if (page.selectedTags.indexOf(tag) < 0) page.toggleTag(tag); close() }
    }
}
