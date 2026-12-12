import QtQuick
import QtQuick.Controls
import PicViewer

// Photos-style details pane that slides in over the content instead of
// shrinking it, so the grid and the viewer keep their layout.
Item {
    id: root

    property string path: ""
    property Item backdropSource: null
    property int paneWidth: 320
    property bool shown: false

    signal closeRequested()

    readonly property var info: path.length > 0 ? ExifReader.info(path) : ({})
    readonly property var tags: info.tags === undefined ? [] : info.tags
    readonly property var exif: info.exif === undefined ? [] : info.exif
    readonly property string description: info.description === undefined ? "" : info.description

    visible: slide > 0.001
    width: paneWidth
    // The pane slides by a factor instead of by its position: a position bound to
    // the window width re-animates on every resize, which flashed the pane open
    // when the window was being scaled.
    readonly property real hiddenX: parent ? parent.width + 8 : 0
    readonly property real shownX: parent ? parent.width - width - 12 : 0
    property real slide: root.shown ? 1 : 0
    Behavior on slide { NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }
    x: hiddenX + (shownX - hiddenX) * slide

    component Row2: Item {
        id: rowItem
        property string label: ""
        property string value: ""
        width: parent ? parent.width : 0
        implicitHeight: Math.max(18, valueText.implicitHeight + 14)
        height: implicitHeight

        Text {
            id: labelText
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.topMargin: 4
            width: 78
            text: rowItem.label
            color: Theme.secondaryText
            font.pixelSize: 12
        }
        Text {
            id: valueText
            anchors.left: labelText.right
            anchors.leftMargin: 8
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.topMargin: 4
            text: rowItem.value
            color: Theme.text
            font.pixelSize: 12
            wrapMode: Text.WrapAtWordBoundaryOrAnywhere
        }
    }

    component SectionTitle: Text {
        property string title: ""
        text: title
        color: Theme.text
        font.pixelSize: 13
        font.bold: true
        topPadding: 8
        bottomPadding: 2
    }

    FrostedPanel {
        anchors.fill: parent
        radius: 10
        backdropSource: root.backdropSource
        tint: Theme.dark ? Qt.rgba(0.12, 0.12, 0.14, 0.76)
                         : Qt.rgba(0.985, 0.985, 0.99, 0.74)
    }

    Column {
        anchors.fill: parent
        anchors.margins: 14
        spacing: 2

        Item {
            width: parent.width
            height: 28
            Text {
                anchors.left: parent.left
                anchors.right: closeButton.left
                anchors.rightMargin: 8
                anchors.verticalCenter: parent.verticalCenter
                text: "详细信息"
                color: Theme.text
                font.pixelSize: 14
                font.bold: true
                elide: Text.ElideRight
            }
            IconButton {
                id: closeButton
                objectName: "detailPaneClose"
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                buttonSize: 26
                glyph: "\uE711"
                tooltip: "关闭"
                onClicked: root.closeRequested()
            }
        }

        Flickable {
            id: paneFlick
            width: parent.width
            height: parent.height - 28
            contentHeight: paneColumn.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

            Column {
                id: paneColumn
                width: paneFlick.width - 8
                spacing: 1

                SectionTitle { title: "基本信息" }
                Row2 { label: "名称"; value: root.info.name === undefined ? "" : root.info.name }
                Row2 { label: "日期"; value: root.info.taken !== undefined && root.info.taken.length > 0
                                                  ? root.info.taken : (root.info.modified === undefined ? "" : root.info.modified) }
                Row2 { label: "大小"; value: root.info.size === undefined ? "" : root.info.size }
                Row2 { label: "分辨率"; value: root.info.dimensions === undefined ? "" : root.info.dimensions }
                Row2 { label: "类型"; value: root.info.type === undefined ? "" : root.info.type }

                SectionTitle { title: "位置" }
                Row2 { label: "文件夹"; value: root.info.folder === undefined ? "" : root.info.folder }
                Row2 { label: "完整路径"; value: root.info.path === undefined ? "" : root.info.path }

                SectionTitle {
                    title: "标签"
                    visible: root.tags.length > 0
                }
                Row2 {
                    visible: root.tags.length > 0
                    label: root.tags.length > 0 ? root.tags[0].label : ""
                    value: root.tags.length > 0 ? root.tags[0].value : ""
                }
                Repeater {
                    model: Math.max(0, root.tags.length - 1)
                    Row2 {
                        label: root.tags[index + 1].label
                        value: root.tags[index + 1].value
                    }
                }

                SectionTitle {
                    title: "描述"
                    visible: root.description.length > 0
                }
                Text {
                    width: parent.width
                    visible: root.description.length > 0
                    text: root.description
                    color: Theme.text
                    font.pixelSize: 12
                    wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                    bottomPadding: 6
                }

                SectionTitle {
                    title: "拍摄信息"
                    visible: root.exif.length > 0
                }
                Repeater {
                    model: root.exif
                    Row2 {
                        label: modelData.label
                        value: modelData.value
                    }
                }

                Item { width: 1; height: 12 }
            }
        }
    }
}
