import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window

ColumnLayout {
    id: notes
    property alias text: body.text
    property string hint: qsTr("Notes")
    property alias editor: body
    signal escapePressed()

    RowLayout {
        Layout.fillWidth: true
        spacing: 2
        Label {
            text: qsTr("Text")
            color: notes.palette.midlight
            font.pixelSize: 11
            Layout.leftMargin: 6
            Layout.rightMargin: 8
        }
        Repeater {
            model: [
                {label: "B", style: "bold", name: qsTr("Bold")},
                {label: "I", style: "italic", name: qsTr("Italic")},
                {label: "S", style: "strike", name: qsTr("Strikethrough")},
                {label: "</>", style: "mono", name: qsTr("Code style")},
                {label: "↗", style: "link", name: qsTr("Link")},
                {label: "•≡", style: "bullets", name: qsTr("Bulleted list")},
                {label: "1≡", style: "numbers", name: qsTr("Numbered list")},
                {label: "☑", style: "checklist", name: qsTr("Checklist")},
                {label: "—", style: "divider", name: qsTr("Divider")}
            ]
            delegate: PlannerButton {
                required property var modelData
                text: modelData.label
                quiet: true
                implicitHeight: 30
                Accessible.name: modelData.name
                focusPolicy: Qt.NoFocus
                onClicked: {
                    if (modelData.style === "link") { linkPopup.open(); return }
                    planner.formatNote(body.textDocument, body.selectionStart, body.selectionEnd, modelData.style)
                    body.forceActiveFocus()
                }
            }
        }
    }
    Popup {
        id: linkPopup
        y: 36
        width: 280
        padding: 8
        background: Rectangle {
            radius: 8
            color: notes.palette.alternateBase
            border.width: 1
            border.color: notes.palette.window.hslLightness < 0.5 ? "#26ffffff" : "#22000000"
        }
        enter: Transition {
            enabled: !(Window.window && Window.window.reduceMotion)
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 150; easing.type: Easing.BezierSpline; easing.bezierCurve: [0.23, 1, 0.32, 1] }
        }
        exit: Transition {
            enabled: !(Window.window && Window.window.reduceMotion)
            NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 100; easing.type: Easing.BezierSpline; easing.bezierCurve: [0.23, 1, 0.32, 1] }
        }
        onAboutToShow: { linkField.text = "https://"; linkField.selectAll() }
        onOpened: linkField.forceActiveFocus()
        contentItem: TextField {
            id: linkField
            placeholderText: qsTr("Paste a link")
            onAccepted: {
                const url = text.trim()
                if (url && url !== "https://")
                    planner.formatNote(body.textDocument, body.selectionStart, body.selectionEnd, "link:" + url)
                linkPopup.close()
                body.forceActiveFocus()
            }
        }
    }
    Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: notes.palette.window.hslLightness < 0.5 ? "#36363d" : "#14000000" }
    ScrollView {
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.minimumHeight: 65
        clip: true
        TextArea {
            id: body
            textFormat: TextEdit.RichText
            wrapMode: TextEdit.Wrap
            persistentSelection: true
            color: notes.palette.windowText
            selectionColor: "#755939"
            selectedTextColor: "#ffffff"
            placeholderText: notes.hint
            placeholderTextColor: notes.palette.midlight
            Accessible.name: placeholderText
            background: null
            Keys.onEscapePressed: notes.escapePressed()
            onLinkActivated: link => Qt.openUrlExternally(link)
            TapHandler {
                onTapped: point => {
                    const pos = body.positionAt(point.position.x, point.position.y)
                    if (point.position.x < 32)
                        planner.toggleCheck(body.textDocument, pos)
                }
            }
        }
    }
}
