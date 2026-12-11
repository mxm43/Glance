import QtQuick
import QtQuick.Controls

// Slider whose track is split at the current value: the left part uses
// `progressColor`, the right part `trackColor`, so position is readable at a
// glance. The knob is hidden until hover/drag unless `handleAlwaysVisible`.
Slider {
    id: root

    property color trackColor: Qt.rgba(1, 1, 1, 0.30)
    property color progressColor: "#ffffff"
    property color handleColor: progressColor
    property int trackThickness: 4
    property int handleDiameter: 12
    property bool handleAlwaysVisible: false

    implicitHeight: 24
    leftPadding: handleDiameter / 2
    rightPadding: handleDiameter / 2
    hoverEnabled: true
    focusPolicy: Qt.NoFocus

    background: Item {
        x: root.leftPadding
        y: root.topPadding + root.availableHeight / 2 - height / 2
        width: root.availableWidth
        height: root.trackThickness

        Rectangle {
            objectName: "mediaSliderTrack"
            anchors.fill: parent
            radius: height / 2
            color: root.trackColor
        }

        Rectangle {
            objectName: "mediaSliderProgress"
            width: Math.max(0, Math.min(parent.width, parent.width * root.visualPosition))
            height: parent.height
            radius: height / 2
            color: root.progressColor
        }
    }

    handle: Rectangle {
        objectName: "mediaSliderHandle"
        readonly property real centerOffset: root.leftPadding
                                                + root.visualPosition * root.availableWidth
        x: centerOffset - width / 2
        y: root.topPadding + root.availableHeight / 2 - height / 2
        width: root.handleDiameter
        height: root.handleDiameter
        radius: width / 2
        color: root.handleColor
        opacity: root.handleAlwaysVisible || root.pressed || root.hovered ? 1 : 0

        Behavior on opacity {
            NumberAnimation { duration: 140 }
        }
    }
}
