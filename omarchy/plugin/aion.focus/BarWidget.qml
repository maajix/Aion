// Aion Focus — Omarchy shell plugin for the Aion planner (issue #79).
//
// Bar: while a focus session runs it shows the task title and the elapsed time
// ("Write report 0:23"); otherwise the count of open tasks today. One long-lived
// `aion watch --json` process feeds every update; when Aion is closed the widget
// goes quiet and retries. Click opens a card with quick add, today's list (check
// off, start focus), Stop/Finish for the running session, and Open Aion.
//
// Every action runs `aion` with its arguments as a list — nothing is ever
// interpolated into a shell string. Titles reach sinks through plain(), which
// neutralises markup for components whose Text format the plugin cannot set.
import QtQuick
import Quickshell.Io
import qs.Commons
import qs.Commons as Commons
import qs.Ui

BarWidget {
  id: root
  moduleName: "aion.focus"
  implicitWidth: button.implicitWidth
  implicitHeight: button.implicitHeight

  property var snapshot: null      // last `status` object from the watch stream
  property var todayTasks: []      // [{id, title, goal, done}]
  property bool connected: false
  property int nowSeconds: Math.floor(Date.now() / 1000)
  property bool popupOpen: false

  function close() { popupOpen = false }

  Translations { id: strings; directory: Qt.resolvedUrl("i18n") }

  // WidgetButton paints its text with a format we cannot choose, so markup from
  // task titles is neutralised before it gets there. Our own Text items use
  // textFormat: Text.PlainText and take the raw value.
  function plain(value) {
    return String(value ?? "").replace(/</g, "\u2039").replace(/>/g, "\u203a")
  }

  // Translations.t() hands back plain JS strings, so %1/%2 are filled here.
  function format(template) {
    var out = String(template)
    for (var i = 1; i < arguments.length; i++)
      out = out.split("%" + i).join(String(arguments[i]))
    return out
  }

  readonly property var focusActive:
    snapshot && snapshot.active && Object.keys(snapshot.active).length > 0 ? snapshot.active : null
  readonly property bool focusing: focusActive !== null

  function elapsedText() {
    if (!focusing)
      return ""
    const started = Number(focusActive.started ?? 0)
    const secs = Math.max(0, started > 0 ? nowSeconds - started : Number(focusActive.elapsedSeconds ?? 0))
    const h = Math.floor(secs / 3600), m = Math.floor((secs % 3600) / 60), s = secs % 60
    return h > 0 ? h + ":" + pad2(m) + ":" + pad2(s) : m + ":" + pad2(s)
  }

  // QV4 in Qt 6.8 has no String.prototype.padStart / trimEnd, and values arriving
  // from C++ are QString-backed, so keep to plain string building and regexes.
  function pad2(n) { return (n < 10 ? "0" : "") + n }

  function shortTitle(value, limit) {
    const t = plain(value)
    return t.length > limit ? t.slice(0, Math.max(1, limit - 1)).replace(/\s+$/, "") + "\u2026" : t
  }

  // Planner::changed fires per data change, not per second — tick locally so the
  // bar counts up while focus runs.
  Timer {
    interval: 1000
    repeat: true
    triggeredOnStart: true
    running: root.focusing
    onTriggered: root.nowSeconds = Math.floor(Date.now() / 1000)
  }

  // ---- data: one long-lived watch stream ------------------------------------
  Process {
    id: watch
    command: ["aion", "watch", "--json"]
    stdout: SplitParser {
      onRead: line => { if (line && line.trim() !== "") root.apply(line) }
    }
    onExited: reconnect.restart()
  }
  Timer { id: reconnect; interval: 5000; onTriggered: watch.running = true }
  Component.onCompleted: watch.running = true

  function apply(line) {
    try {
      const event = JSON.parse(line)
      if (!event || typeof event !== "object" || !event.status)
        return
      snapshot = event.status
      const tasks = Array.isArray(event.today) ? event.today : []
      todayTasks = tasks.filter(task => task && typeof task === "object")
                         .sort((a, b) => (a.done ? 1 : 0) - (b.done ? 1 : 0))
      connected = true
    } catch (e) {
      // A malformed line must never take the bar down.
    }
  }

  // ---- actions: argv lists only ---------------------------------------------
  Process { id: runner }
  function run(argv) { runner.exec(argv) }
  Process { id: launcher; command: ["aion"] }   // detached so the window survives a shell reload

  readonly property int openCount: Number(snapshot?.today?.open ?? 0)
  readonly property int doneCount: Number(snapshot?.today?.done ?? 0)

  WidgetButton {
    id: button
    anchors.fill: parent
    bar: root.bar
    // md-timer (filled) while running, md-timer-outline idle — paired glyphs share rendering.
    text: root.focusing
      ? "\u{F13AB} " + root.shortTitle(root.focusActive.title ?? "", 24) + " " + root.elapsedText()
      : (root.connected ? "\u{F051B} " + Commons.I18n.formatNumber(root.openCount) : "\u{F051B}")
    active: root.focusing
    tooltipText: root.focusing
      ? root.plain(root.focusActive.title ?? "") + " \u00b7 " + root.elapsedText()
      : (root.connected
        ? root.format(strings.t("bar.tooltip.open"), Commons.I18n.formatNumber(root.openCount))
        : strings.t("bar.tooltip.offline"))
    onPressed: function(mouseButton) {
      if (mouseButton === Qt.RightButton) {
        if (root.focusing)
          root.run(["aion", "focus", "stop"])
      } else {
        root.popupOpen = !root.popupOpen
      }
    }
  }

  PopupCard {
    id: popup
    anchorItem: root
    bar: root.bar
    owner: root
    open: root.popupOpen
    contentWidth: popup.fittedContentWidth(Style.space(300))
    contentHeight: popup.fittedContentHeight(column.implicitHeight)

    Column {
      id: column
      width: parent.width
      spacing: Style.space(8)

      // ---- header ------------------------------------------------------------
      Row {
        id: headerRow
        width: parent.width
        spacing: Style.space(8)
        Text {
          id: headerTitle
          anchors.verticalCenter: parent.verticalCenter
          textFormat: Text.PlainText
          text: strings.t("panel.title")
          color: Commons.Color.popups.text
          font.family: Style.font.family
          font.pixelSize: Style.font.subtitle
          font.bold: true
        }
        // Spacer sized from the two labels' own widths: childrenRect here would be
        // the spacer's (empty) rect, so the counts label was pushed outside the card.
        Item {
          width: Math.max(0, headerRow.width - headerTitle.implicitWidth
                                     - headerCounts.implicitWidth - headerRow.spacing * 2)
          height: 1
        }
        Text {
          id: headerCounts
          anchors.verticalCenter: parent.verticalCenter
          textFormat: Text.PlainText
          opacity: 0.65
          text: root.connected
            ? root.format(strings.t("panel.counts"),
                Commons.I18n.formatNumber(root.openCount),
                Commons.I18n.formatNumber(root.doneCount))
            : strings.t("bar.tooltip.offline")
          color: Commons.Color.popups.text
          font.family: Style.font.family
          font.pixelSize: Style.font.body
        }
      }

      // ---- quick add ----------------------------------------------------------
      // qs.Ui.TextField keeps the shell's own input surface — same border, focus
      // and padding every other panel uses.
      TextField {
        id: addField
        width: parent.width
        placeholderText: strings.t("panel.add.placeholder")
        font.family: Style.font.family
        font.pixelSize: Style.font.body
        onAccepted: {
          const title = text.trim()
          if (title !== "") {
            root.run(["aion", "add", title, "--day", "today"])
            text = ""
          }
        }
      }

      // ---- today's tasks -------------------------------------------------------
      // The empty-state label sits in a wrapper, not inside the ListView: an item
      // declared inline joins the content model, so a height measured from
      // contentItem feeds back into itself.
      Item {
        id: listArea
        width: parent.width
        height: Math.min(Style.space(240), Math.max(Style.space(48), taskList.contentHeight))

        ListView {
          id: taskList
          anchors.fill: parent
          clip: true
          spacing: Style.space(2)
          model: root.todayTasks

          delegate: Rectangle {
            required property var modelData
            width: taskList.width
            height: rowLayout.implicitHeight + Style.space(8)
            radius: 6
            color: rowMouse.containsMouse
              ? Qt.rgba(Commons.Color.popups.text.r, Commons.Color.popups.text.g,
                        Commons.Color.popups.text.b, 0.07)
              : "transparent"

            Row {
              id: rowLayout
              anchors.verticalCenter: parent.verticalCenter
              spacing: Style.space(8)

              Text {
                id: checkGlyph
                anchors.verticalCenter: parent.verticalCenter
                textFormat: Text.PlainText
                width: implicitWidth
                text: modelData.done ? "\u{F0133}" : "\u{F0130}"   // checkbox marked / blank circle
                color: Commons.Color.popups.text
                opacity: modelData.done ? 0.5 : 0.8
                font.family: Style.font.family
                font.pixelSize: Style.font.subtitle

                MouseArea {
                  anchors.fill: parent
                  anchors.margins: -Style.space(4)
                  onClicked: root.run(["aion", "done", String(modelData.id)])
                }
              }

              Column {
                anchors.verticalCenter: parent.verticalCenter
                width: taskList.width - checkGlyph.width - focusGlyph.width - rowLayout.spacing * 2 - Style.space(16)
                spacing: 0

                Text {
                  width: parent.width
                  textFormat: Text.PlainText
                  elide: Text.ElideRight
                  text: modelData.title ?? ""
                  color: Commons.Color.popups.text
                  opacity: modelData.done ? 0.45 : 1
                  font.strikeout: modelData.done === true
                  font.family: Style.font.family
                  font.pixelSize: Style.font.body
                }
                Text {
                  width: parent.width
                  visible: (modelData.goal ?? "") !== ""
                  textFormat: Text.PlainText
                  elide: Text.ElideRight
                  text: modelData.goal ?? ""
                  color: Commons.Color.popups.text
                  opacity: 0.5
                  font.family: Style.font.family
                  font.pixelSize: Style.font.caption
                }
              }

              Text {
                id: focusGlyph
                anchors.verticalCenter: parent.verticalCenter
                visible: !modelData.done
                textFormat: Text.PlainText
                width: implicitWidth
                text: "\u{F040D}"                                  // md-play_circle_outline
                color: Commons.Color.popups.text
                opacity: rowMouse.containsMouse ? 1 : 0.75
                font.family: Style.font.family
                font.pixelSize: Style.font.subtitle

                MouseArea {
                  anchors.fill: parent
                  anchors.margins: -Style.space(4)
                  onClicked: root.run(["aion", "focus", "start", String(modelData.id)])
                }
              }
            }

            MouseArea {
              id: rowMouse
              anchors.fill: parent
              acceptedButtons: Qt.LeftButton
              hoverEnabled: true
              onClicked: if (!modelData.done) root.run(["aion", "focus", "start", String(modelData.id)])
            }
          }
        }

        Text {
          anchors.centerIn: parent
          visible: taskList.count === 0
          textFormat: Text.PlainText
          opacity: 0.65
          text: strings.t("panel.empty")
          color: Commons.Color.popups.text
          font.family: Style.font.family
          font.pixelSize: Style.font.body
        }
      }

      // ---- session controls -----------------------------------------------------
      Row {
        width: parent.width
        spacing: Style.space(8)
        visible: root.focusing

        Repeater {
          model: [
            { key: "stop", glyph: "\u{F0667}", label: strings.t("panel.stop"), argv: ["aion", "focus", "stop"] },
            { key: "finish", glyph: "\u{F05E1}", label: strings.t("panel.finish"), argv: ["aion", "focus", "finish"] }
          ]
          delegate: Rectangle {
            required property var modelData
            width: (column.width - Style.space(8)) / 2
            height: sessionRow.implicitHeight + Style.space(12)
            radius: 6
            color: sessionMouse.pressed
              ? Qt.rgba(Commons.Color.popups.text.r, Commons.Color.popups.text.g,
                        Commons.Color.popups.text.b, 0.16)
              : sessionMouse.containsMouse
                ? Qt.rgba(Commons.Color.popups.text.r, Commons.Color.popups.text.g,
                          Commons.Color.popups.text.b, 0.11)
                : Qt.rgba(Commons.Color.popups.text.r, Commons.Color.popups.text.g,
                          Commons.Color.popups.text.b, 0.06)
            scale: sessionMouse.pressed ? 0.97 : 1
            Behavior on scale {
              NumberAnimation { duration: Style.duration(120); easing.type: Easing.OutCubic }
            }

            Row {
              id: sessionRow
              anchors.centerIn: parent
              spacing: Style.space(6)
              Text {
                anchors.verticalCenter: parent.verticalCenter
                textFormat: Text.PlainText
                text: modelData.glyph
                color: Commons.Color.popups.text
                font.family: Style.font.family
                font.pixelSize: Style.font.body
              }
              Text {
                anchors.verticalCenter: parent.verticalCenter
                textFormat: Text.PlainText
                text: modelData.label
                color: Commons.Color.popups.text
                font.family: Style.font.family
                font.pixelSize: Style.font.body
              }
            }

            MouseArea {
              id: sessionMouse
              anchors.fill: parent
              hoverEnabled: true
              onClicked: root.run(modelData.argv)
            }
          }
        }
      }

      // ---- open Aion --------------------------------------------------------------
      Rectangle {
        width: parent.width
        height: openRow.implicitHeight + Style.space(12)
        radius: 6
        color: openMouse.pressed
          ? Qt.rgba(Commons.Color.popups.text.r, Commons.Color.popups.text.g,
                    Commons.Color.popups.text.b, 0.16)
          : openMouse.containsMouse
            ? Qt.rgba(Commons.Color.popups.text.r, Commons.Color.popups.text.g,
                      Commons.Color.popups.text.b, 0.11)
            : "transparent"
        border.width: 1
        border.color: Qt.rgba(Commons.Color.popups.text.r, Commons.Color.popups.text.g,
                              Commons.Color.popups.text.b, 0.35)
        scale: openMouse.pressed ? 0.97 : 1
        Behavior on scale {
          NumberAnimation { duration: Style.duration(120); easing.type: Easing.OutCubic }
        }

        Row {
          id: openRow
          anchors.centerIn: parent
          spacing: Style.space(6)
          Text {
            anchors.verticalCenter: parent.verticalCenter
            textFormat: Text.PlainText
            text: "\u{F051B}"
            color: Commons.Color.popups.text
            font.family: Style.font.family
            font.pixelSize: Style.font.body
          }
          Text {
            anchors.verticalCenter: parent.verticalCenter
            textFormat: Text.PlainText
            text: strings.t("panel.open")
            color: Commons.Color.popups.text
            font.family: Style.font.family
            font.pixelSize: Style.font.body
          }
        }

        MouseArea {
          id: openMouse
          anchors.fill: parent
          hoverEnabled: true
          onClicked: launcher.startDetached()
        }
      }
    }
  }
}
