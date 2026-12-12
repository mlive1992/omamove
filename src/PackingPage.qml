import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Packing, and how it ended (sketch screen 3). The parts are the one bold
// thing here: each box fills as it is written and gets a tick once read back.
Item {
    id: page
    readonly property bool running: backend.page === "packing"
    property double startedAt: 0
    property double now: 0

    Connections {
        target: backend
        function onPageChanged() {
            if (backend.page === "packing")
                page.startedAt = Date.now()
        }
        function onProgressChanged() { page.now = Date.now() }
    }

    // Time left from the speed so far, once there's enough of it to go on.
    readonly property int minutesLeft: {
        const elapsed = (now - startedAt) / 1000
        if (!running || elapsed < 5 || backend.done <= 0)
            return -1
        return Math.max(1, Math.ceil((backend.total - backend.done) / (backend.done / elapsed) / 60))
    }
    readonly property int parts: Math.max(backend.partCount, backend.partsVerified + (running ? 1 : 0))

    ColumnLayout {
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.margins: win.gap * 2
        width: Math.min(parent.width - win.gap * 4, win.textSize * 64)
        spacing: win.gap * 0.8

        Label {
            Layout.fillWidth: true
            font.pixelSize: win.titleSize
            font.weight: Font.DemiBold
            wrapMode: Text.Wrap
            text: backend.page === "packed" ? qsTr("Packed")
                : backend.page === "stopped" ? qsTr("Packing stopped")
                : backend.page === "failed" ? qsTr("Packing failed")
                : qsTr("Packing")
        }
        Label {
            objectName: "packingStatus"
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: backend.page === "failed" ? theme.colors.red : theme.foreground
            text: backend.page === "packed" ? qsTr("Everything was written and read back. Take the folder below to the new computer.")
                : backend.page === "stopped" ? qsTr("Pack again to the same folder today to carry on from the last checked part.")
                : backend.page === "failed" ? backend.error
                : backend.working !== "" ? qsTr("Copying %1").arg(backend.working)
                : qsTr("Getting ready…")
        }

        // Bytes copied, as a bar and in words.
        ColumnLayout {
            Layout.fillWidth: true
            visible: backend.page !== "packed"
            spacing: 6
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: Math.round(win.textSize * 0.5)
                radius: Math.min(2, theme.radius)
                color: win.rule
                Rectangle {
                    width: parent.width * (backend.total > 0 ? Math.min(1, backend.done / backend.total) : 0)
                    height: parent.height
                    radius: parent.radius
                    color: backend.page === "failed" ? theme.colors.red : theme.accent
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Label {
                    text: qsTr("%1 of %2").arg(win.formatSize(backend.done)).arg(win.formatSize(backend.total))
                    color: win.dim
                }
                Item { Layout.fillWidth: true }
                Label {
                    visible: page.minutesLeft > 0
                    text: qsTr("About %Ln minutes left", "", page.minutesLeft)
                    color: win.dim
                }
            }
        }

        Label {
            Layout.topMargin: win.gap * 0.5
            text: qsTr("Parts")
            font.pixelSize: win.headingSize
            font.weight: Font.DemiBold
        }
        Flow {
            objectName: "parts"
            Layout.fillWidth: true
            spacing: win.textSize * 0.6

            Repeater {
                model: page.parts
                delegate: Rectangle {
                    id: part
                    required property int index
                    readonly property bool checked: index < backend.partsVerified
                    readonly property bool current: page.running && index === backend.partsVerified
                    // Roughly how full the part being written is; read back, it is full.
                    readonly property real fill: checked ? 1
                        : current ? Math.max(0, Math.min(1, (backend.done - index * backend.partSize) / backend.partSize)) : 0

                    width: win.textSize * 4.2
                    height: win.textSize * 4.2
                    radius: Math.min(4, theme.radius)
                    color: "transparent"
                    border.color: checked || current ? theme.accent : win.rule
                    border.width: current ? 2 : 1
                    clip: true

                    Rectangle {
                        anchors.bottom: parent.bottom
                        width: parent.width
                        height: parent.height * part.fill
                        color: part.checked ? theme.accent
                             : Qt.rgba(theme.accent.r, theme.accent.g, theme.accent.b, 0.35)
                        Behavior on height { NumberAnimation { duration: 300 } }
                    }
                    Label {
                        anchors.centerIn: parent
                        text: part.checked ? "✓" : (part.index + 1).toLocaleString(Qt.locale(), 'f', 0)
                        color: part.checked ? theme.accentForeground : win.dim
                        font.pixelSize: part.checked ? win.headingSize : win.textSize
                        font.bold: part.checked
                    }
                }
            }
        }
        Label {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: win.dim
            text: qsTr("%1 of %Ln parts written and read back", "", page.parts).arg(backend.partsVerified)
        }

        Label {
            Layout.fillWidth: true
            Layout.topMargin: win.gap * 0.5
            visible: backend.packagePath !== "" && backend.page !== "failed"
            text: backend.packagePath
            elide: Text.ElideMiddle
            font.weight: Font.DemiBold
        }

        ColumnLayout {
            Layout.fillWidth: true
            visible: backend.skipped.length > 0
            spacing: 4
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: theme.colors.yellow
                text: qsTr("%Ln files couldn't be read or kept changing, and are not in the package:", "", backend.skipped.length)
            }
            Repeater {
                model: backend.skipped.slice(0, 8)
                delegate: Label {
                    required property string modelData
                    Layout.fillWidth: true
                    text: modelData
                    elide: Text.ElideMiddle
                    color: win.dim
                    font.pixelSize: win.smallSize
                }
            }
            Label {
                visible: backend.skipped.length > 8
                text: qsTr("and %Ln more", "", backend.skipped.length - 8)
                color: win.dim
                font.pixelSize: win.smallSize
            }
        }

        Label {
            Layout.fillWidth: true
            Layout.topMargin: win.gap * 0.5
            visible: page.running
            wrapMode: Text.Wrap
            color: win.dim
            text: qsTr("You can keep working. Closing the window keeps packing in the background. Nothing on this computer is being changed.")
        }

        RowLayout {
            Layout.topMargin: win.gap * 0.5
            spacing: win.gap * 0.5
            Button {
                objectName: "stopButton"
                visible: page.running
                text: qsTr("Stop")
                Material.roundedScale: theme.radius
                onClicked: backend.stop()
            }
            Button {
                visible: !page.running
                text: backend.page === "packed" ? qsTr("Pack again") : qsTr("Back to the list")
                Material.roundedScale: theme.radius
                onClicked: backend.backToStart()
            }
            Button {
                visible: !page.running
                flat: true
                text: qsTr("Quit")
                Material.roundedScale: theme.radius
                onClicked: Qt.quit()
            }
        }
    }
}
