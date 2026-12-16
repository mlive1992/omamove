import QtQuick
import QtQuick.Shapes

// An arrow out of a tray, or into one: drawn, so both have the same size and weight.
Item {
    id: icon
    property bool into: false
    property color color: theme.accent

    implicitWidth: win.textSize * 2.2
    implicitHeight: implicitWidth

    component Line: ShapePath {
        strokeColor: icon.color
        strokeWidth: Math.max(1.5, win.textSize / 7)
        fillColor: "transparent"
        capStyle: ShapePath.RoundCap
        joinStyle: ShapePath.RoundJoin
    }
    Shape {
        anchors.fill: parent
        preferredRendererType: Shape.CurveRenderer
        Line {
            startX: icon.width * 0.1; startY: icon.height * 0.62
            PathLine { x: icon.width * 0.1; y: icon.height * 0.9 }
            PathLine { x: icon.width * 0.9; y: icon.height * 0.9 }
            PathLine { x: icon.width * 0.9; y: icon.height * 0.62 }
        }
    }
    Shape {
        width: parent.width
        height: parent.height * 0.75
        rotation: icon.into ? 180 : 0
        preferredRendererType: Shape.CurveRenderer
        Line {
            startX: icon.width * 0.5; startY: icon.height * 0.65
            PathLine { x: icon.width * 0.5; y: icon.height * 0.1 }
        }
        Line {
            startX: icon.width * 0.28; startY: icon.height * 0.32
            PathLine { x: icon.width * 0.5; y: icon.height * 0.1 }
            PathLine { x: icon.width * 0.72; y: icon.height * 0.32 }
        }
    }
}
