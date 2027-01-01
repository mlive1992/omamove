import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Choose what to bring (sketch screen 2): the found items on the left, where
// and how to save on the right, and a Pack button that says what's missing.
Item {
    id: page
    property string pickerError

    // A look at one of Omarchy's files before packing it: after resting the pointer on its row,
    // or with V on the selected row, which it then follows until Esc or V closes it.
    property int previewRow: -1
    property string previewText
    property bool previewByKey: false
    function showPreview(row, byKey) {
        const text = row >= 0 ? packModel.preview(row) : ""
        page.previewText = text
        page.previewRow = text === "" ? -1 : row
        page.previewByKey = byKey && text !== ""
    }
    onPreviewRowChanged: win.previewing = page.previewRow >= 0
    Shortcut {
        sequence: "V"
        enabled: backend.page === "choose" && !win.typing
        onActivated: page.showPreview(page.previewRow === list.currentIndex ? -1 : list.currentIndex, true)
    }
    Shortcut {
        sequence: "Escape"
        enabled: page.previewRow >= 0
        onActivated: page.showPreview(-1, false)
    }
    Timer {
        id: hoverTimer
        property int row: -1
        interval: 600
        onTriggered: if (!page.previewByKey) page.showPreview(row, false)
    }

    Connections {
        target: backend
        function onPickerFailed(message) { page.pickerError = message }
        function onDestinationChanged() { page.pickerError = "" }
        // A fresh list starts on its first line, so Space has something to tick.
        function onPageChanged() {
            if (backend.page === "choose" && list.currentIndex < 0)
                list.currentIndex = 0
        }
    }

    component Small: Label {
        Layout.fillWidth: true
        font.pixelSize: win.smallSize
        wrapMode: Text.Wrap
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

    ColumnLayout {
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.margins: win.gap * 1.2
        // Wide enough for the list and its side panel, centred beyond that.
        Layout.maximumWidth: win.textSize * 110
        Layout.alignment: Qt.AlignHCenter
        spacing: win.gap * 0.75

        RowLayout {
            Layout.fillWidth: true
            spacing: win.gap

            Label {
                Layout.fillWidth: true
                text: qsTr("Choose what to bring")
                font.pixelSize: win.titleSize
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: win.gap

            ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: win.textSize * 0.6
            // The list, in its frame.
            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                color: "transparent"
                border.color: win.rule
                radius: theme.radius

            ListView {
                id: list
                objectName: "itemList"
                anchors.fill: parent
                anchors.margins: 1
                clip: true
                model: packModel
                focus: backend.page === "choose"
                activeFocusOnTab: true
                // Little room, as with large text in a small window: names and sizes stay, counts go.
                readonly property bool tight: width < win.textSize * 36
                keyNavigationEnabled: false
                // Rows move under a still pointer while scrolling, so a preview it opened goes.
                onContentYChanged: if (!page.previewByKey && page.previewRow >= 0) page.showPreview(-1, false)
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {}

                Keys.onPressed: event => {
                    const opens = event.key === Qt.Key_Right
                    if (event.key === Qt.Key_Down || event.key === Qt.Key_Up) {
                        list.currentIndex = packModel.nextShown(list.currentIndex, event.key === Qt.Key_Down ? 1 : -1)
                        if (page.previewByKey)
                            page.showPreview(list.currentIndex, true)
                    } else if (event.key === Qt.Key_Space) {
                        packModel.toggle(list.currentIndex)
                    } else if (event.key === Qt.Key_Right || event.key === Qt.Key_Left) {
                        packModel.setExpanded(list.currentIndex, opens)
                    } else {
                        return
                    }
                    event.accepted = true
                }

                delegate: Item {
                    id: row
                    required property int index
                    required property string kind
                    required property int depth
                    required property string label
                    required property string detail
                    required property var tags
                    required property var size
                    required property int check
                    required property bool locked
                    required property bool expanded
                    required property bool shown
                    required property int selected
                    required property int total

                    readonly property bool group: kind === "group"
                    readonly property bool chosen: list.currentIndex === index && list.activeFocus
                    // Quiet text goes to full strength on the selection's own color.
                    readonly property color quiet: chosen ? theme.foreground : win.dim
                    // A row scrolled out of the list takes its preview with it.
                    Component.onDestruction: if (!page.previewByKey && page.previewRow === row.index) page.showPreview(-1, false)
                    width: ListView.view.width
                    // Read out as a tick box with its name; a 🔒 item says why it can't be ticked yet.
                    Accessible.role: Accessible.CheckBox
                    Accessible.name: locked ? qsTr("%1, needs encryption").arg(label) : label
                    Accessible.description: detail
                    Accessible.checkable: !locked
                    Accessible.checked: check === 2
                    Accessible.onToggleAction: packModel.toggle(index)
                    height: shown ? Math.round(win.textSize * (group ? 3 : 2.3)) : 0
                    visible: shown

                    Rectangle {
                        anchors.fill: parent
                        anchors.topMargin: row.group && row.index > 0 ? win.textSize * 0.5 : 0
                        radius: Math.min(4, theme.radius)
                        color: row.chosen ? theme.colors.selection
                             : hover.containsMouse ? Qt.rgba(theme.colors.selection.r, theme.colors.selection.g, theme.colors.selection.b, 0.5)
                             : "transparent"
                    }

                    MouseArea {
                        id: hover
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        // A preview the pointer opened goes once the pointer leaves its row, whichever
                        // row it moved to first.
                        onContainsMouseChanged: {
                            if (containsMouse) {
                                hoverTimer.row = row.index
                                hoverTimer.restart()
                                return
                            }
                            if (hoverTimer.row === row.index)
                                hoverTimer.stop()
                            if (!page.previewByKey && page.previewRow === row.index)
                                page.showPreview(-1, false)
                        }
                        onClicked: {
                            list.currentIndex = row.index
                            list.forceActiveFocus()
                            if (row.kind === "item")
                                packModel.toggle(row.index)
                            else
                                packModel.setExpanded(row.index, !row.expanded)
                        }
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.topMargin: row.group && row.index > 0 ? win.textSize * 0.5 : 0
                        // Items sit well in from their group, so the levels read at a glance.
                        anchors.leftMargin: win.textSize * 0.5 + row.depth * win.textSize * 2.6
                        anchors.rightMargin: win.textSize * 0.5
                        spacing: win.textSize * 0.7

                        Item {
                            Layout.preferredWidth: win.textSize
                            Layout.preferredHeight: win.textSize
                            Chevron {
                                anchors.fill: parent
                                visible: row.kind !== "item"
                                open: row.expanded
                            }
                        }
                        TickBox {
                            check: row.check
                            locked: row.locked
                            MouseArea {
                                anchors.fill: parent
                                anchors.margins: -4
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    list.currentIndex = row.index
                                    packModel.toggle(row.index)
                                }
                            }
                        }
                        Label {
                            Layout.fillWidth: true
                            Layout.maximumWidth: Math.ceil(implicitWidth)
                            Layout.minimumWidth: Math.min(implicitWidth, win.textSize * 8)
                            text: row.label
                            elide: Text.ElideRight
                            font.pixelSize: row.group ? win.headingSize : win.textSize
                            font.weight: row.group ? Font.DemiBold : Font.Normal
                        }
                        Label {
                            visible: row.detail !== ""
                            // Shortened before it pushes the counts and sizes out of the row.
                            Layout.fillWidth: true
                            Layout.maximumWidth: implicitWidth
                            text: row.detail
                            elide: Text.ElideRight
                            color: row.quiet
                            font.pixelSize: win.smallSize
                        }
                        Repeater {
                            // A closed group sums up its items' tags; open, each item shows its own.
                            model: row.kind === "item" || !row.expanded && !list.tight ? row.tags : []
                            delegate: TagPill {
                                required property var modelData
                                // Tags shorten before the sizes do.
                                Layout.fillWidth: true
                                Layout.maximumWidth: implicitWidth
                                Layout.minimumWidth: Math.min(implicitWidth, win.textSize * 4)
                                kind: modelData.kind
                                count: modelData.count
                            }
                        }
                        Item { Layout.fillWidth: true }
                        Label {
                            objectName: "rowCount"
                            visible: row.kind !== "item" && !list.tight
                            Layout.preferredWidth: Math.max(implicitWidth, win.textSize * 6)
                            Layout.minimumWidth: Layout.preferredWidth
                            horizontalAlignment: Text.AlignRight
                            text: qsTr("%1 of %2").arg(row.selected).arg(row.total)
                            color: row.quiet
                        }
                        Label {
                            objectName: "rowSize"
                            Layout.preferredWidth: Math.max(implicitWidth, win.textSize * 6)
                            Layout.minimumWidth: Layout.preferredWidth
                            horizontalAlignment: Text.AlignRight
                            text: row.size > 0 ? win.formatSize(row.size) : "–"
                            color: row.kind === "item" ? row.quiet : theme.foreground
                        }
                    }
                }
            }

            // The preview, just below its row, or above it where the list ends.
            Rectangle {
                id: preview
                objectName: "filePreview"
                readonly property Item anchorRow: page.previewRow >= 0 ? list.itemAtIndex(page.previewRow) : null
                readonly property real rowTop: anchorRow ? anchorRow.y - list.contentY + list.y : 0
                visible: anchorRow !== null
                z: 2
                anchors.right: parent.right
                anchors.rightMargin: win.textSize
                width: Math.min(parent.width * 0.7, win.textSize * 62)
                height: Math.min(previewLabel.implicitHeight + win.textSize * 1.4, parent.height * 0.75)
                y: rowTop + (anchorRow ? anchorRow.height : 0) + height + 2 <= parent.height
                   ? rowTop + (anchorRow ? anchorRow.height : 0) + 2 : Math.max(0, rowTop - height - 2)
                radius: Math.min(4, theme.radius)
                color: theme.background
                border.color: theme.accent
                clip: true
                Accessible.role: Accessible.ToolTip
                Accessible.name: page.previewText

                Label {
                    id: previewLabel
                    x: win.textSize * 0.7
                    y: win.textSize * 0.7
                    width: parent.width - win.textSize * 1.4
                    text: page.previewText
                    textFormat: Text.PlainText
                    wrapMode: Text.NoWrap
                    elide: Text.ElideRight
                    font.pixelSize: win.smallSize
                    color: theme.foreground
                }
            }
            }
            }

            ScrollView {
                id: side
                // Large text leaves the list its share of a narrow window.
                Layout.preferredWidth: Math.min(Math.max(300, win.textSize * 25), win.width * 0.38)
                Layout.fillHeight: true
                contentWidth: availableWidth
                clip: true
                focusPolicy: Qt.NoFocus
                // Tab can reach something below the fold, which then scrolls into view.
                Connections {
                    target: win
                    function onActiveFocusItemChanged() {
                        for (let up = win.activeFocusItem; up; up = up.parent)
                            if (up === sideColumn)
                                win.scrollTo(win.activeFocusItem, side.contentItem)
                    }
                }

                ColumnLayout {
                    id: sideColumn
                    width: side.availableWidth
                    spacing: win.gap * 0.6

                    SidePanel {
                        heading: qsTr("Save to")

                        Small {
                            visible: backend.destination === ""
                            text: qsTr("A USB stick, an external disk, or another disk in this computer.")
                            color: win.dim
                        }
                        Label {
                            Layout.fillWidth: true
                            visible: backend.destination !== ""
                            text: backend.destination
                            elide: Text.ElideMiddle
                        }
                        Small {
                            visible: backend.destination !== ""
                            text: backend.destinationDrive
                            color: win.dim
                        }
                        Rectangle {
                            id: space
                            readonly property real share: backend.freeBytes > 0 ? packModel.selectedSize / backend.freeBytes : 1
                            visible: backend.destination !== ""
                            Layout.fillWidth: true
                            implicitHeight: Math.round(win.textSize * 0.5)
                            radius: Math.min(2, theme.radius)
                            color: win.rule
                            Rectangle {
                                width: parent.width * Math.min(1, space.share)
                                height: parent.height
                                radius: parent.radius
                                color: space.share > 1 ? theme.colors.red : theme.accent
                            }
                        }
                        Small {
                            visible: backend.destination !== ""
                            text: qsTr("%1 chosen, %2 free").arg(win.formatSize(packModel.selectedSize)).arg(win.formatSize(backend.freeBytes))
                        }
                        Small {
                            visible: backend.destination !== ""
                            color: win.dim
                            text: backend.partCount > 1
                                  ? qsTr("Split into %Ln parts of up to 4 GB, so any drive can hold it.", "", backend.partCount)
                                  : qsTr("Fits in one part.")
                        }
                        Small {
                            visible: backend.destination !== ""
                            color: win.dim
                            text: backend.estimateSeconds < 0
                                  ? qsTr("Measuring the drive's speed…")
                                  : qsTr("About %Ln minutes to this drive", "", Math.max(1, Math.ceil(backend.estimateSeconds / 60)))
                        }
                        Small {
                            visible: backend.unfinishedHere
                            color: theme.colors.yellow
                            text: qsTr("An unfinished package from today is here. Packing carries on where it stopped, with what was chosen then and its password, if it had one.")
                        }
                        Small {
                            visible: page.pickerError !== ""
                            color: theme.colors.red
                            text: page.pickerError
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            ActionButton {
                                text: backend.destination === "" ? qsTr("Choose a folder…") : qsTr("Change…")
                                onClicked: backend.chooseDestination()
                            }
                            ActionButton {
                                visible: backend.unfinishedHere
                                flat: true
                                text: qsTr("Start again")
                                onClicked: backend.discardUnfinished()
                            }
                        }
                    }

                    SidePanel {
                        heading: qsTr("Encryption")

                        Toggle {
                            objectName: "encryptSwitch"
                            Layout.fillWidth: true
                            text: qsTr("Encrypt this package")
                            checked: packModel.encrypted
                            onToggled: packModel.encrypted = !packModel.encrypted
                        }
                        Small {
                            visible: !packModel.encrypted && packModel.lockedCount > 0
                            color: win.dim
                            text: "  " + qsTr("Turn this on, or tick any locked item, to include the %Ln locked items: sign-ins, saved logins, keys and tokens.", "", packModel.lockedCount)
                        }
                        Small {
                            visible: packModel.encrypted && packModel.lockedCount > 0
                            color: win.dim
                            text: qsTr("%Ln locked items can now be ticked in the list: sign-ins, saved logins, keys and tokens.", "", packModel.lockedCount)
                        }
                        Small {
                            objectName: "heldBack"
                            visible: packModel.heldBackCount > 0
                            color: theme.colors.yellow
                            text: qsTr("%Ln settings files look like they hold a password or token, so they're left out unless you turn this on. Press V on a row that says so to see which.", "", packModel.heldBackCount)
                        }
                        ColumnLayout {
                            visible: packModel.encrypted
                            Layout.fillWidth: true
                            spacing: win.textSize * 0.5

                            PasswordInput {
                                id: passwordField
                                objectName: "password"
                                placeholderText: qsTr("Password")
                                onTextEdited: backend.password = text
                            }
                            PasswordInput {
                                id: passwordAgainField
                                objectName: "passwordAgain"
                                placeholderText: qsTr("Type it again")
                                onTextEdited: backend.passwordAgain = text
                            }
                            // The app forgets the password once a package is done; the fields follow.
                            Connections {
                                target: backend
                                function onPackBlockerChanged() {
                                    if (backend.password === "")
                                        passwordField.clear()
                                    if (backend.passwordAgain === "")
                                        passwordAgainField.clear()
                                }
                            }
                            Small {
                                visible: backend.password !== "" && backend.passwordAgain !== ""
                                color: backend.password === backend.passwordAgain ? theme.colors.green : theme.colors.red
                                text: backend.password === backend.passwordAgain ? "✓ " + qsTr("The passwords match") : qsTr("The passwords don't match yet")
                            }
                            Small {
                                color: theme.colors.orange
                                text: qsTr("There's no recovery. Without this password the package can't be opened, by you or anyone.")
                            }
                            // A tick like the list's, at the same gap as the lines above.
                            RowLayout {
                                id: saved
                                objectName: "passwordSaved"
                                Layout.fillWidth: true
                                spacing: win.textSize * 0.6
                                activeFocusOnTab: true
                                Keys.onSpacePressed: backend.passwordSaved = !backend.passwordSaved
                                Accessible.role: Accessible.CheckBox
                                Accessible.name: savedLabel.text
                                Accessible.checkable: true
                                Accessible.checked: backend.passwordSaved
                                Accessible.onToggleAction: backend.passwordSaved = !backend.passwordSaved
                                TickBox {
                                    Layout.alignment: Qt.AlignTop
                                    check: backend.passwordSaved ? 2 : 0
                                    focused: saved.activeFocus
                                }
                                Label {
                                    id: savedLabel
                                    Layout.fillWidth: true
                                    text: qsTr("I've saved this password somewhere safe")
                                    wrapMode: Text.Wrap
                                }
                                HoverHandler { cursorShape: Qt.PointingHandCursor }
                                TapHandler {
                                    onTapped: backend.passwordSaved = !backend.passwordSaved
                                }
                            }
                        }
                    }

                    // Only the tags this list has.
                    SidePanel {
                        visible: packModel.tagKinds.length > 0
                        heading: qsTr("Tags")

                        Repeater {
                            model: [
                                { kind: "hardware", meaning: qsTr("may not suit the new computer") },
                                { kind: "reinstall", meaning: qsTr("listed, then installed again") },
                                { kind: "handmade", meaning: qsTr("packed as files") },
                                { kind: "large", meaning: qsTr("1 GB or more") }
                            ].filter(tag => packModel.tagKinds.includes(tag.kind))
                            delegate: RowLayout {
                                required property var modelData
                                Layout.fillWidth: true
                                spacing: win.textSize * 0.6
                                TagPill { kind: modelData.kind }
                                Small {
                                    text: modelData.meaning
                                    color: win.dim
                                }
                            }
                        }
                    }

                    SidePanel {
                        heading: qsTr("Good to know")

                        Small {
                            color: win.dim
                            text: qsTr("Apps, tools and themes travel as lists. On the new computer you tick each one to install, and what's already there is left as it is.")
                        }
                        Small {
                            color: win.dim
                            text: qsTr("Boot menu, snapshots, fingerprint, disk layout and changes to system files in /etc belong to this computer, so they aren't copied. They're written down in the package, to set up again by hand.")
                        }
                    }
                }
            }
        }

    }

        BottomBar {
            ActionButton {
                text: qsTr("Back")
                onClicked: backend.backToStart()
            }
            Label {
                objectName: "packBlocker"
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignRight
                text: backend.packBlocker
                wrapMode: Text.Wrap
            }
            ActionButton {
                id: packButton
                objectName: "packButton"
                text: qsTr("Pack %1").arg(win.formatSize(packModel.selectedSize))
                enabled: backend.packBlocker === ""
                main: true
                onClicked: backend.pack()
            }
        }
    }
}
