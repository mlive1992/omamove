import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1100
    height: 760
    minimumWidth: 860
    minimumHeight: 560
    visible: true
    title: "Omamove"
    color: theme.background
    // The Omarchy font at the shell's text size, inherited by every control.
    font.family: "monospace"
    font.pixelSize: theme.textSize

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    // One type scale from the shell's text size, so every screen grows with it.
    readonly property int textSize: theme.textSize
    readonly property int titleSize: Math.round(textSize * 2)
    readonly property int headingSize: Math.round(textSize * 1.25)
    readonly property int smallSize: Math.max(10, Math.round(textSize * 0.9))
    readonly property int gap: Math.round(textSize * 1.5)
    readonly property color dim: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.62)
    readonly property color rule: theme.colors.selection
    // The strip, the bars and the step list sit a shade off the page, as in the sketches.
    readonly property color chrome: theme.light ? Qt.darker(theme.background, 1.05) : Qt.darker(theme.background, 1.3)
    readonly property bool packingPage: ["packing", "packed", "stopped", "failed"].indexOf(backend.page) >= 0
    readonly property string machine: backend.omarchyVersion
        ? qsTr("Omarchy %1 · user %2").arg(backend.omarchyVersion).arg(backend.userName)
        : qsTr("User %1").arg(backend.userName)
    readonly property int stepNumber: restore.step + 1
    // The strip's two ends: where you are, and what's happening.
    readonly property string place: restore.active ? qsTr("Omamove — Restore")
        : backend.page === "choose" || packingPage ? qsTr("Omamove — Pack")
        : "Omamove"
    readonly property string status: restore.active
        ? (restore.needsPassword || restore.step === 0 ? machine
           : restore.step === 7 ? qsTr("Done")
           : qsTr("Step %1 of %2").arg((stepNumber).toLocaleString(Qt.locale(), 'f', 0)).arg((8).toLocaleString(Qt.locale(), 'f', 0)))
        : backend.page === "choose" ? qsTr("Scan finished · %Ln items found", "", packModel.itemCount)
        : backend.page === "packing" ? qsTr("Writing to %1").arg(backend.destination.split("/").pop())
        : backend.page === "packed" ? qsTr("Packed")
        : backend.page === "stopped" ? qsTr("Stopped")
        : backend.page === "failed" ? qsTr("Failed")
        : machine
    readonly property bool typing: activeFocusItem instanceof TextInput

    function formatSize(bytes) {
        return Qt.locale().formattedDataSize(bytes, bytes >= 1e9 ? 1 : 0, Locale.DataSizeSIFormat)
    }

    // Each tag keeps one theme color everywhere it appears.
    function tagColor(kind) {
        switch (kind) {
        case "changed": return theme.colors.yellow
        case "hardware": return theme.colors.magenta
        case "reinstall": return theme.colors.blue
        case "handmade": return theme.colors.cyan
        case "large": return theme.colors.orange
        case "locked": return theme.colors.red
        default: return theme.colors.muted
        }
    }

    function tagName(kind) {
        switch (kind) {
        case "changed": return qsTr("changed")
        case "hardware": return qsTr("hardware-specific")
        case "reinstall": return qsTr("reinstall")
        case "handmade": return qsTr("made by hand")
        case "large": return qsTr("large")
        case "locked": return qsTr("locked")
        default: return qsTr("note only")
        }
    }

    function quit() {
        if (backend.page === "packing")
            quitQuestion.open()
        else
            Qt.quit()
    }

    Shortcut { sequence: "?"; enabled: !win.typing; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Q"; enabled: !win.typing; onActivated: win.quit() }
    Shortcut {
        sequences: ["P", "Space"]
        enabled: backend.page === "start" && !restore.active && !win.typing
        onActivated: backend.scan()
    }
    Shortcut {
        sequence: "R"
        enabled: backend.page === "start" && !restore.active && !win.typing
        onActivated: restore.canResume ? restore.resume() : restore.open()
    }
    Shortcut {
        sequence: "Escape"
        enabled: !help.opened && !quitQuestion.opened
        // A restore can be left only before anything is written.
        onActivated: restore.active ? ((restore.needsPassword || (restore.step === 0 && !restore.running)) && restore.close())
                                    : backend.backToStart()
    }
    Shortcut {
        sequences: ["Ctrl+Return", "Ctrl+Enter"]
        enabled: backend.page === "choose"
        onActivated: backend.pack()
    }
    Shortcut {
        sequence: "S"
        enabled: backend.page === "choose" && !win.typing
        onActivated: backend.chooseDestination()
    }
    Shortcut {
        sequence: "E"
        enabled: backend.page === "choose" && !win.typing
        onActivated: packModel.encrypted = !packModel.encrypted
    }
    Shortcut {
        sequence: "C"
        enabled: backend.page === "choose" && !win.typing
        onActivated: packModel.changedOnly = !packModel.changedOnly
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Rectangle {
            objectName: "strip"
            Layout.fillWidth: true
            implicitHeight: stripRow.implicitHeight + win.textSize * 1.2
            color: win.chrome
            RowLayout {
                id: stripRow
                anchors.fill: parent
                anchors.leftMargin: win.gap * 1.2
                anchors.rightMargin: win.gap * 1.2
                spacing: win.gap
                Label {
                    objectName: "place"
                    text: win.place
                    color: win.dim
                }
                Label {
                    objectName: "status"
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignRight
                    text: win.status
                    color: win.dim
                    elide: Text.ElideLeft
                }
            }
            Rectangle {
                anchors.bottom: parent.bottom
                width: parent.width
                height: 1
                color: win.rule
            }
        }

        StackLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: restore.active ? 3
                        : backend.page === "choose" ? 1
                        : ["packing", "packed", "stopped", "failed"].indexOf(backend.page) >= 0 ? 2 : 0

            StartPage {}
            ChoosePage {}
            PackingPage {}
            RestorePage {}
        }
    }

    Popup {
        id: help
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: win.gap
        // Material's own overlay lightens a dark window; dim it instead.
        Overlay.modal: Rectangle { color: Qt.rgba(0, 0, 0, 0.5) }
        background: Rectangle {
            color: theme.background
            border.color: win.rule
            radius: theme.radius
        }

        ColumnLayout {
            spacing: 8

            Repeater {
                model: [
                    { keys: "P", action: qsTr("Pack this computer") },
                    { keys: "R", action: qsTr("Restore from a package") },
                    { keys: "↑ ↓", action: qsTr("Move through the list") },
                    { keys: "Space", action: qsTr("Tick or untick the selected line") },
                    { keys: "← →", action: qsTr("Close or open a group") },
                    { keys: "C", action: qsTr("Show everything, or only what changed") },
                    { keys: "S", action: qsTr("Choose where to save the package") },
                    { keys: "E", action: qsTr("Turn encryption on or off") },
                    { keys: "Ctrl+Enter", action: qsTr("Pack") },
                    { keys: "Enter", action: qsTr("Run the restore step, or go on to the next") },
                    { keys: "G  T  U  F", action: qsTr("Go on without a snapshot, take settings back, undo, show the files") },
                    { keys: "S  O  D", action: qsTr("Skip the rest of a step, open the full report, show the details") },
                    { keys: "Esc", action: qsTr("Go back") },
                    { keys: "?", action: qsTr("Show or hide the shortcuts") },
                    { keys: "Q", action: qsTr("Quit") }
                ]
                delegate: RowLayout {
                    required property var modelData
                    spacing: win.gap

                    Label {
                        Layout.preferredWidth: win.textSize * 9
                        text: modelData.keys
                        color: theme.accent
                        font.bold: true
                    }
                    Label { text: modelData.action }
                }
            }
        }
    }

    Dialog {
        id: quitQuestion
        objectName: "quitQuestion"
        anchors.centerIn: Overlay.overlay
        modal: true
        title: qsTr("Stop packing and quit?")
        contentWidth: win.textSize * 30
        Material.roundedScale: theme.radius
        // Material's own overlay lightens a dark window; dim it instead.
        Overlay.modal: Rectangle { color: Qt.rgba(0, 0, 0, 0.5) }
        // Drawn like the shortcuts popup, in the theme's colors.
        background: Rectangle {
            color: theme.background
            border.color: win.rule
            radius: theme.radius
        }

        Label {
            width: win.textSize * 30
            wrapMode: Text.Wrap
            text: qsTr("Pack again to the same folder today to carry on from the last checked part.")
        }

        // Escape keeps packing: the answer that loses nothing.
        footer: DialogButtonBox {
            Button {
                text: qsTr("Keep packing")
                DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
                Material.roundedScale: theme.radius
            }
            Button {
                text: qsTr("Stop and quit")
                DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole
                Material.roundedScale: theme.radius
            }
        }
        onAccepted: {
            backend.stop()
            Qt.quit()
        }
    }
}
