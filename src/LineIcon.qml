import QtQuick
import QtQuick.Shapes
import "IconPaths.mjs" as Icons
import aion

Item {
    id: icon
    property string name
    property color ink: Theme.iconDefault
    property real strokeWidth: 1.6
    implicitWidth: 18
    implicitHeight: 18

    Shape {
        width: 24; height: 24
        scale: icon.width / 24
        transformOrigin: Item.TopLeft
        preferredRendererType: Shape.CurveRenderer
        ShapePath {
            strokeColor: icon.ink
            strokeWidth: icon.strokeWidth
            fillColor: icon.name === "play" || icon.name === "pause" ? icon.ink : "transparent"
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: Icons.paths[icon.name] || "" }
        }
    }
}
