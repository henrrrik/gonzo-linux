import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

Popup {
    id: popup
    signal filePicked(string path)
    signal closeRequested()

    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    width: Math.min(340, parent ? parent.width - 32 : 340)
    height: Math.min(col.implicitHeight + 16, parent ? Math.max(120, parent.height - 60) : 400)
    padding: 0

    Material.theme: theme.darkMode ? Material.Dark : Material.Light
    Material.accent: theme.accent
    Material.roundedScale: theme.radius

    onClosed: popup.closeRequested()

    background: Rectangle {
        color: theme.panelBackground
        border.color: theme.borderColor
        border.width: 1
        radius: theme.radius
    }

    contentItem: Flickable {
        clip: true
        contentWidth: width
        contentHeight: col.implicitHeight + 16
        boundsBehavior: Flickable.StopAtBounds

        ScrollBar.vertical: ScrollBar {
            policy: ScrollBar.AsNeeded
        }

        ColumnLayout {
            id: col
            x: 8
            y: 8
            width: parent.width - 16
            spacing: 4

            Label {
                visible: backend.recentFiles.length === 0
                text: qsTr("No recent documents")
                color: theme.muted
                font.family: backend.fontFamily
                font.pixelSize: 12
                padding: 8
            }

            Repeater {
                model: backend.recentFiles
                delegate: ItemDelegate {
                    Layout.fillWidth: true
                    implicitHeight: 32
                    text: modelData.split("/").pop()
                    font.family: backend.fontFamily
                    font.pixelSize: 12
                    ToolTip.visible: hovered
                    ToolTip.text: modelData
                    onClicked: {
                        popup.close()
                        popup.filePicked(modelData)
                    }
                }
            }

            Rectangle {
                visible: backend.recentFiles.length > 0
                Layout.fillWidth: true
                height: 1
                color: theme.borderColor
            }

            ItemDelegate {
                visible: backend.recentFiles.length > 0
                Layout.fillWidth: true
                implicitHeight: 30
                text: qsTr("Clear Recent")
                font.family: backend.fontFamily
                font.pixelSize: 11
                onClicked: {
                    backend.clearRecentFiles()
                    popup.close()
                }
            }
        }
    }
}
