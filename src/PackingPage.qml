import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Packing, and how it ended (sketch screen 3): what's being copied, the bar,
// then a line for each group, done, under way or waiting, and the read-back.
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

    Shortcut {
        sequence: "O"
        enabled: backend.page === "packed" && !restore.active && !win.typing
        onActivated: backend.openPackageFolder()
    }

    // Time left from the speed so far, once there's enough of it to go on.
    readonly property int minutesLeft: {
        const elapsed = (now - startedAt) / 1000
        if (!running || elapsed < 5 || backend.done <= 0)
            return -1
        return Math.max(1, Math.ceil((backend.total - backend.done) / (backend.done / elapsed) / 60))
    }
    readonly property int parts: Math.max(backend.partCount, backend.partsVerified + (running ? 1 : 0))
    // Which group is being written; every one before it is done.
    readonly property int current: {
        if (backend.page === "packed")
            return backend.stages.length
        for (let i = 0; i < backend.stages.length; ++i)
            if (backend.stages[i].group === backend.workingGroup)
                return i
        return 0
    }

    // One line of the stage list: a mark, what it is, and how it stands.
    component Stage: ColumnLayout {
        id: stage
        property string label
        property string stand   // "done", "now", "waiting", "stopped" or "failed"
        property string detail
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
                Layout.preferredWidth: win.textSize
                text: stage.stand === "done" ? "✓" : stage.stand === "now" ? "▸"
                    : stage.stand === "failed" || stage.stand === "stopped" ? "✗" : "·"
                color: stage.stand === "done" ? theme.colors.green
                     : stage.stand === "failed" ? theme.colors.red
                     : stage.stand === "now" ? theme.accent : win.dim
            }
            Label {
                Layout.fillWidth: true
                text: stage.label
                elide: Text.ElideRight
                color: stage.stand === "done" ? theme.colors.green
                     : stage.stand === "now" ? theme.foreground : win.dim
            }
            Label {
                Layout.preferredWidth: win.textSize * 18
                text: stage.detail
                elide: Text.ElideRight
                color: win.dim
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        ScrollView {
            id: scroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth

            ColumnLayout {
                // A readable column, centred when the window is wider than it.
                width: Math.min(scroll.availableWidth - win.gap * 3.2, win.textSize * 78)
                x: Math.round((scroll.availableWidth - width) / 2)
                // In the middle of the page while it fits, from the top once it doesn't.
                y: Math.max(win.gap * 1.4, Math.round((scroll.availableHeight - height) / 2))
                spacing: win.gap * 0.8

                Label {
                    Layout.fillWidth: true
                    font.pixelSize: win.titleSize
                    font.weight: Font.DemiBold
                    wrapMode: Text.Wrap
                    text: backend.page === "packed" ? qsTr("Packed")
                        : backend.page === "stopped" ? qsTr("Packing stopped")
                        : backend.page === "failed" ? qsTr("Packing failed")
                        : qsTr("Packing…")
                }

                // What's being copied, and how far it has got.
                RowLayout {
                    Layout.fillWidth: true
                    spacing: win.gap
                    Label {
                        objectName: "packingStatus"
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        color: backend.page === "failed" ? theme.colors.red : theme.foreground
                        text: backend.page === "packed" ? qsTr("%1 written, and every part read back and checked.").arg(win.formatSize(backend.packageSize))
                            : backend.page === "stopped" ? qsTr("Pack again to the same folder today to carry on from the last checked part.")
                            : backend.page === "failed" ? backend.error
                            : backend.working !== "" ? qsTr("Copying %1").arg(backend.working)
                            : qsTr("Getting ready…")
                    }
                    Label {
                        visible: backend.page !== "packed"
                        color: win.dim
                        text: page.minutesLeft > 0
                              ? qsTr("%1 of %2 · about %Ln min left", "", page.minutesLeft).arg(win.formatSize(backend.done)).arg(win.formatSize(backend.total))
                              : qsTr("%1 of %2").arg(win.formatSize(backend.done)).arg(win.formatSize(backend.total))
                    }
                }
                Rectangle {
                    Layout.fillWidth: true
                    visible: backend.page !== "packed"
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

                ColumnLayout {
                    objectName: "stages"
                    Layout.fillWidth: true
                    spacing: 0

                    Repeater {
                        model: backend.stages
                        delegate: Stage {
                            required property var modelData
                            required property int index
                            label: modelData.label
                            stand: index < page.current ? "done"
                                 : index > page.current ? "waiting"
                                 : page.running ? "now"
                                 : backend.page === "failed" ? "failed" : "stopped"
                            detail: stand === "done" ? qsTr("done")
                                  : stand === "now" ? qsTr("part %1 of %2").arg(Math.min(backend.partsVerified + 1, page.parts)).arg(page.parts)
                                  : stand === "waiting" ? qsTr("waiting")
                                  : stand === "failed" ? qsTr("failed") : qsTr("stopped")
                        }
                    }
                    Stage {
                        label: qsTr("Read back and check every part")
                        stand: backend.page === "packed" ? "done" : backend.partsVerified > 0 && page.running ? "now" : "waiting"
                        detail: backend.page === "packed" ? qsTr("done")
                              : qsTr("%1 of %2 checked").arg(backend.partsVerified).arg(page.parts)
                    }
                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: 1
                        color: win.rule
                    }
                }

                // Where it is, and what to do with it on the other computer.
                ColumnLayout {
                    objectName: "nextSteps"
                    Layout.fillWidth: true
                    visible: backend.packagePath !== "" && backend.page === "packed"
                    spacing: win.textSize * 0.6
                    Label {
                        Layout.fillWidth: true
                        text: backend.packagePath
                        elide: Text.ElideMiddle
                        font.weight: Font.DemiBold
                    }
                    Label {
                        Layout.topMargin: win.textSize * 0.6
                        text: qsTr("On the new computer")
                        font.pixelSize: win.headingSize
                        font.weight: Font.DemiBold
                    }
                    Repeater {
                        model: [qsTr("Connect this drive, or copy the whole folder over."),
                                qsTr("Install Omamove and choose “Restore from a package”."),
                                qsTr("Open the .omamove file in the folder.")]
                               .concat(packModel.encrypted ? [qsTr("Type the package's password.")] : [])
                        delegate: RowLayout {
                            required property string modelData
                            required property int index
                            Layout.fillWidth: true
                            spacing: win.textSize * 0.6
                            Label {
                                Layout.alignment: Qt.AlignTop
                                text: Number(index + 1).toLocaleString(Qt.locale(), 'f', 0)
                                color: theme.accent
                            }
                            Label {
                                Layout.fillWidth: true
                                text: modelData
                                wrapMode: Text.Wrap
                            }
                        }
                    }
                }

                // What couldn't come along, in a box of its own.
                Rectangle {
                    Layout.fillWidth: true
                    visible: backend.skipped.length > 0
                    implicitHeight: skippedText.implicitHeight + win.textSize * 1.4
                    color: win.chrome
                    border.color: win.rule
                    radius: Math.min(4, theme.radius)
                    Label {
                        id: skippedText
                        anchors.fill: parent
                        anchors.margins: win.textSize * 0.7
                        wrapMode: Text.Wrap
                        color: win.dim
                        font.pixelSize: win.smallSize
                        text: qsTr("Skipped %Ln items you can review later: %1", "", backend.skipped.length)
                              .arg(backend.skipped.slice(0, 8).join(", ") + (backend.skipped.length > 8 ? ", …" : ""))
                    }
                }

                Label {
                    Layout.fillWidth: true
                    visible: page.running
                    wrapMode: Text.Wrap
                    color: win.dim
                    text: qsTr("You can keep working. Closing the window keeps packing in the background.")
                }
                Item { implicitHeight: win.gap }
            }
        }

        BottomBar {
            OutlineButton {
                objectName: "stopButton"
                visible: page.running
                text: qsTr("Stop")
                onClicked: backend.stop()
            }
            ActionButton {
                visible: !page.running
                text: backend.page === "packed" ? qsTr("Pack again") : qsTr("Back to the list")
                onClicked: backend.backToStart()
            }
            Item { Layout.fillWidth: true }
            Label {
                visible: page.running
                text: qsTr("Nothing on this computer is being changed")
                color: win.dim
            }
            ActionButton {
                objectName: "openFolderButton"
                visible: backend.page === "packed"
                main: true
                text: qsTr("Open folder (O)")
                onClicked: backend.openPackageFolder()
            }
            ActionButton {
                visible: !page.running
                text: qsTr("Quit")
                onClicked: Qt.quit()
            }
        }
    }
}
