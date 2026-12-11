import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Window
import PicViewer

ApplicationWindow {
    id: window

    visible: true
    width: 1240
    height: 820
    minimumWidth: 760
    minimumHeight: 480
    title: "Glance"
    color: Theme.window
    flags: Qt.Window | Qt.FramelessWindowHint | Qt.WindowSystemMenuHint
           | Qt.WindowMinMaxButtonsHint | Qt.WindowCloseButtonHint

    property bool favoritesMode: false
    property int collectionId: -1
    property string collectionName: ""
    property var collectionsList: []
    // Bumped whenever the favorite folders may have changed; the sidebar tree
    // binds to it because the collection list itself can stay identical.
    property int favoritesRevision: 0
    property bool viewerOpen: false
    property string searchText: ""
    // Path shown in the details pane; empty closes it.
    property string detailPath: ""
    // Paths waiting for a collection in the picker (used for whole folders).
    property var pickerPaths: []
    property bool detailShown: false
    // Window state to restore when the full-screen slideshow stops.
    property int visibilityBeforeSlideshow: Window.Windowed

    // A floating layer (details pane or dialog) is dismissed by clicking
    // anywhere else in the window. The title bar stays out of that: minimising,
    // maximising and closing the window must never dismiss a layer instead, so
    // only the caption buttons stay live while a layer is open.
    readonly property bool dialogOpen: settingsDialog.visible || collectionPicker.visible
                                       || newCollectionDialog.visible
    readonly property bool floatingOpen: dialogOpen || detailPane.shown

    function dismissFloatingLayer() {
        if (settingsDialog.visible)
            settingsDialog.close()
        else if (collectionPicker.visible)
            collectionPicker.close()
        else if (newCollectionDialog.visible)
            newCollectionDialog.close()
        else if (detailPane.shown)
            window.detailShown = false
    }


    readonly property var activeModel: favoritesMode ? favoritesModel : controller.model
    readonly property bool viewerShowing: viewerOpen
    // Favorited folders are expanded in the background.
    readonly property bool scanningFavorites: favoritesMode && favoritesModel.scanning

    // ---- sidebar ---------------------------------------------------------
    // Collapsed to a 48px icon rail; it opens on hover and only takes layout
    // space once it is pinned (otherwise it floats above the grid).
    readonly property int sidebarRailWidth: 48
    readonly property int sidebarFullWidth: 220
    property bool sidebarHoverOpen: false
    readonly property bool sidebarPinned: AppSettings.sidebarPinned
    readonly property bool sidebarOpen: sidebarPinned || sidebarHoverOpen
    // Width the preview area settles at. During a sidebar slide the grid stays
    // wide (no gaps, no distorted tiles) while the command bar already uses the
    // final width so it never pokes out of the visible area.
    readonly property real previewWidth: contentShell.width
        - (sidebarPinned ? sidebarFullWidth + 1 : sidebarRailWidth)
    // True while the sidebar width animates; the grid keeps its wide geometry
    // until the slide ends so tiles are reflowed once, never scaled.
    property bool sidebarSliding: false

    palette.window: Theme.window
    palette.windowText: Theme.text
    palette.base: Theme.surface
    palette.alternateBase: Theme.elevated
    palette.text: Theme.text
    palette.button: Theme.elevated
    palette.buttonText: Theme.text
    palette.highlight: Theme.accent
    palette.highlightedText: Theme.accentText
    palette.mid: Theme.border
    palette.midlight: Theme.border
    palette.dark: Theme.border
    palette.shadow: "#000000"
    palette.toolTipBase: Theme.elevated
    palette.toolTipText: Theme.text
    palette.placeholderText: Theme.secondaryText

    Browser { id: controller; objectName: "browserController" }
    FavoritesItemModel { id: favoritesModel }

    // ---------------------------------------------------------------------
    // Helpers
    // ---------------------------------------------------------------------
    function refreshCollections() {
        collectionsList = FavoritesManager.collections()
        // The list content alone does not change when only a folder entry is
        // added, so the sidebar tree needs an explicit revision.
        ++favoritesRevision
    }

    function pathForRow(row) {
        if (!activeModel || row < 0)
            return ""
        if (typeof activeModel.pathAt === "function")
            return activeModel.pathAt(row)
        const entry = activeModel.entryAt(row)
        return entry.path === undefined ? "" : entry.path
    }

    function entryForRow(row) {
        if (!activeModel || row < 0 || row >= activeModel.count)
            return ({})
        return activeModel.entryAt(row)
    }

    function openCollection(id, name) {
        favoritesMode = true
        collectionId = id
        collectionName = name
        favoritesModel.collectionId = id
        searchText = ""
        controller.setFilterText("")
        favoritesModel.filterText = ""
        grid.setCurrentRow(-1, false)
        grid.forceActiveFocus()
    }

    // Search filters whichever list is on screen.
    function applySearch(text) {
        grid.exitSelectionMode()
        searchText = text
        if (favoritesMode)
            favoritesModel.filterText = text
        else
            controller.setFilterText(text)
    }

    function collectionNameById(id) {
        for (let i = 0; i < collectionsList.length; ++i) {
            if (collectionsList[i].id === id)
                return collectionsList[i].name
        }
        return ""
    }

    function openCollectionById(id) {
        for (let i = 0; i < collectionsList.length; ++i) {
            if (collectionsList[i].id === id) {
                openCollection(id, collectionsList[i].name)
                return
            }
        }
        openCollection(id, "")
    }

    function exitFavorites() {
        favoritesMode = false
        collectionId = -1
        collectionName = ""
        searchText = ""
        favoritesModel.filterText = ""
        controller.setFilterText("")
        grid.forceActiveFocus()
    }

    // Leaves selection mode (also when it is on with nothing selected).
    function clearSelection() {
        grid.exitSelectionMode()
    }

    // A press outside the thumbnail area (sidebar, title bar, status bar...)
    // leaves selection mode, like a click on the grid's empty space. The
    // command bar belongs to the thumbnail area: its bulk actions need the
    // selection.
    function handlePressForSelection(scenePoint) {
        if (!grid.selectionMode || viewerOpen)
            return
        const inside = function(item) {
            const p = item.mapFromItem(null, scenePoint.x, scenePoint.y)
            return p.x >= 0 && p.y >= 0 && p.x < item.width && p.y < item.height
        }
        if (!inside(sidebarHost) && inside(contentArea))
            return
        grid.exitSelectionMode()
    }

    function refreshActiveView() {
        if (favoritesMode) {
            favoritesModel.reload()
            refreshCollections()
        } else {
            controller.refresh()
        }
    }

    function toggleSidebar() {
        if (sidebarPinned)
            sidebarHoverOpen = sidebarHover.hovered
        // The tiles reflow when the sidebar takes or gives back space; the grid
        // animates them into the new arrangement instead of snapping.
        grid.requestCardTransition()
        AppSettings.sidebarPinned = !AppSettings.sidebarPinned
    }

    function rootRecursionMode(path) {
        const list = controller.roots
        for (let i = 0; i < list.length; ++i) {
            if (list[i].path === path)
                return list[i].recursionMode
        }
        return -1
    }

    function rootIsRecursive(path) {
        const mode = rootRecursionMode(path)
        return mode < 0 ? AppSettings.recursive : mode > 0
    }

    function showDetails(path) {        if (path.length === 0)
            return
        if (detailShown && detailPath === path) {
            detailShown = false
            return
        }
        detailPath = path
        detailShown = true
    }

    function openViewer(row) {
        if (!activeModel || row < 0 || row >= activeModel.count)
            return
        const entry = entryForRow(row)
        if (entry.isFolder === true) {
            favoritesMode = false
            controller.openFolderPath(entry.path, AppSettings.recursive)
            return
        }
        viewer.currentIndex = row
        viewerOpen = true
        viewer.forceActiveFocus()
    }

    function closeViewer() {
        viewerOpen = false
        viewer.slideshowActive = false
        grid.forceActiveFocus()
    }

    function selectedRows() {
        const rows = []
        for (let i = 0; i < activeModel.count; ++i) {
            if (activeModel.isRowSelected(i))
                rows.push(i)
        }
        return rows
    }

    function deleteRows(rows) {
        if (rows.length === 0)
            return
        if (favoritesMode) {
            removeFromCollection(rows)
            return
        }
        const paths = []
        for (let i = 0; i < rows.length; ++i) {
            const path = pathForRow(rows[i])
            if (path.length > 0)
                paths.push(path)
        }
        if (paths.length === 0)
            return
        const removed = ShellIntegration.deleteToRecycleBin(paths)
        if (removed > 0) {
            controller.model.removePaths(paths)
            toast.show("已将 " + removed + " 个项目移到回收站")
            if (viewerOpen && controller.model.count === 0)
                closeViewer()
        } else {
            toast.show("删除失败", true)
        }
    }

    function removeFromCollection(rows) {
        const paths = []
        for (let i = 0; i < rows.length; ++i) {
            const path = pathForRow(rows[i])
            if (path.length > 0)
                paths.push(path)
        }
        if (paths.length === 0)
            return
        // A file provided by a favored folder is hidden from that folder
        // instead of being deleted, so it comes back with the folder.
        if (FavoritesManager.removePathsFromCollection(collectionId, paths))
            toast.show("已从收藏夹移除 " + paths.length + " 个项目")
        if (viewerOpen && favoritesModel.count === 0)
            closeViewer()
    }

    // Star inside a collection: toggle that single file.
    function toggleFavorite(path) {
        if (path.length === 0 || collectionId <= 0)
            return
        const included = FavoritesManager.isPathIncluded(collectionId, path)
        if (!favoritesModel.setPathIncluded(path, !included))
            return
        toast.show(included ? "已从收藏夹移除" : "已添加回收藏夹")
    }

    function removeFolderFromCollection(id, path) {
        if (id <= 0 || path.length === 0)
            return
        if (FavoritesManager.removeFolderEntry(id, path))
            toast.show("已从收藏夹移出该文件夹")
    }

    function openPickerForRows(rows, fromSelection) {
        pickerPaths = []
        collectionPicker.rows = rows
        collectionPicker.fromSelection = fromSelection === true
        collectionPicker.subtitle = rows.length === 1
            ? "选择要添加到的收藏夹"
            : "选择要添加到的收藏夹（" + rows.length + " 个项目）"
        collectionPicker.collections = collectionsList
        collectionPicker.open()
    }

    // Collects whole folders (or any paths) instead of grid rows.
    function openPickerForPaths(paths) {
        pickerPaths = paths
        collectionPicker.rows = []
        collectionPicker.fromSelection = false
        collectionPicker.subtitle = paths.length === 1
            ? "选择要添加到的收藏夹"
            : "选择要添加到的收藏夹（" + paths.length + " 个项目）"
        collectionPicker.collections = collectionsList
        collectionPicker.open()
    }

    function addPathsToCollection(id, paths) {
        if (paths.length === 0)
            return
        if (FavoritesManager.addPaths(id, paths))
            toast.show("已添加到收藏夹")
        else
            toast.show("这些项目已在收藏夹中", true)
        refreshCollections()
        if (favoritesMode)
            favoritesModel.reload()
    }

    function addRowsToCollection(id, rows) {
        const paths = []
        for (let i = 0; i < rows.length; ++i) {
            const path = pathForRow(rows[i])
            if (path.length > 0)
                paths.push(path)
        }
        if (paths.length === 0)
            return
        if (FavoritesManager.addPaths(id, paths))
            toast.show("已添加到收藏夹")
        else
            toast.show("这些项目已在收藏夹中", true)
        refreshCollections()
    }

    Component.onCompleted: {
        refreshCollections()
        ShellIntegration.applyWindowTheme(AppSettings.dark)
        controller.restoreSession()
        grid.forceActiveFocus()
    }

    Connections {
        target: AppSettings
        function onDarkChanged() {
            ShellIntegration.applyWindowTheme(AppSettings.dark)
        }
    }

    Connections {
        target: FavoritesManager
        function onCollectionsChanged() {
            window.refreshCollections()
        }
    }

    Connections {
        target: controller
        function onViewerRequested(path) {
            const row = controller.model.rowOfPath(path)
            if (row >= 0)
                window.openViewer(row)
        }
    }

    Connections {
        target: viewer
        function onCurrentIndexChanged() {
            if (viewer.mediaPath.length > 0)
                controller.saveSelectedPath(viewer.mediaPath)
            // An open details pane follows the picture being shown.
            if (detailShown && viewer.mediaPath.length > 0)
                detailPath = viewer.mediaPath
        }
        // The slideshow runs full screen, like the Photos app.
        function onSlideshowActiveChanged() {
            if (viewer.slideshowActive) {
                if (window.visibility !== Window.FullScreen)
                    window.visibilityBeforeSlideshow = window.visibility
                window.visibility = Window.FullScreen
            } else if (window.visibility === Window.FullScreen) {
                const previous = window.visibilityBeforeSlideshow
                window.visibility = previous === Window.FullScreen ? Window.Maximized
                                                                   : previous
            }
        }
    }

    // ---------------------------------------------------------------------
    // Layout
    // ---------------------------------------------------------------------
    Item {
        id: mainLayer
        anchors.fill: parent

    Column {
        id: shell
        anchors.fill: parent
        spacing: 0

        TitleBar {
            id: titleBar
            objectName: "titleBar"
            width: parent.width
            visible: window.visibility !== Window.FullScreen
            appWindow: window
            maximized: window.visibility === Window.Maximized
            windowTitle: "Glance"
            searchText: window.searchText
            searchVisible: !window.viewerOpen
            passive: window.floatingOpen
            onDismissRequested: window.dismissFloatingLayer()
            onSearchEdited: function(text) {
                window.applySearch(text)
            }
        }

        Item {
            id: contentShell
            clip: true
            width: parent.width
            height: parent.height - statusBar.height
                   - (titleBar.visible ? titleBar.height : 0)

        Row {
            id: contentRow
            anchors.fill: parent
            spacing: 0

            // Room for the icon rail; the whole sidebar only takes space when
            // it is pinned, so an unpinned sidebar floats over the grid.
            Item {
                id: sidebarSpacer
                objectName: "sidebarSpacer"
                height: parent.height
                width: window.sidebarPinned ? window.sidebarFullWidth : window.sidebarRailWidth
                Behavior on width {
                    NumberAnimation { duration: 180; easing.type: Easing.OutCubic }
                }
            }

            Rectangle {
                width: window.sidebarPinned ? 1 : 0
                height: parent.height
                color: Theme.border
            }

            Item {
                id: contentArea
                // The tiles are never scaled to fake an in-between width: the
                // grid keeps its wide geometry while the sidebar slides and
                // reflows once when the slide ends.
                width: window.sidebarSliding ? contentShell.width - window.sidebarRailWidth
                                             : window.previewWidth
                height: parent.height

                CommandBar {
                    id: commandBar
                    objectName: "gridTools"
                    anchors.top: parent.top
                    anchors.left: parent.left
                    anchors.margins: 12
                    // Settled width, so the bar never hangs outside the window
                    // while the grid is still wide mid-slide.
                    width: Math.max(0, window.previewWidth - 24)
                    z: 2
                    blurTarget: mainLayer
                    backdropSource: grid
                    title: grid.grouped ? grid.currentGroupLabel : ""
                    favoritesMode: window.favoritesMode
                    selectedCount: window.activeModel.selectedCount
                    selectionMode: grid.selectionMode
                    itemCount: grid.count
                    sortKey: AppSettings.sortKey
                    sortAscending: AppSettings.sortAscending
                    groupByDate: AppSettings.groupByDate
                    onSortRequested: function(key, ascending) {
                        // Both lists follow the shared sort settings.
                        AppSettings.sortKey = key
                        AppSettings.sortAscending = ascending
                    }
                    onGroupToggled: function(enabled) { AppSettings.groupByDate = enabled }
                    onRefreshRequested: window.refreshActiveView()
                    onAddSelectionClicked: window.openPickerForRows(window.selectedRows(), true)
                    onDeleteSelectionClicked: {
                        window.deleteRows(window.selectedRows())
                        grid.exitSelectionMode()
                    }
                    onCopySelectionClicked: {
                        ShellIntegration.copyToClipboard(window.activeModel.selectedPaths())
                        grid.exitSelectionMode()
                    }
                    onClearSelectionClicked: grid.exitSelectionMode()
                }

                ThumbGrid {
                    id: grid
                    objectName: "thumbGrid"
                    anchors.fill: parent
                    anchors.margins: 8
                    topInset: commandBar.height + 12
                    showStickyBadge: false
                    hideFirstHeader: true
                    occlusion: Qt.rect(commandBar.x - x + commandBar.width - commandBar.panelWidth,
                                       commandBar.y - y, commandBar.panelWidth, commandBar.height)
                    model: window.activeModel
                    rowHeight: AppSettings.thumbRowHeight
                    favoritesMode: window.favoritesMode

                    onItemActivated: function(row) {
                        window.openViewer(row)
                    }
                    onItemContextMenu: function(row, position) {
                        gridMenu.row = row
                        gridMenu.popup(position.x, position.y)
                    }
                    onInfoRequested: function(row) {
                        window.showDetails(window.pathForRow(row))
                    }
                    onFavoriteRequested: function(row) {
                        if (window.favoritesMode)
                            window.toggleFavorite(window.pathForRow(row))
                        else
                            window.openPickerForRows([row])
                    }
                }

                EmptyState {
                    anchors.fill: parent
                    visible: grid.count === 0 && !controller.busy && !scanningFavorites
                    glyph: window.favoritesMode ? "\uE734" : "\uE91B"
                    // Offered when the folder itself holds no media, so its
                    // subfolders can be included with a single click.
                    actionVisible: !window.favoritesMode && controller.currentFolder.length > 0
                                   && !controller.currentFolderRecursive
                    actionText: "包含子文件夹并显示"
                    onActionTriggered: controller.includeSubfoldersInCurrentFolder()
                    title: window.favoritesMode ? "这个收藏夹还是空的" : "这里没有图片或视频"
                    description: window.favoritesMode
                                 ? "在浏览图片时点击「添加到收藏夹」，或把文件、文件夹拖到窗口中收藏。"
                                 : "点击侧边栏的「添加文件夹」选择要浏览的目录，或用「打开图片或视频」直接挑选文件。
如果图片在子文件夹里，右键点击左侧的文件夹，选择「包含子文件夹」。"
                }

                BusyIndicator {
                    anchors.centerIn: parent
                    running: window.favoritesMode ? scanningFavorites : controller.busy
                    visible: running
                    width: 40
                    height: 40
                }
            }
        }

            // Shadow marking the floating sidebar as being above the grid.
            Rectangle {
                x: sidebarHost.width
                width: 14
                height: parent.height
                visible: !window.sidebarPinned && sidebarHost.width > window.sidebarRailWidth + 1
                gradient: Gradient {
                    orientation: Gradient.Horizontal
                    GradientStop { position: 0.0; color: "#38000000" }
                    GradientStop { position: 1.0; color: "#00000000" }
                }
            }

            // Right edge of a pinned sidebar: the layout draws that divider.

            // Floating (or pinned) sidebar. Its width is driven imperatively: a
            // Behavior on a binding would drop changes arriving mid-animation.
            Item {
                id: sidebarHost
                objectName: "sidebarHost"
                height: parent.height
                clip: true
                z: 60
                width: animatedWidth

                property real animatedWidth: window.sidebarOpen ? window.sidebarFullWidth
                                                                : window.sidebarRailWidth
                Component.onCompleted: animatedWidth = window.sidebarOpen
                                                      ? window.sidebarFullWidth
                                                      : window.sidebarRailWidth

                HoverHandler {
                    id: sidebarHover
                    onHoveredChanged: {
                        if (hovered) {
                            sidebarCollapseTimer.stop()
                            if (!window.sidebarPinned)
                                window.sidebarHoverOpen = true
                        } else if (!window.sidebarPinned) {
                            sidebarCollapseTimer.restart()
                        }
                    }
                }

                Connections {
                    target: window
                    function onSidebarOpenChanged() {
                        widthAnim.stop()
                        widthAnim.from = sidebarHost.animatedWidth
                        widthAnim.to = window.sidebarOpen ? window.sidebarFullWidth
                                                          : window.sidebarRailWidth
                        widthAnim.start()
                    }
                }

                NumberAnimation {
                    id: widthAnim
                    target: sidebarHost
                    property: "animatedWidth"
                    duration: 180
                    easing.type: Easing.OutCubic
                    onRunningChanged: window.sidebarSliding = running
                }

                Timer {
                    id: sidebarCollapseTimer
                    interval: 280
                    onTriggered: window.sidebarHoverOpen = false
                }

                Sidebar {
                    id: sidebar
                    width: window.sidebarFullWidth
                    height: parent.height
                    x: 0
                    expanded: window.sidebarOpen
                    pinned: window.sidebarPinned
                    favoritesRevision: window.favoritesRevision
                    tempRoots: controller.tempRoots
                    collections: window.collectionsList
                    roots: controller.roots
                    currentCollectionId: window.collectionId
                    currentFolder: controller.currentFolder
                    showingAllRoots: controller.showingAllRoots
                    favoritesLabel: window.favoritesMode ? window.collectionName : ""

                    onCollectionSelected: function(id) {
                        window.clearSelection()
                        window.openCollectionById(id)
                    }
                    onFolderSelected: function(path) {
                        window.clearSelection()
                        window.favoritesMode = false
                        controller.openFolderPath(path, AppSettings.recursive)
                    }
                    onAllRootsSelected: {
                        window.clearSelection()
                        window.favoritesMode = false
                        controller.showAllRoots()
                    }
                    onBlankAreaClicked: window.clearSelection()
                    onAddFolderRequested: addFolderDialog.open()
                    onAddCollectionRequested: newCollectionDialog.open()
                    onImportRequested: importDialog.open()
                    onSettingsRequested: {
                        window.clearSelection()
                        settingsDialog.open()
                    }
                    onPinToggled: window.toggleSidebar()
                    onExpandRequested: window.sidebarHoverOpen = true
                    onFolderReorderRequested: function(from, to) {
                        controller.moveRoot(from, to)
                    }
                    onCollectionContextMenu: function(id, position) {
                        collectionMenu.targetId = id
                        collectionMenu.popup(position.x, position.y)
                    }
                    onCollectionFolderRequested: function(id) {
                        window.clearSelection()
                        window.openCollectionById(id)
                    }
                    onCollectionFolderRemoveRequested: function(id, path) {
                        window.removeFolderFromCollection(id, path)
                    }
                    onCollectionFolderContextMenu: function(id, path, position) {
                        collectionFolderMenu.targetCollectionId = id
                        collectionFolderMenu.targetPath = path
                        collectionFolderMenu.popup(position.x, position.y)
                    }
                    onFolderContextMenu: function(path, position) {
                        folderMenu.targetPath = path
                        folderMenu.popup(position.x, position.y)
                    }
                    onTempFolderSelected: function(path) {
                        window.clearSelection()
                        window.favoritesMode = false
                        controller.openFolderPath(path, AppSettings.recursive)
                    }
                    onTempFolderContextMenu: function(path, position) {
                        tempFolderMenu.targetPath = path
                        tempFolderMenu.popup(position.x, position.y)
                    }
                }
            }
        }

        Rectangle {
            id: statusBar
            width: parent.width
            height: 26
            color: Theme.window

            Rectangle {
                anchors.top: parent.top
                width: parent.width
                height: 1
                color: Theme.border
            }

            Text {
                anchors.left: parent.left
                anchors.leftMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                text: window.favoritesMode
                      ? (favoritesModel.count + " 个项目")
                      : controller.statusText
                color: Theme.secondaryText
                font.pixelSize: 11
            }

            Row {
                anchors.right: parent.right
                anchors.rightMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                spacing: 4

                Text {
                    visible: controller.busy || window.scanningFavorites
                    text: "正在加载…"
                    color: Theme.secondaryText
                    font.pixelSize: 11
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
        }
    }

    // ---------------------------------------------------------------------
    // Viewer overlay
    // ---------------------------------------------------------------------
    ViewerPage {
        id: viewer
        objectName: "viewerPage"
        anchors.fill: parent
        anchors.topMargin: titleBar.visible ? titleBar.height : 0
        z: 100
        visible: window.viewerOpen
        model: window.activeModel
        blurTarget: mainLayer

        onClosed: window.closeViewer()
        onRequestDelete: function(row) {
            if (window.favoritesMode)
                window.removeFromCollection([row])
            else
                window.deleteRows([row])
        }
        onRequestAddToCollection: function(row) {
            window.openPickerForRows([row])
        }
        onInfoRequested: function(path) {
            window.showDetails(path)
        }
    }

    // Details pane: floats over the grid or the viewer without reflowing them.

    Shortcut {
        sequence: "Ctrl+B"
        onActivated: window.toggleSidebar()
    }

    // ---------------------------------------------------------------------
    // Dialogs & menus
    // ---------------------------------------------------------------------
    FolderDialog {
        id: addFolderDialog
        title: "选择要添加的文件夹"
        currentFolder: controller.currentFolder.length > 0 ? controller.currentFolder
                                                          : controller.roots.length > 0
                                                            ? controller.roots[0].path : ""
        onAccepted: {
            controller.addRoot(selectedFolder)
            window.exitFavorites()
        }
    }

    FileDialog {
        id: exportDialog
        title: "导出收藏夹"
        fileMode: FileDialog.SaveFile
        nameFilters: ["收藏夹文件 (*.jsonl)", "所有文件 (*)"]
        defaultSuffix: "jsonl"
        onAccepted: {
            const error = FavoritesManager.exportCollection(selectedFile, window.collectionId)
            if (error.length === 0)
                toast.show("收藏夹已导出")
            else
                toast.show(error, true)
        }
    }

    FileDialog {
        id: importDialog
        title: "导入收藏夹"
        fileMode: FileDialog.OpenFile
        nameFilters: ["收藏夹文件 (*.jsonl *.json)", "所有文件 (*)"]
        onAccepted: {
            const error = FavoritesManager.importCollection(selectedFile)
            if (error.length === 0)
                toast.show("收藏夹已导入")
            else
                toast.show(error, true)
            window.refreshCollections()
        }
    }

    CollectionPicker {
        id: collectionPicker
        objectName: "collectionPicker"
        property var rows: []
        // Rows came from the multi-selection: adding them ends selection mode.
        property bool fromSelection: false

        onPicked: function(collectionId) {
            if (window.pickerPaths.length > 0)
                window.addPathsToCollection(collectionId, window.pickerPaths)
            else
                window.addRowsToCollection(collectionId, rows)
            if (fromSelection)
                grid.exitSelectionMode()
        }
        onCreateRequested: function(name) {
            const id = FavoritesManager.createCollection(name.trim())
            if (id > 0) {
                window.refreshCollections()
                if (window.pickerPaths.length > 0)
                    window.addPathsToCollection(id, window.pickerPaths)
                else
                    window.addRowsToCollection(id, rows)
                if (fromSelection)
                    grid.exitSelectionMode()
            }
        }
    }

    SettingsDialog {
        id: settingsDialog
        objectName: "settingsDialog"
        blurTarget: mainLayer
    }

    Dialog {
        id: newCollectionDialog
        title: "新建收藏夹"
        anchors.centerIn: parent
        width: 340
        padding: 16
        focus: true
        // Dismissed by the window's floating-layer click catcher, which leaves
        // the caption buttons alone (a modal dialog would swallow them).
        modal: false
        closePolicy: Popup.CloseOnEscape
        standardButtons: Dialog.Ok | Dialog.Cancel

        background: Rectangle {
            color: Theme.elevated
            radius: 8
            border.width: 1
            border.color: Theme.border
        }

        contentItem: Column {
            spacing: 8
            TextField {
                id: newCollectionName
                width: parent.width
                placeholderText: "收藏夹名称"
                selectByMouse: true
            }
        }

        onOpened: newCollectionName.forceActiveFocus()
        onAccepted: {
            const name = newCollectionName.text.trim()
            if (name.length > 0 && FavoritesManager.createCollection(name) > 0) {
                window.refreshCollections()
                newCollectionName.text = ""
                toast.show("已创建收藏夹")
            }
        }
    }

    Dialog {
        id: renameCollectionDialog
        title: "重命名收藏夹"
        modal: true
        anchors.centerIn: parent
        width: 340
        padding: 16
        standardButtons: Dialog.Ok | Dialog.Cancel
        property int targetId: -1

        background: Rectangle {
            color: Theme.elevated
            radius: 8
            border.width: 1
            border.color: Theme.border
        }

        contentItem: Column {
            spacing: 8
            TextField {
                id: renameField
                width: parent.width
                selectByMouse: true
            }
        }

        onAccepted: {
            if (renameField.text.trim().length > 0
                && FavoritesManager.renameCollection(targetId, renameField.text.trim())) {
                window.refreshCollections()
                if (window.collectionId === targetId)
                    window.collectionName = renameField.text.trim()
                toast.show("已重命名")
            }
        }
    }

    AppMenu {
        id: gridMenu
        property int row: -1
        blurTarget: mainLayer

        AppMenuItem {
            text: "打开"
            iconGlyph: "\uE8E5"
            onTriggered: window.openViewer(gridMenu.row)
        }
        AppMenuItem {
            text: "添加到收藏夹"
            iconGlyph: "\uE734"
            visible: !window.favoritesMode
            height: visible ? 32 : 0
            onTriggered: window.openPickerForRows([gridMenu.row])
        }
        AppMenuItem {
            text: "从收藏夹移除"
            iconGlyph: "\uE738"
            visible: window.favoritesMode
            height: visible ? 32 : 0
            onTriggered: window.removeFromCollection([gridMenu.row])
        }
        AppMenuSeparator {}
        AppMenuItem {
            text: "在资源管理器中显示"
            iconGlyph: "\uE838"
            onTriggered: ShellIntegration.revealInExplorer(window.pathForRow(gridMenu.row))
        }
        AppMenuItem {
            text: "复制文件"
            iconGlyph: "\uE8C8"
            onTriggered: ShellIntegration.copyToClipboard([window.pathForRow(gridMenu.row)])
        }
        AppMenuItem {
            text: "用其他应用打开"
            iconGlyph: "\uE8E5"
            onTriggered: ShellIntegration.openWithDialog(window.pathForRow(gridMenu.row))
        }
        AppMenuItem {
            text: "属性"
            iconGlyph: "\uE946"
            onTriggered: ShellIntegration.showProperties(window.pathForRow(gridMenu.row))
        }
        AppMenuSeparator {}
        AppMenuItem {
            text: "删除 (移到回收站)"
            iconGlyph: "\uE74D"
            danger: true
            visible: !window.favoritesMode
            height: visible ? 32 : 0
            onTriggered: window.deleteRows([gridMenu.row])
        }
    }

    AppMenu {
        id: collectionMenu
        property int targetId: -1
        blurTarget: mainLayer

        AppMenuItem {
            text: "打开"
            iconGlyph: "\uE8B7"
            onTriggered: window.openCollectionById(collectionMenu.targetId)
        }
        AppMenuItem {
            text: "导出…"
            iconGlyph: "\uE74E"
            onTriggered: {
                window.openCollectionById(collectionMenu.targetId)
                exportDialog.currentFile = FavoritesManager.suggestedExportUrl(collectionMenu.targetId)
                exportDialog.open()
            }
        }
        AppMenuItem {
            text: "重命名…"
            iconGlyph: "\uE8AC"
            onTriggered: {
                renameCollectionDialog.targetId = collectionMenu.targetId
                renameField.text = window.collectionNameById(collectionMenu.targetId)
                renameCollectionDialog.open()
            }
        }
        AppMenuSeparator {}
        AppMenuItem {
            text: "删除收藏夹"
            iconGlyph: "\uE74D"
            danger: true
            onTriggered: {
                FavoritesManager.removeCollection(collectionMenu.targetId)
                window.refreshCollections()
                if (window.collectionId === collectionMenu.targetId)
                    window.exitFavorites()
            }
        }
    }

    AppMenu {
        id: folderMenu
        objectName: "folderMenu"
        property string targetPath: ""
        blurTarget: mainLayer

        AppMenuItem {
            text: "打开"
            iconGlyph: "\uE838"
            onTriggered: {
                window.favoritesMode = false
                controller.openFolderPath(folderMenu.targetPath, AppSettings.recursive)
            }
        }
        AppMenuItem {
            objectName: "folderMenuFavorite"
            text: "收藏此文件夹"
            iconGlyph: "\uE734"
            onTriggered: window.openPickerForPaths([folderMenu.targetPath])
        }
        AppMenuItem {
            objectName: "folderMenuRecursive"
            text: "包含子文件夹"
            iconGlyph: "\uE8B7"
            checkable: true
            checked: window.rootIsRecursive(folderMenu.targetPath)
            onTriggered: controller.setRootRecursion(folderMenu.targetPath,
                                                     window.rootIsRecursive(folderMenu.targetPath) ? 0 : 1)
        }
        AppMenuItem {
            text: "在资源管理器中显示"
            iconGlyph: "\uE838"
            onTriggered: ShellIntegration.revealInExplorer(folderMenu.targetPath)
        }
        AppMenuSeparator {}
        AppMenuItem {
            text: "从此列表移除"
            iconGlyph: "\uE738"
            onTriggered: controller.removeRoot(folderMenu.targetPath)
        }
    }

    // Right-click menu of a favored folder listed under a collection: it can be
    // browsed, revealed in Explorer, or dropped from the collection.
    AppMenu {
        id: collectionFolderMenu
        objectName: "collectionFolderMenu"
        property int targetCollectionId: -1
        property string targetPath: ""
        blurTarget: mainLayer

        AppMenuItem {
            objectName: "collectionFolderMenuOpen"
            text: "打开文件夹"
            iconGlyph: "\uE838"
            onTriggered: {
                window.clearSelection()
                window.favoritesMode = false
                controller.openFolderPath(collectionFolderMenu.targetPath, AppSettings.recursive)
            }
        }
        AppMenuItem {
            text: "在资源管理器中显示"
            iconGlyph: "\uE8B7"
            onTriggered: ShellIntegration.revealInExplorer(collectionFolderMenu.targetPath)
        }
        AppMenuSeparator {}
        AppMenuItem {
            objectName: "collectionFolderMenuRemove"
            text: "从收藏夹移出"
            iconGlyph: "\uE738"
            danger: true
            onTriggered: window.removeFolderFromCollection(collectionFolderMenu.targetCollectionId,
                                                          collectionFolderMenu.targetPath)
        }
    }

    // Right-click menu of a folder that was only opened temporarily.
    AppMenu {
        id: tempFolderMenu
        objectName: "tempFolderMenu"
        property string targetPath: ""
        blurTarget: mainLayer

        AppMenuItem {
            text: "打开"
            iconGlyph: "\uE838"
            onTriggered: {
                window.favoritesMode = false
                controller.openFolderPath(tempFolderMenu.targetPath, AppSettings.recursive)
            }
        }
        AppMenuItem {
            objectName: "tempFolderMenuSave"
            text: "保存到文件夹列表"
            iconGlyph: "\uE74E"
            onTriggered: {
                controller.promoteTempRoot(tempFolderMenu.targetPath)
                toast.show("已保存到文件夹列表")
            }
        }
        AppMenuItem {
            text: "在资源管理器中显示"
            iconGlyph: "\uE838"
            onTriggered: ShellIntegration.revealInExplorer(tempFolderMenu.targetPath)
        }
        AppMenuSeparator {}
        AppMenuItem {
            objectName: "tempFolderMenuRemove"
            text: "从临时文件夹移除"
            iconGlyph: "\uE738"
            onTriggered: controller.removeTempRoot(tempFolderMenu.targetPath)
        }
    }

    WindowResizer {
        anchors.fill: parent
        target: window
        thickness: 4
        visible: window.visibility !== Window.FullScreen
        z: 300
    }

    Toast {
        id: toast
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 48
        z: 200
    }

    } // mainLayer

    // Clicks anywhere outside a floating layer dismiss it. The layer stops
    // below the title bar so the caption buttons keep working, and it swallows
    // the click so it never reaches the content underneath.
    MouseArea {
        objectName: "floatingDismissArea"
        anchors.fill: parent
        anchors.topMargin: titleBar.visible ? titleBar.height : 0
        z: 149
        visible: window.floatingOpen
        enabled: visible
        onClicked: window.dismissFloatingLayer()
    }

    // Declared outside mainLayer so its frosted backdrop can sample the whole
    // window content without sampling itself.
    DetailPane {
        id: detailPane
        objectName: "detailPane"
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.topMargin: titleBar.visible ? titleBar.height + 12 : 12
        anchors.bottomMargin: statusBar.height + 12
        z: 150
        shown: window.detailShown && window.detailPath.length > 0
        path: window.detailPath
        backdropSource: mainLayer
        onCloseRequested: window.detailShown = false
    }


    // ---------------------------------------------------------------------
    // Shortcuts
    // ---------------------------------------------------------------------
    Shortcut {
        sequence: "Alt+Space"
        onActivated: ShellIntegration.showSystemMenu(window, 8, titleBar.height)
    }
    Shortcut {
        sequence: "Alt+F4"
        onActivated: window.close()
    }
    Shortcut {
        sequence: "Ctrl+O"
        onActivated: addFolderDialog.open()
    }
    Shortcut {
        sequence: "Ctrl+Shift+O"
        onActivated: newCollectionDialog.open()
    }
    Shortcut {
        sequence: "Ctrl+,"
        onActivated: settingsDialog.open()
    }
    Shortcut {
        sequence: "F11"
        onActivated: {
            window.visibility = window.visibility === Window.FullScreen
                                ? Window.Windowed : Window.FullScreen
        }
    }
    Shortcut {
        sequence: "Ctrl+A"
        enabled: !window.viewerOpen && grid.activeFocus
        onActivated: {
            window.activeModel.selectAll()
        }
    }
    Shortcut {
        sequence: "Delete"
        enabled: !window.viewerOpen && grid.activeFocus
        onActivated: {
            const rows = window.selectedRows()
            if (rows.length > 0) {
                window.deleteRows(rows)
                grid.exitSelectionMode()
            }
        }
    }
    Shortcut {
        sequence: "Shift+F10"
        enabled: !window.viewerOpen && grid.activeFocus && grid.currentRow >= 0
        onActivated: {
            const point = grid.itemPoint(grid.currentRow)
            gridMenu.row = grid.currentRow
            gridMenu.popup(point.x, point.y)
        }
    }

    // ---------------------------------------------------------------------
    // Selection mode ends on a press outside the thumbnail area. A passive
    // PointHandler above everything sees each press without taking it away
    // from the control underneath.
    // ---------------------------------------------------------------------
    Item {
        anchors.fill: parent
        z: 100000
        PointHandler {
            objectName: "selectionOutsidePress"
            acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton
            enabled: grid.selectionMode && !window.viewerOpen
            onActiveChanged: {
                if (active)
                    window.handlePressForSelection(point.scenePressPosition)
            }
        }
    }

    // ---------------------------------------------------------------------
    // Drag and drop
    // ---------------------------------------------------------------------
    DropArea {
        anchors.fill: parent
        enabled: !window.viewerOpen
        onDropped: function(drop) {
            if (drop.hasUrls) {
                controller.handleDroppedUrls(drop.urls)
                window.favoritesMode = false
            }
        }
    }
}
