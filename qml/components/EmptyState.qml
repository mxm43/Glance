import QtQuick
import QtQuick.Controls
import PicViewer

Item {
    id: root

    property string title: ""
    property string description: ""
    property string glyph: "\uE91B"
    property string actionText: ""
    property bool actionVisible: false

    signal actionTriggered()

    Column {
        anchors.centerIn: parent
        spacing: 10
        width: Math.min(parent.width - 80, 420)

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: root.glyph
            font.family: Theme.iconFont
            font.pixelSize: 44
            color: Theme.secondaryText
        }
        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            text: root.title
            color: Theme.text
            font.pixelSize: 16
        }
        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            text: root.description
            color: Theme.secondaryText
            font.pixelSize: 13
            wrapMode: Text.WordWrap
            visible: text.length > 0
        }
        Button {
            objectName: "emptyStateAction"
            anchors.horizontalCenter: parent.horizontalCenter
            visible: root.actionVisible && root.actionText.length > 0
            text: root.actionText
            onClicked: root.actionTriggered()
        }
    }
}
