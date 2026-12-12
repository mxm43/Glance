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

    // The settings gear keeps one fixed spot across both states, so the two
    // footers share the same margin and height and the glyph is centred on the
    // rail's axis.
    readonly property int footerMargin: 8
    readonly property int footerHeight: 36

    property var collections: []
    // Changes whenever favorite folders may have changed; the collection list
    // alone does not change when only a folder entry is added.
    property int favoritesRevision: 0
    // The folder list as one ordered set, straight from the browser: [{path, name,
    // exists, pinned}]. Any row can be dragged anywhere in it.
    property var folderRows: []
    property int currentCollectionId: -1
    property string currentFolder: ""
    // Collection whose "files added one by one" view is on screen, or -1.
    property int currentSinglesCollectionId: -1
    property bool showingAllRoots: false
    property string favoritesLabel: ""

    signal collectionSelected(int id)
    signal folderSelected(string path)
    signal allRootsSelected()
    signal addFolderRequested()
    signal addCollectionRequested()
    signal collectionContextMenu(int id, var position)
    signal folderContextMenu(string path, bool pinned, var position)
    signal collectionFolderRequested(int collectionId, string path)
    // The files that were added to the collection one by one.
    signal collectionSinglesRequested(int collectionId)
    signal collectionFolderRemoveRequested(int collectionId, string path)
    signal collectionFolderContextMenu(int collectionId, string path, var position)
    // A favored folder dragged onto another collection.
    signal collectionFolderMoveRequested(int fromCollectionId, int toCollectionId, string path)
    signal collectionFolderReorderRequested(int collectionId, int from, int to)
    signal importRequested()
    signal settingsRequested()
    signal pinToggled()
    signal expandRequested()
    signal folderReorderRequested(int from, int to)
    // The pin button on a folder row saves it to the list or drops it back to
    // "opened for now".
    signal folderPinToggled(string path, bool pinned)
    // A folder dragged onto a collection (from the folder list or Explorer)
    // is added to it.
    signal folderToCollectionRequested(string path, int collectionId)

    color: Theme.surface
    border.width: 0

    // Clicking empty sidebar space leaves the grid's selection mode.
    signal blankAreaClicked()

    // ---- folder drag reordering -----------------------------------------
    // Row height plus the column spacing.
    readonly property int folderRowPitch: 36
    property int folderDragIndex: -1
    property int folderDropIndex: -1
    property real folderDragFirstY: 0
    // Blue line showing where the row will land (in column coordinates).
    property bool dropLineVisible: false
    property real dropLineY: 0
    // Collection highlighted as the target of a folder drag: one of these is
    // set by an internal drag (from the folder list), the other by the window's
    // drop area when folders come in from Explorer.
    property int folderDragOverCollection: -1
    property int dropTargetCollectionId: -1

    function beginFolderDrag(index, rowY) {
        folderDragIndex = index
        folderDropIndex = index
        folderDragOverCollection = -1
        // All rows move together, so the first row's y is a fixed reference.
        folderDragFirstY = rowY - index * folderRowPitch
        dropLineVisible = true
        dropLineY = folderDragFirstY + (index <= folderDragIndex ? index : index + 1) * folderRowPitch
    }

    function updateFolderDrag(index, centerY, translationY) {
        // A folder dropped on a collection above the list is added to it.
        const overCollection = collectionIdAt(column.mapToItem(null, 0, centerY + translationY))
        if (overCollection > 0) {
            folderDragOverCollection = overCollection
            folderDropIndex = -1
            dropLineVisible = false
            return
        }
        folderDragOverCollection = -1
        // Every row takes part: the list is one order, and the pin only decides
        // whether the folder comes back after a restart.
        const steps = Math.round(translationY / folderRowPitch)
        folderDropIndex = Math.max(0, Math.min(root.folderRows.length - 1, index + steps))
        dropLineVisible = true
        dropLineY = folderDragFirstY
                    + (folderDropIndex <= index ? folderDropIndex : folderDropIndex + 1) * folderRowPitch
    }

    function endFolderDrag() {
        const from = folderDragIndex
        const to = folderDropIndex
        const toCollection = folderDragOverCollection
        folderDragIndex = -1
        folderDropIndex = -1
        folderDragOverCollection = -1
        dropLineVisible = false
        if (from < 0 || from >= root.folderRows.length)
            return
        if (toCollection > 0) {
            root.folderToCollectionRequested(root.folderRows[from].path, toCollection)
            return
        }
        if (to >= 0 && from !== to)
            root.folderReorderRequested(from, to)
    }

    // ---- favored folder drag between / inside collections ----------------
    property int folderEntryDragFromCollection: -1
    property string folderEntryDragPath: ""
    property point folderEntryDragOrigin: Qt.point(0, 0)
    property int folderEntryDropCollection: -1
    // Reordering among the folders of the same collection.
    property int folderEntryDragIndex: -1
    property int folderEntryDragCount: 0
    property real folderEntryDragListTop: 0
    property int folderEntryDropIndex: -1
    property bool folderEntryReorderVisible: false
    property real folderEntryReorderY: 0

    function beginFolderEntryDrag(collectionId, path, origin, index, listTop, count) {
        folderEntryDragFromCollection = collectionId
        folderEntryDragPath = path
        folderEntryDragOrigin = origin
        folderEntryDragIndex = index
        folderEntryDragListTop = listTop
        folderEntryDragCount = count
        folderEntryDropIndex = index
        folderEntryDropCollection = -1
        folderEntryReorderVisible = false
    }

    function updateFolderEntryDrag(scenePoint) {
        const target = collectionIdAt(scenePoint)
        if (target > 0 && target !== folderEntryDragFromCollection) {
            folderEntryDropCollection = target
            // The row lands among that collection's folders: show the same
            // landing line there instead of only highlighting the collection.
            folderEntryReorderVisible = true
            folderEntryReorderY = collectionFoldersEndY(target)
            return
        }
        folderEntryDropCollection = -1
        // The pointer can be anywhere over this collection's own rows, which
        // collectionIdAt() does not cover (it only matches header rows).
        const local = column.mapFromItem(null, scenePoint.x, scenePoint.y)
        const top = folderEntryDragListTop
        const bottom = top + folderEntryDragCount * 30
        if (local.y < top - 20 || local.y > bottom + 20) {
            folderEntryReorderVisible = false
            return
        }
        const reached = Math.round((local.y - top - 15) / 30)
        folderEntryDropIndex = Math.max(0, Math.min(folderEntryDragCount - 1, reached))
        folderEntryReorderVisible = true
        folderEntryReorderY = folderEntryDragListTop
            + (folderEntryDropIndex <= folderEntryDragIndex
               ? folderEntryDropIndex : folderEntryDropIndex + 1) * 30
    }

    function endFolderEntryDrag() {
        const fromCollection = folderEntryDragFromCollection
        const toCollection = folderEntryDropCollection
        const path = folderEntryDragPath
        const fromIndex = folderEntryDragIndex
        const toIndex = folderEntryDropIndex
        const reorder = folderEntryReorderVisible
        folderEntryDragFromCollection = -1
        folderEntryDragPath = ""
        folderEntryDropCollection = -1
        folderEntryDragIndex = -1
        folderEntryDropIndex = -1
        folderEntryReorderVisible = false
        if (fromCollection <= 0)
            return
        if (toCollection > 0 && path.length > 0) {
            root.collectionFolderMoveRequested(fromCollection, toCollection, path)
            return
        }
        if (reorder && fromIndex >= 0 && toIndex >= 0 && fromIndex !== toIndex)
            root.collectionFolderReorderRequested(fromCollection, fromIndex, toIndex)
    }

    // Bottom of a collection in the tree: under its folders, or right under the
    // header while it is collapsed (or empty).
    function collectionFoldersEndY(id) {
        for (let i = 0; i < collectionRepeater.count; ++i) {
            const entry = collectionRepeater.itemAt(i)
            if (!entry || !entry.modelData || entry.modelData.id !== id)
                continue
            return entry.mapToItem(column, 0, entry.height).y
        }
        return 0
    }

    // Collection whose header row contains the given scene point, -1 otherwise.
    // Shared by the folder drags and by the window's drop area, which uses it to
    // tell whether folders dragged in from Explorer are landing on a collection.
    function collectionIdAt(scenePoint) {
        // Nothing is droppable while the sidebar is collapsed to its icon rail.
        if (!full.visible)
            return -1
        for (let i = 0; i < collectionRepeater.count; ++i) {
            const entry = collectionRepeater.itemAt(i)
            if (!entry || !entry.headerRow)
                continue
            // The whole tree row counts, so an expanded collection can be hit
            // on its folders too.
            const topLeft = entry.mapToItem(null, 0, 0)
            if (scenePoint.x >= topLeft.x && scenePoint.x <= topLeft.x + entry.width
                    && scenePoint.y >= topLeft.y && scenePoint.y <= topLeft.y + entry.height)
                return entry.modelData.id
        }
        return -1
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
        // The panel fills whatever width the host was given: the sidebar can be
        // dragged wider, and its rows have to grow with it.
        width: root.width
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
                id: collectionRepeater
                model: root.collections
                delegate: Column {
                    id: collectionDelegate
                    required property var modelData
                    width: column.width
                    spacing: 0
                    // Used to find the collection under a dragged folder row.
                    readonly property Item headerRow: collectionRow

                    // Folders favored as a whole; their media are what the
                    // collection shows, so the sidebar lists them explicitly.
                    function folders() {
                        root.collections
                        root.favoritesRevision
                        return FavoritesManager.folders(collectionDelegate.modelData.id)
                    }
                    readonly property var folderEntries: folders()
                    // Files added to the collection one by one: listed by a
                    // fixed row of their own instead of a folder entry.
                    function singleCount() {
                        root.collections
                        root.favoritesRevision
                        return FavoritesManager.singleFileCount(collectionDelegate.modelData.id)
                    }
                    readonly property int singleFiles: singleCount()
                    readonly property bool expandable: folderEntries.length > 0
                                                       || singleFiles > 0
                    // Comes back the way it was left, per collection.
                    property bool expanded: AppSettings.isCollectionExpanded(
                                                collectionDelegate.modelData.id)
                    onExpandedChanged: AppSettings.setCollectionExpanded(
                                           collectionDelegate.modelData.id, expanded)

                    Rectangle {
                        id: collectionRow
                        objectName: "collectionRow"
                        width: parent.width
                        height: 34
                        radius: 4
                        readonly property bool rowHovered: rowMouse.containsMouse
                        color: (root.favoritesLabel.length > 0 && root.currentCollectionId === collectionDelegate.modelData.id)
                               ? Theme.selection
                               : ((root.folderEntryDropCollection === collectionDelegate.modelData.id
                                   || root.folderDragOverCollection === collectionDelegate.modelData.id
                                                  || root.dropTargetCollectionId === collectionDelegate.modelData.id)
                                  ? Theme.selection
                                  : (rowHovered ? Theme.hover : "transparent"))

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
                            anchors.leftMargin: 26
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
                            // Kept in place for an empty collection so every
                            // name starts at the same x.
                            opacity: collectionDelegate.expandable ? 1.0 : 0.45

                            Text {
                                anchors.centerIn: parent
                                text: collectionDelegate.expandable && collectionDelegate.expanded
                                      ? "\uE70D" : "\uE76C"
                                font.family: Theme.iconFont
                                font.pixelSize: 10
                                color: Theme.secondaryText
                            }
                            MouseArea {
                                id: twistyMouse
                                anchors.fill: parent
                                anchors.margins: -3
                                enabled: collectionDelegate.expandable
                                cursorShape: Qt.PointingHandCursor
                                onClicked: collectionDelegate.expanded = !collectionDelegate.expanded
                            }
                        }
                    }

                    // Fixed row at the top: the media added to the collection one
                    // by one. It is not a favored folder, so it cannot be
                    // dragged, dropped on or sorted; the photo glyph and the
                    // hairline keep it from reading as one.
                    Column {
                        id: singlesBlock
                        width: collectionDelegate.width
                        visible: collectionDelegate.expanded
                                 && collectionDelegate.singleFiles > 0

                        Rectangle {
                            id: singlesRow
                            objectName: "collectionSinglesRow"
                            width: parent.width
                            height: 30
                            radius: 4
                            color: singlesMouse.containsMouse
                                   || root.currentSinglesCollectionId === collectionDelegate.modelData.id
                                   ? Theme.hover : "transparent"

                            MouseArea {
                                id: singlesMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: root.collectionSinglesRequested(
                                               collectionDelegate.modelData.id)
                            }

                            AppToolTip {
                                objectName: "collectionSinglesTip"
                                visible: singlesMouse.containsMouse
                                x: 26
                                text: "只显示单张加入收藏夹的文件"
                            }

                            Row {
                                anchors.left: parent.left
                                anchors.leftMargin: 26
                                anchors.right: parent.right
                                anchors.rightMargin: 8
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 6

                                Text {
                                    text: "\uE91B"
                                    font.family: Theme.iconFont
                                    font.pixelSize: 12
                                    color: Theme.secondaryText
                                    anchors.verticalCenter: parent.verticalCenter
                                }
                                Text {
                                    width: parent.width - 26 - countText.implicitWidth
                                    text: "单张收藏"
                                    color: Theme.text
                                    font.pixelSize: 12
                                    elide: Text.ElideRight
                                    anchors.verticalCenter: parent.verticalCenter
                                }
                                Text {
                                    id: countText
                                    objectName: "collectionSinglesCount"
                                    text: collectionDelegate.singleFiles
                                    color: Theme.secondaryText
                                    font.pixelSize: 11
                                    anchors.verticalCenter: parent.verticalCenter
                                }
                            }
                        }

                        // Divider between the fixed row and the folders below it.
                        Rectangle {
                            width: parent.width - 34
                            x: 26
                            height: 1
                            visible: collectionDelegate.folderEntries.length > 0
                            color: Theme.border
                        }
                    }

                    Repeater {
                        model: collectionDelegate.expanded ? collectionDelegate.folderEntries : []
                        delegate: Rectangle {
                            id: folderRowItem
                            required property var modelData
                            required property int index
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
                            color: rowHovered || root.currentFolder === modelData.path
                                   ? Theme.hover : "transparent"

                            // Dropping it on another collection moves it there,
                            // exclusions included.
                            transform: Translate {
                                y: (root.folderEntryDragPath === folderRowItem.modelData.path
                                    && root.folderEntryDragFromCollection === collectionDelegate.modelData.id)
                                   ? folderEntryDrag.activeTranslation.y : 0
                            }

                            DragHandler {
                                id: folderEntryDrag
                                xAxis.enabled: false
                                target: null
                                onActiveChanged: {
                                    if (active)
                                        root.beginFolderEntryDrag(
                                            collectionDelegate.modelData.id,
                                            folderRowItem.modelData.path,
                                            folderRowItem.mapToItem(null,
                                                                    folderRowItem.width / 2,
                                                                    folderRowItem.height / 2),
                                            folderRowItem.index,
                                            collectionDelegate.y + folderRowItem.y
                                                - folderRowItem.index * 30,
                                            collectionDelegate.folderEntries.length)
                                    else
                                        root.endFolderEntryDrag()
                                }
                                onActiveTranslationChanged: {
                                    if (active)
                                        root.updateFolderEntryDrag(
                                            Qt.point(root.folderEntryDragOrigin.x,
                                                     root.folderEntryDragOrigin.y
                                                     + activeTranslation.y))
                                }
                            }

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
                                        root.collectionFolderRequested(
                                            collectionDelegate.modelData.id, modelData.path)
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

            // One list: the saved folders first, then the ones that were only
            // opened for now. The pin on each row decides which it is.
            Repeater {
                id: rootsRepeater
                model: root.folderRows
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
                           : ((folderMouse.containsMouse || rowDrag.active)
                              ? Theme.hover : "transparent")
                    opacity: modelData.exists ? 1.0 : 0.5

                    // Follows the pointer without touching the column layout.
                    transform: Translate {
                        y: root.folderDragIndex === folderRow.index ? rowDrag.activeTranslation.y : 0
                    }

                    // Dragging a row reorders the folder list. The rows are all
                    // the same height, so the target index is a simple distance
                    // / row-height calculation. Any row can be moved, saved or
                    // not.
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
                                root.updateFolderDrag(folderRow.index,
                                                      folderRow.y + folderRow.height / 2,
                                                      activeTranslation.y)
                        }
                    }

                    Row {
                        anchors.left: parent.left
                        anchors.leftMargin: 8
                        anchors.right: folderPin.left
                        anchors.rightMargin: 4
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
                                root.folderContextMenu(modelData.path, modelData.pinned,
                                                       mapToItem(null, mouse.x, mouse.y))
                            else
                                root.folderSelected(modelData.path)
                        }
                    }

                    // Hidden while the row is being dragged around. Over the pin
                    // the row's own hover is gone (the pin takes it), so the tip
                    // makes room for the pin's tip by itself.
                    FolderPathTip {
                        objectName: "sidebarFolderPathTip"
                        visible: folderMouse.containsMouse && !rowDrag.active
                        folderPath: modelData.path
                    }

                    // The pin says whether the folder is saved in the list, and
                    // what a click would do: a filled pin means saved, and while
                    // the pointer is on it a slash crosses it out (clicking
                    // removes it). A folder that was only opened for now shows no
                    // pin until its row is hovered, then an outline pin offers to
                    // save it. The glyph alone, no button background.
                    Item {
                        id: folderPin
                        objectName: "folderPinButton_" + folderRow.index
                        readonly property bool pinned: folderRow.modelData.pinned
                        // The pin takes the hover itself, so it keeps showing
                        // while the pointer is on it.
                        readonly property bool hovering: pinMouse.containsMouse
                        // Filled pin = saved; outline pin = only opened for now.
                        readonly property string glyph: pinned ? "\uE840" : "\uE718"
                        signal clicked()
                        onClicked: root.folderPinToggled(folderRow.modelData.path,
                                                         !folderRow.modelData.pinned)

                        width: 26
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        anchors.right: parent.right
                        anchors.rightMargin: 2
                        visible: pinned || folderMouse.containsMouse || hovering

                        Text {
                            anchors.centerIn: parent
                            text: folderPin.glyph
                            font.family: Theme.iconFont
                            font.pixelSize: 13
                            color: folderPin.pinned && !folderPin.hovering ? Theme.accent
                                                                           : Theme.secondaryText
                        }

                        // Struck through while hovering a saved folder: the pin
                        // is there, a click takes it away. The pin leans to the
                        // upper right, so the line crosses it the other way
                        // (top-left to bottom-right).
                        Rectangle {
                            objectName: "folderPinStrike"
                            anchors.centerIn: parent
                            visible: folderPin.pinned && folderPin.hovering
                            width: 16
                            height: 1.4
                            radius: 0.7
                            color: Theme.secondaryText
                            rotation: 45
                        }

                        MouseArea {
                            id: pinMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: folderPin.clicked()
                        }
                    }

                    AppToolTip {
                        objectName: "folderPinTip"
                        visible: folderPin.hovering
                        x: Math.round(folderPin.x + (folderPin.width - implicitWidth) / 2)
                        text: folderRow.modelData.pinned ? "取消固定" : "固定到文件夹列表"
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
                visible: root.dropLineVisible
                y: column.y + root.dropLineY - 1
            }

            // Where a favored folder lands while it is dragged inside its
            // collection (or into another one, which highlights that row).
            Rectangle {
                parent: flick.contentItem
                objectName: "collectionFolderDropIndicator"
                x: 0
                width: column.width
                height: 2
                radius: 1
                color: Theme.accent
                z: 10
                visible: root.folderEntryReorderVisible
                y: column.y + root.folderEntryReorderY - 1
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
