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
import QtQuick.Dialogs
import "../components"

Item {
    id: root

    FolderDialog {
        id: folderDialog
        currentFolder: "file:///" + (kernel.instanceManager.currentRootDir || kernel.mcDir)
        onAccepted: {
            if (selectedFolder)
                kernel.instanceManager.addRootDir(kernel.localPathFromUrl(selectedFolder))
        }
    }

    FileDialog {
        id: importDialog
        title: I18n.tr("instances.importModpack")
        nameFilters: [I18n.tr("instances.modpackFilter"), I18n.tr("instances.allFiles")]
        fileMode: FileDialog.OpenFile
        onAccepted: {
            var src = kernel.localPathFromUrl(selectedFile)
            kernel.modpackManager.installFromFile(
                src, kernel.instanceManager.currentRootDir)
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 24
        spacing: 16

        // Header
        RowLayout {
            Layout.fillWidth: true
            spacing: 12

            Button {
                flat: true
                font.weight: Font.Normal
                contentItem: RowLayout {
                    spacing: 4
                    AppIcon { iconName: "arrow-left-long"; iconSize: 18 }
                    Text { text: I18n.tr("back"); elide: Text.ElideRight }
                }
                onClicked: window.navigateToPage(0, "")
            }

            Text {
                text: I18n.tr("instanceManage")
                font.pixelSize: 20
                font.weight: Font.Bold
                color: palette.text
                Layout.fillWidth: true
            }

            Rectangle {
                width: 32; height: 32; radius: Theme.shapeSmall
                color: refHover.hovered ? Qt.alpha(Theme.primary, 0.15) : "transparent"
                AppIcon { anchors.centerIn: parent; iconName: "arrow-rotate-right"; iconSize: 16 }
                HoverHandler { id: refHover }
                MouseArea {
                    anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                    onClicked: kernel.instanceManager.scanInstances()
                }
            }

            Button {
                text: I18n.tr("instances.addFolder")
                font.weight: Font.Normal
                onClicked: folderDialog.open()
            }

            Button {
                text: I18n.tr("instances.import")
                font.weight: Font.Normal
                onClicked: importDialog.open()
            }
        }

        Rectangle {
            Layout.fillWidth: true
            height: 1
            color: palette.mid
            opacity: 0.3
        }

        // Root directories
        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Text {
                text: I18n.tr("instances.scanDirs")
                font.pixelSize: 13
                color: palette.placeholderText
            }

            Repeater {
                model: kernel.instanceManager.rootDirs
                delegate: Rectangle {
                    id: dirChip
                    Layout.preferredWidth: rootDirText.implicitWidth + 24
                    Layout.preferredHeight: 28
                    radius: Theme.shapeLarge
                    color: modelData === kernel.instanceManager.currentRootDir
                           ? Qt.alpha(Theme.primary, 0.18)
                           : Qt.alpha(Theme.primary, 0.1)

                    // Declared before the Row so the ✕ hit area inside it stays
                    // on top (hover/click are only seen by the topmost MouseArea).
                    MouseArea {
                        id: maDir
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: kernel.instanceManager.setCurrentRootDir(modelData)
                    }

                    Row {
                        anchors.centerIn: parent
                        spacing: 6

                        Text {
                            id: rootDirText
                            text: modelData.split("/").pop() || modelData
                            font.pixelSize: 12
                            font.weight: modelData === kernel.instanceManager.currentRootDir ? Font.DemiBold : Font.Normal
                            color: Theme.primary
                            anchors.verticalCenter: parent.verticalCenter
                        }

                        AppIcon {
                            iconName: "xmark"
                            iconSize: 10

                            anchors.verticalCenter: parent.verticalCenter

                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: kernel.instanceManager.removeRootDir(modelData)
                            }
                        }
                    }

                    ToolTip {
                        // Also require the page to be visible: hover events can
                        // arrive while the page is faded out (disabled items
                        // still receive them), which used to leave this tooltip
                        // floating over the next page.
                        visible: maDir.containsMouse && root.visible
                        text: modelData
                        delay: 300
                    }
                }

                Item { Layout.fillWidth: true }
            }
        }

        // Instance count
        Text {
            text: kernel.instanceManager.instances.length + " " + I18n.tr("instances.count")
            font.pixelSize: 13
            color: palette.placeholderText
        }

        // Instance list
        ListView {
            id: listView
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: kernel.instanceManager.instances
            spacing: 8

            ScrollBar.vertical: OverlayScrollBar {
                followAlways: true
                policy: Theme.alwaysScrollbars ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                width: 8
            }

            delegate: Rectangle {
                id: instanceDelegate
                width: listView.width
                height: 72
                radius: Theme.shapeLarge
                // Hover is read straight from the row's own handler. A
                // page-wide "hoveredIndex" was clobbered by the leave of the
                // previous row (Qt can deliver enter-before-leave), which made
                // the highlight and the action buttons flicker or never show.
                color: rowHover.hovered ? Theme.surfaceContainerHigh
                                        : Theme.surfaceContainer
                border.color: modelData.id === kernel.instanceManager.selectedId
                              ? Qt.alpha(Theme.primary, 0.35)
                              : "transparent"
                border.width: 1

                // Selection is marked by this accent bar (plus the border)
                // instead of an accent-filled row: the fill made the first
                // row — selected by default — look permanently hovered.
                Rectangle {
                    x: 6
                    anchors.verticalCenter: parent.verticalCenter
                    width: 3
                    height: 40
                    radius: 1.5
                    color: Theme.primary
                    visible: modelData.id === kernel.instanceManager.selectedId
                }

                // HoverHandler instead of a full-size MouseArea: a MouseArea
                // would swallow hover before it reaches the gear/trash buttons.
                HoverHandler {
                    id: rowHover
                    // Disabled items still receive hover in Qt 6; stop the
                    // handler while the page is not the active one.
                    enabled: root.visible && root.enabled
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 16
                    spacing: 16

                    // Instance icon (real image; block/loader icon or
                    // a custom/modpack cover saved alongside the version)
                    Rectangle {
                        Layout.preferredWidth: 48
                        Layout.preferredHeight: 48
                        radius: Theme.shapeMedium
                        color: Theme.surfaceContainer
                        clip: true

                        Image {
                            id: iconImg
                            anchors.fill: parent
                            source: modelData.customIcon
                                    ? "file:///" + modelData.customIcon.replace(/\\/g, "/")
                                    : "qrc:/icons/instances/" + (modelData.iconKey || "grass") + ".png"
                            asynchronous: true
                            cache: true
                            fillMode: Image.PreserveAspectFit
                            sourceSize.width: 48
                            sourceSize.height: 48
                            mipmap: false
                        }
                    }

                    // Instance info
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 4

                        Text {
                            Layout.fillWidth: true
                            horizontalAlignment: Text.AlignLeft
                            text: modelData.id || "Unknown"
                            font.pixelSize: 16
                            font.weight: Font.Medium
                            color: palette.text
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 12

                            Text {
                                text: {
                                    var t = modelData.type || "release"
                                    var k = "type." + t
                                    if (t === "release") return I18n.tr("type.release")
                                    if (t === "snapshot") return I18n.tr("type.snapshot")
                                    if (t === "old_beta") return I18n.tr("type.old_beta")
                                    if (t === "old_alpha") return I18n.tr("type.old_alpha")
                                    return t
                                }
                                font.pixelSize: 12
                                color: palette.placeholderText
                            }

                            Text {
                                text: modelData.libraryCount + " " + I18n.tr("instances.libs")
                                font.pixelSize: 12
                                color: palette.placeholderText
                            }

                            Text {
                                text: "Java " + modelData.javaMajorVersion
                                font.pixelSize: 12
                                color: palette.placeholderText
                            }

                            AppIcon {
                                iconName: modelData.hasJar ? "check" : "xmark"
                                iconSize: 12
                            }
                        }
                    }
                }

                // Click overlay (main area, not buttons)
                MouseArea {
                    id: mainClickArea
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    anchors.right: parent.right
                    anchors.leftMargin: 16
                    anchors.topMargin: 16
                    anchors.bottomMargin: 16
                    anchors.rightMargin: 80
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    onClicked: function(mouse) {
                        if (mouse.button === Qt.RightButton) {
                            kernel.selectInstance(modelData.id, modelData.rootDir)
                            window.navigateToPage(5, I18n.tr("instances.settingsSubTitle"))
                        } else {
                            kernel.selectInstance(modelData.id, modelData.rootDir)
                            window.navigateTo(0)
                        }
                    }
                }

                // Hover action buttons
                Row {
                    id: hoverButtons
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.rightMargin: 16
                    spacing: 8
                    // Keep the (opacity-0) buttons from receiving clicks when
                    // the row is not hovered. The row handler above re-enables
                    // them as soon as the pointer enters the row.
                    enabled: rowHover.hovered
                    opacity: rowHover.hovered ? 1.0 : 0.0
                    Behavior on opacity { NumberAnimation { duration: 150 } }

                    Rectangle {
                        width: 32; height: 32; radius: Theme.shapeSmall
                        property bool gearHovered: false
                        color: gearHovered ? Theme.hoverOverlay : "transparent"
                        Behavior on color { ColorAnimation { duration: 150 } }

                        AppIcon {
                            anchors.centerIn: parent
                            iconName: "gear"
                            iconSize: 16
                        }

                        MouseArea {
                            id: ma1
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onEntered: parent.gearHovered = true
                            onExited: parent.gearHovered = false
                            onClicked: {
                                kernel.selectInstance(modelData.id, modelData.rootDir)
window.navigateToPage(5, I18n.tr("instances.settingsSubTitle"))
                            }
                        }
                    }

                    Rectangle {
                        width: 32; height: 32; radius: Theme.shapeSmall
                        property bool trashHovered: false
                        color: trashHovered ? Theme.dangerHover : "transparent"
                        Behavior on color { ColorAnimation { duration: 150 } }

                        AppIcon {
                            anchors.centerIn: parent
                            iconName: "trash"
                            iconSize: 16
                            tint: parent.trashHovered ? "#F44336" : ""
                        }

                        MouseArea {
                            id: ma2
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onEntered: parent.trashHovered = true
                            onExited: parent.trashHovered = false
                            onClicked: {
                                deleteConfirmPopup.instanceId = modelData.id
                                deleteConfirmPopup.instanceName = modelData.id
                                deleteConfirmPopup.open()
                            }
                        }
                    }
                }
            }
        }

        // Empty state
        Text {
            Layout.fillWidth: true
            text: I18n.tr("instances.empty")
            font.pixelSize: 14
            color: palette.placeholderText
            horizontalAlignment: Text.AlignHCenter
            visible: kernel.instanceManager.instances.length === 0
        }
    }

    // Delete confirmation dialog
    Popup {
        id: deleteConfirmPopup

        // Center on the window, not on the page (which sits after the sidebar).
        parent: Overlay.overlay

        property string instanceId: ""
        property string instanceName: ""

        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        x: Math.round((parent.width - width) / 2)
        y: Math.round((parent.height - height) / 2)
        width: Math.min(parent.width - 64, 420)
        padding: 24

        background: Rectangle {
            radius: Theme.shapeLarge
            color: palette.window
            border.color: palette.mid
            border.width: 1
        }

        contentItem: ColumnLayout {
            spacing: 20

            Text {
                text: I18n.tr("instances.deleteTitle")
                font.pixelSize: 20
                font.weight: Font.Bold
                color: palette.text
            }

            Text {
                text: I18n.tr("instances.deleteConfirm").replace("%1", deleteConfirmPopup.instanceName)
                font.pixelSize: 13
                color: palette.placeholderText
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
                lineHeight: 1.4
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 12
                Layout.alignment: Qt.AlignRight

                Button {
                    text: I18n.tr("cancel")
                    font.weight: Font.Normal
                    onClicked: deleteConfirmPopup.close()
                }

                Button {
                    text: I18n.tr("delete")
                    font.weight: Font.Normal
                    highlighted: true
                    onClicked: {
                        kernel.instanceManager.removeInstance(deleteConfirmPopup.instanceId)
                        deleteConfirmPopup.close()
                    }
                }
            }
        }
    }

    // Name input dialog (copy / rename)
    Popup {
        id: namePopup

        // Center on the window, not on the page (which sits after the sidebar).
        parent: Overlay.overlay

        property string instanceId: ""
        property string titleText: ""
        property string okText: ""
        property string action: "copy"

        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        x: Math.round((parent.width - width) / 2)
        y: Math.round((parent.height - height) / 2)
        width: Math.min(parent.width - 64, 420)
        padding: 24

        onOpened: nameField.forceActiveFocus()

        background: Rectangle {
            radius: Theme.shapeLarge
            color: palette.window
            border.color: palette.mid
            border.width: 1
        }

        contentItem: ColumnLayout {
            spacing: 20

            Text {
                text: namePopup.titleText
                font.pixelSize: 20
                font.weight: Font.Bold
                color: palette.text
            }

            TextField {
                id: nameField
                Layout.fillWidth: true
                placeholderText: I18n.tr("instances.newName")
                selectByMouse: true
                onAccepted: nameOkButton.clicked()
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 12
                Layout.alignment: Qt.AlignRight

                Button {
                    text: I18n.tr("cancel")
                    font.weight: Font.Normal
                    onClicked: namePopup.close()
                }

                Button {
                    id: nameOkButton
                    text: namePopup.okText
                    font.weight: Font.Normal
                    highlighted: true
                    onClicked: {
                        var newName = nameField.text.trim()
                        if (newName.length === 0) return
                        if (namePopup.action === "copy")
                            kernel.instanceManager.copyInstance(namePopup.instanceId, newName)
                        else
                            kernel.instanceManager.renameInstance(namePopup.instanceId, newName)
                        namePopup.close()
                    }
                }
            }
        }
    }

}