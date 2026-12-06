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
    width: 340
    // The style's implicit Popup padding is not always 0 (FluentWinUI3 and the
    // Windows style use 16), so set it explicitly. The contentItem below is a
    // layout: Popup sizes itself from the layout's implicit height + padding.
    padding: 16

    parent: Overlay.overlay
    property real bottomGap: 24
    x: parent.width - width - 24
    y: parent.height - height - bottomGap

    visible: kernel.updateAvailable && !kernel.updateDownloading && !dismissed
    property bool dismissed: false

    // A finished check republishes "available" even if the user dismissed the
    // card earlier (manual "check for updates" must bring it back). Reacting
    // to updateAvailableChanged only avoids resurrecting it while a download
    // of the same release is in flight.
    Connections {
        target: kernel
        function onUpdateAvailableChanged() {
            if (kernel.updateAvailable)
                root.dismissed = false
        }
    }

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

    // Assign the layout as the popup's contentItem (instead of a plain child
    // anchored to the content area). Popup derives its height from the
    // contentItem's implicit height; with anchors.fill + margins the layout
    // was sized to (implicit height - 2 * margin), squeezing/clipping the rows.
    contentItem: ColumnLayout {
        id: contentColumn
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

            // Plain item instead of a Button: native Qt Quick Controls styles
            // (FluentWinUI3 / Windows) ignore `contentItem` and `background`
            // customisation, which left this control blank with the default
            // chrome. A MouseArea keeps the icon and hover state consistent
            // across every style.
            Item {
                id: closeBtn
                implicitWidth: 28
                implicitHeight: 28
                Layout.alignment: Qt.AlignVCenter

                Rectangle {
                    anchors.fill: parent
                    radius: Theme.shapeSmall
                    color: closeMa.containsMouse || closeMa.pressed
                           ? Theme.hoverOverlay
                           : "transparent"
                }

                AppIcon {
                    anchors.centerIn: parent
                    iconName: "xmark"
                    iconSize: 14
                }

                MouseArea {
                    id: closeMa
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.dismissed = true
                }

                ToolTip.visible: closeMa.containsMouse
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
            Layout.alignment: Qt.AlignRight
            spacing: 12

            Button {
                text: I18n.tr("update.cancel")
                Layout.fillWidth: false
                Layout.preferredWidth: 80
                onClicked: {
                    kernel.cancelUpdate()
                    root.dismissed = true
                }
            }

            Button {
                text: I18n.tr("update.download")
                highlighted: true
                Layout.fillWidth: false
                Layout.preferredWidth: 120
                onClicked: {
                    root.dismissed = true
                    kernel.downloadUpdate()
                }
            }
        }
    }
}
