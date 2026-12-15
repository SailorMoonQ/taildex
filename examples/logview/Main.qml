// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// The example's page: rows that are all one height, a field for words, and a
// choice of lowest level. `logRows` is a taildex RowWindowModel, the rows of
// the view that are on the screen, and `logPage` the object in log_page.h.
//
// The page draws every row of `logRows` and scrolls by telling it which row
// of the view is at the top. Nothing here is ever as tall as the whole log.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ApplicationWindow {
    id: window

    width: 1100
    height: 700
    visible: true
    title: "taildex example"

    header: ToolBar {
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 8
            anchors.rightMargin: 8
            spacing: 8

            TextField {
                Layout.fillWidth: true
                id: wordsField

                placeholderText: "words that must all be in a record"
                // A filter is a pass over the whole log, so it is set when
                // the typing pauses and not at every key.
                onTextEdited: wordsPause.restart()

                Timer {
                    id: wordsPause

                    interval: 300
                    onTriggered: logPage.words = wordsField.text
                }
            }

            TextField {
                Layout.fillWidth: true
                placeholderText: "a regular expression a record must match"
                font.family: "monospace"
                id: patternField

                onTextEdited: patternPause.restart()

                Timer {
                    id: patternPause

                    interval: 300
                    onTriggered: logPage.pattern = patternField.text
                }
            }

            ComboBox {
                // In the order of taildex's levels, so the index is the level.
                model: ["everything", "trace and up", "debug and up", "info and up", "warnings and up", "errors and up", "fatal"]
                onActivated: index => logPage.lowestLevel = index
            }

            CheckBox {
                text: "follow"
                checked: logRows.followsEnd
                onToggled: logRows.followsEnd = checked
            }
        }
    }

    Item {
        id: page

        // Every row is this high, so which row is at the top is arithmetic.
        readonly property int rowHeight: 18
        // The last row a window can begin at.
        readonly property int lastFirstRow: Math.max(0, logRows.sourceRows - logRows.windowRows)

        anchors.fill: parent
        clip: true
        focus: true

        // As many rows as fit.
        Binding {
            target: logRows
            property: "windowRows"
            value: Math.floor(page.height / page.rowHeight)
        }

        Column {
            anchors.left: parent.left
            anchors.right: scroll.left

            Repeater {
                model: logRows

                delegate: Item {
                    id: row

                    required property var text
                    required property var level
                    required property var startsRecord

                    width: parent.width
                    height: page.rowHeight

                    Component.onCompleted: logPage.rowItemMade()
                    Component.onDestruction: logPage.rowItemDestroyed()

                    Text {
                        // Held by its baseline, so that a row in another
                        // script, drawn in another font, sits on the same
                        // line as its neighbours.
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.leftMargin: 8
                        anchors.baseline: parent.top
                        anchors.baselineOffset: 13
                        // One line: never wrapped, cut at the right edge.
                        elide: Text.ElideRight
                        textFormat: Text.PlainText
                        font.family: "monospace"
                        font.pixelSize: 13
                        // A row whose text has not arrived has no roles yet.
                        text: row.text === undefined ? "" : row.text
                        // Errors and worse, warnings, and the rest. A line
                        // under a record's first is drawn fainter.
                        color: row.level >= 5 ? "#b3261e" : row.level === 4 ? "#8a5a00" : "#1c1b1f"
                        opacity: row.startsRecord === false ? 0.7 : 1.0
                    }
                }
            }
        }

        ScrollBar {
            id: scroll

            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.right: parent.right
            orientation: Qt.Vertical
            policy: ScrollBar.AlwaysOn
            minimumSize: 0.04
            size: logRows.sourceRows > 0 ? Math.min(1, logRows.windowRows / logRows.sourceRows) : 1

            // The bar goes over rows, not pixels: where it is says which row
            // is at the top.
            onPositionChanged: {
                if (pressed)
                    logRows.firstRow = Math.round(position / Math.max(1e-9, 1 - size) * page.lastFirstRow);
            }

            Binding {
                target: scroll
                property: "position"
                value: page.lastFirstRow > 0 ? logRows.firstRow / page.lastFirstRow * (1 - scroll.size) : 0
                when: !scroll.pressed
            }
        }

        // Three rows a notch of the wheel.
        WheelHandler {
            onWheel: event => logRows.scrollBy(-Math.round(event.angleDelta.y / 40))
        }

        Keys.onPressed: event => {
            if (event.key === Qt.Key_PageDown)
                logRows.scrollBy(logRows.windowRows - 1);
            else if (event.key === Qt.Key_PageUp)
                logRows.scrollBy(1 - logRows.windowRows);
            else if (event.key === Qt.Key_Down)
                logRows.scrollBy(1);
            else if (event.key === Qt.Key_Up)
                logRows.scrollBy(-1);
            else if (event.key === Qt.Key_Home)
                logRows.firstRow = 0;
            else if (event.key === Qt.Key_End)
                logRows.followsEnd = true;
        }
    }

    footer: Label {
        padding: 6
        text: logPage.status
    }
}
