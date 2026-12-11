import QtQuick
import QtQuick.Controls
import PicViewer

MenuItem {
    id: control

    property string iconGlyph: ""
    property bool danger: false
    property bool selected: false

    // The menu surface is translucent in both themes, so the text color flips
    // with the highlight to keep contrast. Danger rows turn into a solid red
    // pill with white content when highlighted.
    readonly property color menuTextColor: control.highlighted && control.enabled
        ? (control.danger ? "#ffffff" : Theme.menuHighlightText)
        : (control.enabled ? (control.danger ? Theme.menuDanger : Theme.menuText)
                           : Theme.menuTextDisabled)

    // The control does not derive its width from a custom contentItem, so the
    // implicit width has to be set on the item itself.
    implicitWidth: 190
    implicitHeight: 32
    padding: 0

    // The checked state is drawn on the right by this component, so the built-in
    // indicator (a second check mark on the left) is suppressed.
    indicator: Item { implicitWidth: 0; implicitHeight: 0 }

    background: Rectangle {
        anchors.fill: parent
        anchors.leftMargin: 4
        anchors.rightMargin: 4
        anchors.topMargin: 1
        anchors.bottomMargin: 1
        radius: 5
        color: control.highlighted && control.enabled
               ? (control.danger ? Theme.menuHighlightDanger : Theme.menuHighlight)
               : "transparent"
    }

    contentItem: Item {
        implicitHeight: 30
        implicitWidth: 190

        Text {
            id: icon
            anchors.left: parent.left
            anchors.leftMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            width: 16
            horizontalAlignment: Text.AlignHCenter
            visible: control.iconGlyph.length > 0
            text: control.iconGlyph
            font.family: Theme.iconFont
            font.pixelSize: 13
            color: control.menuTextColor
        }

        Text {
            id: label
            anchors.left: icon.visible ? icon.right : parent.left
            anchors.leftMargin: icon.visible ? 10 : 12
            anchors.right: checkMark.visible ? checkMark.left : parent.right
            anchors.rightMargin: 10
            anchors.verticalCenter: parent.verticalCenter
            text: control.text
            font.pixelSize: 13
            color: control.menuTextColor
            elide: Text.ElideRight
        }

        Text {
            id: checkMark
            anchors.right: parent.right
            anchors.rightMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            visible: control.selected || (control.checkable && control.checked)
            text: "\uE73E"
            font.family: Theme.iconFont
            font.pixelSize: 11
            color: control.menuTextColor
        }
    }
}
