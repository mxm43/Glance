import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import PicViewer

// Photos-style context menu with a real frosted glass surface. The pixels
// behind the menu are snapshotted to a GPU texture (ShaderEffectSource) and
// blurred by MultiEffect entirely on the GPU. blurTarget must be set and must
// not contain the popup overlay (otherwise the menu would sample itself).
Menu {
    id: control

    padding: 5

    // Item whose coordinate system the crop rectangle is expressed in.
    property Item blurTarget: null

    background: Item {
        id: bg
        implicitWidth: 190
        implicitHeight: 40

        // GPU snapshot of the area exactly behind this popup.
        ShaderEffectSource {
            id: backdrop
            anchors.fill: parent
            visible: false
            sourceItem: control.blurTarget
            sourceRect: control._backdropRect
            live: true
            smooth: true
        }

        // MultiEffect needs a texture provider as mask, so the rounded shape is
        // rendered into its own (hidden) layer.
        Rectangle {
            id: glassMask
            anchors.fill: parent
            radius: 8
            color: "white"
            visible: false
            layer.enabled: true
            layer.smooth: true
        }

        MultiEffect {
            id: glass
            anchors.fill: parent
            visible: control.blurTarget !== null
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

        // Tint + rounded corners + border on top of the blurred backdrop.
        Rectangle {
            id: surface
            anchors.fill: parent
            radius: 8
            color: Theme.menuSurface
            border.width: 1
            border.color: Theme.menuBorder
        }

        // Soft shadow behind the rounded surface (source must be a layer).
        Rectangle {
            id: shadowSource
            anchors.fill: parent
            radius: 8
            color: Theme.dark ? "#202022" : "#f3f3f3"
            visible: false
            layer.enabled: true
        }

        MultiEffect {
            source: shadowSource
            anchors.fill: parent
            z: -1
            autoPaddingEnabled: true
            shadowEnabled: true
            shadowColor: Theme.dark ? "#70000000" : "#38000000"
            shadowBlur: 0.9
            shadowVerticalOffset: 3
            shadowHorizontalOffset: 0
        }
    }

    property rect _backdropRect: Qt.rect(0, 0, 1, 1)

    // Map the background's real scene position (after Popup clamps it inside
    // the window) into blurTarget coordinates.
    function _updateBackdropRect() {
        if (!control.blurTarget || !control.background)
            return
        const bgItem = control.background
        const pt = bgItem.mapToItem(control.blurTarget, 0, 0)
        control._backdropRect = Qt.rect(pt.x, pt.y, Math.max(1, bgItem.width), Math.max(1, bgItem.height))
    }

    onAboutToShow: Qt.callLater(_updateBackdropRect)
    onOpened: _updateBackdropRect()
    onXChanged: if (visible) _updateBackdropRect()
    onYChanged: if (visible) _updateBackdropRect()
    onWidthChanged: if (visible) _updateBackdropRect()
    onHeightChanged: if (visible) _updateBackdropRect()
}
