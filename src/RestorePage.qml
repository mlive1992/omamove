import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// The restore, one step at a time (sketch screens 4 to 6). The rail of eight
// steps on the left is the one bold thing: where the move is, at a glance.
// The right side shows the current step's checklist, then how it went.
Item {
    id: page

    readonly property int step: restore.step
    readonly property var outcome: restore.outcomes.length > step ? restore.outcomes[step] : ({})
    readonly property bool finished: outcome.finished === true
    readonly property bool ok: outcome.ok === true
    readonly property var facts: restore.packageFacts
    // The steps that run Omarchy's commands in the background, with their output under "Show details".
    readonly property bool runsCommands: step === 1 || step === 2 || step === 3
    property int currentRow: 0
    property bool details: false

    readonly property var titles: [qsTr("Open and check"), qsTr("Safety snapshot"), qsTr("Apps"),
        qsTr("Plugins and themes"), qsTr("Settings"), qsTr("Personal files"), qsTr("Secrets"), qsTr("Finish")]
    readonly property var headings: [qsTr("Check the package"), qsTr("Take a safety snapshot"), qsTr("Install your apps"),
        qsTr("Add your plugins and themes"), qsTr("Restore your settings"), qsTr("Copy your personal files"),
        qsTr("Restore your secrets"), qsTr("Your new install is ready")]
    readonly property var explanations: [
        qsTr("Every part is read back and checked before anything is written, along with the Omarchy version and whether this computer is a fresh install."),
        qsTr("A snapshot lets you roll the app installs back from the boot menu. It's taken with Omarchy's own command."),
        qsTr("Missing apps are installed with Omarchy's own commands, in the background. Apps already here are left as they are."),
        qsTr("Plugins run as unsandboxed code inside the Omarchy shell, so only the ones you tick are added: tick those you trust, and review their code before you switch them on. Themes from git are added with Omarchy's own command, and ones made by hand are copied from the package."),
        qsTr("Settings take effect as they're written. If Hyprland or the shell report new errors afterwards, you can take this step back."),
        qsTr("Your files are copied into your home folder and each one is checked. A file that's already here is kept and listed."),
        qsTr("Keys, tokens and passwords, from an encrypted package only."),
        ""]
    readonly property var runLabels: [qsTr("Check again"), qsTr("Take the snapshot"), qsTr("Install"),
        qsTr("Add them"), qsTr("Restore settings"), qsTr("Copy files"), qsTr("Restore secrets"), ""]

    // What Enter does: the button drawn first in the row below.
    function primary() {
        if (restore.needsSudo && !restore.running) {
            if (sudoPassword.text !== "")
                restore.giveSudoPassword(sudoPassword.text)
            return
        }
        if (restore.needsPassword) {
            if (password.text !== "")
                restore.unlock(password.text)
            return
        }
        if (restore.running || restore.undone.running)
            return
        if (step === 7) {
            if (restore.undone.putBack !== undefined)
                restore.close()
            else
                restore.logOut()
        } else if (!finished) {
            restore.run()
        } else if (ok) {
            restore.next()
        } else if (step === 0) {
            restore.close()
        } else {
            restore.run()
        }
    }

    Shortcut {
        sequences: ["Return", "Enter"]
        enabled: restore.active && !undoQuestion.opened
        onActivated: page.primary()
    }
    // The buttons beside the main one, each on its own key.
    Shortcut {
        sequence: "G"
        enabled: restore.active && !win.typing && page.step === 1 && page.finished && !page.ok
        onActivated: restore.skipSnapshot()
    }
    Shortcut {
        sequence: "T"
        enabled: restore.active && !win.typing && page.step === 4 && page.finished && (page.outcome.failed || []).length > 0
        onActivated: restore.revertSettings()
    }
    Shortcut {
        sequence: "U"
        enabled: restore.active && !win.typing && page.step === 7 && restore.undone.putBack === undefined && !restore.undone.running
        onActivated: undoQuestion.open()
    }
    Shortcut {
        sequence: "F"
        enabled: restore.active && !win.typing && rewrite.visible
        onActivated: rewrite.open = !rewrite.open
    }
    Shortcut {
        sequence: "D"
        enabled: restore.active && !win.typing && detailsButton.visible
        onActivated: page.details = !page.details
    }
    Shortcut {
        sequence: "Space"
        enabled: restore.active && !win.typing && rows.count > 0 && !page.finished && !restore.running
        onActivated: {
            const row = restore.checklist[page.currentRow]
            restore.setTicked(row.id, !row.ticked)
        }
    }
    Shortcut {
        sequence: "Down"
        enabled: restore.active && rows.count > 0
        onActivated: page.currentRow = Math.min(rows.count - 1, page.currentRow + 1)
    }
    Shortcut {
        sequence: "Up"
        enabled: restore.active && rows.count > 0
        onActivated: page.currentRow = Math.max(0, page.currentRow - 1)
    }
    onStepChanged: { currentRow = 0; page.details = false }

    // A heading, then lines, each marked: ✓ fine, ✗ failed, ! worth a look, – skipped.
    component Lines: ColumnLayout {
        id: lines
        property string heading
        property var items: []
        property string mark
        property color markColor: win.dim
        property int limit: 8
        property bool shown: true

        Layout.fillWidth: true
        visible: shown && items.length > 0
        spacing: 4

        Label {
            Layout.fillWidth: true
            visible: lines.heading !== ""
            text: lines.heading
            wrapMode: Text.Wrap
            font.weight: Font.DemiBold
        }
        Repeater {
            model: lines.items.slice(0, lines.limit)
            delegate: RowLayout {
                required property string modelData
                Layout.fillWidth: true
                spacing: win.textSize * 0.6
                Label {
                    Layout.alignment: Qt.AlignTop
                    visible: lines.mark !== ""
                    text: lines.mark
                    color: lines.markColor
                    font.bold: true
                }
                Label {
                    Layout.fillWidth: true
                    text: modelData
                    wrapMode: Text.Wrap
                }
            }
        }
        Label {
            visible: lines.items.length > lines.limit
            text: qsTr("and %Ln more", "", lines.items.length - lines.limit)
            color: win.dim
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        // The rail: the package, then the eight steps.
        ColumnLayout {
            objectName: "rail"
            Layout.preferredWidth: win.textSize * 19
            Layout.fillHeight: true
            Layout.margins: win.gap * 1.5
            spacing: win.textSize * 0.9

            Label {
                Layout.fillWidth: true
                text: page.facts.hostname || restore.packageName
                font.pixelSize: win.headingSize
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }
            Label {
                Layout.fillWidth: true
                Layout.bottomMargin: win.gap * 0.5
                visible: page.facts.created !== undefined && !isNaN(page.facts.created)
                text: page.facts.created ? page.facts.created.toLocaleDateString(Qt.locale(), Locale.ShortFormat) : ""
                color: win.dim
            }

            Repeater {
                model: page.titles
                delegate: RowLayout {
                    id: railStep
                    required property string modelData
                    required property int index
                    readonly property var o: restore.outcomes[index] || ({})
                    readonly property bool current: index === page.step
                    readonly property bool past: index < page.step
                    Layout.fillWidth: true
                    Accessible.role: Accessible.ListItem
                    Accessible.name: past ? qsTr("Step %1, %2: done").arg(index + 1).arg(modelData)
                                   : current ? qsTr("Step %1, %2: current").arg(index + 1).arg(modelData)
                                   : qsTr("Step %1, %2").arg(index + 1).arg(modelData)
                    spacing: win.textSize * 0.8

                    Rectangle {
                        implicitWidth: win.textSize * 2.2
                        implicitHeight: win.textSize * 2.2
                        radius: Math.min(4, theme.radius)
                        color: railStep.past ? theme.accent : "transparent"
                        border.color: railStep.current ? theme.accent : railStep.past ? theme.accent : win.rule
                        border.width: railStep.current ? 2 : 1
                        Label {
                            anchors.centerIn: parent
                            text: railStep.past ? "✓"
                                : railStep.current && railStep.o.finished && !railStep.o.ok ? "✗"
                                : (railStep.index + 1).toLocaleString(Qt.locale(), 'f', 0)
                            color: railStep.past ? theme.accentForeground
                                 : railStep.current && railStep.o.finished && !railStep.o.ok ? theme.colors.red
                                 : railStep.current ? theme.accent : win.dim
                            font.bold: railStep.past || railStep.current
                        }
                    }
                    Label {
                        Layout.fillWidth: true
                        text: railStep.modelData
                        color: railStep.current ? theme.foreground : win.dim
                        font.weight: railStep.current ? Font.DemiBold : Font.Normal
                        elide: Text.ElideRight
                    }
                }
            }
            Item { Layout.fillHeight: true }
        }

        Rectangle {
            Layout.fillHeight: true
            implicitWidth: 1
            color: win.rule
        }

        // The step, or before it the password of an encrypted package (sketch screen 4b).
        StackLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: restore.needsPassword ? 1 : 0

        ScrollView {
            id: scroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth

            ColumnLayout {
                x: win.gap * 2
                y: win.gap * 1.5
                width: Math.min(scroll.availableWidth - win.gap * 4, win.textSize * 60)
                spacing: win.gap * 0.7

                Label {
                    visible: page.step < 7
                    text: qsTr("Step %1 of %2").arg((page.step + 1).toLocaleString(Qt.locale(), 'f', 0)).arg((8).toLocaleString(Qt.locale(), 'f', 0))
                    color: win.dim
                }
                Label {
                    objectName: "stepHeading"
                    Layout.fillWidth: true
                    text: page.headings[page.step]
                    font.pixelSize: win.titleSize
                    font.weight: Font.DemiBold
                    wrapMode: Text.Wrap
                }
                Label {
                    Layout.fillWidth: true
                    visible: text !== ""
                    text: page.explanations[page.step]
                    color: win.dim
                    wrapMode: Text.Wrap
                }

                // The step's checklist: what it will bring, ticked or not, until it runs.
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.topMargin: win.gap * 0.3
                    visible: rows.count > 0 && page.step < 7
                    spacing: 2

                    Repeater {
                        id: rows
                        objectName: "checklist"
                        model: restore.checklist
                        delegate: Rectangle {
                            id: row
                            required property var modelData
                            required property int index
                            readonly property bool editable: !page.finished && !restore.running
                            Layout.fillWidth: true
                            implicitHeight: line.implicitHeight + win.textSize * 0.8
                            Accessible.role: Accessible.CheckBox
                            Accessible.name: row.modelData.label
                            Accessible.description: row.modelData.detail
                            Accessible.checkable: editable
                            Accessible.checked: row.modelData.ticked
                            Accessible.onToggleAction: restore.setTicked(row.modelData.id, !row.modelData.ticked)
                            radius: Math.min(4, theme.radius)
                            color: index === page.currentRow && editable ? theme.colors.selection : "transparent"

                            RowLayout {
                                id: line
                                anchors.fill: parent
                                anchors.leftMargin: win.textSize * 0.6
                                anchors.rightMargin: win.textSize * 0.6
                                spacing: win.textSize * 0.8
                                TickBox {
                                    check: row.modelData.ticked ? 2 : 0
                                    opacity: row.editable ? 1 : 0.6
                                }
                                Label {
                                    Layout.maximumWidth: line.width * 0.6
                                    text: row.modelData.label
                                    wrapMode: Text.Wrap
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: row.modelData.detail
                                    color: win.dim
                                    wrapMode: Text.Wrap
                                }
                                TagPill {
                                    visible: row.modelData.hardware
                                    kind: "hardware"
                                }
                            }
                            MouseArea {
                                anchors.fill: parent
                                enabled: row.editable
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    page.currentRow = row.index
                                    restore.setTicked(row.modelData.id, !row.modelData.ticked)
                                }
                            }
                        }
                    }
                }

                // The password for Omarchy's commands, asked once, before the first step that needs it.
                ColumnLayout {
                    objectName: "sudoPanel"
                    Layout.fillWidth: true
                    Layout.maximumWidth: win.textSize * 44
                    Layout.topMargin: win.gap * 0.3
                    visible: restore.needsSudo && !restore.running
                    spacing: win.gap * 0.4

                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Your password")
                        font.weight: Font.DemiBold
                    }
                    PasswordInput {
                        id: sudoPassword
                        objectName: "sudoPassword"
                        placeholderText: qsTr("The password you use for sudo")
                        enabled: !restore.sudoChecking
                        // Hidden once the password is held: what was typed goes, and so does the focus.
                        onVisibleChanged: {
                            const hadFocus = activeFocus
                            text = ""
                            if (visible)
                                forceActiveFocus()
                            else if (hadFocus)
                                page.forceActiveFocus()
                        }
                    }
                    Label {
                        objectName: "sudoError"
                        Layout.fillWidth: true
                        visible: restore.sudoError !== ""
                        text: restore.sudoError
                        color: theme.colors.red
                        wrapMode: Text.Wrap
                    }
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Omarchy's commands ask for it with sudo. Omamove asks once, keeps it in memory only, hands it to them when they ask, and forgets it once the apps are installed.")
                        color: win.dim
                        wrapMode: Text.Wrap
                    }
                }

                // Running: Omarchy's commands in the background, or here with a bar.
                RowLayout {
                    Layout.fillWidth: true
                    visible: restore.running
                    spacing: win.gap * 0.6
                    BusyIndicator {
                        implicitWidth: win.textSize * 2.4
                        implicitHeight: win.textSize * 2.4
                        running: restore.running
                    }
                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        text: page.runsCommands ? qsTr("Running Omarchy's commands. This can take a while for many apps.")
                            : restore.total > 0 ? qsTr("%1 of %2").arg(win.formatSize(restore.done)).arg(win.formatSize(restore.total))
                            : qsTr("Working…")
                    }
                }
                Rectangle {
                    Layout.fillWidth: true
                    visible: restore.running && !page.runsCommands && restore.total > 0
                    implicitHeight: Math.round(win.textSize * 0.5)
                    radius: Math.min(2, theme.radius)
                    color: win.rule
                    Rectangle {
                        width: parent.width * Math.min(1, restore.done / Math.max(1, restore.total))
                        height: parent.height
                        radius: parent.radius
                        color: theme.accent
                    }
                }

                // What Omarchy's commands print, hidden until asked for.
                Button {
                    id: detailsButton
                    objectName: "detailsButton"
                    visible: page.runsCommands && restore.log !== ""
                    flat: true
                    text: page.details ? qsTr("Hide details (D)") : qsTr("Show details (D)")
                    Material.roundedScale: theme.radius
                    onClicked: page.details = !page.details
                }
                ScrollView {
                    id: logView
                    Layout.fillWidth: true
                    Layout.preferredHeight: win.textSize * 22
                    visible: detailsButton.visible && page.details
                    clip: true
                    background: Rectangle {
                        color: "transparent"
                        border.color: win.rule
                        radius: Math.min(4, theme.radius)
                    }
                    TextArea {
                        objectName: "log"
                        readOnly: true
                        selectByMouse: true
                        wrapMode: TextEdit.WrapAnywhere
                        text: restore.log
                        color: win.dim
                        background: null
                        // Follows the newest output, like a terminal.
                        onTextChanged: cursorPosition = length
                    }
                }

                // How the step went.
                Label {
                    objectName: "stepError"
                    Layout.fillWidth: true
                    visible: page.finished && !page.ok && page.step < 7
                    text: page.outcome.error || ""
                    color: theme.colors.red
                    wrapMode: Text.Wrap
                }
                Lines {
                    shown: page.step === 0 && page.finished && page.ok
                    items: [qsTr("Every part was read back and matches its checksum."),
                            page.facts.encrypted ? qsTr("Encrypted.") : qsTr("Not encrypted, so there are no secrets to restore.")]
                    mark: "✓"
                    markColor: theme.colors.green
                }
                Lines {
                    shown: page.finished && page.step < 7
                    items: page.outcome.notes || []
                    mark: "!"
                    markColor: theme.colors.yellow
                }
                Lines {
                    shown: page.finished && page.step < 7
                    heading: page.step === 0 ? qsTr("What shows this computer is in use:")
                           : page.step === 4 ? qsTr("New errors:")
                           : qsTr("Skipped:")
                    items: page.outcome.failed || []
                    mark: "✗"
                    markColor: theme.colors.red
                }
                Lines {
                    shown: page.finished && page.step < 7
                    heading: qsTr("Already here, so kept as they are:")
                    items: page.outcome.skipped || []
                    markColor: win.dim
                }

                // The move to another home, step 1 only.
                SidePanel {
                    id: rewrite
                    objectName: "rewritePreview"
                    visible: page.step === 0 && page.ok && restore.preview.from !== undefined
                    heading: qsTr("Paths will be rewritten")
                    property bool open: false

                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        text: qsTr("%1 becomes your home folder inside %Ln files.", "", (restore.preview.rewritten || []).length)
                                .arg(restore.preview.from || "")
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: (restore.preview.renamed || []).length > 0
                        wrapMode: Text.Wrap
                        text: qsTr("%Ln folders named after it are renamed.", "", (restore.preview.renamed || []).length)
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: (restore.preview.notRewritten || []).length > 0
                        wrapMode: Text.Wrap
                        color: theme.colors.yellow
                        text: qsTr("%Ln binary files mention it and are copied unchanged.", "", (restore.preview.notRewritten || []).length)
                    }
                    Button {
                        flat: true
                        text: rewrite.open ? qsTr("Hide the files (F)") : qsTr("Show the files (F)")
                        Material.roundedScale: theme.radius
                        onClicked: rewrite.open = !rewrite.open
                    }
                    Lines {
                        shown: rewrite.open
                        items: (restore.preview.rewritten || []).concat(restore.preview.renamed || [])
                        limit: 200
                    }
                }

                // Finish: a line per step, then what needs the user, then Undo.
                ColumnLayout {
                    Layout.fillWidth: true
                    visible: page.step === 7
                    spacing: win.textSize * 0.5

                    Repeater {
                        model: [1, 2, 3, 4, 5, 6]
                        delegate: RowLayout {
                            id: summary
                            required property int modelData
                            readonly property var o: restore.outcomes[modelData] || ({})
                            // Secrets with no encryption had nothing to do: skipped, not a warning.
                            readonly property bool skipped: modelData === 6 && !page.facts.encrypted
                            readonly property bool trouble: !skipped && ((o.failed || []).length > 0 || (o.notes || []).length > 0)
                            Layout.fillWidth: true
                            spacing: win.textSize * 0.8
                            Label {
                                text: summary.skipped ? "–" : summary.trouble ? "!" : "✓"
                                color: summary.skipped ? win.dim : summary.trouble ? theme.colors.yellow : theme.colors.green
                                font.bold: true
                            }
                            Label {
                                Layout.preferredWidth: win.textSize * 16
                                text: page.titles[summary.modelData]
                                font.weight: Font.DemiBold
                            }
                            Label {
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                                color: win.dim
                                text: (summary.o.failed || []).length > 0 ? qsTr("%Ln things couldn't be done", "", summary.o.failed.length)
                                    : (summary.o.notes || []).length > 0 ? summary.o.notes[summary.o.notes.length - 1]
                                    : summary.o.written > 0 && (summary.o.skipped || []).length > 0
                                    ? qsTr("%1 files written; %2 already here were kept")
                                          .arg(summary.o.written.toLocaleString(Qt.locale(), 'f', 0))
                                          .arg(summary.o.skipped.length.toLocaleString(Qt.locale(), 'f', 0))
                                    : summary.o.written > 0 ? qsTr("%Ln files written", "", summary.o.written)
                                    : qsTr("Done")
                            }
                        }
                    }

                    Lines {
                        Layout.topMargin: win.gap * 0.5
                        heading: qsTr("Needs you")
                        items: {
                            let all = []
                            for (let i = 1; i < 7; ++i)
                                all = all.concat((restore.outcomes[i] || {}).failed || [])
                            return all
                        }
                        mark: "✗"
                        markColor: theme.colors.red
                    }

                    SidePanel {
                        Layout.topMargin: win.gap * 0.5
                        heading: qsTr("Undo")
                        Label {
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            text: restore.undone.running ? qsTr("Taking the restore back…")
                                : restore.undone.putBack !== undefined
                                  ? qsTr("Undone: %1 files put back and %2 removed.").arg(restore.undone.putBack).arg(restore.undone.removed)
                                  : qsTr("Undo removes what the restore added to your home folder and puts back the default files it replaced. App installs are undone with the snapshot, from the boot menu.")
                        }
                        Lines {
                            heading: qsTr("Changed since the restore, so left as they are:")
                            items: restore.undone.kept || []
                        }
                        Button {
                            objectName: "undoButton"
                            visible: restore.undone.putBack === undefined
                            enabled: !restore.undone.running
                            text: qsTr("Undo restore (U)")
                            Material.roundedScale: theme.radius
                            onClicked: undoQuestion.open()
                        }
                    }
                }

                // The step's buttons; the first is what Enter does.
                RowLayout {
                    Layout.topMargin: win.gap * 0.5
                    visible: !restore.running
                    spacing: win.gap * 0.5

                    Button {
                        id: primaryButton
                        objectName: "primaryButton"
                        highlighted: true
                        visible: !restore.undone.running
                        enabled: !(restore.needsSudo && (sudoPassword.text === "" || restore.sudoChecking))
                        text: page.step === 7 ? (restore.undone.putBack !== undefined ? qsTr("Done") : qsTr("Log out to finish"))
                            : restore.sudoChecking ? qsTr("Checking…")
                            : !page.finished ? page.runLabels[page.step]
                            : page.ok ? qsTr("Next: %1").arg(page.titles[page.step + 1])
                            : page.step === 0 ? qsTr("Close this package")
                            : qsTr("Try again")
                        Material.roundedScale: theme.radius
                        onClicked: page.primary()
                        // Material picks its own caption color on a highlighted button; this one reads on any accent.
                        contentItem: Label {
                            text: primaryButton.text
                            font: primaryButton.font
                            color: primaryButton.enabled ? theme.accentForeground : win.dim
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                    Button {
                        visible: page.step === 1 && page.finished && !page.ok
                        text: qsTr("Go on without a snapshot (G)")
                        Material.roundedScale: theme.radius
                        onClicked: restore.skipSnapshot()
                    }
                    Button {
                        objectName: "revertButton"
                        visible: page.step === 4 && page.finished && (page.outcome.failed || []).length > 0
                        text: qsTr("Take these settings back (T)")
                        Material.roundedScale: theme.radius
                        onClicked: restore.revertSettings()
                    }
                    Button {
                        visible: page.step === 0 && page.ok
                        flat: true
                        text: qsTr("Close this package")
                        Material.roundedScale: theme.radius
                        onClicked: restore.close()
                    }
                }
                Label {
                    Layout.fillWidth: true
                    visible: page.step > 0 && page.step < 7
                    wrapMode: Text.Wrap
                    color: win.dim
                    text: qsTr("If the app closes or the computer restarts, the restore carries on at this step.")
                }
                Item { implicitHeight: win.gap }
            }
        }

        ColumnLayout {
            objectName: "passwordPanel"
            spacing: win.gap * 0.7

            ColumnLayout {
                Layout.leftMargin: win.gap * 2
                Layout.topMargin: win.gap * 1.5
                Layout.maximumWidth: win.textSize * 44
                spacing: win.gap * 0.7

                Label {
                    Layout.fillWidth: true
                    text: qsTr("This package is encrypted")
                    font.pixelSize: win.titleSize
                    font.weight: Font.DemiBold
                    wrapMode: Text.Wrap
                }
                Label {
                    Layout.fillWidth: true
                    text: qsTr("Type the password it was packed with. Nothing in it can be read until then.")
                    color: win.dim
                    wrapMode: Text.Wrap
                }
                PasswordInput {
                    id: password
                    objectName: "restorePassword"
                    placeholderText: qsTr("Password")
                    enabled: !restore.unlocking
                    focus: restore.needsPassword
                    onVisibleChanged: if (visible) { text = ""; forceActiveFocus() }
                }
                Label {
                    objectName: "passwordError"
                    Layout.fillWidth: true
                    visible: restore.passwordError !== ""
                    text: restore.passwordError
                    color: theme.colors.red
                    wrapMode: Text.Wrap
                }
                Label {
                    Layout.fillWidth: true
                    text: qsTr("The password is kept in memory only while the app runs. If the restore carries on after a restart, it asks again.")
                    color: win.dim
                    wrapMode: Text.Wrap
                }
                RowLayout {
                    spacing: win.gap * 0.5
                    Button {
                        id: openButton
                        highlighted: true
                        enabled: password.text !== "" && !restore.unlocking
                        text: restore.unlocking ? qsTr("Opening…") : qsTr("Open")
                        Material.roundedScale: theme.radius
                        onClicked: page.primary()
                        contentItem: Label {
                            text: openButton.text
                            font: openButton.font
                            color: openButton.enabled ? theme.accentForeground : win.dim
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                    Button {
                        flat: true
                        enabled: !restore.unlocking
                        text: qsTr("Close this package")
                        Material.roundedScale: theme.radius
                        onClicked: restore.close()
                    }
                }
            }
            Item { Layout.fillHeight: true }
        }
        }
    }

    Dialog {
        id: undoQuestion
        objectName: "undoQuestion"
        anchors.centerIn: Overlay.overlay
        modal: true
        title: qsTr("Undo the restore?")
        contentWidth: win.textSize * 32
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
            width: win.textSize * 32
            wrapMode: Text.Wrap
            text: qsTr("Everything the restore added to your home folder is removed, and the default files it replaced are put back. Files you've changed since are left as they are.")
        }

        // Escape keeps everything: the answer that loses nothing.
        footer: DialogButtonBox {
            Button {
                text: qsTr("Keep everything")
                DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
                Material.roundedScale: theme.radius
            }
            Button {
                text: qsTr("Undo restore")
                DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole
                Material.roundedScale: theme.radius
            }
        }
        onAccepted: restore.undo()
    }
}
