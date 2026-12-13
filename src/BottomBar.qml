import QtQuick
import QtQuick.Layouts

// The bar along the bottom of a screen (the sketches): its buttons always in
// the same place, the way back on the left and the way on at the right.
Rectangle {
    default property alias content: row.data

    Layout.fillWidth: true
    implicitHeight: row.implicitHeight + win.gap * 1.2
    color: win.chrome

    Rectangle {
        width: parent.width
        height: 1
        color: win.rule
    }
    RowLayout {
        id: row
        anchors.fill: parent
        anchors.leftMargin: win.gap * 1.2
        anchors.rightMargin: win.gap * 1.2
        spacing: win.gap * 0.6
    }
}
