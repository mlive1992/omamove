import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// The first screen on either computer: what Omamove does, and the two ways in,
// each behind a single key.
Item {
    id: page

    component Way: Rectangle {
        id: way
        property string key
        property string heading
        property string body
        property bool busy: false
        signal chosen()

        Layout.fillWidth: true
        implicitHeight: content.implicitHeight + win.gap * 1.5
        radius: theme.radius
        color: area.containsMouse && way.enabled ? theme.colors.selection : "transparent"
        Accessible.role: Accessible.Button
        Accessible.name: way.heading
        Accessible.description: way.body
        Accessible.onPressAction: way.chosen()
        opacity: enabled ? 1 : 0.5

        RowLayout {
            id: content
            anchors.fill: parent
            anchors.margins: win.gap * 0.75
            spacing: win.gap

            // The key that does it, drawn as a key cap: Omarchy is driven from the keyboard.
            Rectangle {
                Layout.alignment: Qt.AlignTop
                implicitWidth: win.textSize * 3.2
                implicitHeight: win.textSize * 3.2
                radius: Math.min(4, theme.radius)
                color: "transparent"
                border.color: way.enabled ? theme.accent : win.rule
                border.width: 2

                Label {
                    anchors.centerIn: parent
                    text: way.key
                    font.pixelSize: win.headingSize
                    font.bold: true
                    color: way.enabled ? theme.accent : win.dim
                    visible: !way.busy
                }
                BusyIndicator {
                    anchors.centerIn: parent
                    width: parent.width
                    height: parent.height
                    running: way.busy
                    visible: way.busy
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 4
                Label {
                    text: way.heading
                    font.pixelSize: win.headingSize
                    font.weight: Font.DemiBold
                }
                Label {
                    Layout.fillWidth: true
                    text: way.body
                    color: win.dim
                    wrapMode: Text.Wrap
                }
            }
        }

        MouseArea {
            id: area
            anchors.fill: parent
            hoverEnabled: true
            enabled: way.enabled && !way.busy
            cursorShape: Qt.PointingHandCursor
            onClicked: way.chosen()
        }
    }

    ColumnLayout {
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.margins: win.gap * 2.5
        width: Math.min(parent.width - win.gap * 5, win.textSize * 56)
        spacing: win.gap

        Label {
            text: backend.omarchyVersion
                  ? qsTr("Omarchy %1, user %2").arg(backend.omarchyVersion).arg(backend.userName)
                  : qsTr("User %1").arg(backend.userName)
            color: win.dim
        }
        Label {
            Layout.fillWidth: true
            text: qsTr("Move to a new Omarchy install")
            font.pixelSize: win.titleSize
            font.weight: Font.DemiBold
            wrapMode: Text.Wrap
        }
        Label {
            Layout.fillWidth: true
            Layout.bottomMargin: win.gap
            text: qsTr("Pack this computer into one package on a USB stick or another disk, then open it on the new install.")
            wrapMode: Text.Wrap
        }

        Way {
            objectName: "packWay"
            key: "P"
            heading: qsTr("Pack this computer")
            body: backend.page === "scanning"
                  ? qsTr("Looking through your home folder…")
                  : qsTr("Scan what's here, choose what to bring, and write a package. Nothing on this computer is changed.")
            busy: backend.page === "scanning"
            onChosen: backend.scan()
        }
        Way {
            objectName: "restoreWay"
            key: "R"
            heading: restore.canResume ? qsTr("Carry on with the restore") : qsTr("Restore from a package")
            body: restore.canResume ? qsTr("Pick up the restore from %1 where it stopped.").arg(restore.resumeName)
                : qsTr("Open a package made on your old computer and restore it onto this fresh install, one step at a time.")
            enabled: backend.page === "start"
            onChosen: restore.canResume ? restore.resume() : restore.open()
        }
        Label {
            objectName: "openError"
            Layout.fillWidth: true
            visible: restore.openError !== ""
            text: qsTr("That package couldn't be opened: %1").arg(restore.openError)
            color: theme.colors.red
            wrapMode: Text.Wrap
        }
    }
}
