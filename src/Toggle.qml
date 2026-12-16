import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// An on/off switch sized to the text, like the tick boxes, with its label beside it.
Item {
    id: toggle
    property bool checked: false
    property string text
    signal toggled()

    implicitWidth: row.implicitWidth
    implicitHeight: row.implicitHeight
    activeFocusOnTab: true
    Keys.onSpacePressed: toggle.toggled()
    Accessible.role: Accessible.CheckBox
    Accessible.name: text
    Accessible.checkable: true
    Accessible.checked: checked
    Accessible.onToggleAction: toggle.toggled()

    RowLayout {
        id: row
        anchors.fill: parent
        spacing: win.textSize * 0.6

        Rectangle {
            id: track
            implicitWidth: Math.round(win.textSize * 2.5)
            implicitHeight: Math.round(win.textSize * 1.4)
            radius: height / 2
            color: toggle.checked ? theme.accent : "transparent"
            border.color: toggle.checked ? theme.accent : win.dim
            border.width: 1.5

            Rectangle {
                width: track.height - 6
                height: width
                radius: width / 2
                anchors.verticalCenter: parent.verticalCenter
                x: toggle.checked ? track.width - width - 3 : 3
                color: toggle.checked ? theme.accentForeground : win.dim
                Behavior on x { NumberAnimation { duration: 120 } }
            }
            // The keyboard is on it.
            Rectangle {
                visible: toggle.activeFocus
                anchors.fill: parent
                anchors.margins: -4
                radius: height / 2
                color: "transparent"
                border.color: theme.foreground
                border.width: 2
            }
        }
        Label {
            Layout.fillWidth: true
            text: toggle.text
            wrapMode: Text.Wrap
        }
    }
    MouseArea {
        anchors.fill: parent
        cursorShape: Qt.PointingHandCursor
        onClicked: toggle.toggled()
    }
}
