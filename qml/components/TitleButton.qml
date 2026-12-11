import QtQuick
import PicViewer

Item {
    id: root

    property string glyph: ""
    property bool isClose: false

    signal clicked()

    width: 46
    implicitHeight: 32

    Rectangle {
        anchors.fill: parent
        color: root.isClose
               ? (mouseArea.pressed || mouseArea.containsMouse ? "#c42b1c" : "transparent")
               : (mouseArea.pressed ? Theme.pressed
                                    : (mouseArea.containsMouse ? Theme.hover : "transparent"))
    }

    Text {
        anchors.centerIn: parent
        text: root.glyph
        font.family: Theme.iconFont
        font.pixelSize: 10
        color: root.isClose && mouseArea.containsMouse ? "#ffffff" : Theme.text
    }

    MouseArea {
        id: mouseArea
        anchors.fill: parent
        hoverEnabled: true
        onClicked: root.clicked()
    }
}
