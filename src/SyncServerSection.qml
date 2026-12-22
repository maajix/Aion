import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import aion

// Settings surface for the LAN sync relay (issue #35): pairing by address and
// one-time code, then a live status line with a manual "sync now". Colours all
// resolve through Theme roles; the only motion is the focus ring's colour.
ColumnLayout {
    id: syncSection
    required property var engine

    property string pairMessage
    property bool pairOk: false
    // Re-evaluates the "… ago" status every so often while the page is shown.
    property int clockTick: 0

    readonly property string statusText: {
        syncSection.clockTick
        if (engine.state === "syncing")
            return qsTr("Syncing…")
        if (engine.conflictPossible)
            return qsTr("Conflict possible")
        if (engine.state === "offline")
            return qsTr("Offline")
        if (engine.state === "error")
            return engine.errorText
        if (engine.lastSyncMs > 0)
            return qsTr("Synced · %1 ago").arg(relativeTime(engine.lastSyncMs))
        return qsTr("Waiting for the first sync")
    }
    readonly property color statusInk: {
        if (engine.state === "error")
            return Theme.dangerText
        if (engine.conflictPossible)
            return Theme.warnText
        if (engine.state === "offline")
            return Theme.textTertiary
        return Theme.textSecondary
    }

    function relativeTime(ms) {
        const seconds = Math.max(0, Math.round((Date.now() - ms) / 1000))
        if (seconds < 60) return qsTr("%1 s").arg(seconds)
        const minutes = Math.floor(seconds / 60)
        if (minutes < 60) return qsTr("%1 min").arg(minutes)
        const hours = Math.floor(minutes / 60)
        if (hours < 24) return qsTr("%1 h").arg(hours)
        return qsTr("%1 d").arg(Math.floor(hours / 24))
    }

    component Field: Rectangle {
        id: field
        property alias text: input.text
        property alias validator: input.validator
        property alias inputMethodHints: input.inputMethodHints
        property string placeholder
        signal entered()
        implicitHeight: 34
        radius: 5
        color: Theme.surfaceInset
        border.color: input.activeFocus ? Theme.accent : Theme.borderInput
        // A field's border is its focus indicator — colour only, never width.
        Behavior on border.color { enabled: !Motion.reduceMotion; ColorAnimation { duration: Motion.fast } }
        TextInput {
            id: input
            anchors.fill: parent
            anchors.leftMargin: 10
            anchors.rightMargin: 10
            verticalAlignment: TextInput.AlignVCenter
            color: Theme.textPrimary
            selectionColor: Theme.accentSoft
            selectedTextColor: Theme.textPrimary
            font.pixelSize: 13
            clip: true
            selectByMouse: true
            onAccepted: field.entered()
        }
        Text {
            anchors.verticalCenter: parent.verticalCenter
            anchors.left: parent.left
            anchors.leftMargin: 10
            text: field.placeholder
            visible: !input.text && !input.activeFocus
            color: Theme.placeholderText
            font.pixelSize: 13
        }
    }

    // ------------------------------------------------------------------ pairing
    ColumnLayout {
        visible: !syncSection.engine.paired
        spacing: 0

        Label {
            Layout.fillWidth: true
            Layout.bottomMargin: 12
            text: qsTr("Keep this device in sync with your other Aion devices through a small relay in your network — the server only hands changes over, every device keeps its own copy.")
            color: Theme.textSecondary
            wrapMode: Text.WordWrap
            font.pixelSize: 12
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.bottomMargin: 8
            spacing: 10
            Field {
                id: addressField
                Layout.fillWidth: true
                placeholder: "https://192.168.1.5:8443"
                Accessible.name: qsTr("Sync server address")
            }
            PlannerButton {
                id: pairingButton
                text: qsTr("Pair")
                enabled: addressField.text.trim().length > 0 && codeField.text.length === 6
                    && !pairing
                property bool pairing: false
                onClicked: {
                    pairing = true
                    syncSection.pairMessage = ""
                    syncSection.engine.pair(addressField.text.trim(), codeField.text,
                                            syncSection.engine.suggestedDeviceName())
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Field {
                id: codeField
                Layout.preferredWidth: 96
                placeholder: qsTr("Code")
                inputMethodHints: Qt.ImhDigitsOnly
                // Six digits — leading zeros are meaningful in relay codes.
                validator: RegularExpressionValidator { regularExpression: /^\d{0,6}$/ }
                Accessible.name: qsTr("One-time pairing code")
            }
            Label {
                Layout.fillWidth: true
                text: qsTr("Start `aion-syncserver` and type the six-digit code it prints.")
                color: Theme.textTertiary
                wrapMode: Text.WordWrap
                font.pixelSize: 12
            }
        }

        Label {
            Layout.fillWidth: true
            Layout.topMargin: 8
            text: qsTr("No build on hand? The relay is also a standalone download on the Aion releases page — it runs without Aion or Qt installed on that machine.")
            color: Theme.textTertiary
            wrapMode: Text.WordWrap
            font.pixelSize: 12
        }

        Label {
            visible: syncSection.pairMessage.length > 0
            Layout.fillWidth: true
            Layout.topMargin: 10
            text: syncSection.pairMessage
            color: syncSection.pairOk ? Theme.textSecondary : Theme.dangerText
            wrapMode: Text.WordWrap
            font.pixelSize: 12
        }
    }

    // ------------------------------------------------------------------ paired
    ColumnLayout {
        visible: syncSection.engine.paired
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Label {
                Layout.fillWidth: true
                text: syncSection.statusText
                color: syncSection.statusInk
                wrapMode: Text.WordWrap
                font.pixelSize: 13
                Accessible.name: syncSection.statusText
            }
            PlannerButton {
                text: qsTr("Sync now")
                enabled: syncSection.engine.state !== "syncing"
                onClicked: syncSection.engine.syncNow()
            }
        }

        Label {
            objectName: "syncHeldBackNotice"
            visible: syncSection.engine.existingDataHeldBack
            Layout.topMargin: 8
            Layout.fillWidth: true
            text: qsTr("This device's existing entries predate the pairing and stay on this device — they are not uploaded, because the server already holds data from other devices. New and changed entries sync normally.")
            color: Theme.warnText
            wrapMode: Text.WordWrap
            font.pixelSize: 12
        }

        // Issue #63: hold-back marking failed — pre-pairing rows are neither held nor announced,
        // the one state that must never pass unseen. pairMessage (unpaired column) and errorText
        // (state=="error" only) both miss it, so the paired section owns this danger line; the
        // engine persists the flag, so it survives restarts until unpair().
        Label {
            objectName: "syncHoldbackFailureNotice"
            visible: syncSection.engine.holdbackFailed
            Layout.topMargin: 8
            Layout.fillWidth: true
            text: qsTr("Existing local data could not be protected — unpair and try again.")
            color: Theme.dangerText
            wrapMode: Text.WordWrap
            font.pixelSize: 12
        }

        Label {
            visible: syncSection.engine.pendingCount > 0 && syncSection.engine.state === "offline"
            Layout.topMargin: 4
            Layout.fillWidth: true
            text: qsTr("Changes are held on this device until the server can be reached.")
            color: Theme.textTertiary
            wrapMode: Text.WordWrap
            font.pixelSize: 12
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 14
            spacing: 10
            Label {
                Layout.fillWidth: true
                text: qsTr("Paired with %1").arg(syncSection.engine.serverAddress)
                color: Theme.textTertiary
                elide: Text.ElideMiddle
                font.pixelSize: 12
            }
            PlannerButton {
                text: qsTr("Unpair")
                tone: "danger"
                onClicked: syncSection.engine.unpair()
            }
        }
    }

    Timer {
        interval: 10000
        running: syncSection.visible && syncSection.engine.paired
        repeat: true
        onTriggered: syncSection.clockTick += 1
    }

    Connections {
        target: syncSection.engine
        function onPairFinished(ok, message) {
            pairingButton.pairing = false
            syncSection.pairOk = ok
            syncSection.pairMessage = message
            if (ok)
                codeField.text = ""
        }
    }
}
