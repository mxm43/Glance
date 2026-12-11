import QtQuick
import PicViewer

Rectangle {
    id: root

    property string message: ""
    property bool isError: false

    width: Math.min(parent ? parent.width - 80 : 400, label.implicitWidth + 32)
    height: 40
    radius: 8
    color: isError ? Theme.danger : Theme.elevated
    border.width: 1
    border.color: Theme.border
    opacity: 0
    visible: opacity > 0

    function show(text, error) {
        message = text
        isError = error === true
        opacity = 1
        hideTimer.restart()
    }

    Text {
        id: label
        anchors.centerIn: parent
        text: root.message
        color: root.isError ? "#ffffff" : Theme.text
        font.pixelSize: 13
    }

    Timer {
        id: hideTimer
        interval: 2600
        onTriggered: root.opacity = 0
    }

    Behavior on opacity {
        NumberAnimation { duration: 160 }
    }
}
