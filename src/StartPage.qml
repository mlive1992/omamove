import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// The first screen on either computer (sketch screen 1): what Omamove does, and
// the two ways in, side by side, each with its button and its key.
Item {
    id: page

    readonly property var last: restore.lastRestore

    component Way: Rectangle {
        id: way
        property string arrow
        property string heading
        property string body
        property string action
        property bool main: false
        signal chosen()

        Layout.fillWidth: true
        Layout.preferredWidth: 1
        // As tall as its words need; the row then stretches both to the taller one, buttons level.
        Layout.fillHeight: true
        implicitHeight: column.implicitHeight + column.anchors.margins * 2
        radius: theme.radius
        color: theme.light ? Qt.darker(theme.background, 1.02) : Qt.darker(theme.background, 1.12)
        border.color: main && enabled ? theme.accent : win.rule
        opacity: enabled ? 1 : 0.5
        Accessible.role: Accessible.Grouping
        Accessible.name: way.heading

        ColumnLayout {
            id: column
            anchors.fill: parent
            anchors.margins: win.gap * 1.1
            spacing: win.textSize * 0.9

            Label {
                // A fixed line, so both cards' words start level whatever the arrow's shape.
                Layout.preferredHeight: Math.round(win.titleSize * 1.6)
                verticalAlignment: Text.AlignVCenter
                text: way.arrow
                color: theme.accent
                font.pixelSize: Math.round(win.titleSize * 1.2)
            }
            Label {
                Layout.fillWidth: true
                text: way.heading
                font.weight: Font.DemiBold
                wrapMode: Text.Wrap
            }
            Label {
                Layout.fillWidth: true
                text: way.body
                color: win.dim
                wrapMode: Text.Wrap
            }
            Item { Layout.fillHeight: true }
            Button {
                id: button
                HoverHandler { cursorShape: Qt.PointingHandCursor }
                text: way.action
                enabled: way.enabled
                highlighted: way.main
                Material.roundedScale: theme.radius
                onClicked: way.chosen()
                // A highlighted button colors its caption by Material's own rule; this one reads on any accent.
                contentItem: Label {
                    text: button.text
                    font: button.font
                    color: button.highlighted && button.enabled ? theme.accentForeground : theme.foreground
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
            }
        }
    }

    // A readable column, in the middle of the page while it fits.
    ColumnLayout {
        y: Math.max(win.gap * 1.6, Math.round((parent.height - height) / 2))
        width: Math.min(parent.width - win.gap * 3.2, win.textSize * 78)
        x: Math.round((parent.width - width) / 2)
        spacing: win.gap

        Label {
            Layout.fillWidth: true
            text: qsTr("Move to a new Omarchy install")
            font.pixelSize: win.titleSize
            font.weight: Font.DemiBold
            wrapMode: Text.Wrap
        }
        Label {
            Layout.fillWidth: true
            text: qsTr("Pack this computer into one package on a USB stick or another disk, then open it on the new install.")
            color: win.dim
            wrapMode: Text.Wrap
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: win.gap * 0.4
            spacing: win.gap * 0.8

            Way {
                objectName: "packWay"
                main: true
                arrow: "⇧"
                heading: qsTr("Pack this computer")
                body: backend.page === "scanning"
                      ? qsTr("Looking through your home folder…")
                      : qsTr("Scan what's here, choose what to bring, and write a package. Nothing on this computer is changed or deleted.")
                action: backend.page === "scanning" ? qsTr("Scanning…") : qsTr("Start scan (P)")
                enabled: backend.page === "start"
                onChosen: backend.scan()
            }
            Way {
                objectName: "restoreWay"
                arrow: "⇩"
                heading: restore.canResume ? (page.last.finished ? qsTr("Look at the last restore") : qsTr("Carry on with the restore"))
                                           : qsTr("Restore from a package")
                body: restore.canResume
                      ? (page.last.finished ? qsTr("See what the restore of %1 did, or undo it.").arg(restore.resumeName)
                                            : qsTr("Pick up the restore from %1 where it stopped.").arg(restore.resumeName))
                      : qsTr("Open a package, choose what to restore, and go step by step. A snapshot and an undo are made first.")
                action: restore.canResume ? (page.last.finished ? qsTr("Open it (R)") : qsTr("Carry on (R)")) : qsTr("Open package… (R)")
                enabled: backend.page === "start"
                onChosen: restore.canResume ? restore.resume() : restore.open()
            }
        }

        Label {
            objectName: "openError"
            Layout.fillWidth: true
            visible: restore.openError !== ""
            text: qsTr("That package couldn't be opened: %1").arg(restore.openError)
            color: theme.colors.red
            wrapMode: Text.Wrap
        }
        Label {
            objectName: "lastRestore"
            Layout.fillWidth: true
            Layout.topMargin: win.gap * 0.4
            color: win.dim
            wrapMode: Text.Wrap
            text: page.last.name === undefined ? qsTr("Last restore on this machine: none.")
                : page.last.finished
                  ? qsTr("Last restore on this machine: %1, %2. Undo is available until you remove it.")
                        .arg(page.last.name).arg(page.last.date.toLocaleDateString(Qt.locale(), "d MMM yyyy"))
                  : qsTr("Last restore on this machine: %1, stopped at a step on %2.")
                        .arg(page.last.name).arg(page.last.date.toLocaleDateString(Qt.locale(), "d MMM yyyy"))
        }
    }
}
