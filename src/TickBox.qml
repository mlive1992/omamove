import QtQuick
import QtQuick.Controls

// A three-state tick: none, some (a dash) or all; a secret that waits for
// encryption shows a lock instead.
Rectangle {
    id: box
    property int check: 0
    property bool locked: false

    implicitWidth: win.textSize * 1.4
    implicitHeight: win.textSize * 1.4
    radius: Math.min(3, theme.radius)
    color: check > 0 && !locked ? theme.accent : "transparent"
    border.color: locked ? theme.colors.red : check > 0 ? theme.accent : win.dim
    border.width: locked || check > 0 ? 1 : 1.5

    Label {
        anchors.centerIn: parent
        // The Nerd Font lock in the Omarchy font.
        text: box.locked ? "" : box.check === 2 ? "✓" : box.check === 1 ? "–" : ""
        color: box.locked ? theme.colors.red : theme.accentForeground
        font.pixelSize: win.smallSize
        font.bold: true
    }
}
