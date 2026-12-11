import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import PicViewer

Item {
    id: root

    property string thumbSource: ""
    // Identifies the shown item (its path), so a recycled tile never shows
    // the previous item's picture as a fallback.
    property string itemKey: ""
    property string filePath: ""
    property bool isVideo: false
    property bool isFolder: false
    property bool exists: true
    property bool selected: false
    // Pushes the selection circle down when a floating bar covers the tile top.
    property real markerOffset: 0
    property bool selectable: true
    // While any item is selected, every tile shows its selection circle.
    property bool selectionMode: false
    property bool showCaption: false
    property string caption: ""
    property string subtitle: ""
    property int radius: Theme.cardRadius
    property int durationMs: 0
    // Inside a collection every tile is a favorite; its star removes it again.
    property bool favorited: false

    // The card frame is drawn above the picture, so it stays unbroken where the
    // thumbnail's rounded corners meet the border.
    readonly property int frameWidth: selected ? 2 : 1
    readonly property color frameColor: selected ? Theme.accent : Theme.border

    readonly property string durationText: {        if (root.durationMs <= 0)
            return ""
        const total = Math.round(root.durationMs / 1000)
        const hours = Math.floor(total / 3600)
        const minutes = Math.floor((total % 3600) / 60)
        const seconds = total % 60
        const tail = String(seconds).padStart(2, "0")
        const mm = String(minutes).padStart(2, "0")
        return hours > 0 ? hours + ":" + mm + ":" + tail : mm + ":" + tail
    }

    onThumbSourceChanged: mediaSnap.scheduleUpdate()

    signal tapped(var mouse)
    signal doubleTapped()
    signal rightClicked(var mouse)
    signal selectionToggled()
    signal infoClicked()
    signal favoriteClicked()
    // Set by the grid once a press in selection mode turned into a sweep, so
    // the release does not also toggle the tile it ended on.
    property bool sweepConsumed: false

    // Loaded on demand so hovering never blocks scrolling.
    property var hoverInfo: infoArea.containsMouse && root.filePath.length > 0
                            ? ExifReader.summary(root.filePath) : ({})
    readonly property bool quickActionsVisible: (mouseArea.containsMouse
                                                 || infoArea.containsMouse
                                                 || favoriteArea.containsMouse)
                                                && root.exists && !root.selectionMode

    Rectangle {
        id: tile
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: root.showCaption ? parent.height - 40 : parent.height
        radius: root.radius
        color: root.selected ? (Theme.dark ? "#1d3550" : "#cde3f7") : Theme.elevated
        // Painted by `cardFrame` below instead, on top of the picture.
        border.width: 0
        clip: true

        // The media is rendered through MultiEffect so the tile gets real
        // rounded corners instead of square picture corners.
        Item {
            id: mediaArea
            anchors.fill: parent
            anchors.margins: root.selected ? 10 : 1
            Behavior on anchors.margins { NumberAnimation { id: marginAnimation; duration: 120; easing.type: Easing.OutCubic } }

            Item {
                id: mediaContent
                anchors.fill: parent

                // Previous thumbnail of the same item (e.g. a lower resolution
                // one) stays visible while a new source loads, so tiles never
                // blink.
                Image {
                    id: fallbackPreview
                    property string itemKey: ""
                    anchors.fill: parent
                    asynchronous: true
                    cache: true
                    fillMode: Image.PreserveAspectCrop
                    visible: !root.isFolder && preview.status !== Image.Ready
                             && status === Image.Ready && itemKey === root.itemKey
                    onStatusChanged: mediaSnap.scheduleUpdate()
                }

                // Photos-style selection: the picture shrinks inside a tinted frame.
                Image {
                    id: preview
                    anchors.fill: parent
                    source: root.thumbSource
                    asynchronous: true
                    cache: true
                    fillMode: Image.PreserveAspectCrop
                    visible: status === Image.Ready && !root.isFolder
                    onStatusChanged: {
                        if (status === Image.Ready) {
                            fallbackPreview.itemKey = root.itemKey
                            fallbackPreview.source = source
                        }
                        mediaSnap.scheduleUpdate()
                    }
                }

                // Placeholder while the thumbnail is being generated (or unsupported).
                Column {
                    anchors.centerIn: parent
                    spacing: 6
                    visible: !root.isFolder && preview.status !== Image.Ready
                             && !fallbackPreview.visible
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: root.isVideo ? "\uE714" : "\uE91B"
                        font.family: Theme.iconFont
                        font.pixelSize: 30
                        color: Theme.secondaryText
                    }
                }

                Column {
                    anchors.centerIn: parent
                    spacing: 8
                    visible: root.isFolder
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: "\uE8B7"
                        font.family: Theme.iconFont
                        font.pixelSize: Math.min(root.width, root.height) * 0.3
                        color: Theme.accent
                    }
                }

                Rectangle {
                    visible: !root.exists
                    anchors.fill: parent
                    color: root.selected ? Theme.selection : Theme.hover
                    Text {
                        anchors.centerIn: parent
                        text: "路径不可用"
                        color: Theme.secondaryText
                        font.pixelSize: 12
                    }
                }
            }

            Rectangle {
                id: mediaMask
                anchors.fill: parent
                // Concentric with the tile's frame: the picture must stop at the
                // inner edge of the border, otherwise its corners cover the
                // border arc.
                radius: Math.max(0, root.radius - root.frameWidth)
                color: "white"
                visible: false
                layer.enabled: true
                layer.smooth: true
            }

            // Snapshot of the tile content, so the effect can round its corners.
            // Live only while selection is animating; otherwise it repaints on
            // demand to keep a grid full of thumbnails cheap.
            ShaderEffectSource {
                id: mediaSnap
                visible: false
                anchors.fill: parent
                sourceItem: mediaContent
                hideSource: true
                live: root.selectionMode || root.selected || marginAnimation.running
                smooth: true
                onWidthChanged: scheduleUpdate()
                onHeightChanged: scheduleUpdate()
                Component.onCompleted: scheduleUpdate()
            }

            MultiEffect {
                anchors.fill: parent
                source: mediaSnap
                autoPaddingEnabled: false
                maskEnabled: true
                maskSource: mediaMask
            }
        }

        // Videos show their running time instead of a "video" label.
        Text {
            objectName: "videoDuration"
            visible: root.isVideo && root.durationText.length > 0
            anchors.left: parent.left
            anchors.bottom: parent.bottom
            anchors.leftMargin: 8
            anchors.bottomMargin: 8
            // Same 26px line box as the corner buttons, so both sit on one
            // centre line and the digits match the icon height.
            height: 26
            verticalAlignment: Text.AlignVCenter
            z: 2
            text: root.durationText
            color: "#ccffffff"
            font.pixelSize: 17
        }

        // Selection marker
        Rectangle {
            id: selectionMarker
            visible: root.selectable && (root.selected || root.selectionMode
                                         || mouseArea.containsMouse || selectionArea.containsMouse)
            z: 2
            anchors.top: parent.top
            anchors.right: parent.right
            anchors.margins: 8
            anchors.topMargin: 8 + root.markerOffset
            width: 22
            height: 22
            radius: 11
            color: root.selected ? Theme.accent : "#99000000"
            border.width: root.selected ? 0 : 1
            border.color: "#ffffff"
            Text {
                visible: root.selected
                anchors.centerIn: parent
                text: "\uE73E"
                font.family: Theme.iconFont
                font.pixelSize: 10
                color: Theme.accentText
            }
        }

        // Hover wash: rounded and inset by the frame width, so it never paints
        // over the rounded corners or the border of the card.
        Rectangle {
            objectName: "cardHoverHighlight"
            anchors.fill: parent
            anchors.margins: root.frameWidth
            radius: Math.max(0, tile.radius - root.frameWidth)
            color: mouseArea.containsMouse ? Theme.hover : "transparent"
            visible: mouseArea.containsMouse && !root.selected
        }

        Rectangle {
            objectName: "cardFrame"
            anchors.fill: parent
            radius: root.radius
            color: "transparent"
            border.width: root.frameWidth
            border.color: root.frameColor
        }
    }

    Column {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: tile.bottom
        anchors.topMargin: 4
        visible: root.showCaption
        Text {
            width: parent.width
            text: root.caption
            color: Theme.text
            font.pixelSize: 12
            elide: Text.ElideMiddle
        }
        Text {
            width: parent.width
            text: root.subtitle
            color: Theme.secondaryText
            font.pixelSize: 11
            elide: Text.ElideRight
            visible: text.length > 0
        }
    }

    MouseArea {
        id: mouseArea
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        cursorShape: Qt.PointingHandCursor

        // In selection mode the drag belongs to the grid's sweep: the list must
        // not steal it and scroll itself out from under the pointer.
        preventStealing: root.selectionMode

        onClicked: function(mouse) {
            if (mouse.button === Qt.RightButton) {
                root.rightClicked(mouse)
                return
            }
            if (root.sweepConsumed)
                return
            root.tapped(mouse)
        }
        onDoubleClicked: function(mouse) {
            if (mouse.button === Qt.LeftButton)
                root.doubleTapped()
        }

        MouseArea {
            id: selectionArea
            objectName: "selectionToggle"
            x: tile.width - width - 2
            y: 2 + root.markerOffset
            width: 34
            height: 34
            enabled: root.selectable
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            preventStealing: root.selectionMode
            onClicked: {
                if (!root.sweepConsumed)
                    root.selectionToggled()
            }
            onDoubleClicked: {}
        }

        // Photos-style quick actions in the bottom-right corner of the card.
        Row {
            id: quickActions
            z: 3
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.rightMargin: 8
            anchors.bottomMargin: 8
            spacing: 6
            opacity: root.quickActionsVisible ? 1 : 0
            visible: opacity > 0
            Behavior on opacity { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }

            // Icons only: solid glyphs on a transparent footprint, so bright
            // thumbnails stay visible through the thin outline.
            Item {
                id: infoButton
                objectName: "cardInfoButton"
                width: 26
                height: 26
                scale: infoArea.containsMouse ? 1.12 : 1.0
                Behavior on scale { NumberAnimation { duration: 100; easing.type: Easing.OutCubic } }
                Text {
                    anchors.centerIn: parent
                    text: "\uE946"
                    font.family: Theme.iconFont
                    font.pixelSize: 16
                    anchors.verticalCenterOffset: 0
                    color: "#ffffff"
                    style: Text.Outline
                    styleColor: "#80000000"
                }
                MouseArea {
                    id: infoArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.infoClicked()
                }
                AppToolTip {
                    objectName: "cardInfoTip"
                    visible: infoArea.containsMouse && root.hoverInfo.name !== undefined
                    delay: 220
                    contentItem: Column {
                        spacing: 2
                        Text {
                            text: root.hoverInfo.name === undefined ? "" : root.hoverInfo.name
                            color: Theme.text
                            font.pixelSize: 12
                            font.bold: true
                            elide: Text.ElideMiddle
                            width: Math.min(implicitWidth, 240)
                        }
                        Text {
                            text: root.hoverInfo.date === undefined ? "" : root.hoverInfo.date
                            color: Theme.secondaryText
                            font.pixelSize: 11
                        }
                        Text {
                            text: {
                                const size = root.hoverInfo.size === undefined ? "" : root.hoverInfo.size
                                const dims = root.hoverInfo.dimensions === undefined
                                             ? "" : root.hoverInfo.dimensions
                                if (size.length === 0)
                                    return dims
                                return dims.length === 0 ? size : size + "  \u00b7  " + dims
                            }
                            color: Theme.secondaryText
                            font.pixelSize: 11
                        }
                    }
                }
            }

            Item {
                id: favoriteButton
                objectName: "cardFavoriteButton"
                width: 26
                height: 26
                scale: favoriteArea.containsMouse ? 1.12 : 1.0
                Behavior on scale { NumberAnimation { duration: 100; easing.type: Easing.OutCubic } }
                Text {
                    anchors.centerIn: parent
                    // Filled star inside a collection, outline while browsing.
                    text: root.favorited ? "\uE735" : "\uE734"
                    font.family: Theme.iconFont
                    font.pixelSize: 16
                    anchors.verticalCenterOffset: -1
                    color: "#ffffff"
                    style: Text.Outline
                    styleColor: "#80000000"
                }
                MouseArea {
                    id: favoriteArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.favoriteClicked()
                }
                AppToolTip {
                    visible: favoriteArea.containsMouse
                    delay: 400
                    text: root.favorited ? "\u4ece\u6536\u85cf\u5939\u79fb\u9664"
                                         : "\u6dfb\u52a0\u5230\u6536\u85cf\u5939"
                }
            }
        }
    }

}
