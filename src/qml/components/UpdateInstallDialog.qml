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

// Shown after a downloaded update has been unpacked. The platform updater has
// to wait for Beacon to exit before it can replace the running files, so the
// user picks the moment: immediately (restart), on close, or next launch.
Dialog {
    id: root

    // Signals the chosen mode to main.qml: "now" | "close" | "next".
    signal installRequested(string mode)

    property string version: kernel.latestVersion

    readonly property var modes: [
        I18n.tr("update.installNow"),
        I18n.tr("update.installOnClose"),
        I18n.tr("update.installOnNext")
    ]

    // Modal: it must block interaction with the window until a choice is made.
    // The contentItem layout drives the dialog's implicit height; the header
    // badge/title live in the `header` slot, and the buttons are anchored to
    // the bottom of the Dialog frame.
    modal: true
    focus: true
    // Only the two footer buttons may close the dialog: Escape and outside
    // clicks must not silently turn the choice into "next launch".
    closePolicy: Popup.NoAutoClose
    parent: Overlay.overlay

    x: Math.max(16, Math.round((parent.width - width) / 2))
    y: Math.max(16, Math.round((parent.height - height) / 2))
    width: Math.min(parent ? parent.width - 64 : 420, 460)
    padding: 24

    standardButtons: Dialog.NoButton

    opacity: visible ? 1 : 0
    scale: visible ? 1 : 0.92
    Behavior on opacity { enabled: Theme.animationsEnabled; NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }
    Behavior on scale  { enabled: Theme.animationsEnabled; NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }

    header: ColumnLayout {
        spacing: 12

        RowLayout {
            Layout.fillWidth: true
            spacing: 14

            Rectangle {
                width: 42; height: 42; radius: 21
                color: Qt.alpha(Theme.primary, 0.14)

                AppIcon {
                    anchors.centerIn: parent
                    iconName: "download"
                    iconSize: 22
                    tint: Theme.primary
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Text {
                    text: I18n.tr("update.installTitle")
                    font.pixelSize: 18
                    font.weight: Font.Bold
                    color: palette.text
                    Layout.fillWidth: true
                }
                Text {
                    text: root.version
                    font.pixelSize: 12
                    color: palette.placeholderText
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
            }
        }
    }

    contentItem: ColumnLayout {
        spacing: 12

        Text {
            Layout.fillWidth: true
            text: I18n.tr("update.installDesc").replace("%1", root.version)
            font.pixelSize: 12
            color: palette.placeholderText
            wrapMode: Text.WordWrap
            lineHeight: 1.3
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 12

            Text {
                text: I18n.tr("update.installTime")
                font.pixelSize: 13
                color: palette.text
                Layout.alignment: Qt.AlignVCenter
            }

            ComboBox {
                id: modeCombo
                Layout.fillWidth: true
                Layout.preferredWidth: 220
                model: root.modes
                currentIndex: 0
            }
        }
    }

    background: Rectangle {
        radius: Theme.shapeLarge
        color: palette.window
        border.color: palette.mid
        border.width: 1
    }

    // Footer: a plain Button row anchored at the bottom (native Dialog buttons
    // are styled by the platform look, which is inconsistent across
    // FluentWinUI3/Windows/basic styles and sometimes ignores custom chrome).
    ColumnLayout {
        anchors.left: root.left
        anchors.right: root.right
        anchors.bottom: root.bottom
        x: root.padding
        width: root.width - root.padding * 2
        height: 44
        spacing: 8

        Item { Layout.fillWidth: true }

        Button {
            text: I18n.tr("update.installLater")
            onClicked: {
                // Nothing scheduled: the unpacked payload stays and is applied
                // on the next launch, so the choice is not lost.
                kernel.dismissUpdateReady()
                root.close()
            }
        }

        Button {
            text: I18n.tr("update.installConfirm")
            highlighted: true
            onClicked: {
                var mode = modeCombo.currentIndex === 0 ? "now"
                         : modeCombo.currentIndex === 1 ? "close"
                                                        : "next"
                root.installRequested(mode)
            }
        }
    }
}
