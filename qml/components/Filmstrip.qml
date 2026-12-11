import QtQuick
import QtQuick.Controls
import PicViewer

Rectangle {
    id: root

    property var model: null
    property int currentIndex: -1
    property bool visibleStrip: true

    signal activated(int index)

    readonly property int stripHeight: 74
    readonly property int scrubRowHeight: 22
    readonly property int stripTopPad: 2
    implicitHeight: visibleStrip ? stripHeight : 0
    visible: visibleStrip
    color: "transparent"

    // 0..1 for the visible window inside the strip, used to keep the whole-list
    // scrubber in sync when the thumbnails are scrolled or dragged.
    readonly property real scrollProgress: {
        const span = strip.contentWidth - strip.width
        if (span <= 0)
            return 0
        return Math.max(0, Math.min(1, strip.contentX / span))
    }

    ListView {
        id: strip
        objectName: "filmstripStrip"
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: root.stripHeight - root.stripTopPad
        anchors.leftMargin: 8
        anchors.rightMargin: 8
        anchors.topMargin: root.stripTopPad
        orientation: ListView.Horizontal
        spacing: 4
        model: root.model
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        currentIndex: root.currentIndex
        highlightFollowsCurrentItem: false

        // Only the thumbnail row reveals the whole-list scrubber.
        HoverHandler {
            id: stripHover
            onHoveredChanged: root.updateScrubber()
        }

        delegate: Item {
            width: 72
            height: strip.height

            Rectangle {
                anchors.centerIn: parent
                width: 68
                height: 68
                radius: 4
                color: "#242424"
                clip: true

                Image {
                    anchors.fill: parent
                    source: model.thumbUrl !== undefined ? model.thumbUrl : ""
                    asynchronous: true
                    cache: true
                    fillMode: Image.PreserveAspectCrop
                    visible: status === Image.Ready
                }

                Text {
                    anchors.centerIn: parent
                    visible: model.isFolder === true
                    text: "\uE8B7"
                    font.family: Theme.iconFont
                    font.pixelSize: 22
                    color: Theme.accent
                }

                Rectangle {
                    visible: model.isVideo === true
                    anchors.bottom: parent.bottom
                    anchors.right: parent.right
                    anchors.margins: 3
                    width: 16
                    height: 16
                    radius: 8
                    color: "#cc000000"
                    Text {
                        anchors.centerIn: parent
                        text: "\uE768"
                        font.family: Theme.iconFont
                        font.pixelSize: 8
                        color: "#ffffff"
                    }
                }

                Rectangle {
                    anchors.fill: parent
                    radius: 4
                    color: "transparent"
                    border.width: index === root.currentIndex ? 3 : 1
                    border.color: index === root.currentIndex ? Theme.accent : "#3b3b3b"
                }
            }

            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: root.activated(index)
            }
        }
    }

    onCurrentIndexChanged: {
        if (currentIndex >= 0)
            strip.positionViewAtIndex(currentIndex, ListView.Center)
    }

    onModelChanged: strip.positionViewAtIndex(Math.max(0, currentIndex), ListView.Center)

    // ------------------------------------------------------------------
    // Whole-list scrubber: fades in over the lower part of the thumbnails
    // while the mouse is over them, so huge folders (tens of thousands of
    // items) can be crossed in one drag without eating extra screen space.
    // ------------------------------------------------------------------
    readonly property int itemCount: model && model.count !== undefined ? model.count : 0
    readonly property int scrubIndex: Math.round(scrollProgress * Math.max(0, itemCount - 1))
    property bool scrubberWanted: false
    property int scrubValue: 0

    function updateScrubber() {
        if (stripHover.hovered || (scrubber.visible && scrubberHover.hovered) || scrubSlider.pressed) {
            hideTimer.stop()
            scrubberWanted = true
        } else {
            hideTimer.restart()
        }
    }

    Timer {
        id: hideTimer
        interval: 700
        onTriggered: root.scrubberWanted = false
    }

    Item {
        id: scrubber
        objectName: "filmstripScrubber"
        z: 2
        anchors.bottom: parent.bottom
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.min(parent.width - 16, 900)
        height: root.scrubRowHeight
        opacity: root.visibleStrip && root.itemCount > 1 && root.scrubberWanted ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 220; easing.type: Easing.OutCubic } }

        HoverHandler {
            id: scrubberHover
            onHoveredChanged: root.updateScrubber()
        }

        Rectangle {
            anchors.fill: parent
            radius: height / 2
            color: "#1f1f1f"
            border.width: 1
            border.color: "#33ffffff"
        }

        Text {
            id: firstLabel
            anchors.left: parent.left
            anchors.leftMargin: 10
            anchors.verticalCenter: parent.verticalCenter
            text: "1"
            color: "#c0c0c0"
            font.pixelSize: 10
        }

        Text {
            id: lastLabel
            anchors.right: parent.right
            anchors.rightMargin: 10
            anchors.verticalCenter: parent.verticalCenter
            text: root.itemCount.toLocaleString(Qt.locale(), "f", 0)
            color: "#c0c0c0"
            font.pixelSize: 10
        }

        Slider {
            id: scrubSlider
            objectName: "filmstripScrubSlider"
            anchors.left: firstLabel.right
            anchors.right: lastLabel.left
            anchors.leftMargin: 8
            anchors.rightMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            focusPolicy: Qt.NoFocus
            from: 0
            to: Math.max(1, root.itemCount - 1)
            stepSize: 1
            snapMode: Slider.SnapAlways
            live: true
            // Follows the strip; while dragging, the drag itself owns the value.
            value: scrubSlider.pressed ? root.scrubValue : root.scrubIndex
            readonly property int index: Math.round(value)

            onMoved: {
                root.scrubValue = Math.round(value)
                strip.positionViewAtIndex(index, ListView.Center)
            }
            onPressedChanged: {
                if (pressed)
                    root.scrubValue = Math.round(value)
                root.updateScrubber()
                if (!pressed && index !== root.currentIndex)
                    root.activated(index)
            }

            background: Rectangle {
                x: scrubSlider.leftPadding
                y: scrubSlider.topPadding + scrubSlider.availableHeight / 2 - height / 2
                width: scrubSlider.availableWidth
                height: 4
                radius: 2
                color: "#55ffffff"
                Rectangle {
                    width: scrubSlider.visualPosition * parent.width
                    height: parent.height
                    radius: 2
                    color: Theme.accent
                }
            }
            handle: Rectangle {
                x: scrubSlider.leftPadding + scrubSlider.visualPosition * (scrubSlider.availableWidth - width)
                y: scrubSlider.topPadding + scrubSlider.availableHeight / 2 - height / 2
                width: 16
                height: 16
                radius: 8
                color: "#ffffff"
                border.width: 3
                border.color: Theme.accent
            }
        }

        // Preview bubble while dragging.
        Rectangle {
            readonly property var entry: scrubSlider.pressed && root.model
                                         ? root.model.entryAt(scrubSlider.index) : ({})
            visible: scrubSlider.pressed
            width: 168
            height: 132
            radius: 8
            color: "#e6202020"
            border.width: 1
            border.color: "#33ffffff"
            anchors.bottom: parent.top
            anchors.bottomMargin: 2
            x: Math.max(0, Math.min(scrubber.width - width,
                                    scrubSlider.x + scrubSlider.handle.x
                                    + scrubSlider.handle.width / 2 - width / 2))

            Image {
                anchors.top: parent.top
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.topMargin: 8
                width: parent.width - 16
                height: 84
                fillMode: Image.PreserveAspectFit
                asynchronous: true
                source: parent.entry.thumbUrl !== undefined ? parent.entry.thumbUrl : ""
            }
            Text {
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 22
                width: parent.width - 16
                anchors.horizontalCenter: parent.horizontalCenter
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideMiddle
                text: parent.entry.fileName !== undefined ? parent.entry.fileName : ""
                color: "#ffffff"
                font.pixelSize: 11
            }
            Text {
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 6
                anchors.horizontalCenter: parent.horizontalCenter
                text: (scrubSlider.index + 1).toLocaleString(Qt.locale(), "f", 0) + " / "
                      + root.itemCount.toLocaleString(Qt.locale(), "f", 0)
                color: "#b0b0b0"
                font.pixelSize: 11
            }
        }
    }
}
