import QtQuick
import QtQuick.Controls

// "Keep playing / Pause / Stop (free memory)" picker bound to an integer config key.
ComboBox {
    implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
    id: box
    property var cfgRoot
    property string key
    model: ["Keep playing", "Pause (stays in memory, instant resume)", "Stop (frees RAM, GPU and CPU)"]
    currentIndex: cfgRoot ? (cfgRoot["cfg_" + key] || 0) : 0
    onActivated: (i) => cfgRoot["cfg_" + key] = i
    implicitWidth: 340
}
