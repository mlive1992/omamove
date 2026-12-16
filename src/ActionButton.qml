import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

// A button in the theme's colors: filled with the accent for the way on, else a
// tint of the page. Enter presses it, like Space, once the keyboard is on it.
Button {
    id: button
    property bool main: false

    // Tab reaches it; a click leaves the keyboard where it was, such as on the list.
    focusPolicy: Qt.TabFocus
    HoverHandler { cursorShape: Qt.PointingHandCursor }
    Keys.onReturnPressed: click()
    Keys.onEnterPressed: click()
    background: Rectangle {
        implicitWidth: 64
        implicitHeight: button.Material.buttonHeight
        radius: theme.radius
        color: button.main && button.enabled ? (button.down ? Qt.darker(theme.accent, 1.15) : button.hovered ? Qt.lighter(theme.accent, 1.08) : theme.accent)
             : button.flat && !button.hovered && !button.down ? "transparent"
             : win.tint(!button.enabled ? 0.05 : button.down ? 0.24 : button.hovered ? 0.17 : 0.1)
        border.color: button.visualFocus ? theme.foreground : button.flat || button.main ? "transparent" : win.tint(0.22)
        border.width: button.visualFocus ? 2 : 1
    }
    // Material colors a caption by its own rule; this one reads on any accent.
    contentItem: Label {
        text: button.text
        font: button.font
        color: !button.enabled ? win.dim : button.main ? theme.accentForeground : theme.foreground
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
    }
}
