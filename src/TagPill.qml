import QtQuick
import QtQuick.Controls

// A tag in its theme color: on an item ("large"), or counted on a closed
// group ("3 large").
Rectangle {
    id: pill
    property string kind
    property int count: 0

    implicitWidth: label.implicitWidth + win.textSize
    implicitHeight: label.implicitHeight + 4
    radius: Math.min(4, theme.radius)
    color: "transparent"
    border.color: win.tagColor(kind)

    Label {
        id: label
        anchors.centerIn: parent
        width: Math.min(implicitWidth, pill.width - win.textSize * 0.6)
        elide: Text.ElideRight
        text: pill.count > 0 ? qsTr("%1 %2").arg(pill.count).arg(win.tagName(pill.kind)) : win.tagName(pill.kind)
        color: win.tagColor(pill.kind)
        font.pixelSize: win.smallSize
    }
}
