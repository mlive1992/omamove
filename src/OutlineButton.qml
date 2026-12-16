import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

// A button drawn as an outline in one color: Stop and Undo, which take
// something back, are red (the sketches).
Button {
    id: button
    HoverHandler { cursorShape: Qt.PointingHandCursor }
    property color tone: theme.colors.red
    Keys.onReturnPressed: click()
    Keys.onEnterPressed: click()

    flat: true
    focusPolicy: Qt.TabFocus
    Material.roundedScale: theme.radius
    Material.foreground: tone
    background: Rectangle {
        implicitWidth: 64
        implicitHeight: button.Material.buttonHeight
        radius: theme.radius
        color: button.down ? Qt.rgba(button.tone.r, button.tone.g, button.tone.b, 0.25)
             : button.hovered || button.visualFocus ? Qt.rgba(button.tone.r, button.tone.g, button.tone.b, 0.12)
             : "transparent"
        border.color: button.enabled ? button.tone : win.rule
        border.width: button.visualFocus ? 2 : 1
    }
}
