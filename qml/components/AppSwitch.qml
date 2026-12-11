import QtQuick
import QtQuick.Controls
import PicViewer

// Windows-style toggle switch: the on state is a filled accent track with a
// contrast knob, the off state only an outline, so the two states are told
// apart at a glance instead of only by the knob position.
Switch {
    id: root

    // Exposed so tests can check that the two states really look different.
    readonly property color trackColor: track.color

    padding: 0
    topPadding: 6
    bottomPadding: 6
    opacity: enabled ? 1.0 : 0.4

    indicator: Rectangle {
        id: track
        implicitWidth: 40
        implicitHeight: 20
        x: root.leftPadding
        y: root.topPadding + (root.availableHeight - height) / 2
        radius: height / 2
        color: root.checked
               ? (root.down ? Qt.darker(Theme.accent, 1.15) : Theme.accent)
               : (root.hovered ? Theme.hover : "transparent")
        border.width: root.checked ? 0 : 1
        border.color: root.hovered ? Theme.text : Theme.secondaryText

        Rectangle {
            width: 12
            height: 12
            radius: width / 2
            y: (parent.height - height) / 2
            x: root.checked ? parent.width - width - 4 : 4
            color: root.checked
                   ? Theme.accentText
                   : (root.hovered ? Theme.text : Theme.secondaryText)
            Behavior on x {
                NumberAnimation { duration: 140; easing.type: Easing.OutCubic }
            }
        }
    }
}
