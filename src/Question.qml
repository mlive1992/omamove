import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

// A question before something that can't simply be taken back. The keyboard starts on the
// answer that loses nothing, which Escape gives too.
Dialog {
    id: question
    property string text
    property string keep
    property string act
    property color tone: theme.colors.red

    anchors.centerIn: Overlay.overlay
    modal: true
    contentWidth: win.textSize * 32
    // Set here, as Material's own sum loops when the desktop's text size changes.
    implicitWidth: contentWidth + leftPadding + rightPadding
    Material.roundedScale: theme.radius
    onOpened: keepButton.forceActiveFocus(Qt.TabFocusReason)
    // Material's own overlay lightens a dark window; dim it instead.
    Overlay.modal: Rectangle { color: Qt.rgba(0, 0, 0, 0.5) }
    // Drawn like the shortcuts popup, in the theme's colors.
    background: Rectangle {
        color: theme.background
        border.color: win.rule
        radius: theme.radius
    }

    Label {
        width: win.textSize * 32
        wrapMode: Text.Wrap
        text: question.text
    }

    footer: DialogButtonBox {
        padding: win.gap
        spacing: win.textSize * 0.6
        ActionButton {
            id: keepButton
            text: question.keep
            DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
        }
        OutlineButton {
            text: question.act
            tone: question.tone
            DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole
        }
    }
}
