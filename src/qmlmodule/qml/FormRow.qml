import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// "Label: control" row with a consistent label column.
RowLayout {
    id: row
    property alias label: lbl.text
    property string help: ""
    default property alias content: holder.data
    Layout.fillWidth: true
    spacing: 14
    Label {
        id: lbl
        Layout.preferredWidth: 250
        horizontalAlignment: Text.AlignRight
        wrapMode: Text.WordWrap
        ToolTip.visible: row.help.length > 0 && ma.containsMouse
        ToolTip.text: row.help
        MouseArea { id: ma; anchors.fill: parent; hoverEnabled: true; acceptedButtons: Qt.NoButton }
    }
    RowLayout { id: holder; Layout.fillWidth: true; spacing: 8 }
}
