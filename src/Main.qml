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
    readonly property color dim: theme.dim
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
    // Tab has reached a button, so Enter and Space are its own.
    readonly property bool onButton: (activeFocusItem as AbstractButton)?.visualFocus ?? false
    // A screen that goes takes its keyboard focus along, or keys would still land in its fields.
    readonly property bool strayFocus: activeFocusItem !== null && !activeFocusItem.visible
    onStrayFocusChanged: Qt.callLater(() => { if (win.strayFocus) win.contentItem.forceActiveFocus() })
    // Esc closes the Choose page's file preview first, before it goes back.
    property bool previewing: false

    // The page's color with some of the text's in it, for buttons that aren't the main one.
    function tint(share) {
        return Qt.tint(theme.background, Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, share))
    }

    // Scrolls a Flickable just enough to show one of its items whole.
    function scrollTo(item, flick) {
        const top = item.mapToItem(flick.contentItem, 0, 0).y
        if (top < flick.contentY)
            flick.contentY = Math.max(0, top)
        else if (top + item.height > flick.contentY + flick.height)
            flick.contentY = top + item.height - flick.height
    }

    function formatSize(bytes) {
        return Qt.locale().formattedDataSize(bytes, bytes >= 1e9 ? 1 : 0, Locale.DataSizeSIFormat)
    }

    // Each tag keeps one theme color everywhere it appears.
    function tagColor(kind) {
        switch (kind) {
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
        case "hardware": return qsTr("hardware-specific")
        case "reinstall": return qsTr("reinstall")
        case "handmade": return qsTr("made by hand")
        case "large": return qsTr("large")
        default: return qsTr("locked")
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
        enabled: backend.page === "start" && !restore.active && !win.typing && !win.onButton
        onActivated: backend.scan()
    }
    Shortcut {
        sequence: "R"
        enabled: backend.page === "start" && !restore.active && !win.typing
        onActivated: restore.canResume ? restore.resume() : restore.open()
    }
    Shortcut {
        sequence: "Escape"
        enabled: !help.opened && !quitQuestion.opened && !win.previewing
        // A restore can be left only before anything is written.
        onActivated: restore.active ? ((restore.needsPassword || (restore.step === 0 && !restore.running)) && restore.close())
                                    : backend.backToStart()
    }
    Shortcut {
        sequences: ["Ctrl+Return", "Ctrl+Enter"]
        enabled: backend.page === "choose" && !restore.active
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
        // Only what works on the screen it's opened from.
        readonly property var keys: {
            const list = [{ keys: "↑ ↓", action: qsTr("Move through the list") },
                          { keys: "Space", action: qsTr("Tick or untick the selected line") }]
            const groups = { keys: "← →", action: qsTr("Close or open a group") }
            const details = { keys: "D", action: qsTr("Show or hide the details") }
            const back = { keys: "Esc", action: qsTr("Go back") }
            let keys = []
            if (restore.active) {
                const step = restore.step
                if (restore.needsPassword)
                    keys = [{ keys: "Enter", action: qsTr("Open the package") }, back]
                else if (step === 0)
                    keys = [{ keys: "Enter", action: qsTr("Go on to the snapshot") },
                            { keys: "G", action: qsTr("Restore onto a computer in use") },
                            { keys: "F", action: qsTr("Show or hide the rewritten files") }, back]
                else if (step === 1)
                    keys = [{ keys: "Enter", action: qsTr("Take the snapshot, then go on") },
                            { keys: "G", action: qsTr("Go on without a snapshot") }, details]
                else if (step === 7)
                    keys = [{ keys: "Enter", action: qsTr("Log out to finish") },
                            { keys: "U", action: qsTr("Undo the restore") },
                            { keys: "O", action: qsTr("Open the full report") }]
                else
                    keys = [{ keys: "Enter", action: qsTr("Run this step, then go on") }].concat(list)
                        .concat([{ keys: "V", action: qsTr("Say what the selected row is") }])
                        .concat(step <= 3 ? [groups, { keys: "R", action: qsTr("Try what's missing again") }, details] : [])
                        .concat(step === 4 ? [{ keys: "T", action: qsTr("Take these settings back") }] : [])
                        .concat([{ keys: "S", action: qsTr("Skip the rest while it runs") }])
            } else if (backend.page === "choose") {
                keys = list.concat([groups,
                    { keys: "V", action: qsTr("Look inside the selected settings row") },
                    { keys: "S", action: qsTr("Choose where to save the package") },
                    { keys: "E", action: qsTr("Turn encryption on or off") },
                    { keys: "Ctrl+Enter", action: qsTr("Pack") }, back])
            } else if (backend.page === "packed") {
                keys = [{ keys: "O", action: qsTr("Open the package's folder") }, back]
            } else if (backend.page === "stopped" || backend.page === "failed") {
                keys = [back]
            } else if (backend.page !== "packing") {
                keys = [{ keys: "P", action: qsTr("Pack this computer") },
                        { keys: "R", action: qsTr("Restore from a package") }]
            }
            return keys.concat([{ keys: "Tab", action: qsTr("Move to the next button or field") },
                                { keys: "?", action: qsTr("Show or hide the shortcuts") },
                                { keys: "Q", action: qsTr("Quit") }])
        }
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
                model: help.keys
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

    Question {
        id: quitQuestion
        objectName: "quitQuestion"
        title: qsTr("Stop packing and quit?")
        text: qsTr("Pack again to the same folder today to carry on from the last checked part.")
        keep: qsTr("Keep packing")
        act: qsTr("Stop and quit")
        onAccepted: {
            backend.stop()
            Qt.quit()
        }
    }
}
