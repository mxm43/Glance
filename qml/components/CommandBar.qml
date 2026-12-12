import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import PicViewer

// Photos-style floating command bar over the thumbnail grid. While browsing
// ungrouped it is a small frosted pill in the top-right corner (item count,
// sort, group). It expands leftwards across the content area when date
// grouping is on (current date shown on the left) or items are selected
// (bulk actions on the left, "已选择 N 项 ×" on the right).
Item {
    id: root

    property bool favoritesMode: false
    property int selectedCount: 0
    // Selection mode can stay on with nothing selected; the bulk actions are
    // then shown but disabled.
    property bool selectionMode: selectedCount > 0
    property int itemCount: 0
    property string sortKey: "name"
    property bool sortAscending: true
    property bool groupByDate: false
    // "none", "date" or "type".
    property string groupMode: "none"
    property string title: ""
    // Only the files removed from the collection/folder are listed.
    property bool showExcludedOnly: false
    // Only the files added to the collection one by one are listed; there is
    // nothing removed to show there.
    property bool singlesView: false
    // Item used for the popup menus' frosted background (must not contain popups).
    property Item blurTarget: null
    // Item rendered (blurred) behind the bar; must not contain the bar itself.
    property Item backdropSource: null

    signal sortRequested(string key, bool ascending)
    signal groupModeRequested(string mode)
    signal showExcludedRequested(bool enabled)
    signal refreshRequested()
    signal addSelectionClicked()
    signal deleteSelectionClicked()
    signal deleteFilesClicked()
    signal copySelectionClicked()
    signal clearSelectionClicked()

    readonly property bool selecting: selectionMode
    readonly property bool expanded: grouped || selecting
    readonly property bool grouped: groupMode !== "" && groupMode !== "none"
    readonly property alias panelWidth: panel.width

    implicitHeight: 48

    readonly property var sortOptions: [
        { key: "name", label: "名称", glyph: "\uE8C1" },
        { key: "created", label: "创建日期", glyph: "\uE787" },
        { key: "modified", label: "修改日期", glyph: "\uE70F" },
        { key: "size", label: "大小", glyph: "\uE9F9" },
        { key: "type", label: "类型", glyph: "\uE8A5" },
        { key: "dimensions", label: "尺寸", glyph: "\uE740" }
    ]

    function sortLabel() {
        for (let i = 0; i < sortOptions.length; ++i)
            if (sortOptions[i].key === sortKey)
                return sortOptions[i].label
        return "名称"
    }

    readonly property var groupOptions: [
        { mode: "none", label: "不分组", glyph: "\uE8FD" },
        { mode: "date", label: "按日期", glyph: "\uE787" },
        { mode: "type", label: "按文件类型", glyph: "\uE8A5" }
    ]

    function groupLabel() {
        for (let i = 0; i < groupOptions.length; ++i)
            if (groupOptions[i].mode === groupMode)
                return groupOptions[i].label
        return "不分组"
    }

    component BarButton: Item {
        id: btn
        property string glyph: ""
        property string label: ""
        property bool checked: false
        property bool danger: false
        property string tooltip: ""
        signal clicked()

        implicitWidth: btnRow.implicitWidth + (label.length > 0 ? 20 : 18)
        implicitHeight: 34
        opacity: enabled ? 1 : 0.4

        Rectangle {
            anchors.fill: parent
            radius: 5
            color: area.pressed ? Theme.pressed
                                : (area.containsMouse || btn.checked ? Theme.hover : "transparent")
        }

        Row {
            id: btnRow
            anchors.centerIn: parent
            spacing: 8
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: btn.glyph
                font.family: Theme.iconFont
                font.pixelSize: 15
                color: btn.danger ? Theme.danger : (btn.checked ? Theme.accent : Theme.text)
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                visible: btn.label.length > 0
                text: btn.label
                font.pixelSize: 13
                color: btn.danger ? Theme.danger : Theme.text
            }
        }

        MouseArea {
            id: area
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: btn.clicked()
        }

        AppToolTip {
            objectName: "barButtonTip"
            visible: btn.tooltip.length > 0 && area.containsMouse
            text: btn.tooltip
        }
    }

    Item {
        id: panel
        objectName: "commandPanel"
        anchors.right: parent.right
        anchors.top: parent.top
        height: parent.height
        width: root.expanded ? root.width : Math.min(root.width, rightRow.implicitWidth + 16)
        clip: true

        Behavior on width {
            NumberAnimation { duration: 260; easing.type: Easing.OutCubic }
        }

        // ---- frosted background --------------------------------------------
        property rect backdropRect: Qt.rect(0, 0, 1, 1)
        function updateBackdropRect() {
            if (!root.backdropSource)
                return
            const pt = panel.mapToItem(root.backdropSource, 0, 0)
            backdropRect = Qt.rect(pt.x, pt.y, Math.max(1, width), Math.max(1, height))
        }
        onWidthChanged: updateBackdropRect()
        onHeightChanged: updateBackdropRect()
        Component.onCompleted: updateBackdropRect()
        Connections {
            target: root
            function onXChanged() { panel.updateBackdropRect() }
            function onYChanged() { panel.updateBackdropRect() }
            function onWidthChanged() { panel.updateBackdropRect() }
            function onBackdropSourceChanged() { panel.updateBackdropRect() }
        }

        ShaderEffectSource {
            id: backdrop
            anchors.fill: parent
            visible: false
            sourceItem: root.backdropSource
            sourceRect: panel.backdropRect
            live: true
            smooth: true
        }

        Rectangle {
            id: glassMask
            anchors.fill: parent
            radius: 8
            visible: false
            layer.enabled: true
        }

        MultiEffect {
            anchors.fill: parent
            visible: root.backdropSource !== null
            source: backdrop
            autoPaddingEnabled: false
            blurEnabled: true
            blur: 1.0
            blurMax: 48
            saturation: 0.1
            maskEnabled: true
            maskSource: glassMask
        }

        Rectangle {
            anchors.fill: parent
            radius: 8
            color: Theme.dark ? Qt.rgba(0.17, 0.17, 0.17, 0.80) : Qt.rgba(0.98, 0.98, 0.98, 0.82)
            border.width: 1
            border.color: Theme.dark ? "#22ffffff" : "#18000000"
        }

        // Swallow clicks so they do not reach the grid underneath.
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            onWheel: function(wheel) { wheel.accepted = false }
        }

        // ---- left: date title + bulk actions (expanded only) ----------------
        Row {
            id: leftRow
            anchors.left: parent.left
            anchors.leftMargin: 16
            anchors.verticalCenter: parent.verticalCenter
            spacing: 6
            opacity: root.expanded ? 1 : 0
            visible: opacity > 0
            Behavior on opacity {
                NumberAnimation { duration: root.expanded ? 260 : 120 }
            }

            Text {
                id: titleText
                objectName: "commandBarTitle"
                anchors.verticalCenter: parent.verticalCenter
                visible: text.length > 0
                text: root.title
                width: Math.min(implicitWidth, 240)
                elide: Text.ElideRight
                font.pixelSize: 15
                font.weight: Font.DemiBold
                color: Theme.text
                rightPadding: 6
            }

            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                visible: titleText.visible && root.selecting
                width: 1
                height: 22
                color: Theme.border
            }

            BarButton {
                objectName: "addSelectionButton"
                visible: root.selecting
                enabled: root.selectedCount > 0
                glyph: root.showExcludedOnly ? "\uE8FB" : "\uE734"
                label: root.showExcludedOnly ? "取消移出"
                                         : (root.favoritesMode ? "移到其他收藏夹" : "添加到收藏夹")
                onClicked: root.addSelectionClicked()
            }
            BarButton {
                objectName: "copySelectionButton"
                visible: root.selecting
                enabled: root.selectedCount > 0
                glyph: "\uE8C8"
                label: "复制"
                onClicked: root.copySelectionClicked()
            }
            // Nothing to un-favorite while the removed files are being shown.
            BarButton {
                objectName: "deleteSelectionButton"
                visible: root.selecting && !root.showExcludedOnly
                enabled: root.selectedCount > 0
                glyph: root.favoritesMode ? "\uE738" : "\uE74D"
                label: root.favoritesMode ? "从收藏夹移除" : "删除"
                danger: !root.favoritesMode
                onClicked: root.deleteSelectionClicked()
            }
            // Inside a collection the files themselves live on disk, so they
            // can still be deleted from there.
            BarButton {
                objectName: "deleteFilesButton"
                visible: root.selecting && root.favoritesMode
                enabled: root.selectedCount > 0
                glyph: "\uE74D"
                label: "删除文件"
                danger: true
                onClicked: root.deleteFilesClicked()
            }
        }

        // ---- right: count + sort/group (browsing) or selection pill ---------
        Row {
            id: rightRow
            anchors.right: parent.right
            anchors.rightMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            spacing: 2

            Text {
                objectName: "itemCountLabel"
                anchors.verticalCenter: parent.verticalCenter
                visible: !root.selecting
                text: root.itemCount + " 项"
                leftPadding: 6
                rightPadding: 6
                font.pixelSize: 13
                color: Theme.secondaryText
            }

            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                visible: !root.selecting
                width: 1
                height: 20
                color: Theme.border
            }

            BarButton {
                id: sortButton
                objectName: "sortButton"
                visible: !root.selecting
                glyph: "\uE8CB"
                tooltip: "排序：" + root.sortLabel() + (root.sortAscending ? "（升序）" : "（降序）")
                onClicked: sortMenu.popup(sortButton, sortButton.width - sortMenu.width,
                                          sortButton.height + 10)
            }
            BarButton {
                id: groupButton
                objectName: "groupButton"
                visible: !root.selecting
                glyph: "\uE8FD"
                checked: root.grouped
                tooltip: "分组：" + root.groupLabel()
                onClicked: groupMenu.popup(groupButton, groupButton.width - groupMenu.width,
                                           groupButton.height + 10)
            }
            // Inside a collection (or one of its folders) the button swaps the
            // grid to the files that were removed from it.
            BarButton {
                objectName: "showExcludedButton"
                visible: !root.selecting && root.favoritesMode && !root.singlesView
                glyph: "\uE7BA"
                checked: root.showExcludedOnly
                tooltip: root.showExcludedOnly ? "显示全部文件" : "只看移出收藏夹的文件"
                onClicked: root.showExcludedRequested(!root.showExcludedOnly)
            }
            BarButton {
                objectName: "refreshButton"
                visible: !root.selecting
                glyph: "\uE72C"
                tooltip: "刷新"
                onClicked: root.refreshRequested()
            }

            Rectangle {
                id: selectionPill
                objectName: "selectionPill"
                visible: root.selecting
                anchors.verticalCenter: parent.verticalCenter
                height: 32
                width: pillRow.implicitWidth + 24
                radius: 5
                color: pillArea.pressed ? Theme.pressed : (pillArea.containsMouse ? Theme.hover : "transparent")
                border.width: 1
                border.color: Theme.border

                Row {
                    id: pillRow
                    anchors.centerIn: parent
                    spacing: 10
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: "已选择 " + root.selectedCount + " 项"
                        font.pixelSize: 13
                        color: Theme.text
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: "\uE711"
                        font.family: Theme.iconFont
                        font.pixelSize: 11
                        color: Theme.text
                    }
                }

                MouseArea {
                    id: pillArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.clearSelectionClicked()
                }

                AppToolTip {
                    objectName: "clearSelectionTip"
                    visible: pillArea.containsMouse
                    text: "取消选择 (Esc)"
                }
            }
        }
    }

    AppMenu {
        id: groupMenu
        objectName: "groupMenu"
        blurTarget: root.blurTarget

        Repeater {
            model: root.groupOptions
            delegate: AppMenuItem {
                required property var modelData
                text: modelData.label
                iconGlyph: modelData.glyph
                selected: root.groupMode === modelData.mode
                onTriggered: root.groupModeRequested(modelData.mode)
            }
        }
    }

    AppMenu {
        id: sortMenu
        objectName: "sortMenu"
        blurTarget: root.blurTarget

        Repeater {
            model: root.sortOptions
            delegate: AppMenuItem {
                required property var modelData
                text: modelData.label
                iconGlyph: modelData.glyph
                selected: root.sortKey === modelData.key
                onTriggered: root.sortRequested(modelData.key, root.sortAscending)
            }
        }
        AppMenuSeparator {}
        AppMenuItem {
            text: "升序"
            iconGlyph: "\uE74A"
            selected: root.sortAscending
            onTriggered: root.sortRequested(root.sortKey, true)
        }
        AppMenuItem {
            text: "降序"
            iconGlyph: "\uE74B"
            selected: !root.sortAscending
            onTriggered: root.sortRequested(root.sortKey, false)
        }
    }
}
