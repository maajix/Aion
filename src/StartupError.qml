import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ApplicationWindow {
    id: window
    visible: true
    width: 480
    height: 240
    minimumWidth: 360
    minimumHeight: 220
    title: qsTr("Aion")
    required property string message

    ColumnLayout {
        anchors.centerIn: parent
        width: Math.min(parent.width - 64, 400)
        spacing: 16
        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            text: qsTr("Could not open Aion")
            font.pixelSize: 20
            font.weight: Font.DemiBold
        }
        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            text: window.message
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: palette.windowText
        }
        Button {
            Layout.alignment: Qt.AlignHCenter
            text: qsTr("Close")
            onClicked: window.close()
        }
    }
}
