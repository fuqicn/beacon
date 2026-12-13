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
import "../components"

Item {
    id: root

    property var categories: []
    property var filteredVersions: []
    property int currentCategory: 0
    property bool loading: false

    property int modeIndex: 0

    // Hover highlights in this page are read straight from each control's own
    // MouseArea.containsMouse. Tracking a single "hovered index" on the page
    // instead was fragile: Qt may deliver the enter of the new tab before the
    // leave of the old one, and the leave then reset the index to -1, so hover
    // silently did nothing while moving between tabs/rows.

function selectCategory(index) {
        currentCategory = index
        if (index >= 0 && index < root.categories.length) {
            filteredVersions = root.categories[index].versions || []
        } else {
            filteredVersions = []
        }
    }

    onCurrentCategoryChanged: {
        if (listContainer && Theme.animationsEnabled) {
            listContainer.scale = 0.96
            catSwitchAnim.restart()
        }
    }

    NumberAnimation {
        id: catSwitchAnim
        target: listContainer
        property: "scale"
        to: 1
        duration: 240
        easing.type: Easing.OutCubic
    }

    Connections {
        target: kernel.versionManager
        function onManifestReady() {
            loading = false
            root.categories = kernel.versionManager.classifyVersions()
            categoryTabs.model = root.categories
            selectCategory(0)
        }
    }

    Component.onCompleted: {
        loading = true
        if (kernel.versionManager.versionCount > 0) {
            // Defer to avoid blocking the event loop during page activation
            Qt.callLater(function() {
                root.categories = kernel.versionManager.classifyVersions()
                categoryTabs.model = root.categories
                selectCategory(0)
                loading = false
                // Pre-warm all three resource search types so results are ready
                // when the user switches to any of those tabs.
                kernel.searchManager.search("", "relevance", 20, "", "", 0, "all", "resourcepack")
                kernel.searchManager.search("", "relevance", 20, "", "", 0, "all", "shader")
                kernel.searchManager.search("", "relevance", 20, "", "", 0, "all", "datapack")
            })
        } else {
            kernel.versionManager.fetchManifest()
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 24
        spacing: 12

        Text {
            text: I18n.tr("download.mainTitle")
            font.pixelSize: 22
            font.weight: Font.Bold
            color: palette.text
        }

// Mode tabs: 版本下载 / 模组下载 / 整合包下载.
        // Fixed tab widths (no implicitWidth timing) + a sliding pill so the
        // three buttons never overlap and switching reads as an animation.
        Item {
            id: modeBar
            Layout.fillWidth: true
            Layout.leftMargin: 12
            // Slightly taller than the old 34 px bar: the hover/click target
            // felt cramped, especially with six narrow tabs in a row.
            readonly property int tabHeight: 38
            height: tabHeight

            // Six tabs must fit side by side at the minimum window width, so
            // the width is derived from the available space instead of being
            // hard-coded (fixed 100 px tabs were clipped on narrow windows).
            readonly property real tabWidth: Math.max(70, Math.min(100,
                (width - 5 * 8) / 6))

            Rectangle {
                id: modePill
                x: root.modeIndex * (modeBar.tabWidth + 8)
                y: 0
                width: modeBar.tabWidth
                height: modeBar.tabHeight
                radius: Theme.shapeFull
                color: Qt.alpha(Theme.primary, 0.15)
                z: -1
                Behavior on x {
                    enabled: Theme.animationsEnabled
                    NumberAnimation { duration: 320; easing.type: Easing.OutBack; easing.overshoot: 1.1 }
                }
                Behavior on width {
                    enabled: Theme.animationsEnabled
                    NumberAnimation { duration: 320; easing.type: Easing.OutBack; easing.overshoot: 1.1 }
                }
            }

            Row {
                anchors.fill: parent
                spacing: 8
                layoutDirection: Qt.LeftToRight

                Repeater {
                    model: [
                        { label: I18n.tr("download.tabVersion") },
                        { label: I18n.tr("download.tabMod") },
                        { label: I18n.tr("download.tabPack") },
                        { label: I18n.tr("download.tabResource") },
                        { label: I18n.tr("download.tabShader") },
                        { label: I18n.tr("download.tabDataPack") }
                    ]
                    delegate: Item {
                        width: modeBar.tabWidth
                        height: modeBar.tabHeight

                        Rectangle {
                            anchors.fill: parent
                            radius: Theme.shapeFull
                            // No hover tint on the selected tab: the accent
                            // pill behind it would turn muddy grey.
                            color: (mtMouse.containsMouse
                                    && index !== root.modeIndex)
                                   ? Qt.alpha(palette.placeholderText, 0.15)
                                   : "transparent"
                        }
                        MouseArea {
                            id: mtMouse
                            // Extend the hover area into the 8 px gap between
                            // tabs (negative margins overlap the neighbours;
                            // the later tab wins in the overlap) so the bar no
                            // longer requires pixel-accurate hovering.
                            anchors.fill: parent
                            anchors.leftMargin: -4
                            anchors.rightMargin: -4
                            anchors.topMargin: -4
                            anchors.bottomMargin: -4
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.modeIndex = index
                        }

                        Text {
                            anchors.centerIn: parent
                            width: parent.width - 8
                            horizontalAlignment: Text.AlignHCenter
                            elide: Text.ElideRight
                            text: modelData.label
                            font.pixelSize: 13
                            font.weight: index === root.modeIndex ? Font.Medium : Font.Normal
                            color: index === root.modeIndex ? Theme.primary : palette.placeholderText
                        }
                    }
                }
            }
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: palette.mid; opacity: 0.3 }

Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true

            // ---------------- 版本下载 ----------------
            Item {
                id: versionPage
                anchors.fill: parent
                visible: opacity > 0
                opacity: root.modeIndex === 0 ? 1 : 0
                x: root.modeIndex === 0 ? 0 : (root.modeIndex < 0 ? -48 : 48)
                Behavior on opacity { enabled: Theme.animationsEnabled; NumberAnimation { duration: 260; easing.type: Easing.OutCubic } }
                Behavior on x { enabled: Theme.animationsEnabled; NumberAnimation { duration: 340; easing.type: Easing.OutCubic } }

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 16

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8

                        Item {
                            Layout.fillWidth: true
                            Layout.leftMargin: 12
                            height: 36

                            // Sliding pill that bounces to the selected category.
                            Rectangle {
                                id: catPill
                                y: 0
                                height: 36
                                radius: Theme.shapeExtraLarge
                                color: Qt.alpha(Theme.primary, 0.15)
                                width: root.currentCategory >= 0 && categoryTabs.count > root.currentCategory
                                       ? categoryTabs.itemAt(root.currentCategory).width
                                       : 0
                                x: root.currentCategory >= 0 && categoryTabs.count > root.currentCategory
                                   ? categoryTabs.itemAt(root.currentCategory).x
                                   : 0
                                Behavior on x {
                                    enabled: Theme.animationsEnabled
                                    NumberAnimation { duration: 320; easing.type: Easing.OutBack; easing.overshoot: 1.1 }
                                }
                                Behavior on width {
                                    enabled: Theme.animationsEnabled
                                    NumberAnimation { duration: 320; easing.type: Easing.OutBack; easing.overshoot: 1.1 }
                                }
                            }

                            Row {
                                anchors.fill: parent
                                spacing: 8

                                Repeater {
                                    id: categoryTabs
                                    delegate: Rectangle {
                                        id: tabBg
                                        implicitWidth: implicitLabel.implicitWidth + 32
                                        width: implicitWidth
                                        height: 36
                                        radius: Theme.shapeExtraLarge
                                        color: "transparent"

                                        Rectangle {
                                            anchors.fill: parent
                                            radius: parent.radius
                                            // Skip the tint on the selected tab;
                                            // it already sits on the accent pill.
                                            color: (catMouse.containsMouse
                                                    && index !== root.currentCategory)
                                                ? Qt.alpha(palette.placeholderText, 0.15)
                                                : "transparent"
                                            Behavior on color {
                                                enabled: Theme.animationsEnabled
                                                ColorAnimation { duration: 150 }
                                            }
                                        }

                                        Text {
                                            id: implicitLabel
                                            anchors.centerIn: parent
                                            text: modelData.label + " (" + (modelData.versions ? modelData.versions.length : 0) + ")"
                                            font.pixelSize: 13
                                            font.weight: index === root.currentCategory ? Font.Medium : Font.Normal
                                            color: index === root.currentCategory ? Theme.primary : palette.placeholderText
                                        }

                                         MouseArea {
                                             id: catMouse
                                             anchors.fill: parent
                                             hoverEnabled: true
                                             cursorShape: Qt.PointingHandCursor
                                             onClicked: root.selectCategory(index)
                                         }
                                    }
                                }
                            }
                        }

                        Item { Layout.fillWidth: true }
                    }

                    Rectangle { Layout.fillWidth: true; height: 1; color: palette.mid; opacity: 0.3 }

                    Rectangle {
                        id: loadingContainer
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        color: "transparent"
                        visible: root.loading

                        BusyIndicator {
                            anchors.centerIn: parent
                            running: parent.visible
                            implicitWidth: 40
                            implicitHeight: 40
                        }
                    }

                    Rectangle {
                        id: listContainer
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        radius: Theme.shapeMedium
                        color: Theme.surfaceContainer
                        clip: true
                        visible: !loading

                        opacity: root.loading ? 0 : 1
                        Behavior on opacity { NumberAnimation { duration: 150 } }

                        ListView {
                            id: versionListView
                            anchors.fill: parent
                            anchors.margins: 8
                            spacing: 4
                            model: filteredVersions
                            clip: true

                            ScrollBar.vertical: OverlayScrollBar {
                                followAlways: true
                                policy: Theme.alwaysScrollbars ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                                width: 8
                            }

                            add: Transition {
                                NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 200 }
                                NumberAnimation { property: "scale"; from: Theme.scaleAnim ? 0.92 : 1; to: 1; duration: 200 }
                            }
                            populate: Transition {
                                NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 200 }
                            }

                            delegate: Rectangle {
                                id: listDelegate
                                width: versionListView.width
                                height: 48
                                radius: Theme.shapeSmall
                                // Neutral hover (not an accent wash): this row
                                // is also reachable by the category pills above
                                // it, so a bluish tint read like a selection
                                // that never cleared. Qt re-evaluates hover on
                                // delegate moves (frame-sync hover), so
                                // containsMouse is also correct while the list
                                // scrolls under a still pointer.
                                color: rowMouse.containsMouse
                                       ? Theme.surfaceContainerHigh
                                       : "transparent"

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 16
                                    anchors.rightMargin: 16
                                    spacing: 12

                                    Column {
                                        Layout.fillWidth: true
                                        Layout.alignment: Qt.AlignVCenter
                                        spacing: 2

                                        Text {
                                            text: modelData.id || ""
                                            font.pixelSize: 14
                                            font.weight: Font.Medium
                                            color: palette.text
                                            elide: Text.ElideRight
                                        }

                                        Text {
                                            text: modelData.type || ""
                                            font.pixelSize: 11
                                            color: palette.placeholderText
                                        }
                                    }

                                    Text {
                                        text: {
                                            if (modelData.id === kernel.versionManager.latestRelease) return I18n.tr("download.latestRelease")
                                            if (modelData.id === kernel.versionManager.latestSnapshot) return I18n.tr("download.latestSnapshot")
                                            return ""
                                        }
                                        font.pixelSize: 11
                                        color: Theme.primary
                                        visible: text !== ""
                                    }
                                }

                                MouseArea {
                                    id: rowMouse
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        downloadDialog.versionId = modelData.id
                                        downloadDialog.versionType = modelData.type
                                        downloadDialog.open()
                                    }
                                }
                            }
                        }

                        Text {
                            anchors.centerIn: parent
                            text: I18n.tr("download.noVersions")
                            font.pixelSize: 14
                            color: palette.placeholderText
                            visible: !loading && filteredVersions.length === 0
                        }
                    }
                }
            }

            // ---------------- 模组下载 ----------------
            StackView {
                id: modsStack
                anchors.fill: parent
                visible: opacity > 0
                opacity: root.modeIndex === 1 ? 1 : 0
                x: root.modeIndex === 1 ? 0 : (root.modeIndex < 1 ? -48 : 48)
                Behavior on opacity { enabled: Theme.animationsEnabled; NumberAnimation { duration: 260; easing.type: Easing.OutCubic } }
                Behavior on x { enabled: Theme.animationsEnabled; NumberAnimation { duration: 340; easing.type: Easing.OutCubic } }
                initialItem: ModsSearchPage {
                    stackView: modsStack
                    downloadDialog: modDownloadDialog
                }
                focus: true

                // All four transitions share one 320ms timing so the entering
                // and exiting pages slide in sync (the covered page's visible
                // sliver keeps fading -> the fade is actually seen), and every
                // page is restored to x=0 / opacity=1 on reveal (no more page
                // stuck invisible-but-clickable after a back navigation).
                pushEnter: Transition {
                    enabled: Theme.animationsEnabled
                    NumberAnimation { property: "x"; from: item.width; to: 0; duration: 320; easing.type: Easing.OutCubic }
                    NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 320; easing.type: Easing.OutCubic }
                }
                pushExit: Transition {
                    enabled: Theme.animationsEnabled
                    NumberAnimation { property: "x"; from: 0; to: -item.width; duration: 320; easing.type: Easing.OutCubic }
                    NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 320; easing.type: Easing.InCubic }
                }
                popEnter: Transition {
                    enabled: Theme.animationsEnabled
                    NumberAnimation { property: "x"; from: item.width; to: 0; duration: 320; easing.type: Easing.OutCubic }
                    NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 320; easing.type: Easing.OutCubic }
                }
                popExit: Transition {
                    enabled: Theme.animationsEnabled
                    NumberAnimation { property: "x"; from: 0; to: item.width; duration: 320; easing.type: Easing.OutCubic }
                    NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 320; easing.type: Easing.InCubic }
                }
            }

            // ---------------- 整合包下载 ----------------
            StackView {
                id: packsStack
                anchors.fill: parent
                visible: opacity > 0
                opacity: root.modeIndex === 2 ? 1 : 0
                x: root.modeIndex === 2 ? 0 : (root.modeIndex < 2 ? -48 : 48)
                Behavior on opacity { enabled: Theme.animationsEnabled; NumberAnimation { duration: 260; easing.type: Easing.OutCubic } }
                Behavior on x { enabled: Theme.animationsEnabled; NumberAnimation { duration: 340; easing.type: Easing.OutCubic } }
                initialItem: ModpackSearchPage {
                    stackView: packsStack
                    installDialog: modpackInstallDialog
                }
                focus: true

                pushEnter: Transition {
                    enabled: Theme.animationsEnabled
                    NumberAnimation { property: "x"; from: item.width; to: 0; duration: 320; easing.type: Easing.OutCubic }
                    NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 320; easing.type: Easing.OutCubic }
                }
                pushExit: Transition {
                    enabled: Theme.animationsEnabled
                    NumberAnimation { property: "x"; from: 0; to: -item.width; duration: 320; easing.type: Easing.OutCubic }
                    NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 320; easing.type: Easing.InCubic }
                }
                popEnter: Transition {
                    enabled: Theme.animationsEnabled
                    NumberAnimation { property: "x"; from: item.width; to: 0; duration: 320; easing.type: Easing.OutCubic }
                    NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 320; easing.type: Easing.OutCubic }
                }
                popExit: Transition {
                    enabled: Theme.animationsEnabled
                    NumberAnimation { property: "x"; from: 0; to: item.width; duration: 320; easing.type: Easing.OutCubic }
                    NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 320; easing.type: Easing.InCubic }
                }
            }

            // ---------------- 资源包下载 ----------------
            StackView {
                id: resourceStack
                anchors.fill: parent
                visible: opacity > 0
                opacity: root.modeIndex === 3 ? 1 : 0
                x: root.modeIndex === 3 ? 0 : (root.modeIndex < 3 ? -48 : 48)
                Behavior on opacity { enabled: Theme.animationsEnabled; NumberAnimation { duration: 260; easing.type: Easing.OutCubic } }
                Behavior on x { enabled: Theme.animationsEnabled; NumberAnimation { duration: 340; easing.type: Easing.OutCubic } }
                initialItem: SearchResourcePage {
                    type: "resourcepack"
                    stackView: resourceStack
                    downloadDialog: searchDownloadDialog
                }
                focus: true

                pushEnter: Transition {
                    enabled: Theme.animationsEnabled
                    NumberAnimation { property: "x"; from: item.width; to: 0; duration: 320; easing.type: Easing.OutCubic }
                    NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 320; easing.type: Easing.OutCubic }
                }
                pushExit: Transition {
                    enabled: Theme.animationsEnabled
                    NumberAnimation { property: "x"; from: 0; to: -item.width; duration: 320; easing.type: Easing.OutCubic }
                    NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 320; easing.type: Easing.InCubic }
                }
                popEnter: Transition {
                    enabled: Theme.animationsEnabled
                    NumberAnimation { property: "x"; from: item.width; to: 0; duration: 320; easing.type: Easing.OutCubic }
                    NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 320; easing.type: Easing.OutCubic }
                }
                popExit: Transition {
                    enabled: Theme.animationsEnabled
                    NumberAnimation { property: "x"; from: 0; to: item.width; duration: 320; easing.type: Easing.OutCubic }
                    NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 320; easing.type: Easing.InCubic }
                }
            }

            // ---------------- 光影包下载 ----------------
            StackView {
                id: shaderStack
                anchors.fill: parent
                visible: opacity > 0
                opacity: root.modeIndex === 4 ? 1 : 0
                x: root.modeIndex === 4 ? 0 : (root.modeIndex < 4 ? -48 : 48)
                Behavior on opacity { enabled: Theme.animationsEnabled; NumberAnimation { duration: 260; easing.type: Easing.OutCubic } }
                Behavior on x { enabled: Theme.animationsEnabled; NumberAnimation { duration: 340; easing.type: Easing.OutCubic } }
                initialItem: SearchResourcePage {
                    type: "shader"
                    stackView: shaderStack
                    downloadDialog: searchDownloadDialog
                }
                focus: true

                pushEnter: Transition {
                    enabled: Theme.animationsEnabled
                    NumberAnimation { property: "x"; from: item.width; to: 0; duration: 320; easing.type: Easing.OutCubic }
                    NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 320; easing.type: Easing.OutCubic }
                }
                pushExit: Transition {
                    enabled: Theme.animationsEnabled
                    NumberAnimation { property: "x"; from: 0; to: -item.width; duration: 320; easing.type: Easing.OutCubic }
                    NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 320; easing.type: Easing.InCubic }
                }
                popEnter: Transition {
                    enabled: Theme.animationsEnabled
                    NumberAnimation { property: "x"; from: item.width; to: 0; duration: 320; easing.type: Easing.OutCubic }
                    NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 320; easing.type: Easing.OutCubic }
                }
                popExit: Transition {
                    enabled: Theme.animationsEnabled
                    NumberAnimation { property: "x"; from: 0; to: item.width; duration: 320; easing.type: Easing.OutCubic }
                    NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 320; easing.type: Easing.InCubic }
                }
            }

            // ---------------- 数据包下载 ----------------
            StackView {
                id: dataPackStack
                anchors.fill: parent
                visible: opacity > 0
                opacity: root.modeIndex === 5 ? 1 : 0
                x: root.modeIndex === 5 ? 0 : (root.modeIndex < 5 ? -48 : 48)
                Behavior on opacity { enabled: Theme.animationsEnabled; NumberAnimation { duration: 260; easing.type: Easing.OutCubic } }
                Behavior on x { enabled: Theme.animationsEnabled; NumberAnimation { duration: 340; easing.type: Easing.OutCubic } }
                initialItem: SearchResourcePage {
                    type: "datapack"
                    stackView: dataPackStack
                    downloadDialog: searchDownloadDialog
                }
                focus: true

                pushEnter: Transition {
                    enabled: Theme.animationsEnabled
                    NumberAnimation { property: "x"; from: item.width; to: 0; duration: 320; easing.type: Easing.OutCubic }
                    NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 320; easing.type: Easing.OutCubic }
                }
                pushExit: Transition {
                    enabled: Theme.animationsEnabled
                    NumberAnimation { property: "x"; from: 0; to: -item.width; duration: 320; easing.type: Easing.OutCubic }
                    NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 320; easing.type: Easing.InCubic }
                }
                popEnter: Transition {
                    enabled: Theme.animationsEnabled
                    NumberAnimation { property: "x"; from: item.width; to: 0; duration: 320; easing.type: Easing.OutCubic }
                    NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 320; easing.type: Easing.OutCubic }
                }
                popExit: Transition {
                    enabled: Theme.animationsEnabled
                    NumberAnimation { property: "x"; from: 0; to: item.width; duration: 320; easing.type: Easing.OutCubic }
                    NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 320; easing.type: Easing.InCubic }
                }
            }
        }
    }

    DownloadDialog {
        id: downloadDialog
    }

    // Mod / modpack install dialogs are declared here (outside the StackView
    // pages) so they render like DownloadDialog instead of inside a page.
    ModDownloadDialog {
        id: modDownloadDialog
    }

    ModpackInstallDialog {
        id: modpackInstallDialog
    }

    SearchDownloadDialog {
        id: searchDownloadDialog
    }
}
