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

Popup {
    id: root

    // Center on the window, not on the page: pages start to the right of the
    // sidebar, so centering on the parent item would look off-centre.
    parent: Overlay.overlay

    property var file: ({})
    property string projectName: ""
    property string logoUrl: ""
    property string source: "modrinth"
    property bool loading: true
    property string targetDir: ""
    property string customName: ""

    signal installed(string message)

    FolderDialog {
        id: dirDialog
        currentFolder: "file:///" + (root.targetDir || kernel.mcDir)
        onAccepted: {
            if (selectedFolder)
                root.targetDir = kernel.localPathFromUrl(selectedFolder)
        }
    }

    onOpened: {
        root.targetDir = kernel.instanceManager.currentRootDir || kernel.mcDir
        Qt.callLater(function() { dirCombo.currentIndex = dirCombo._findDirIndex(root.targetDir) })
    }

    readonly property bool fileReady: !root.loading && root.file
                                     && root.file.fileName
                                     && root.file.downloadUrl

    modal: true
    // Smooth open/close animation (opacity + scale from centre).
    // Gated by Theme.animationsEnabled so users who disable animations in
    // settings still get instant switches.
    opacity: visible ? 1 : 0
    scale: visible ? 1 : 0.92
    Behavior on opacity { enabled: Theme.animationsEnabled; NumberAnimation { duration: 200; easing.type: Easing.OutCubic } }
    Behavior on scale  { enabled: Theme.animationsEnabled; NumberAnimation { duration: 200; easing.type: Easing.OutCubic } }

    focus: true
    closePolicy: Popup.CloseOnEscape
    x: Math.round((parent.width - width) / 2)
    y: Math.round((parent.height - height) / 2)
    width: Math.min(parent.width - 64, 460)
    height: contentColumn.implicitHeight + 64
    padding: 24

    background: Rectangle {
        radius: Theme.shapeLarge
        color: palette.window
        border.color: palette.mid
        border.width: 1
    }

    contentItem: ColumnLayout {
        id: contentColumn
        spacing: 16

        // Loading state (version info still being fetched)
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 12
            visible: !root.fileReady

            BusyIndicator {
                Layout.alignment: Qt.AlignHCenter
                running: true
                implicitWidth: 36
                implicitHeight: 36
            }

            Text {
                Layout.alignment: Qt.AlignHCenter
                text: I18n.tr("modpackInstall.loading")
                font.pixelSize: 12
                color: palette.placeholderText
            }
        }

        // Ready state
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 16
            visible: root.fileReady

            Text {
                text: I18n.tr("modpackInstall.title").replace("%1", root.projectName || "Modpack")
                font.pixelSize: 18
                font.weight: Font.Bold
                color: palette.text
                elide: Text.ElideRight
                Layout.fillWidth: true
            }

            Text {
                text: root.file.fileName || ""
                font.pixelSize: 12
                color: palette.placeholderText
                elide: Text.ElideRight
                Layout.fillWidth: true
                visible: text !== ""
            }

            Text {
                text: I18n.tr("modpackInstall.desc")
                font.pixelSize: 11
                color: palette.placeholderText
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }

            // Target directory — ComboBox of known dirs + "Other..."
            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Text {
                    text: I18n.tr("modpackInstall.dirLabel")
                    font.pixelSize: 13
                    color: palette.placeholderText
                }

                ComboBox {
                    id: dirCombo
                    Layout.fillWidth: true
                    model: _dirModel
                    currentIndex: _findDirIndex(root.targetDir)
                    onCurrentIndexChanged: {
                        if (currentIndex >= 0 && currentIndex < model.length - 1)
                            root.targetDir = model[currentIndex]
                    }

                    readonly property var _dirModel: {
                        var arr = []
                        var dirs = kernel.instanceManager.rootDirs || []
                        for (var i = 0; i < dirs.length; ++i)
                            arr.push(dirs[i])
                        arr.push(I18n.tr("modpackInstall.otherDir"))
                        return arr
                    }

                    function _findDirIndex(path) {
                        var dirs = kernel.instanceManager.rootDirs || []
                        for (var i = 0; i < dirs.length; ++i) {
                            if (dirs[i] === path) return i
                        }
                        return dirs.length
                    }

                    onActivated: {
                        if (index === model.length - 1)
                            dirDialog.open()
                    }
                }
            }

            // Custom instance name
            RowLayout {
                Layout.fillWidth: true
                spacing: 12

                Text {
                    text: I18n.tr("download.instanceName")
                    font.pixelSize: 14
                    color: palette.placeholderText
                }

                TextField {
                    Layout.fillWidth: true
                    placeholderText: I18n.tr("download.instanceNamePlaceholder")
                    text: root.customName
                    onTextChanged: root.customName = text
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 12
                Layout.alignment: Qt.AlignRight

                Item { Layout.fillWidth: true }

                Button {
                    text: I18n.tr("modpackInstall.cancel")
                    font.weight: Font.Normal
                    onClicked: root.close()
                }

                Button {
                    text: I18n.tr("modpackInstall.start")
                    font.weight: Font.Normal
                    highlighted: true
                    onClicked: {
                        if (root.targetDir.length > 0) {
                            var f = root.file
                            f.iconUrl = root.logoUrl || ""
                            f.source = root.source
                            kernel.modpackManager.installFromProject(f, root.targetDir, root.customName)
                            root.installed(I18n.tr("modpackInstall.started"))
                        }
                        root.close()
                    }
                }
            }
        }
    }
}
