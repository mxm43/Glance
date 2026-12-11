import QtQuick
import QtQuick.Controls
import PicViewer

MenuSeparator {
    id: control

    implicitHeight: 9
    padding: 0

    contentItem: Item {
        implicitHeight: 9

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.leftMargin: 10
            anchors.rightMargin: 10
            anchors.verticalCenter: parent.verticalCenter
            height: 1
            color: Theme.menuBorder
        }
    }
}
