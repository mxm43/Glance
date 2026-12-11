import QtQuick
import QtQuick.Controls
import PicViewer

Item {
    id: root

    property string glyph: ""
    property string tooltip: ""
    property bool checked: false
    property bool isDanger: false
    property int buttonSize: 34
    property color glyphColor: isDanger ? Theme.danger : Theme.text
    // Rows that show this button on their own hover turn this off, so the
    // button never takes the hover away from the row it belongs to.
    property bool hoverTracking: true

    signal clicked()

    implicitWidth: buttonSize
    implicitHeight: buttonSize
    opacity: enabled ? 1.0 : 0.4

    Rectangle {
        anchors.fill: parent
        radius: 4
        color: mouseArea.pressed
               ? Theme.pressed
               : (mouseArea.containsMouse || root.checked ? Theme.hover : "transparent")
        border.width: root.checked ? 1 : 0
        border.color: Theme.border
    }

    Text {
        anchors.centerIn: parent
        text: root.glyph
        font.family: Theme.iconFont
        font.pixelSize: Theme.iconSize
        color: root.glyphColor
    }

    MouseArea {
        id: mouseArea
        anchors.fill: parent
        hoverEnabled: root.hoverTracking
        enabled: root.enabled
        cursorShape: Qt.PointingHandCursor
        onClicked: root.clicked()
    }

    AppToolTip {
        objectName: "iconButtonTip"
        visible: root.tooltip.length > 0 && mouseArea.containsMouse
        text: root.tooltip
    }
}
