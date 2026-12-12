import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Choose what to bring (sketch screen 2): the found items on the left, where
// and how to save on the right, and a Pack button that says what's missing.
Item {
    id: page
    property string pickerError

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

    component PasswordInput: TextField {
        id: input
        property bool reveal: false
        Layout.fillWidth: true
        echoMode: reveal ? TextInput.Normal : TextInput.Password
        rightPadding: eye.width + 4
        Material.roundedScale: theme.radius

        ToolButton {
            id: eye
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            focusPolicy: Qt.NoFocus
            text: input.reveal ? "" : ""
            onClicked: input.reveal = !input.reveal
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: win.gap
        spacing: win.gap * 0.75

        RowLayout {
            Layout.fillWidth: true
            spacing: win.gap

            Label {
                text: qsTr("Choose what to bring")
                font.pixelSize: Math.round(win.headingSize * 1.3)
                font.weight: Font.DemiBold
            }
            Label {
                Layout.fillWidth: true
                text: qsTr("%Ln items found", "", packModel.itemCount)
                color: win.dim
                elide: Text.ElideRight
            }

            // Everything found, or only what differs from Omarchy's defaults (§6.2).
            Rectangle {
                implicitWidth: filters.implicitWidth
                implicitHeight: filters.implicitHeight
                radius: theme.radius
                color: "transparent"
                border.color: win.rule

                Row {
                    id: filters
                    Repeater {
                        model: [
                            { changedOnly: false, text: qsTr("All found") },
                            { changedOnly: true, text: qsTr("Changed from defaults") }
                        ]
                        delegate: Rectangle {
                            required property var modelData
                            readonly property bool on: packModel.changedOnly === modelData.changedOnly
                            implicitWidth: filterLabel.implicitWidth + win.gap
                            implicitHeight: filterLabel.implicitHeight + win.textSize * 0.8
                            radius: theme.radius
                            color: on ? theme.colors.selection : "transparent"

                            Label {
                                id: filterLabel
                                anchors.centerIn: parent
                                text: modelData.text
                                color: parent.on ? theme.foreground : win.dim
                            }
                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: packModel.changedOnly = modelData.changedOnly
                            }
                        }
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: win.gap

            ListView {
                id: list
                objectName: "itemList"
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: packModel
                focus: backend.page === "choose"
                keyNavigationEnabled: false
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {}

                Keys.onPressed: event => {
                    const opens = event.key === Qt.Key_Right
                    if (event.key === Qt.Key_Down || event.key === Qt.Key_Up) {
                        list.currentIndex = packModel.nextShown(list.currentIndex, event.key === Qt.Key_Down ? 1 : -1)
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
                        color: list.currentIndex === row.index && list.activeFocus ? theme.colors.selection
                             : hover.containsMouse ? Qt.rgba(theme.colors.selection.r, theme.colors.selection.g, theme.colors.selection.b, 0.5)
                             : "transparent"
                    }

                    MouseArea {
                        id: hover
                        anchors.fill: parent
                        hoverEnabled: true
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

                        Label {
                            Layout.preferredWidth: win.textSize
                            text: row.kind === "item" ? "" : row.expanded ? "▾" : "▸"
                            color: win.dim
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
                            Layout.preferredWidth: implicitWidth
                            Layout.minimumWidth: Math.min(implicitWidth, win.textSize * 8)
                            text: row.label
                            elide: Text.ElideRight
                            font.pixelSize: row.group ? win.headingSize : win.textSize
                            font.weight: row.group ? Font.DemiBold : Font.Normal
                        }
                        Label {
                            visible: row.detail !== ""
                            text: row.detail
                            color: win.dim
                            font.pixelSize: win.smallSize
                        }
                        Repeater {
                            // A closed group sums up its items' tags; open, each item shows its own.
                            model: row.kind === "item" || !row.expanded ? row.tags : []
                            delegate: TagPill {
                                required property var modelData
                                kind: modelData.kind
                                count: modelData.count
                            }
                        }
                        Item { Layout.fillWidth: true }
                        Label {
                            visible: row.kind !== "item"
                            Layout.preferredWidth: win.textSize * 8
                            horizontalAlignment: Text.AlignRight
                            text: qsTr("%1 of %2").arg(row.selected).arg(row.total)
                            color: win.dim
                        }
                        Label {
                            Layout.preferredWidth: win.textSize * 7
                            horizontalAlignment: Text.AlignRight
                            text: row.size > 0 ? win.formatSize(row.size) : "–"
                            color: row.kind === "item" ? win.dim : theme.foreground
                        }
                    }
                }
            }

            ScrollView {
                id: side
                Layout.preferredWidth: Math.max(300, win.textSize * 25)
                Layout.fillHeight: true
                contentWidth: availableWidth
                clip: true

                ColumnLayout {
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
                            text: qsTr("An unfinished package from today is here. Packing carries on where it stopped, with what was chosen then.")
                        }
                        Small {
                            visible: page.pickerError !== ""
                            color: theme.colors.red
                            text: page.pickerError
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            Button {
                                text: backend.destination === "" ? qsTr("Choose a folder…") : qsTr("Change…")
                                Material.roundedScale: theme.radius
                                focusPolicy: Qt.NoFocus
                                onClicked: backend.chooseDestination()
                            }
                            Button {
                                visible: backend.unfinishedHere
                                flat: true
                                text: qsTr("Start again")
                                Material.roundedScale: theme.radius
                                focusPolicy: Qt.NoFocus
                                onClicked: backend.discardUnfinished()
                            }
                        }
                    }

                    SidePanel {
                        heading: qsTr("Encryption")

                        Switch {
                            objectName: "encryptSwitch"
                            Layout.fillWidth: true
                            text: qsTr("Encrypt this package")
                            checked: packModel.encrypted
                            focusPolicy: Qt.NoFocus
                            onToggled: packModel.encrypted = checked
                        }
                        Small {
                            visible: !packModel.encrypted && packModel.lockedCount > 0
                            color: win.dim
                            text: "  " + qsTr("Turn this on, or tick any locked item, to include the %Ln locked items: sign-ins, saved logins, keys and tokens.", "", packModel.lockedCount)
                        }
                        ColumnLayout {
                            visible: packModel.encrypted
                            Layout.fillWidth: true
                            spacing: win.textSize * 0.5

                            PasswordInput {
                                objectName: "password"
                                placeholderText: qsTr("Password")
                                onTextEdited: backend.password = text
                            }
                            PasswordInput {
                                objectName: "passwordAgain"
                                placeholderText: qsTr("Type it again")
                                onTextEdited: backend.passwordAgain = text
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
                            CheckBox {
                                id: saved
                                Layout.fillWidth: true
                                text: qsTr("I've saved this password somewhere safe")
                                checked: backend.passwordSaved
                                focusPolicy: Qt.NoFocus
                                onToggled: backend.passwordSaved = checked
                                contentItem: Label {
                                    leftPadding: saved.indicator.width + saved.spacing
                                    text: saved.text
                                    wrapMode: Text.Wrap
                                    verticalAlignment: Text.AlignVCenter
                                }
                            }
                        }
                    }

                    SidePanel {
                        heading: qsTr("Tags")

                        Repeater {
                            model: [
                                { kind: "changed", meaning: qsTr("differs from Omarchy's default") },
                                { kind: "hardware", meaning: qsTr("may not suit the new computer") },
                                { kind: "reinstall", meaning: qsTr("listed, then installed again") },
                                { kind: "handmade", meaning: qsTr("packed as files") },
                                { kind: "large", meaning: qsTr("1 GB or more") },
                                { kind: "note", meaning: qsTr("written down, not copied") },
                                { kind: "locked", meaning: qsTr("needs encryption") }
                            ]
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
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 1
            color: win.rule
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: win.gap

            Button {
                flat: true
                text: qsTr("Back")
                Material.roundedScale: theme.radius
                focusPolicy: Qt.NoFocus
                onClicked: backend.backToStart()
            }
            Label {
                objectName: "packBlocker"
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignRight
                text: backend.packBlocker
                wrapMode: Text.Wrap
            }
            Button {
                id: packButton
                objectName: "packButton"
                text: qsTr("Pack %1").arg(win.formatSize(packModel.selectedSize))
                enabled: backend.packBlocker === ""
                highlighted: true
                Material.roundedScale: theme.radius
                focusPolicy: Qt.NoFocus
                onClicked: backend.pack()
                // A highlighted button colors its caption by Material's own
                // rule, not Material.foreground, so it can't read on every accent.
                contentItem: Label {
                    text: packButton.text
                    font: packButton.font
                    color: packButton.enabled ? theme.accentForeground : win.dim
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
            }
        }
    }
}
