import QtQuick
import QtQuick.Controls
import PicViewer

// Sidebar folder rows only have room for the last path segment, so hovering one
// reveals the whole path. Long paths wrap instead of being cut off.
AppToolTip {
    id: root

    property string folderPath: ""

    contentItem: Text {
        // Windows form, matching how the path reads elsewhere in the app.
        text: root.folderPath.replace(/\//g, "\\")
        color: Theme.text
        font.pixelSize: 12
        wrapMode: Text.WrapAnywhere
        width: Math.min(implicitWidth, 320)
    }
}
