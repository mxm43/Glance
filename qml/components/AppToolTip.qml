import QtQuick
import QtQuick.Controls
import PicViewer

// The one tooltip look used everywhere: rounded, themed, and shown above the
// item - which puts it above the pointer - unless there is no room up there.
ToolTip {
    id: root

    delay: 600
    padding: 8

    x: parent ? Math.round((parent.width - implicitWidth) / 2) : 0
    y: parent
       ? (parent.mapToItem(null, 0, 0).y > implicitHeight + 8
          ? -implicitHeight - 6
          : parent.height + 6)
       : 0

    background: Rectangle {
        radius: 6
        color: Theme.dark ? "#ee262628" : "#f2fbfbfb"
        border.width: 1
        border.color: Theme.border
    }

    contentItem: Text {
        text: root.text
        color: Theme.text
        font.pixelSize: 12
        wrapMode: Text.NoWrap
    }
}
