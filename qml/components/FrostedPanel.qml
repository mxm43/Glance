import QtQuick
import QtQuick.Effects
import PicViewer

// Rounded surface with a blurred backdrop, used by the detail pane and the
// settings dialog. The pixels behind the panel are snapshotted from
// `backdropSource` (which must not contain this panel) and blurred on the GPU.
Item {
    id: root

    property Item backdropSource: null
    property color tint: Theme.dark ? Qt.rgba(0.13, 0.13, 0.15, 0.72)
                                    : Qt.rgba(0.98, 0.98, 0.99, 0.68)
    property color borderColor: Theme.menuBorder
    property real radius: 12
    property int borderWidth: 1
    property bool shadow: true

    property rect backdropRect: Qt.rect(0, 0, 1, 1)

    function refreshBackdrop() {
        if (!root.backdropSource)
            return
        const pt = root.mapToItem(root.backdropSource, 0, 0)
        root.backdropRect = Qt.rect(pt.x, pt.y, Math.max(1, root.width), Math.max(1, root.height))
    }

    onWidthChanged: refreshBackdrop()
    onHeightChanged: refreshBackdrop()
    onXChanged: refreshBackdrop()
    onYChanged: refreshBackdrop()
    onVisibleChanged: if (visible) Qt.callLater(refreshBackdrop)
    onBackdropSourceChanged: Qt.callLater(refreshBackdrop)
    Component.onCompleted: Qt.callLater(refreshBackdrop)

    Connections {
        target: root.parent
        function onXChanged() { root.refreshBackdrop() }
        function onYChanged() { root.refreshBackdrop() }
    }

    ShaderEffectSource {
        id: backdrop
        anchors.fill: parent
        visible: false
        sourceItem: root.backdropSource
        sourceRect: root.backdropRect
        live: true
        smooth: true
    }

    // MultiEffect needs a layer as mask, so the rounded shape is rendered into
    // its own hidden layer.
    Rectangle {
        id: glassMask
        anchors.fill: parent
        radius: root.radius
        color: "white"
        visible: false
        layer.enabled: true
        layer.smooth: true
    }

    MultiEffect {
        anchors.fill: parent
        visible: root.backdropSource !== null
        source: backdrop
        autoPaddingEnabled: false
        blurEnabled: true
        blur: 1.0
        blurMax: 64
        blurMultiplier: 0.5
        saturation: Theme.dark ? -0.1 : 0.2
        brightness: Theme.dark ? -0.1 : 0.08
        maskEnabled: true
        maskSource: glassMask
    }

    Rectangle {
        id: shadowSource
        anchors.fill: parent
        radius: root.radius
        color: Theme.dark ? "#202022" : "#f3f3f3"
        visible: false
        layer.enabled: root.shadow
    }

    MultiEffect {
        source: shadowSource
        anchors.fill: parent
        z: -1
        visible: root.shadow
        // Keep the original surface, but constrain its shifted shadow to the
        // same rounded bounds as the tint and blurred backdrop.
        autoPaddingEnabled: false
        maskEnabled: true
        maskSource: glassMask
        shadowEnabled: true
        shadowColor: Theme.dark ? "#70000000" : "#38000000"
        shadowBlur: 0.9
        shadowVerticalOffset: 3
    }

    Rectangle {
        anchors.fill: parent
        radius: root.radius
        color: root.tint
        border.width: root.borderWidth
        border.color: root.borderColor
    }
}
