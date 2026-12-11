import QtQuick
import QtQuick.Controls
import QtQuick.Window
import PicViewer

Item {
    id: root

    property var appWindow: null
    property string windowTitle: "Glance"
    property bool maximized: false
    property string searchText: ""
    property bool searchVisible: true
    // A floating layer (details pane, dialog) owns the window: clicking the bar
    // asks for it to be dismissed, the search box goes quiet, and the caption
    // buttons below stay live - closing the window must always work.
    property bool passive: false

    signal closeRequested()
    signal searchEdited(string text)
    signal dismissRequested()

    implicitHeight: 48

    Rectangle {
        anchors.fill: parent
        color: Theme.window

        Rectangle {
            anchors.bottom: parent.bottom
            width: parent.width
            height: 1
            color: Theme.border
        }
    }

    MouseArea {
        anchors.fill: parent
        anchors.rightMargin: captionRow.width
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        property point pressPosition
        property bool moving: false

        onPressed: function(mouse) {
            if (root.passive)
                return
            pressPosition = Qt.point(mouse.x, mouse.y)
            moving = false
        }
        onPositionChanged: function(mouse) {
            if (root.passive)
                return
            if (pressedButtons & Qt.LeftButton && !moving
                    && Math.hypot(mouse.x - pressPosition.x, mouse.y - pressPosition.y)
                    >= Qt.styleHints.startDragDistance) {
                moving = true
                if (root.appWindow)
                    ShellIntegration.startSystemMove(root.appWindow)
            }
        }
        onDoubleClicked: function(mouse) {
            if (!root.passive && mouse.button === Qt.LeftButton)
                root.toggleMaximize()
        }
        onClicked: function(mouse) {
            if (root.passive) {
                if (mouse.button === Qt.LeftButton)
                    root.dismissRequested()
                return
            }
            if (mouse.button === Qt.RightButton && root.appWindow) {
                const pt = mapToItem(root.appWindow.contentItem, mouse.x, mouse.y)
                ShellIntegration.showSystemMenu(root.appWindow, pt.x, pt.y)
            }
        }
    }

    Row {
        anchors.left: parent.left
        anchors.leftMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        spacing: 6

        Image {
            objectName: "titleBarLogo"
            width: 18
            height: 18
            anchors.verticalCenter: parent.verticalCenter
            source: Theme.dark ? "../../resources/icons/glance-dark.svg"
                               : "../../resources/icons/glance-light.svg"
            sourceSize: Qt.size(width * Screen.devicePixelRatio, height * Screen.devicePixelRatio)
            smooth: true
            mipmap: true
        }

        Text {
            text: root.windowTitle
            color: Theme.text
            font.pixelSize: 12
            anchors.verticalCenter: parent.verticalCenter
            elide: Text.ElideRight
            width: Math.min(implicitWidth, Math.max(0, root.width - 220))
        }
    }

    TextField {
        id: searchField
        objectName: "searchField"
        anchors.centerIn: parent
        width: Math.min(420, root.width - 440)
        height: 32
        visible: root.searchVisible
        // Clicking into the search box would swallow the click that should
        // dismiss the layer on top of the grid.
        enabled: !root.passive
        placeholderText: "搜索图片和视频"
        text: root.searchText
        selectByMouse: true
        leftPadding: 32
        onTextEdited: root.searchEdited(text)

        background: Rectangle {
            radius: height / 2
            color: Theme.elevated
            border.width: 1
            border.color: searchField.activeFocus ? Theme.accent : Theme.border
        }

        Text {
            anchors.left: parent.left
            anchors.leftMargin: 10
            anchors.verticalCenter: parent.verticalCenter
            text: "\uE721"
            font.family: Theme.iconFont
            font.pixelSize: 13
            color: Theme.secondaryText
        }
    }

    Row {
        id: captionRow
        anchors.right: parent.right
        anchors.top: parent.top
        height: parent.height
        spacing: 0

        TitleButton {
            objectName: "windowMinimizeButton"
            width: 46
            height: captionRow.height
            glyph: "\uE921"
            onClicked: if (root.appWindow) root.appWindow.showMinimized()
        }
        TitleButton {
            objectName: "windowMaximizeButton"
            width: 46
            height: captionRow.height
            glyph: root.maximized ? "\uE923" : "\uE922"
            onClicked: root.toggleMaximize()
        }
        TitleButton {
            objectName: "windowCloseButton"
            width: 46
            height: captionRow.height
            glyph: "\uE8BB"
            isClose: true
            onClicked: {
                root.closeRequested()
                if (root.appWindow)
                    root.appWindow.close()
            }
        }
    }

    function toggleMaximize() {
        if (!appWindow)
            return
        if (appWindow.visibility === Window.Maximized)
            appWindow.showNormal()
        else
            appWindow.showMaximized()
    }
}
