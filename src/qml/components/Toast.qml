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

// Bottom-right toast notification. Auto-dismissing; caller positions it.
Item {
    id: root
    property string text: ""
    property string kind: "info"      // "info" | "success" | "error"
    property int duration: 3000
    property bool showing: false

    signal dismissed()

    function show(msg, dur) {
        text = msg
        if (dur !== undefined) duration = dur
        showing = true
    }

    width: 320
    height: 48
    visible: showing

    Behavior on opacity { enabled: Theme.animationsEnabled; NumberAnimation { duration: 200; easing.type: Easing.OutCubic } }

    Rectangle {
        anchors.fill: parent
        radius: Theme.shapeLarge
        color: {
            if (root.kind === "success") return Qt.rgba(0.2, 0.8, 0.4, 0.18)
            if (root.kind === "error") return Qt.rgba(0.9, 0.3, 0.3, 0.18)
            return Qt.alpha(palette.window, Theme.transparencyOpacity)
        }
        border.color: Qt.alpha(palette.mid, 0.35)
        border.width: 1
    }

    RowLayout {
        anchors.fill: parent
        anchors.margins: 12
        spacing: 8

        AppIcon {
            iconName: {
                if (root.kind === "success") return "circle-check"
                if (root.kind === "error") return "exclamation-circle"
                return "info-circle"
            }
            iconSize: 16
            Layout.alignment: Qt.AlignVCenter
            tint: {
                if (root.kind === "success") return "#2ecc71"
                if (root.kind === "error") return "#e74c3c"
                return ""
            }
        }

        Text {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignVCenter
            text: root.text
            font.pixelSize: 13
            color: palette.text
            elide: Text.ElideRight
            wrapMode: Text.NoWrap
        }
    }

    Timer {
        id: autoDismiss
        running: root.showing
        interval: root.duration
        repeat: false
        onTriggered: {
            root.showing = false
            root.dismissed()
        }
    }
}
