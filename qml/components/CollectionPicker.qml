import QtQuick
import QtQuick.Controls
import PicViewer

Dialog {
    id: root

    property var collections: []
    property string heading: "添加到收藏夹"
    property string subtitle: ""

    signal picked(int collectionId)
    signal createRequested(string name)

    modal: false
    closePolicy: Popup.CloseOnEscape
    focus: true
    anchors.centerIn: parent
    width: 380
    padding: 16

    background: Rectangle {
        color: Theme.elevated
        radius: 8
        border.width: 1
        border.color: Theme.border
    }

    contentItem: Column {
        spacing: 0

        Text {
            text: root.heading
            color: Theme.text
            font.pixelSize: 16
            font.bold: true
        }
        Text {
            topPadding: 4
            text: root.subtitle
            color: Theme.secondaryText
            font.pixelSize: 12
            visible: text.length > 0
        }

        Item { width: 1; height: 10 }

        Repeater {
            model: root.collections

            Rectangle {
                width: parent.width
                height: 36
                radius: 4
                color: rowMouse.containsMouse ? Theme.hover : "transparent"

                Row {
                    anchors.left: parent.left
                    anchors.leftMargin: 8
                    anchors.right: parent.right
                    anchors.rightMargin: 8
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 8

                    Text {
                        text: "\uE8B7"
                        font.family: Theme.iconFont
                        font.pixelSize: 13
                        color: Theme.accent
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Text {
                        text: modelData.name
                        color: Theme.text
                        font.pixelSize: 13
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width - 26
                        elide: Text.ElideRight
                    }
                }

                MouseArea {
                    id: rowMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    onClicked: {
                        root.picked(modelData.id)
                        root.close()
                    }
                }
            }
        }

        Item { width: 1; height: 8 }

        Row {
            width: parent.width
            spacing: 8

            TextField {
                id: newName
                width: parent.width - 90
                height: 32
                placeholderText: "新建收藏夹名称"
                selectByMouse: true
            }
            Button {
                width: 78
                height: 32
                text: "创建并添加"
                enabled: newName.text.trim().length > 0
                onClicked: {
                    root.createRequested(newName.text.trim())
                    newName.text = ""
                    root.close()
                }
            }
        }
    }

    footer: Item {
        width: 1
        height: 8
    }
}
