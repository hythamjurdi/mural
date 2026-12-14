import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Section heading used by the settings pages.
ColumnLayout {
    property alias title: heading.text
    property string description: ""
    Layout.fillWidth: true
    Layout.topMargin: 14
    spacing: 2
    Label { id: heading; font.bold: true; font.pixelSize: 15 }
    Label {
        visible: parent.description.length > 0
        text: parent.description
        opacity: 0.7
        wrapMode: Text.WordWrap
        Layout.fillWidth: true
    }
    Rectangle { Layout.fillWidth: true; height: 1; color: palette.mid; opacity: 0.5; Layout.topMargin: 4 }
}
