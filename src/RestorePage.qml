import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// The restore, one step at a time (sketch screens 4 to 6): the eight steps down
// the side, the current one filled; the step itself on the right; its buttons
// in the bar along the bottom.
Item {
    id: page
    objectName: "restorePage"

    // While a package waits for its password, the steps still hold the one before it: nothing of that shows.
    readonly property int step: restore.needsPassword ? 0 : restore.step
    readonly property var outcome: !restore.needsPassword && restore.outcomes.length > step ? restore.outcomes[step] : ({})
    readonly property bool finished: outcome.finished === true
    readonly property bool ok: outcome.ok === true
    readonly property var facts: restore.packageFacts
    // The steps that run Omarchy's commands in the background, with their output under "Show details".
    readonly property bool runsCommands: step === 1 || step === 2 || step === 3
    readonly property bool canSkip: restore.running && step > 0 && step < 7
    // A step that lists what to restore, with nothing of it ticked, goes straight on.
    readonly property bool noneTicked: step >= 2 && step <= 6 && !finished && restore.checklist.length > 0
                                       && !restore.checklist.some(r => r.ticked)
    property int currentRow: 0
    // Command-line tools rows the user opened, by id; their tools show below them.
    property var opened: ({})
    readonly property var shownRows: restore.needsPassword ? [] : restore.checklist.filter(r => !r.parent || page.opened[r.parent])
    // Rows that open to show others: a source's tools, and what's on this computer already.
    readonly property bool hasTools: restore.checklist.some(r => r.group === true)
    // The list scrolls to keep the keyboard's row in view. Only for the keys: a click picks a
    // row already in view, and its tick rebuilds the rows, which until they're laid out each
    // read as at the top, so the list would jump there.
    onCurrentRowChanged: {
        if (page.tipByKey)
            page.showTip(page.currentRow, true)
    }
    function showCurrentRow() {
        const row = rows.itemAt(page.currentRow)
        const flick = scroll.contentItem as Flickable
        if (row && flick)
            win.scrollTo(row, flick)
    }
    // What a row is, for a name that doesn't say: after resting the pointer on the row, or
    // with V on the selected row, which it then follows until Esc or V closes it.
    property int tipRow: -1
    property bool tipByKey: false
    readonly property string tipText: tipRow >= 0 && tipRow < shownRows.length ? (shownRows[tipRow].about || "") : ""
    function showTip(row, byKey) {
        page.tipRow = row
        page.tipByKey = byKey && row >= 0
    }
    onTipTextChanged: win.previewing = page.tipText !== ""
    Timer {
        id: tipTimer
        property int row: -1
        interval: 600
        onTriggered: if (!page.tipByKey) page.showTip(row, false)
    }
    Shortcut {
        sequence: "V"
        enabled: restore.active && !win.typing && rows.count > 0
        onActivated: page.showTip(page.tipByKey ? -1 : page.currentRow, true)
    }
    Shortcut {
        sequence: "Escape"
        enabled: page.tipText !== ""
        onActivated: page.showTip(-1, false)
    }
    function setOpened(id, on) {
        const next = Object.assign({}, page.opened)
        next[id] = on
        page.opened = next
    }
    property bool details: false

    readonly property var titles: [qsTr("Open & check"), qsTr("Safety snapshot"), qsTr("Apps"),
        qsTr("Plugins & themes"), qsTr("Settings"), qsTr("Personal files"), qsTr("Secrets"), qsTr("Finish")]
    readonly property var headings: [qsTr("Check the package"), qsTr("Take a safety snapshot"), qsTr("Install your apps"),
        qsTr("Add your plugins and themes"), qsTr("Restore your settings"), qsTr("Copy your personal files"),
        qsTr("Restore your secrets"), qsTr("Your new install is ready")]
    readonly property var explanations: [
        "",
        qsTr("A snapshot lets you roll the app installs back from the boot menu. It's taken with Omarchy's own command."),
        qsTr("Missing apps are installed with Omarchy's own commands, in the background. Apps already here are left as they are."),
        qsTr("Plugins run as unsandboxed code inside the Omarchy shell, so only the ones you tick are added, and switched on where they were on your old bar: tick only those you trust. Themes from git are added with Omarchy's own command, and ones made by hand are copied from the package."),
        qsTr("Settings take effect as they're written: Hyprland reloads them, and switching on the theme runs your Omarchy hooks, so restore settings only from a package you trust. If Hyprland or the shell report new errors afterwards, you can take this step back."),
        qsTr("Your files are copied into your home folder and each one is checked. A file that's already here is kept and listed."),
        qsTr("Keys, tokens and passwords, from an encrypted package only."),
        ""]
    readonly property var runLabels: [qsTr("Check again"), qsTr("Take the snapshot"), qsTr("Install"),
        qsTr("Add them"), qsTr("Restore settings"), qsTr("Copy files"), qsTr("Restore secrets"), ""]

    // What Enter does: the main button in the bar.
    function primary() {
        if (restore.needsPassword) {
            if (password.text !== "")
                restore.unlock(password.text)
            return
        }
        if (restore.needsSudo && !restore.running) {
            if (sudoPassword.text !== "")
                restore.giveSudoPassword(sudoPassword.text)
            return
        }
        if (restore.running || restore.undone.running)
            return
        if (step === 7) {
            if (restore.undone.putBack !== undefined)
                restore.close()
            else
                logOutQuestion.open()
        } else if (noneTicked) {
            restore.passOver()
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
        enabled: restore.active && !undoQuestion.opened && !logOutQuestion.opened && !win.onButton
        onActivated: page.primary()
    }
    // The buttons beside the main one, each on its own key.
    Shortcut {
        sequence: "G"
        enabled: restore.active && !win.typing && page.step <= 1 && page.finished && !page.ok
                 && (page.step === 1 || page.outcome.inUse === true)
        onActivated: page.step === 0 ? restore.restoreAnyway() : restore.skipSnapshot()
    }
    Shortcut {
        sequence: "R"
        enabled: restore.active && !win.typing && retryButton.visible
        onActivated: restore.retryMissing()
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
        sequence: "S"
        enabled: restore.active && !win.typing && page.canSkip
        onActivated: restore.skipRest()
    }
    Shortcut {
        sequence: "O"
        enabled: restore.active && !win.typing && page.step === 7
        onActivated: restore.openReport()
    }
    Shortcut {
        sequence: "F"
        enabled: restore.active && !win.typing && (rewrite.visible || willChange.visible)
        onActivated: {
            if (rewrite.visible)
                rewrite.open = !rewrite.open
            else
                willChange.open = !willChange.open
        }
    }
    Shortcut {
        sequence: "D"
        enabled: restore.active && !win.typing && detailsButton.visible
        onActivated: page.details = !page.details
    }
    Shortcut {
        sequence: "Space"
        enabled: restore.active && !win.typing && !win.onButton && rows.count > 0 && !page.finished && !restore.running
        onActivated: {
            const row = page.shownRows[page.currentRow]
            restore.setTicked(row.id, !row.ticked)
        }
    }
    // Right opens a tools row, Left closes it, from the row or one of its tools.
    Shortcut {
        sequence: "Right"
        enabled: restore.active && !win.typing && rows.count > 0
        onActivated: {
            const row = page.shownRows[page.currentRow]
            if (row && row.group)
                page.setOpened(row.id, true)
        }
    }
    Shortcut {
        sequence: "Left"
        enabled: restore.active && !win.typing && rows.count > 0
        onActivated: {
            const row = page.shownRows[page.currentRow]
            const tools = row && (row.parent || (row.group ? row.id : ""))
            if (!tools)
                return
            page.currentRow = page.shownRows.findIndex(r => r.id === tools)
            page.setOpened(tools, false)
            Qt.callLater(page.showCurrentRow)
        }
    }
    Shortcut {
        sequence: "Down"
        enabled: restore.active && rows.count > 0
        onActivated: {
            page.currentRow = Math.min(rows.count - 1, page.currentRow + 1)
            Qt.callLater(page.showCurrentRow)
        }
    }
    Shortcut {
        sequence: "Up"
        enabled: restore.active && rows.count > 0
        onActivated: {
            page.currentRow = Math.max(0, page.currentRow - 1)
            Qt.callLater(page.showCurrentRow)
        }
    }
    onStepChanged: { currentRow = 0; page.details = false; page.opened = {} }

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

    // A row of a table: a name, then what it says, with a rule above.
    component Fact: ColumnLayout {
        id: fact
        property string name
        property string value
        property string mark
        property color tone: theme.foreground
        property color nameTone: theme.foreground
        Layout.fillWidth: true
        spacing: 0

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 1
            color: win.rule
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: win.textSize * 0.5
            Layout.bottomMargin: win.textSize * 0.5
            Layout.leftMargin: win.textSize * 0.6
            spacing: win.textSize * 0.6
            Label {
                visible: fact.mark !== ""
                Layout.preferredWidth: win.textSize
                Layout.alignment: Qt.AlignTop
                text: fact.mark
                color: fact.nameTone
                font.bold: true
            }
            Label {
                Layout.preferredWidth: win.textSize * (fact.mark !== "" ? 15 : 9)
                Layout.alignment: Qt.AlignTop
                text: fact.name
                color: fact.nameTone
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }
            Label {
                Layout.fillWidth: true
                text: fact.value
                color: fact.tone
                wrapMode: Text.Wrap
            }
        }
    }

    // A box with a heading, for Paths and Undo.
    component Box: Rectangle {
        id: box
        default property alias content: boxColumn.data
        property string heading
        Layout.fillWidth: true
        implicitHeight: boxColumn.implicitHeight + win.textSize * 1.6
        color: win.chrome
        border.color: win.rule
        radius: Math.min(4, theme.radius)
        ColumnLayout {
            id: boxColumn
            x: win.textSize * 0.9
            y: win.textSize * 0.8
            width: parent.width - win.textSize * 1.8
            spacing: win.textSize * 0.5
            Label {
                text: box.heading
                font.weight: Font.DemiBold
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            // The eight steps: done ones ticked, the current one filled.
            Rectangle {
                objectName: "rail"
                Layout.preferredWidth: win.textSize * 19
                Layout.fillHeight: true
                color: win.chrome

                Column {
                    anchors.fill: parent
                    anchors.topMargin: win.gap * 0.8

                    Repeater {
                        model: page.titles
                        delegate: Rectangle {
                            id: railStep
                            required property string modelData
                            required property int index
                            readonly property var o: restore.outcomes[index] || ({})
                            readonly property bool current: index === page.step && !restore.needsPassword
                                                            || index === 0 && restore.needsPassword
                            readonly property bool past: index < page.step && !restore.needsPassword
                            // Done, but with something for the user: no snapshot, or things that couldn't be done.
                            readonly property bool warn: past && (!!o.error || (o.failed || []).length > 0)
                            // Secrets with no encryption have nothing to do.
                            readonly property bool locked: index === 6 && !page.facts.encrypted && !restore.needsPassword
                            width: parent.width
                            height: Math.round(win.textSize * 2.6)
                            color: current ? theme.accent : "transparent"
                            Accessible.role: Accessible.ListItem
                            Accessible.name: past ? qsTr("Step %1, %2: done").arg(index + 1).arg(modelData)
                                           : current ? qsTr("Step %1, %2: current").arg(index + 1).arg(modelData)
                                           : qsTr("Step %1, %2").arg(index + 1).arg(modelData)

                            Label {
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.leftMargin: win.gap * 0.8
                                anchors.rightMargin: win.textSize * 0.6
                                anchors.verticalCenter: parent.verticalCenter
                                elide: Text.ElideRight
                                text: (railStep.warn ? "! " : railStep.past ? "✓ " : railStep.current ? "▸ " : railStep.locked ? " " : "· ")
                                      + (railStep.index + 1).toLocaleString(Qt.locale(), 'f', 0) + " " + railStep.modelData
                                color: railStep.current ? theme.accentForeground
                                     : railStep.warn ? theme.colors.yellow
                                     : railStep.past ? theme.colors.green
                                     : win.dim
                                font.weight: railStep.current ? Font.DemiBold : Font.Normal
                            }
                        }
                    }
                }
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
                objectName: "restoreScroll"
                Layout.fillWidth: true
                Layout.fillHeight: true
                contentWidth: availableWidth

                ColumnLayout {
                    // A readable column, centred beside the steps when the window is wider than it.
                    width: Math.min(scroll.availableWidth - win.gap * 2.4, win.textSize * 64)
                    x: Math.round((scroll.availableWidth - width) / 2)
                    // Short steps (check, snapshot, finish) sit in the middle while they fit; steps
                    // with a list stay at the top, so their heading doesn't move from step to step.
                    readonly property bool centered: page.step === 0 || page.step === 1 || page.step === 7
                    y: centered ? Math.max(win.gap * 1.2, Math.round((scroll.availableHeight - height) / 2)) : win.gap * 1.2
                    spacing: win.gap * 0.7

                    Label {
                        objectName: "stepHeading"
                        Layout.fillWidth: true
                        text: page.step === 0 && page.finished && page.ok && page.facts.hostname
                              ? qsTr("%1 · %2").arg(page.facts.hostname)
                                    .arg(page.facts.created ? page.facts.created.toLocaleDateString(Qt.locale(), "d MMM yyyy") : restore.packageName)
                              : page.headings[page.step]
                        font.pixelSize: win.titleSize
                        font.weight: Font.DemiBold
                        wrapMode: Text.Wrap
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: text !== ""
                        text: page.step === 0 && !(page.finished && page.ok)
                              ? qsTr("Every part is read back and checked before anything is written, along with the Omarchy version and whether this computer is a fresh install.")
                              : page.explanations[page.step]
                        color: win.dim
                        wrapMode: Text.Wrap
                    }

                    // Step 1, checked: what the package is, and what that means here.
                    ColumnLayout {
                        objectName: "checkFacts"
                        Layout.fillWidth: true
                        visible: page.step === 0 && page.finished && page.ok
                        spacing: 0
                        readonly property bool sameUser: !page.facts.user || page.facts.user === backend.userName

                        Fact {
                            name: qsTr("Integrity")
                            value: "✓ " + qsTr("%Ln parts, all files match their checksums", "", page.facts.parts || 0)
                            tone: theme.colors.green
                        }
                        Fact {
                            visible: !!page.facts.omarchyVersion
                            name: qsTr("Omarchy")
                            value: backend.omarchyVersion
                                   ? "✓ " + qsTr("Made on %1, restoring on %2").arg(page.facts.omarchyVersion).arg(backend.omarchyVersion)
                                   : qsTr("Made on %1").arg(page.facts.omarchyVersion)
                            tone: theme.colors.green
                        }
                        Fact {
                            name: qsTr("Encryption")
                            value: page.facts.encrypted ? "✓ " + qsTr("Encrypted") : qsTr("Not encrypted — the Secrets step is skipped")
                            tone: page.facts.encrypted ? theme.colors.green : win.dim
                        }
                        Fact {
                            visible: !!page.facts.user
                            name: qsTr("Username")
                            value: parent.sameUser ? qsTr("Same: %1").arg(backend.userName)
                                                   : qsTr("Different: %1 → %2").arg(page.facts.user).arg(backend.userName)
                            tone: parent.sameUser ? win.dim : theme.colors.yellow
                        }
                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: 1
                            color: win.rule
                        }
                    }

                    // The move to another home, step 1 only.
                    Box {
                        id: rewrite
                        objectName: "rewritePreview"
                        visible: page.step === 0 && page.ok && restore.preview.from !== undefined
                        heading: qsTr("Paths will be rewritten")
                        property bool open: false

                        Label {
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            color: win.dim
                            text: qsTr("%1 becomes your home folder inside %Ln files.", "", (restore.preview.rewritten || []).length)
                                    .arg(restore.preview.from || "")
                                  + ((restore.preview.renamed || []).length > 0
                                     ? " " + qsTr("%Ln folders named after it are renamed.", "", (restore.preview.renamed || []).length) : "")
                        }
                        Label {
                            Layout.fillWidth: true
                            visible: (restore.preview.notRewritten || []).length > 0
                            wrapMode: Text.Wrap
                            color: theme.colors.yellow
                            text: qsTr("%Ln binary files mention it and are copied unchanged.", "", (restore.preview.notRewritten || []).length)
                        }
                        ActionButton {
                            flat: true
                            text: rewrite.open ? qsTr("Hide the files (F)") : qsTr("Show the files (F)")
                            onClicked: rewrite.open = !rewrite.open
                        }
                        Lines {
                            shown: rewrite.open
                            items: (restore.preview.rewritten || []).concat(restore.preview.renamed || [])
                            limit: 200
                        }
                    }

                    // What the Settings step will do to the files here, before it runs; it follows the ticks.
                    Box {
                        id: willChange
                        objectName: "willChange"
                        readonly property var files: restore.changes
                        readonly property var replaced: files.replaced || []
                        readonly property var added: files.added || []
                        readonly property var kept: files.kept || []
                        visible: page.step === 4 && !page.finished && !restore.running
                                 && replaced.length + added.length + kept.length > 0
                        heading: qsTr("What will change")
                        property bool open: false

                        Label {
                            objectName: "willChangeText"
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            color: win.dim
                            text: [willChange.replaced.length > 0 ? qsTr("%Ln of Omarchy's own files are replaced with yours.", "", willChange.replaced.length) : "",
                                   willChange.added.length > 0 ? qsTr("%Ln files are added.", "", willChange.added.length) : "",
                                   willChange.kept.length > 0 ? qsTr("%Ln files are already here and stay as they are.", "", willChange.kept.length) : "",
                                   willChange.files.theme ? qsTr("The theme becomes %1.").arg(willChange.files.theme) : ""
                                  ].filter(s => s !== "").join(" ")
                        }
                        ActionButton {
                            flat: true
                            text: willChange.open ? qsTr("Hide the files (F)") : qsTr("Show the files (F)")
                            onClicked: willChange.open = !willChange.open
                        }
                        // The rows are made only once they're asked for.
                        Lines {
                            heading: qsTr("Replaced")
                            items: willChange.open ? willChange.replaced : []
                            limit: 200
                        }
                        Lines {
                            heading: qsTr("Added")
                            items: willChange.open ? willChange.added : []
                            limit: 200
                        }
                        Lines {
                            heading: qsTr("Stay as they are")
                            items: willChange.open ? willChange.kept : []
                            limit: 200
                        }
                    }

                    // The step's checklist, in a frame: what it will bring, ticked or not, then how each went.
                    Rectangle {
                        Layout.fillWidth: true
                        visible: rows.count > 0 && page.step > 0 && page.step < 7
                        implicitHeight: table.implicitHeight + 2
                        color: "transparent"
                        border.color: win.rule
                        radius: Math.min(4, theme.radius)

                        ColumnLayout {
                            id: table
                            x: 1
                            y: 1
                            width: parent.width - 2
                            spacing: 0

                            Repeater {
                                id: rows
                                objectName: "checklist"
                                model: page.shownRows
                                // Steps that copy files go item by item: the first unfinished row is the one under way.
                                readonly property bool byItem: page.step >= 4 && page.step <= 6 && restore.running
                                readonly property string working: {
                                    // Read once: each read of a C++ list copies it.
                                    const done = restore.doneItems
                                    for (const r of restore.checklist)
                                        if (r.ticked && !done.includes(r.id))
                                            return r.id
                                    return ""
                                }
                                delegate: Rectangle {
                                    id: row
                                    required property var modelData
                                    required property int index
                                    readonly property bool editable: !page.finished && !restore.running
                                    readonly property bool tools: row.modelData.group === true
                                    // What's here already has nothing to tick; its row only opens and closes.
                                    readonly property bool here: row.modelData.here === true
                                    readonly property bool chosen: index === page.currentRow && editable
                                    // Quiet text goes to full strength on the selection's own color.
                                    readonly property color quiet: chosen ? theme.foreground : win.dim
                                    Layout.fillWidth: true
                                    implicitHeight: line.implicitHeight + win.textSize * 1.1
                                    Accessible.role: Accessible.CheckBox
                                    Accessible.name: row.modelData.label
                                    Accessible.description: row.modelData.detail
                                    Accessible.checkable: editable && !here
                                    Accessible.checked: row.modelData.ticked === true
                                    Accessible.onToggleAction: restore.setTicked(row.modelData.id, !row.modelData.ticked)
                                    color: chosen ? theme.colors.selection : "transparent"
                                    // A tip the pointer opened goes once the pointer leaves its row.
                                    Component.onDestruction: if (!page.tipByKey && page.tipRow === row.index) page.showTip(-1, false)
                                    HoverHandler {
                                        enabled: (row.modelData.about || "") !== ""
                                        onHoveredChanged: {
                                            if (hovered) {
                                                tipTimer.row = row.index
                                                tipTimer.restart()
                                                return
                                            }
                                            if (tipTimer.row === row.index)
                                                tipTimer.stop()
                                            if (!page.tipByKey && page.tipRow === row.index)
                                                page.showTip(-1, false)
                                        }
                                    }

                                    Rectangle {
                                        visible: row.index > 0
                                        width: parent.width
                                        height: 1
                                        color: win.rule
                                    }
                                    RowLayout {
                                        id: line
                                        anchors.fill: parent
                                        // A tool sits in from its row, so the two levels read at a glance.
                                        anchors.leftMargin: win.textSize * (row.modelData.parent ? 3.4 : 0.8)
                                        anchors.rightMargin: win.textSize * 0.8
                                        spacing: win.textSize * 0.8
                                        Item {
                                            visible: page.hasTools && !row.modelData.parent
                                            Layout.preferredWidth: win.textSize
                                            Layout.preferredHeight: win.textSize
                                            Chevron {
                                                anchors.fill: parent
                                                visible: row.tools
                                                open: !!page.opened[row.modelData.id]
                                            }
                                            HoverHandler {
                                                enabled: row.tools
                                                cursorShape: Qt.PointingHandCursor
                                            }
                                            TapHandler {
                                                enabled: row.tools
                                                onTapped: page.setOpened(row.modelData.id, !page.opened[row.modelData.id])
                                            }
                                        }
                                        TickBox {
                                            check: row.modelData.ticked ? 2 : row.modelData.partial ? 1 : 0
                                            opacity: row.here ? 0 : row.editable ? 1 : 0.6
                                        }
                                        // Its name, then what it is, such as an app's source or a plugin's
                                        // address; one above the other where there's little room.
                                        GridLayout {
                                            id: naming
                                            Layout.fillWidth: true
                                            columns: line.width < win.textSize * 38 ? 1 : 2
                                            columnSpacing: win.textSize * 0.8
                                            rowSpacing: 2
                                            Label {
                                                Layout.fillWidth: naming.columns === 1
                                                Layout.preferredWidth: naming.columns === 1 ? -1 : Math.min(implicitWidth, line.width * 0.42)
                                                text: row.modelData.label
                                                font.weight: row.modelData.parent ? Font.Normal : Font.DemiBold
                                                wrapMode: Text.Wrap
                                            }
                                            Label {
                                                Layout.fillWidth: true
                                                visible: naming.columns === 2 || text !== ""
                                                text: row.modelData.detail
                                                color: row.quiet
                                                wrapMode: Text.Wrap
                                            }
                                        }
                                        TagPill {
                                            visible: row.modelData.hardware === true
                                            kind: "hardware"
                                        }
                                        Label {
                                            objectName: "rowStatus"
                                            // Once the step is over, each ticked row says whether it arrived;
                                            // a tools row says how many of its tools didn't.
                                            readonly property var mine: !row.tools ? [row.modelData]
                                                : restore.checklist.filter(r => r.parent === row.modelData.id && r.ticked)
                                            readonly property int missing: !page.finished ? 0
                                                : mine.filter(r => (page.outcome.missingIds || []).includes(r.id)).length
                                            readonly property bool missed: missing > 0
                                            readonly property bool arrived: page.finished && row.modelData.ticked === true && !missed
                                            horizontalAlignment: Text.AlignRight
                                            text: row.here ? (row.tools ? "" : qsTr("already here"))
                                                : row.editable ? (row.modelData.size > 0 ? win.formatSize(row.modelData.size) : "")
                                                : !row.modelData.ticked && !row.modelData.partial ? qsTr("not ticked")
                                                : missed && missing < mine.length ? "! " + qsTr("%1 of %2 not added").arg(missing).arg(mine.length)
                                                : missed ? "! " + qsTr("not added")
                                                : arrived && /^(app|tools):/.test(row.modelData.id) ? "✓ " + qsTr("installed")
                                                : arrived && /^(webapp:|theme:|plugin:|handmade\.)/.test(row.modelData.id) ? "✓ " + qsTr("added")
                                                : page.finished ? "✓ " + qsTr("done")
                                                : rows.byItem ? (restore.doneItems.includes(row.modelData.id) ? "✓ " + qsTr("done")
                                                                 : row.modelData.id === rows.working ? qsTr("under way")
                                                                 : qsTr("waiting"))
                                                : qsTr("under way")
                                            color: missed ? theme.colors.yellow
                                                 : text.startsWith("✓") && row.modelData.ticked ? theme.colors.green
                                                 : row.quiet
                                        }
                                    }
                                    MouseArea {
                                        anchors.fill: parent
                                        // A group opens any time, to look at; ticking waits until the step runs.
                                        enabled: row.editable || row.tools
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: mouse => {
                                            page.currentRow = row.index
                                            // The chevron opens or closes; anywhere else ticks.
                                            const chevronEnd = line.anchors.leftMargin + win.textSize * 1.4
                                            if (row.tools && (row.here || !row.editable || (LayoutMirroring.enabled ? mouse.x > row.width - chevronEnd : mouse.x < chevronEnd)))
                                                page.setOpened(row.modelData.id, !page.opened[row.modelData.id])
                                            else if (!row.here && row.editable)
                                                restore.setTicked(row.modelData.id, !row.modelData.ticked)
                                        }
                                    }
                                }
                            }
                            // What couldn't be done, inside the same frame.
                            Repeater {
                                model: page.finished ? (page.outcome.failed || []).slice(0, 20) : []
                                delegate: Rectangle {
                                    required property string modelData
                                    Layout.fillWidth: true
                                    implicitHeight: failedLine.implicitHeight + win.textSize * 0.9
                                    color: win.chrome
                                    Rectangle {
                                        width: parent.width
                                        height: 1
                                        color: win.rule
                                    }
                                    // All three start on the first line's top, so a wrapped message keeps them in line.
                                    RowLayout {
                                        id: failedLine
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.top: parent.top
                                        anchors.topMargin: win.textSize * 0.45
                                        anchors.leftMargin: win.textSize * 2.6
                                        anchors.rightMargin: win.textSize * 0.8
                                        spacing: win.textSize * 0.6
                                        Label {
                                            Layout.alignment: Qt.AlignTop
                                            text: "✗"
                                            color: theme.colors.red
                                        }
                                        Label {
                                            Layout.fillWidth: true
                                            Layout.alignment: Qt.AlignTop
                                            text: modelData
                                            textFormat: Text.PlainText
                                            color: theme.colors.red
                                            wrapMode: Text.Wrap
                                        }
                                        Label {
                                            Layout.alignment: Qt.AlignTop
                                            text: page.step === 4 ? qsTr("new error") : qsTr("skipped")
                                            color: win.dim
                                        }
                                    }
                                }
                            }
                            // AUR packages that say they replace one the AUR doesn't have: the user picks, or not.
                            Repeater {
                                objectName: "replacements"
                                model: page.finished && page.step === 2 ? (page.outcome.replacements || []) : []
                                delegate: Rectangle {
                                    id: replacement
                                    required property var modelData
                                    Layout.fillWidth: true
                                    implicitHeight: replacementLine.implicitHeight + win.textSize * 0.6
                                    color: win.chrome
                                    Rectangle {
                                        width: parent.width
                                        height: 1
                                        color: win.rule
                                    }
                                    RowLayout {
                                        id: replacementLine
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.verticalCenter: parent.verticalCenter
                                        anchors.leftMargin: win.textSize * 2.6
                                        anchors.rightMargin: win.textSize * 0.8
                                        spacing: win.textSize * 0.8
                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            spacing: 2
                                            Label {
                                                Layout.fillWidth: true
                                                text: qsTr("%1 %2 from the AUR can replace %3").arg(replacement.modelData.name)
                                                    .arg(replacement.modelData.version).arg(replacement.modelData.instead)
                                                textFormat: Text.PlainText
                                                wrapMode: Text.Wrap
                                            }
                                            Label {
                                                Layout.fillWidth: true
                                                visible: text !== ""
                                                text: [replacement.modelData.had ? qsTr("Older than the %1 you had.").arg(replacement.modelData.had) : "",
                                                       replacement.modelData.outOfDate ? qsTr("Marked out of date in the AUR.") : ""].filter(t => t !== "").join(" ")
                                                textFormat: Text.PlainText
                                                color: theme.colors.yellow
                                                wrapMode: Text.Wrap
                                            }
                                        }
                                        OutlineButton {
                                            objectName: "installInstead"
                                            tone: theme.foreground
                                            enabled: !restore.running
                                            text: qsTr("Install")
                                            Accessible.name: qsTr("Install %1").arg(replacement.modelData.name)
                                            onClicked: restore.installInstead(replacement.modelData.instead, replacement.modelData.name)
                                        }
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
                            text: page.step === 0 ? qsTr("Reading back every part…")
                                : page.runsCommands ? qsTr("Running Omarchy's commands. This can take a while for many apps.")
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

                    Label {
                        objectName: "snapshotDone"
                        Layout.fillWidth: true
                        visible: page.step === 1 && page.finished && page.ok
                        text: "✓ " + qsTr("The snapshot is taken. Pick it in the boot menu if you ever need to roll the app installs back.")
                        color: theme.colors.green
                        wrapMode: Text.Wrap
                    }
                    // What Omarchy's commands print, hidden until asked for.
                    ActionButton {
                        id: detailsButton
                        objectName: "detailsButton"
                        visible: page.runsCommands && restore.log !== ""
                        flat: true
                        text: page.details ? qsTr("Hide details (D)") : qsTr("Show details (D)")
                        onClicked: page.details = !page.details
                    }
                    ScrollView {
                        id: logView
                        Layout.fillWidth: true
                        Layout.preferredHeight: win.textSize * 22
                        visible: detailsButton.visible && page.details
                        clip: true
                        background: Rectangle {
                            color: win.chrome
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
                        // In use is a warning the user can go past, not a failure.
                        color: page.outcome.inUse ? theme.colors.yellow : theme.colors.red
                        wrapMode: Text.Wrap
                    }
                    Lines {
                        shown: page.finished && page.step < 7
                        items: page.outcome.notes || []
                        mark: "!"
                        markColor: theme.colors.yellow
                    }
                    Lines {
                        // With a checklist, what failed is listed inside its frame.
                        shown: page.finished && page.step < 7 && (rows.count === 0 || page.step === 0)
                        heading: page.step === 0 ? qsTr("Already on this computer:")
                               : page.step === 4 ? qsTr("New errors:")
                               : qsTr("Skipped:")
                        items: page.outcome.failed || []
                        mark: page.outcome.inUse ? "!" : "✗"
                        markColor: page.outcome.inUse ? theme.colors.yellow : theme.colors.red
                    }
                    Lines {
                        shown: page.finished && page.step < 7
                        heading: qsTr("Not copied, and why:")
                        items: page.outcome.skipped || []
                        markColor: win.dim
                    }

                    // Finish: a line per step, what needs the user, then Undo.
                    ColumnLayout {
                        objectName: "summary"
                        Layout.fillWidth: true
                        visible: page.step === 7
                        spacing: 0

                        Repeater {
                            model: [2, 3, 4, 5, 6]
                            delegate: Fact {
                                required property int modelData
                                readonly property var o: restore.outcomes[modelData] || ({})
                                // Apps and plugins are counted by the ticked rows that arrived.
                                readonly property string prefix: modelData === 2 ? "app:|webapp:" : modelData === 3 ? "theme:|plugin:|handmade." : ""
                                readonly property int arrived: prefix === "" ? 0
                                    : restore.items.filter(id => prefix.split("|").some(p => id.startsWith(p))
                                                                 && !(o.missingIds || []).includes(id)).length
                                // Secrets with no encryption had nothing to do: skipped, not a warning.
                                readonly property bool skipped: modelData === 6 && !page.facts.encrypted
                                readonly property bool trouble: !skipped && (o.failed || []).length > 0
                                mark: skipped ? "–" : trouble ? "!" : "✓"
                                name: page.titles[modelData]
                                nameTone: skipped ? win.dim : trouble ? theme.colors.yellow : theme.colors.green
                                tone: win.dim
                                readonly property string counted: modelData === 2 ? qsTr("%Ln apps installed", "", arrived)
                                                                : qsTr("%Ln added", "", arrived)
                                value: skipped ? qsTr("skipped (package not encrypted)")
                                    : prefix !== "" && trouble ? qsTr("%1; %2").arg(counted).arg(qsTr("%Ln things couldn't be done", "", o.failed.length))
                                    : prefix !== "" ? counted
                                    : trouble ? qsTr("%Ln things couldn't be done", "", o.failed.length)
                                    : o.written > 0
                                    ? [qsTr("%Ln files written", "", o.written),
                                       o.kept > 0 ? qsTr("%Ln already here and kept", "", o.kept) : "",
                                       o.skipped.length > o.kept ? qsTr("%Ln left out", "", o.skipped.length - o.kept) : ""].filter(s => s).join("; ")
                                    : (o.notes || []).length > 0 ? o.notes[o.notes.length - 1]
                                    : qsTr("nothing to restore")
                            }
                        }
                        Fact {
                            readonly property var needs: {
                                let all = []
                                // Going on without one keeps the reason, so an error means there's no snapshot.
                                if ((restore.outcomes[1] || {}).error)
                                    all.push(qsTr("No safety snapshot, so app installs can't be rolled back."))
                                for (let i = 2; i < 7; ++i)
                                    all = all.concat((restore.outcomes[i] || {}).failed || [])
                                return all
                            }
                            visible: needs.length > 0
                            mark: "!"
                            name: qsTr("Needs you")
                            nameTone: theme.colors.yellow
                            tone: win.dim
                            value: needs.join("\n")
                        }
                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: 1
                            color: win.rule
                        }
                    }

                    Box {
                        visible: page.step === 7
                        heading: qsTr("Undo")
                        Label {
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            color: win.dim
                            text: restore.undone.running ? qsTr("Taking the restore back…")
                                : restore.undone.putBack !== undefined
                                  ? qsTr("Undone: %1 files put back and %2 removed.").arg(restore.undone.putBack).arg(restore.undone.removed)
                                  : qsTr("Undo removes what the restore added to your home folder and puts back the default files it replaced. App installs are undone with the snapshot, from the boot menu.")
                        }
                        Lines {
                            heading: qsTr("Changed since the restore, so left as they are:")
                            items: restore.undone.kept || []
                        }
                        OutlineButton {
                            objectName: "undoButton"
                            visible: restore.undone.putBack === undefined
                            enabled: !restore.undone.running
                            text: qsTr("Undo restore (U)")
                            onClicked: undoQuestion.open()
                        }
                    }

                    Label {
                        Layout.fillWidth: true
                        visible: page.step > 0 && page.step < 7 && !page.finished
                        wrapMode: Text.Wrap
                        color: win.dim
                        text: qsTr("If the app closes or the computer restarts, the restore carries on at this step.")
                    }
                    Item { implicitHeight: win.gap }
                }
            }

            ColumnLayout {
                id: passwordPanel
                objectName: "passwordPanel"
                spacing: win.gap * 0.7

                Item { Layout.fillHeight: true }
                ColumnLayout {
                    // Where the steps' column starts, so the screen doesn't shift once it opens.
                    Layout.leftMargin: Math.max(win.gap * 1.2, Math.round((passwordPanel.width - win.textSize * 64) / 2))
                    Layout.topMargin: win.gap * 1.2
                    Layout.maximumWidth: win.textSize * 44
                    spacing: win.gap * 0.7

                    Label {
                        Layout.fillWidth: true
                        text: " " + qsTr("This package is encrypted")
                        font.pixelSize: win.titleSize
                        font.weight: Font.DemiBold
                        wrapMode: Text.Wrap
                    }
                    Label {
                        Layout.fillWidth: true
                        text: restore.packageName
                        color: win.dim
                        elide: Text.ElideRight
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
                        font.pixelSize: win.smallSize
                        wrapMode: Text.Wrap
                    }
                }
                Item { Layout.fillHeight: true }
            }
            }
        }

        BottomBar {
            // The way back or aside, on the left.
            ActionButton {
                visible: restore.needsPassword
                enabled: !restore.unlocking
                text: qsTr("Choose another package")
                onClicked: {
                    restore.close()
                    restore.open()
                }
            }
            ActionButton {
                // When the check didn't pass, the main button closes already.
                visible: !restore.needsPassword && page.step === 0 && !restore.running && !(page.finished && !page.ok)
                text: qsTr("Close this package")
                onClicked: restore.close()
            }
            ActionButton {
                objectName: "skipButton"
                visible: page.canSkip
                text: qsTr("Skip the rest of this step (S)")
                onClicked: restore.skipRest()
            }
            ActionButton {
                objectName: "restoreAnywayButton"
                visible: page.step === 0 && page.finished && !page.ok && page.outcome.inUse === true && !restore.running
                text: qsTr("Restore anyway (G)")
                onClicked: restore.restoreAnyway()
            }
            ActionButton {
                visible: page.step === 1 && page.finished && !page.ok && !restore.running
                text: qsTr("Go on without a snapshot (G)")
                onClicked: restore.skipSnapshot()
            }
            ActionButton {
                id: retryButton
                objectName: "retryButton"
                visible: (page.step === 2 || page.step === 3) && page.finished && (page.outcome.missingIds || []).length > 0 && !restore.running
                text: qsTr("Try what's missing again (R)")
                onClicked: restore.retryMissing()
            }
            ActionButton {
                objectName: "revertButton"
                visible: page.step === 4 && page.finished && (page.outcome.failed || []).length > 0 && !restore.running
                text: qsTr("Take these settings back (T)")
                onClicked: restore.revertSettings()
            }
            ActionButton {
                objectName: "reportButton"
                visible: page.step === 7 && !restore.needsPassword
                text: qsTr("Open full report (O)")
                onClicked: restore.openReport()
            }
            Item { Layout.fillWidth: true }

            // The way on, on the right: what Enter does.
            ActionButton {
                id: primaryButton
                objectName: "primaryButton"
                main: true
                visible: !restore.undone.running
                enabled: restore.needsPassword ? password.text !== "" && !restore.unlocking
                       : !restore.running && !(restore.needsSudo && (sudoPassword.text === "" || restore.sudoChecking))
                text: restore.needsPassword ? (restore.unlocking ? qsTr("Opening…") : qsTr("Open"))
                    : page.step === 7 ? (restore.undone.putBack !== undefined ? qsTr("Done") : qsTr("Log out to finish"))
                    : restore.sudoChecking ? qsTr("Checking…")
                    : restore.running || page.noneTicked ? qsTr("Next: %1").arg(page.titles[page.step + 1])
                    : !page.finished ? page.runLabels[page.step]
                    : page.ok ? (page.step === 0 ? qsTr("Continue to safety snapshot") : qsTr("Next: %1").arg(page.titles[page.step + 1]))
                    : page.step === 0 ? qsTr("Close this package")
                    : qsTr("Try again")
                onClicked: page.primary()
            }
        }
    }

    Question {
        id: undoQuestion
        objectName: "undoQuestion"
        title: qsTr("Undo the restore?")
        text: qsTr("Everything the restore added to your home folder is removed, and the default files it replaced are put back. Files you've changed since are left as they are.")
        keep: qsTr("Keep everything")
        act: qsTr("Undo restore")
        onAccepted: restore.undo()
    }

    Question {
        id: logOutQuestion
        objectName: "logOutQuestion"
        title: qsTr("Log out now?")
        text: qsTr("Logging out closes every open app, so save your work first. Your restored setup is complete once you log in again.")
        keep: qsTr("Not yet")
        act: qsTr("Log out")
        tone: theme.accent
        onAccepted: restore.logOut()
    }

    // The tip, just below its row, or above it where the window ends; like Choose's file preview.
    Rectangle {
        id: tip
        objectName: "rowTip"
        readonly property Item anchorRow: page.tipText !== "" ? rows.itemAt(page.tipRow) : null
        // Read so the tip moves with the list as it scrolls.
        readonly property real scrolled: (scroll.contentItem as Flickable)?.contentY ?? 0
        readonly property point at: anchorRow && scrolled >= -1e9 ? anchorRow.mapToItem(page, 0, 0) : Qt.point(0, 0)
        visible: anchorRow !== null
        z: 2
        width: anchorRow ? Math.min(tipLabel.implicitWidth + win.textSize * 1.4, anchorRow.width - win.textSize * 2, win.textSize * 48) : 0
        height: tipLabel.implicitHeight + win.textSize * 1.4
        x: anchorRow ? at.x + anchorRow.width - width - win.textSize : 0
        y: !anchorRow ? 0 : at.y + anchorRow.height + height + 2 <= page.height
           ? at.y + anchorRow.height + 2 : Math.max(0, at.y - height - 2)
        radius: Math.min(4, theme.radius)
        color: theme.background
        border.color: theme.accent
        Accessible.role: Accessible.ToolTip
        Accessible.name: page.tipText

        Label {
            id: tipLabel
            x: win.textSize * 0.7
            y: win.textSize * 0.7
            width: parent.width - win.textSize * 1.4
            text: page.tipText
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            font.pixelSize: win.smallSize
            color: theme.foreground
        }
    }
}
