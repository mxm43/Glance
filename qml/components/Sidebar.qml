import QtQuick
import QtQuick.Controls
import PicViewer

Rectangle {
    id: root

    // Collapsed to an icon rail until the pointer comes near or the sidebar is
    // pinned; the width itself is animated by the host that clips it.
    property bool expanded: true
    property bool pinned: false
    property int railWidth: 48
    property int fullWidth: 220

    // The settings gear keeps one fixed spot across both states, so the two
    // footers share the same margin and height and the glyph is centred on the
    // rail's axis.
    readonly property int footerMargin: 8
    readonly property int footerHeight: 36

    property var collections: []
    // Changes whenever favorite folders may have changed; the collection list
    // alone does not change when only a folder entry is added.
    property int favoritesRevision: 0
    // Folders opened from outside that are not part of the saved folder list.
    property var tempRoots: []
    property var roots: []
    property int currentCollectionId: -1
    property string currentFolder: ""
    property bool showingAllRoots: false
    property string favoritesLabel: ""

    signal collectionSelected(int id)
    signal folderSelected(string path)
    signal allRootsSelected()
    signal addFolderRequested()
    signal addCollectionRequested()
    signal collectionContextMenu(int id, var position)
    signal folderContextMenu(string path, var position)
    signal collectionFolderRequested(int collectionId)
    signal collectionFolderRemoveRequested(int collectionId, string path)
    signal collectionFolderContextMenu(int collectionId, string path, var position)
    signal importRequested()
    signal settingsRequested()
    signal pinToggled()
    signal expandRequested()
    signal folderReorderRequested(int from, int to)
    signal tempFolderSelected(string path)
    signal tempFolderContextMenu(string path, var position)

    color: Theme.surface
    border.width: 0

    // Clicking empty sidebar space leaves the grid's selection mode.
    signal blankAreaClicked()

    // ---- folder drag reordering -----------------------------------------
    property int folderDragIndex: -1
    property int folderDropIndex: -1
    property real folderDragFirstY: 0

    function beginFolderDrag(index, rowY) {
        folderDragIndex = index
        folderDropIndex = index
        // All rows move together, so the first row's y is a fixed reference.
        folderDragFirstY = rowY - index * 34
    }

    function updateFolderDrag(index, translationY) {
        const steps = Math.round(translationY / 34)
        const target = Math.max(0, Math.min(root.roots.length - 1, index + steps))
        folderDropIndex = target
    }

    function endFolderDrag() {
        const from = folderDragIndex
        const to = folderDropIndex
        folderDragIndex = -1
        folderDropIndex = -1
        if (from >= 0 && to >= 0 && from !== to)
            root.folderReorderRequested(from, to)
    }

    // Icon rail: the sidebar's sections as icons while it is collapsed.
    Item {
        id: rail
        objectName: "sidebarRail"
        width: root.railWidth
        height: root.height
        opacity: root.expanded ? 0 : 1
        visible: opacity > 0
        Behavior on opacity {
            NumberAnimation { duration: 120; easing.type: Easing.OutCubic }
        }

        Rectangle {
            anchors.right: parent.right
            width: 1
            height: parent.height
            color: Theme.border
        }

        Column {
            anchors.top: parent.top
            anchors.topMargin: 8
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: 2

            IconButton {
                objectName: "railCollections"
                buttonSize: 36
                glyph: "\uE734"
                tooltip: "收藏夹"
                onClicked: root.expandRequested()
            }
            IconButton {
                objectName: "railFolders"
                buttonSize: 36
                glyph: "\uE8B7"
                tooltip: "文件夹"
                onClicked: root.expandRequested()
            }
        }

        // Hit area and hover chrome only: the glyph itself is drawn once for
        // both states, see the shared text below.
        IconButton {
            objectName: "railSettings"
            anchors.bottom: parent.bottom
            anchors.bottomMargin: root.footerMargin
            anchors.horizontalCenter: parent.horizontalCenter
            buttonSize: root.footerHeight
            tooltip: "设置"
            onClicked: root.settingsRequested()
        }
    }

    Item {
        id: full
        objectName: "sidebarFull"
        width: root.fullWidth
        height: root.height
        opacity: root.expanded ? 1 : 0
        visible: opacity > 0
        Behavior on opacity {
            NumberAnimation { duration: 120; easing.type: Easing.OutCubic }
        }

    Flickable {
        id: flick
        anchors.fill: parent
        anchors.margins: 8
        anchors.bottomMargin: 56
        clip: true
        contentHeight: column.implicitHeight
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

        MouseArea {
            parent: flick.contentItem
            z: -1
            width: flick.width
            height: Math.max(flick.contentHeight, flick.height)
            onClicked: root.blankAreaClicked()
        }

        Column {
            id: column
            width: parent.width - 6
            spacing: 2

            Item {
                width: parent.width
                height: 30
                Row {
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 6
                    Text {
                        text: "\uE734"
                        font.family: Theme.iconFont
                        font.pixelSize: 12
                        color: Theme.secondaryText
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Text {
                        text: "收藏夹"
                        color: Theme.secondaryText
                        font.pixelSize: 12
                        font.bold: true
                        anchors.verticalCenter: parent.verticalCenter
                    }

                }
                IconButton {
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    buttonSize: 24
                    glyph: "\uE710"
                    tooltip: "新建收藏夹"
                    onClicked: root.addCollectionRequested()
                }
            }

            Repeater {
                model: root.collections
                delegate: Column {
                    id: collectionDelegate
                    required property var modelData
                    width: column.width
                    spacing: 0

                    // Folders favored as a whole; their media are what the
                    // collection shows, so the sidebar lists them explicitly.
                    function folders() {
                        root.collections
                        root.favoritesRevision
                        return FavoritesManager.folders(collectionDelegate.modelData.id)
                    }
                    readonly property var folderEntries: folders()
                    readonly property bool expandable: folderEntries.length > 0
                    property bool expanded: false

                    Rectangle {
                        id: collectionRow
                        objectName: "collectionRow"
                        width: parent.width
                        height: 34
                        radius: 4
                        readonly property bool rowHovered: rowMouse.containsMouse
                        color: (root.favoritesLabel.length > 0 && root.currentCollectionId === collectionDelegate.modelData.id)
                               ? Theme.selection
                               : (rowHovered ? Theme.hover : "transparent")

                        MouseArea {
                            id: rowMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            acceptedButtons: Qt.LeftButton | Qt.RightButton
                            onClicked: function(mouse) {
                                if (mouse.button === Qt.RightButton)
                                    root.collectionContextMenu(collectionDelegate.modelData.id,
                                                               mapToItem(null, mouse.x, mouse.y))
                                else
                                    root.collectionSelected(collectionDelegate.modelData.id)
                            }
                        }

                        Row {
                            anchors.left: parent.left
                            anchors.leftMargin: collectionDelegate.expandable ? 26 : 8
                            anchors.right: parent.right
                            anchors.rightMargin: 8
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 6

                            Text {
                                text: "\uE8B7"
                                font.family: Theme.iconFont
                                font.pixelSize: 13
                                color: Theme.accent
                                anchors.verticalCenter: parent.verticalCenter
                            }
                            Text {
                                width: parent.width - 22
                                text: collectionDelegate.modelData.name
                                color: Theme.text
                                font.pixelSize: 13
                                elide: Text.ElideRight
                                anchors.verticalCenter: parent.verticalCenter
                            }
                        }

                        // Declared last so it sits above the row's click area.
                        Item {
                            id: twisty
                            objectName: "collectionTwisty"
                            width: 16
                            height: 16
                            x: 4
                            anchors.verticalCenter: parent.verticalCenter
                            visible: collectionDelegate.expandable

                            Text {
                                anchors.centerIn: parent
                                text: collectionDelegate.expanded ? "\uE70D" : "\uE76C"
                                font.family: Theme.iconFont
                                font.pixelSize: 10
                                color: Theme.secondaryText
                            }
                            MouseArea {
                                id: twistyMouse
                                anchors.fill: parent
                                anchors.margins: -3
                                cursorShape: Qt.PointingHandCursor
                                onClicked: collectionDelegate.expanded = !collectionDelegate.expanded
                            }
                        }
                    }

                    Repeater {
                        model: collectionDelegate.expanded ? collectionDelegate.folderEntries : []
                        delegate: Rectangle {
                            id: folderRowItem
                            required property var modelData
                            objectName: "collectionFolderRowItem"
                            width: collectionDelegate.width
                            height: 30
                            radius: 4
                            opacity: modelData.exists ? 1.0 : 0.5
                            // A single hover source for the whole row: no child
                            // here takes hover, so sliding across the row (or
                            // onto its button) never drops the highlight.
                            readonly property bool rowHovered: folderRowMouse.containsMouse
                            // The remove button never takes hover itself (that
                            // would make the row highlight blink), so the row's
                            // own pointer position decides which tip is shown.
                            readonly property bool overRemoveButton: folderRowMouse.containsMouse
                                && folderRowMouse.mouseX >= removeButton.x
                                && folderRowMouse.mouseX <= removeButton.x + removeButton.width
                            color: rowHovered ? Theme.hover : "transparent"

                            MouseArea {
                                id: folderRowMouse
                                objectName: "collectionFolderRow"
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                acceptedButtons: Qt.LeftButton | Qt.RightButton
                                onClicked: function(mouse) {
                                    if (mouse.button === Qt.RightButton)
                                        root.collectionFolderContextMenu(
                                            collectionDelegate.modelData.id, modelData.path,
                                            mapToItem(null, mouse.x, mouse.y))
                                    else
                                        root.collectionFolderRequested(collectionDelegate.modelData.id)
                                }
                            }

                            FolderPathTip {
                                objectName: "collectionFolderPathTip"
                                visible: folderRowMouse.containsMouse && !folderRowItem.overRemoveButton
                                folderPath: modelData.path
                            }

                            AppToolTip {
                                objectName: "collectionFolderRemoveTip"
                                visible: folderRowItem.overRemoveButton
                                x: Math.round(removeButton.x + (removeButton.width - implicitWidth) / 2)
                                text: "从收藏夹移出"
                            }

                            Row {
                                anchors.left: parent.left
                                anchors.leftMargin: 26
                                anchors.right: removeButton.left
                                anchors.rightMargin: 4
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 6

                                Text {
                                    text: "\uE8B7"
                                    font.family: Theme.iconFont
                                    font.pixelSize: 12
                                    color: Theme.secondaryText
                                    anchors.verticalCenter: parent.verticalCenter
                                }
                                Text {
                                    width: parent.width - 20
                                    text: modelData.name
                                    color: Theme.text
                                    font.pixelSize: 12
                                    elide: Text.ElideRight
                                    anchors.verticalCenter: parent.verticalCenter
                                }
                            }

                            IconButton {
                                id: removeButton
                                objectName: "collectionFolderRemove"
                                // Fills the row's height so there is no dead gap
                                // between the row and the button.
                                width: 26
                                anchors.top: parent.top
                                anchors.bottom: parent.bottom
                                anchors.right: parent.right
                                anchors.rightMargin: 2
                                glyph: "\uE738"
                                // Always available while the folder is listed:
                                // hiding it on hover made it blink, because the
                                // button and its row compete for the hover.
                                hoverTracking: false
                                onClicked: root.collectionFolderRemoveRequested(
                                               collectionDelegate.modelData.id, modelData.path)
                            }
                        }
                    }
                }
            }

            Rectangle {
                width: column.width
                height: 30
                color: "transparent"
                visible: root.collections.length === 0
                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: 8
                    anchors.verticalCenter: parent.verticalCenter
                    text: "还没有收藏夹"
                    color: Theme.secondaryText
                    font.pixelSize: 12
                }
            }

            // Belongs to the collections above, not to the folder list below.
            Rectangle {
                objectName: "importFavoritesRow"
                width: column.width
                height: 32
                radius: 4
                color: importMouse.containsMouse ? Theme.hover : "transparent"

                Row {
                    anchors.left: parent.left
                    anchors.leftMargin: 8
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 8
                    Text {
                        text: "\uE8E5"
                        font.family: Theme.iconFont
                        font.pixelSize: 13
                        color: Theme.secondaryText
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Text {
                        text: "导入收藏夹…"
                        color: Theme.text
                        font.pixelSize: 13
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }

                MouseArea {
                    id: importMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    onClicked: root.importRequested()
                }
            }

            Item { width: 1; height: 10 }

            Item {
                width: parent.width
                height: 30
                Row {
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 6
                    Text {
                        text: "\uE8B7"
                        font.family: Theme.iconFont
                        font.pixelSize: 12
                        color: Theme.secondaryText
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Text {
                        text: "文件夹"
                        color: Theme.secondaryText
                        font.pixelSize: 12
                        font.bold: true
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }
                IconButton {
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    buttonSize: 24
                    glyph: "\uE8F4"
                    tooltip: "添加文件夹"
                    onClicked: root.addFolderRequested()
                }
            }

            Rectangle {
                width: column.width
                height: 34
                radius: 4
                color: (root.currentFolder.length === 0 && root.showingAllRoots)
                       ? Theme.selection
                       : (allRootsMouse.containsMouse ? Theme.hover : "transparent")

                Row {
                    anchors.left: parent.left
                    anchors.leftMargin: 8
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 8
                    Text {
                        text: "\uE80F"
                        font.family: Theme.iconFont
                        font.pixelSize: 13
                        color: Theme.secondaryText
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Text {
                        text: "所有文件夹"
                        color: Theme.text
                        font.pixelSize: 13
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }

                MouseArea {
                    id: allRootsMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    onClicked: root.allRootsSelected()
                }
            }

            Repeater {
                model: root.roots
                delegate: Rectangle {
                    id: folderRow
                    required property int index
                    required property var modelData
                    objectName: "sidebarFolderRow_" + index
                    width: column.width
                    height: 34
                    radius: 4
                    z: rowDrag.active ? 2 : 0
                    color: (root.currentFolder === modelData.path)
                           ? Theme.selection
                           : (folderMouse.containsMouse || rowDrag.active ? Theme.hover : "transparent")
                    opacity: modelData.exists ? 1.0 : 0.5

                    // Follows the pointer without touching the column layout.
                    transform: Translate {
                        y: root.folderDragIndex === folderRow.index ? rowDrag.activeTranslation.y : 0
                    }

                    // Dragging a row reorders the folder list. The rows are all
                    // the same height, so the target index is a simple distance
                    // / row-height calculation.
                    DragHandler {
                        id: rowDrag
                        xAxis.enabled: false
                        target: null
                        onActiveChanged: {
                            if (active)
                                root.beginFolderDrag(folderRow.index, folderRow.y)
                            else
                                root.endFolderDrag()
                        }
                        onActiveTranslationChanged: {
                            if (active)
                                root.updateFolderDrag(folderRow.index, activeTranslation.y)
                        }
                    }

                    Row {
                        anchors.left: parent.left
                        anchors.leftMargin: 8
                        anchors.right: parent.right
                        anchors.rightMargin: 8
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 8

                        Text {
                            text: modelData.path === root.currentFolder ? "\uE838" : "\uE8B7"
                            font.family: Theme.iconFont
                            font.pixelSize: 13
                            color: Theme.accent
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        Text {
                            width: parent.width - 30
                            text: modelData.name
                            color: Theme.text
                            font.pixelSize: 13
                            elide: Text.ElideRight
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }

                    MouseArea {
                        id: folderMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        onClicked: function(mouse) {
                            if (mouse.button === Qt.RightButton)
                                root.folderContextMenu(modelData.path, mapToItem(null, mouse.x, mouse.y))
                            else
                                root.folderSelected(modelData.path)
                        }
                    }

                    // Hidden while the row is being dragged around.
                    FolderPathTip {
                        objectName: "sidebarFolderPathTip"
                        visible: folderMouse.containsMouse && !rowDrag.active
                        folderPath: modelData.path
                    }
                }
            }

            // Where the dragged folder will land.
            Rectangle {
                parent: flick.contentItem
                objectName: "folderDropIndicator"
                x: 0
                width: column.width
                height: 2
                radius: 1
                color: Theme.accent
                z: 10
                visible: root.folderDragIndex >= 0 && root.folderDropIndex >= 0
                y: column.y + root.folderDragFirstY
                   + (root.folderDropIndex <= root.folderDragIndex
                      ? root.folderDropIndex : root.folderDropIndex + 1) * 34 - 1
            }

            // Folders opened from outside (Explorer, command line) that are not
            // saved in the list above; they disappear with the app.
            Item {
                width: parent.width
                height: root.tempRoots.length > 0 ? 40 : 0
                visible: root.tempRoots.length > 0
                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: 8
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: 8
                    text: "临时文件夹"
                    color: Theme.secondaryText
                    font.pixelSize: 12
                    font.bold: true
                }
            }

            Repeater {
                model: root.tempRoots
                delegate: Rectangle {
                    required property int index
                    required property var modelData
                    objectName: "tempFolderRow_" + index
                    width: column.width
                    height: 34
                    radius: 4
                    color: (root.currentFolder === modelData.path)
                           ? Theme.selection
                           : (tempMouse.containsMouse ? Theme.hover : "transparent")
                    opacity: modelData.exists ? 1.0 : 0.5

                    Row {
                        anchors.left: parent.left
                        anchors.leftMargin: 8
                        anchors.right: parent.right
                        anchors.rightMargin: 8
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 8

                        Text {
                            text: "\uE8B7"
                            font.family: Theme.iconFont
                            font.pixelSize: 13
                            color: Theme.accent
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        Text {
                            width: parent.width - 30
                            text: modelData.name
                            color: Theme.text
                            font.pixelSize: 13
                            elide: Text.ElideRight
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }

                    MouseArea {
                        id: tempMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        onClicked: function(mouse) {
                            if (mouse.button === Qt.RightButton)
                                root.tempFolderContextMenu(modelData.path,
                                                           mapToItem(null, mouse.x, mouse.y))
                            else
                                root.tempFolderSelected(modelData.path)
                        }
                    }

                    FolderPathTip {
                        objectName: "tempFolderPathTip"
                        visible: tempMouse.containsMouse
                        folderPath: modelData.path
                    }
                }
            }
        }
    }

        Row {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.margins: root.footerMargin
            height: root.footerHeight
            spacing: 4

            ItemDelegate {
                objectName: "sidebarSettings"
                width: parent.width - pinButton.width - parent.spacing
                height: parent.height
                padding: 0
                onClicked: root.settingsRequested()
                contentItem: Item {
                    // The gear is not drawn here: a single shared glyph keeps
                    // the icon still while the two panel states cross-fade.
                    Text {
                        x: root.railWidth / 2 + 14
                        anchors.verticalCenter: parent.verticalCenter
                        text: "设置"
                        color: Theme.text
                        font.pixelSize: 13
                    }
                }
            }

            // Pinned: the sidebar keeps its space. Unpinned: it floats above the
            // grid and collapses as soon as the pointer leaves.
            IconButton {
                id: pinButton
                objectName: "sidebarPin"
                buttonSize: root.footerHeight
                glyph: root.pinned ? "\uE840" : "\uE718"
                checked: root.pinned
                tooltip: root.pinned ? "取消固定侧边栏 (Ctrl+B)" : "固定侧边栏 (Ctrl+B)"
                onClicked: root.pinToggled()
            }
        }
    }

    // One gear for both states: fading two copies of it made the icon blink and
    // shift while the panel resized.
    Text {
        objectName: "sidebarSettingsGlyph"
        text: "\uE713"
        font.family: Theme.iconFont
        font.pixelSize: Theme.iconSize
        color: Theme.text
        x: root.railWidth / 2 - width / 2
        y: root.height - root.footerMargin - root.footerHeight / 2 - height / 2
    }
}
