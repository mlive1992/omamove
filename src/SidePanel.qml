import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// One box in the Choose screen's side column: a heading and what belongs under it.
Rectangle {
    id: panel
    property string heading
    default property alias content: body.data

    Layout.fillWidth: true
    implicitHeight: column.implicitHeight + win.gap * 1.2
    radius: theme.radius
    color: "transparent"
    border.color: win.rule

    ColumnLayout {
        id: column
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: win.gap * 0.6
        spacing: win.textSize * 0.6

        Label {
            text: panel.heading
            font.weight: Font.DemiBold
        }
        ColumnLayout {
            id: body
            Layout.fillWidth: true
            spacing: win.textSize * 0.5
        }
    }
}
