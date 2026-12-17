import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

Popup {
    id: panel
    signal closeRequested()

    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    anchors.centerIn: parent
    width: Math.min(540, parent ? parent.width - 48 : 540)
    height: Math.min(contentCol.implicitHeight + 32, parent ? Math.max(160, parent.height - 48) : 500)
    padding: 0

    Material.theme: theme.darkMode ? Material.Dark : Material.Light
    Material.accent: theme.accent
    Material.roundedScale: theme.radius

    onClosed: panel.closeRequested()

    background: Rectangle {
        color: theme.panelBackground
        border.color: theme.borderColor
        border.width: 1
        radius: theme.radius
    }

    readonly property var rows: [
        { keys: "Ctrl+N", label: qsTr("New window") },
        { keys: "Ctrl+O", label: qsTr("Open document") },
        { keys: "Ctrl+Shift+O", label: qsTr("Recent documents") },
        { keys: "Ctrl+S / Ctrl+Shift+S", label: qsTr("Save document") + " / " + qsTr("Save as") },
        { keys: "Ctrl+P", label: qsTr("Print Markdown source") },
        { keys: "Ctrl+F / Ctrl+H", label: qsTr("Find in document") + " / " + qsTr("Find and replace") },
        { keys: "Ctrl+G / Ctrl+Shift+G", label: qsTr("Find next / previous") },
        { keys: "Ctrl+E", label: qsTr("Use selection for find") },
        { keys: "Ctrl+B / Ctrl+I / Ctrl+K", label: qsTr("Bold / Italic / Link") },
        { keys: "Shift+Return", label: qsTr("Soft line break") },
        { keys: "Ctrl+= / Ctrl+- / Ctrl+0", label: qsTr("Increase / decrease / reset text size") },
        { keys: "Ctrl+Shift+;", label: qsTr("Toggle spell check") },
        { keys: "F11 / Super+F", label: qsTr("Toggle fullscreen") },
        { keys: "Ctrl+? / F1", label: qsTr("Show shortcuts") },
        { keys: "Ctrl+Q", label: qsTr("Quit") }
    ]

    contentItem: Flickable {
        clip: true
        contentWidth: width
        contentHeight: contentCol.implicitHeight + 32
        boundsBehavior: Flickable.StopAtBounds

        ScrollBar.vertical: ScrollBar {
            policy: ScrollBar.AsNeeded
        }

        ColumnLayout {
            id: contentCol
            x: 16
            y: 16
            width: parent.width - 32
            spacing: 8

            RowLayout {
                Layout.fillWidth: true

                Label {
                    text: qsTr("Keyboard Shortcuts")
                    font.family: backend.fontFamily
                    font.pixelSize: 14
                    font.bold: true
                    color: theme.foreground
                    Layout.fillWidth: true
                }

                ToolButton {
                    text: "×"
                    font.pixelSize: 15
                    onClicked: panel.close()
                }
            }

            Repeater {
                model: panel.rows
                delegate: RowLayout {
                    Layout.fillWidth: true
                    spacing: 12

                    Label {
                        text: modelData.label
                        color: theme.foreground
                        font.family: backend.fontFamily
                        font.pixelSize: 12
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                    }

                    Rectangle {
                        color: theme.codeBackground
                        radius: Math.min(4, theme.radius)
                        implicitWidth: keyLabel.implicitWidth + 12
                        implicitHeight: keyLabel.implicitHeight + 4

                        Label {
                            id: keyLabel
                            anchors.centerIn: parent
                            text: modelData.keys
                            color: theme.muted
                            font.family: backend.fontFamily
                            font.pixelSize: 11
                        }
                    }
                }
            }
        }
    }
}
