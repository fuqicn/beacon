/*
 * Beacon - a cross-platform Minecraft launcher.
 *
 * Copyright (C) 2024-2026 fuqicn
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Non-blocking update prompt docked at the bottom-right corner. It never
// steals focus or blocks interaction; while an update downloads, the prompt
// hides itself and progress moves to the unified download status panel.
Popup {
    id: root
    modal: false
    closePolicy: Popup.NoAutoClose
    focus: false
    padding: 0
    width: 340

    parent: Overlay.overlay
    property real bottomGap: 24
    x: parent.width - width - 24
    y: parent.height - height - bottomGap

    visible: kernel.updateAvailable && !kernel.updateDownloading && !dismissed
    property bool dismissed: false

    Behavior on opacity { enabled: Theme.animationsEnabled; NumberAnimation { duration: 200; easing.type: Easing.OutCubic } }
    Behavior on scale  { enabled: Theme.animationsEnabled; NumberAnimation { duration: 200; easing.type: Easing.OutCubic } }
    opacity: visible ? 1 : 0
    scale: visible ? 1 : 0.92

    background: Rectangle {
        radius: Theme.shapeExtraLarge
        color: Qt.alpha(palette.window, Theme.transparencyOpacity)
        border.color: Qt.alpha(palette.mid, 0.4)
        border.width: 1
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 16
        spacing: 10

        // Header: download icon + title + close button
        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            AppIcon {
                iconName: "download"
                iconSize: 16
                Layout.alignment: Qt.AlignVCenter
            }

            Text {
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignVCenter
                text: I18n.tr("update.title").replace("%1", kernel.latestVersion)
                font.pixelSize: 13
                font.weight: Font.DemiBold
                color: palette.text
                elide: Text.ElideRight
            }

            Button {
                id: closeBtn
                flat: true
                implicitWidth: 28
                implicitHeight: 28
                padding: 0
                Layout.alignment: Qt.AlignVCenter
                onClicked: root.dismissed = true

                contentItem: AppIcon {
                    iconName: "xmark"
                    iconSize: 14
                }

                background: Rectangle {
                    radius: Theme.shapeSmall
                    color: closeBtn.hovered || closeBtn.pressed
                           ? Theme.hoverOverlay
                           : "transparent"
                }

                ToolTip.visible: closeBtn.hovered
                ToolTip.delay: 500
                ToolTip.text: I18n.tr("update.later")
            }
        }

        // Description
        Text {
            Layout.fillWidth: true
            text: I18n.tr("update.desc")
            font.pixelSize: 12
            color: palette.placeholderText
            wrapMode: Text.WordWrap
            lineHeight: 1.3
        }

        // Action row: right-aligned buttons
        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Item { Layout.fillWidth: true }

            Button {
                text: I18n.tr("update.cancel")
                onClicked: {
                    kernel.cancelUpdate()
                    root.dismissed = true
                }
            }

            Button {
                text: I18n.tr("update.download")
                highlighted: true
                onClicked: {
                    root.dismissed = true
                    kernel.downloadUpdate()
                }
            }
        }
    }
}
