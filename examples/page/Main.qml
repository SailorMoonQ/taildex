// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// The page: rows that are all one height, a scroll bar, a choice of what to
// show and a line of status. `logRows` is a taildex RowWindowModel, the rows
// of the view that are on the screen. The page draws every row of it and
// scrolls by telling it which row of the view is at the top, so nothing here
// is ever as tall as the whole log. `page` is the object in page.h.
import QtQuick
import QtQuick.Controls

ApplicationWindow {
    width: 1000
    height: 600
    visible: true
    title: "log"

    header: ToolBar {
        CheckBox {
            text: "warnings and worse only"
            // taildex::Level: 4 is a warning, 0 lets everything through.
            onToggled: page.showFrom(checked ? 4 : 0)
        }
    }

    footer: Label {
        padding: 6
        text: page.status
    }

    Item {
        id: list

        // Every row is this high, so which row is at the top is arithmetic.
        readonly property int rowHeight: 18
        // The last row a window can begin at.
        readonly property int lastFirstRow: Math.max(0, logRows.sourceRows - logRows.windowRows)

        anchors.fill: parent
        clip: true

        // As many rows as fit.
        Binding {
            target: logRows
            property: "windowRows"
            value: Math.floor(list.height / list.rowHeight)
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

                    width: parent.width
                    height: list.rowHeight

                    Text {
                        // Held by its baseline, so that a row drawn in
                        // another font sits on the same line as the rest.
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
                        // taildex::Level: 4 is a warning, 5 and 6 are worse.
                        color: row.level >= 5 ? "#b3261e" : row.level === 4 ? "#8a5a00" : "#1c1b1f"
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
                    logRows.firstRow = Math.round(position / Math.max(1e-9, 1 - size) * list.lastFirstRow);
            }

            Binding {
                target: scroll
                property: "position"
                value: list.lastFirstRow > 0 ? logRows.firstRow / list.lastFirstRow * (1 - scroll.size) : 0
                when: !scroll.pressed
            }
        }

        // Three rows a notch of the wheel.
        WheelHandler {
            onWheel: event => logRows.scrollBy(-Math.round(event.angleDelta.y / 40))
        }
    }
}
