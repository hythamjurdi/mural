import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import io.github.hythamjurdi.mural

// Confirms an unsubscribe: Steam deletes the wallpaper's files afterwards.
Dialog {
    // inside the window, not a popup window of its own: KWin's "Morphing popups" effect cross-fades
    // popup windows when their content changes size, which left this panel blurry and doubled
    Component.onCompleted: if (typeof Popup.Item !== "undefined") popupType = Popup.Item
    id: dlg
    property var steam
    property MuralRemote remote
    property string workshopId: ""
    property string itemTitle: ""
    property string path: ""
    readonly property var usedOn: {
        const out = []
        if (!remote || !path) return out
        for (const s of remote.screens) if (s.path === path) out.push(MuralConfig.displayName(s.screen))
        return out
    }
    function ask(id, t, p) { workshopId = id; itemTitle = t; path = p || ""; open() }

    title: "Unsubscribe?"
    modal: true
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(520, parent ? parent.width - 80 : 520)
    padding: 20

    contentItem: ColumnLayout {
        spacing: 12
        Label {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            text: "Unsubscribe from “" + dlg.itemTitle + "”? Steam will delete its files from your PC. You can subscribe again any time."
        }
        Label {
            visible: dlg.usedOn.length > 0
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            color: "#f67400"
            text: "It's currently your wallpaper on " + dlg.usedOn.join(", ") + ". Those screens will show a still image until you pick another one."
        }
        Label {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            opacity: 0.7
            text: "Your customisation for it (colours, sliders…) is kept in case you come back to it."
        }
    }

    footer: DialogButtonBox {
        alignment: Qt.AlignRight
        padding: 12
        Button {
            text: "Cancel"
            DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
        }
        Button {
            text: "Unsubscribe"
            icon.name: "edit-delete"
            highlighted: true
            DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole
        }
    }

    onAccepted: {
        if (!dlg.steam) return
        if (dlg.steam.signedIn) dlg.steam.unsubscribe(dlg.workshopId)
        else dlg.steam.openSignIn()
    }
}
