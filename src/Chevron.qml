import QtQuick
import QtQuick.Shapes

// The open-or-closed mark beside a group: a drawn chevron, so it keeps its weight at any text size.
Item {
    id: chevron
    property bool open: false
    property color color: win.dim

    implicitWidth: win.textSize
    implicitHeight: win.textSize
    // Points the way the line reads when closed, down when open.
    rotation: open ? 90 : LayoutMirroring.enabled ? 180 : 0
    Behavior on rotation { NumberAnimation { duration: 120 } }

    Shape {
        anchors.centerIn: parent
        width: chevron.width * 0.5
        height: chevron.height * 0.7
        preferredRendererType: Shape.CurveRenderer
        ShapePath {
            strokeColor: chevron.color
            strokeWidth: Math.max(1.5, win.textSize / 9)
            fillColor: "transparent"
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            startX: 0; startY: 0
            PathLine { x: chevron.width * 0.5; y: chevron.height * 0.35 }
            PathLine { x: 0; y: chevron.height * 0.7 }
        }
    }
}
