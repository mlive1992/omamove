import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// A password field with a button that shows or hides what's typed.
TextField {
    id: input
    property bool reveal: false
    Layout.fillWidth: true
    echoMode: reveal ? TextInput.Normal : TextInput.Password
    rightPadding: eye.width + 4
    Material.roundedScale: theme.radius

    ToolButton {
        id: eye
        HoverHandler { cursorShape: Qt.PointingHandCursor }
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        focusPolicy: Qt.NoFocus
        // Nerd Font eye icons, in the Omarchy font.
        text: input.reveal ? "" : ""
        Accessible.name: input.reveal ? qsTr("Hide the password") : qsTr("Show the password")
        onClicked: input.reveal = !input.reveal
    }
}
