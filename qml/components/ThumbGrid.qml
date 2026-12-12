import QtQuick
import QtQuick.Controls
import PicViewer

// Thumbnail browser with a justified layout like the Windows Photos gallery:
// tiles follow each picture's aspect ratio (clamped, the rest is cropped) and
// every row fills the width exactly. When the model groups by date, each
// group gets a header row and a draggable timeline appears on the right.
Item {
    id: root

    property var model: null
    property bool selectable: true
    // Tiles are shown as favorites (inside a collection) instead of as items
    // that can be added to one.
    property bool favoritesMode: false
    // Target row height; actual rows vary a little so they can fill the width.
    property int rowHeight: 200
    property int currentRow: -1
    property int anchorRow: 0
    focus: true

    readonly property int spacing: 6
    readonly property bool grouped: model !== null
                                    && (model.grouped === true || model.groupByDate === true)
                                    && typeof model.groupLayout === "function"
    readonly property int rightReserve: grouped ? 46 : 14
    // While the window is being resized the layout keeps the width it was
    // arranged at: re-arranging every frame is what made a resize look busy, and
    // the tiles are reflowed once, with the usual card animation, on release.
    property real frozenWidth: 0
    readonly property int availableWidth: frozenWidth > 0
                                          ? frozenWidth
                                          : Math.max(60, width - rightReserve)
    readonly property int headerHeight: 52
    readonly property string stickyLabel: sticky.text
    // Date group at the top of the viewport (grouped mode), for the command bar.
    property string currentGroupLabel: ""
    // Height covered by the floating command bar. Content starts at the very
    // top and scrolls under it; the inset only keeps the scrollbar/timeline
    // clear of the bar and keeps revealed items from hiding underneath it.
    property real topInset: 0
    property bool showStickyBadge: true
    property bool hideFirstHeader: false
    // Area (grid coordinates) covered by the floating command bar.
    property rect occlusion: Qt.rect(0, 0, 0, 0)

    readonly property int count: model ? model.count : 0
    // Selection mode starts with the first selected item and then stays on,
    // even with nothing selected, until exitSelectionMode() (blank click,
    // click elsewhere, or a bulk action finishing).
    property bool selectionLatched: false
    readonly property bool selectionMode: selectable && model !== null
                                          && (selectionLatched
                                              || (model.selectedCount !== undefined
                                                  && model.selectedCount > 0))

    property var groups: []          // model groups plus displayRow / y
    readonly property JustifiedLayout justifiedLayout: layout
    property int selectionRevision: 0

    // ---- animated reflow ---------------------------------------------------
    // The list recycles row delegates, so after a width change every tile slot
    // shows a different picture and nothing can be animated in place. Instead
    // the tiles on screen are copied into lightweight "ghost" cards that glide
    // from their old rectangles to the new ones (cards that change rows slide
    // off one edge and in at the other, like reflowing text); the real cells
    // stay hidden underneath until the ghosts have landed.
    property double pendingReflowAt: 0
    property var reflowGhosts: []
    property real reflowProgress: 1
    property real reflowContentY: 0
    property real reflowClipWidth: 0
    readonly property bool reflowing: reflowGhosts.length > 0
    property real laidOutWidth: 0

    // Called by the window right before the sidebar takes or gives back space.
    function requestCardTransition() {
        pendingReflowAt = Date.now()
    }

    // ---- deletion transition -------------------------------------------------
    // Deleting files is like a reflow with fewer cards: the tiles that stay
    // glide up into the gaps and the deleted ones fade out where they were,
    // while the list keeps the tile at the top of the viewport in place.
    property var removalGhosts: []
    property var removalPaths: ({})
    property real removalProgress: 1
    property real removalContentY: 0
    // Top item and offset remembered before the model changes.
    property string pendingTopPath: ""
    property int pendingTopIndex: -1
    property real pendingTopOffset: 0
    property var pendingRemovalTiles: null
    property bool removalPending: false

    readonly property bool removalActive: removalGhosts.length > 0

    // Both models list files, but only the plain one has pathAt(); the
    // collection model carries the path in its entry.
    function pathOfRow(row) {
        if (!model || row < 0)
            return ""
        if (typeof model.pathAt === "function")
            return model.pathAt(row)
        if (typeof model.entryAt === "function")
            return model.entryAt(row).path || ""
        return ""
    }

    function rememberTop() {
        pendingTopPath = ""
        pendingTopIndex = -1
        if (relayouting || !model || layout.rowCount === 0 || list.height <= 0)
            return
        let top = topDisplayRow()
        while (top < layout.rowCount && layout.row(top).count <= 0)
            ++top
        if (top >= layout.rowCount)
            return
        const r = layout.row(top)
        if (!r || typeof model.rowOfPath !== "function")
            return
        pendingTopIndex = r.start
        pendingTopPath = pathOfRow(r.start)
        const delegate = list.itemAtIndex(top)
        pendingTopOffset = list.contentY + root.topInset
                           - (delegate ? delegate.y : layout.rowY(top) + layoutOffset())
    }

    // Tiles of the rows on screen, keyed by path, with the picture they show
    // already resolved: after the model changed the row indices mean nothing.
    function captureRemovalTiles() {
        removalPending = true
        pendingRemovalTiles = null
        if (!model || layout.rowCount === 0 || list.height <= 0 || !model.rowOfPath)
            return
        const h = list.height
        const offset = layoutOffset()
        const top = list.contentY
        const tiles = tilesIn(top - offset - h, top - offset + 2 * h, offset - top)
        const out = []
        for (const key in tiles) {
            const row = Number(key)
            const t = tiles[key]
            const path = root.pathOfRow(row)
            if (!path || path.length === 0)
                continue
            const size = root.thumbSizeFor(t.w, t.h, t.a === undefined ? 0 : t.a)
            const url = model.thumbUrlAt(row, size)
            out.push({ path: path, x: t.x, y: t.y, w: t.w, h: t.h,
                       thumb: url.length > 0 || size === 320 ? url
                                                            : model.thumbUrlAt(row, 320, false) })
        }
        pendingRemovalTiles = out
    }

    function completeRemoval() {
        if (!removalPending)
            return
        // Rebuild only after the model has finished compacting its rows. Layout
        // notifications during removal can still refer to the old row indices.
        relayout()
        pendingTopPath = ""
        pendingTopIndex = -1
        removalPending = false
        startRemovalTransition()
    }

    function startRemovalTransition() {
        const before = pendingRemovalTiles
        pendingRemovalTiles = null
        if (!before || before.length === 0 || !model || layout.rowCount === 0)
            return
        const offset = layoutOffset()
        const top = list.contentY
        const ghosts = []
        for (let i = 0; i < before.length; ++i) {
            const b = before[i]
            const row = model.rowOfPath(b.path)
            if (row < 0) {
                // Deleted: fade out where it stood.
                ghosts.push({ kind: 1, path: b.path, thumb: b.thumb,
                              fx: b.x, fy: b.y, fw: b.w, fh: b.h,
                              tx: b.x, ty: b.y, tw: b.w, th: b.h })
                continue
            }
            const rect = layout.itemRect(row)
            if (rect.width <= 0 || rect.height <= 0)
                continue
            const x = rect.x
            const y = rect.y + offset - top
            ghosts.push({ kind: 0, path: b.path, thumb: b.thumb,
                          fx: b.x, fy: b.y, fw: b.w, fh: b.h,
                          tx: x, ty: y, tw: rect.width, th: rect.height })
        }
        if (ghosts.length === 0)
            return
        const paths = {}
        for (const ghost of ghosts)
            paths[ghost.path] = true
        removalPaths = paths
        removalContentY = list.contentY
        removalGhosts = ghosts
        removalProgress = 0
        removalAnimation.restart()
    }

    function finishRemovalTransition() {
        removalAnimation.stop()
        removalProgress = 1
        if (removalGhosts.length > 0)
            removalGhosts = []
        removalPaths = ({})
        pendingRemovalTiles = null
        removalPending = false
        pendingTopPath = ""
        pendingTopIndex = -1
    }

    NumberAnimation {
        id: removalAnimation
        objectName: "removalAnimation"
        target: root
        property: "removalProgress"
        from: 0
        to: 1
        duration: 400
        easing.type: Easing.BezierSpline
        easing.bezierCurve: [0.2, 0.0, 0.0, 1.0, 1.0, 1.0]
        onFinished: root.finishRemovalTransition()
    }

    function finishReflow() {
        reflowAnimation.stop()
        reflowProgress = 1
        if (reflowGhosts.length > 0)
            reflowGhosts = []
    }

    // Content-y offset between the layout and the list's delegates. The list
    // places far rows with estimated heights, so after a long jump this offset
    // can be large; it is still the same for every row the list has created.
    function layoutOffset() {
        const top = list.indexAt(10, list.contentY + 1)
        const index = top >= 0 ? top : 0
        const delegate = list.itemAtIndex(index)
        return delegate ? delegate.y - layout.rowY(index) : 0
    }

    // Top of the viewport in layout coordinates.
    function layoutTop() {
        return list.contentY - layoutOffset()
    }

    // Tiles of the rows within [fromY, toY] (layout coordinates), keyed by
    // model row, with y moved by `shiftY`.
    function tilesIn(fromY, toY, shiftY) {
        const out = {}
        if (layout.rowCount === 0)
            return out
        for (let r = Math.max(0, layout.rowAtY(fromY)); r < layout.rowCount; ++r) {
            const d = layout.row(r)
            if (d.y > toY)
                break
            if (d.header || d.placeholder)
                continue
            for (let i = 0; i < d.count; ++i)
                out[d.start + i] = { x: d.xs[i], y: d.y + shiftY, w: d.ws[i], h: d.tileHeight,
                                     a: d.aspects[i] }
        }
        return out
    }

    // Where every tile is on screen right now (viewport coordinates), taking a
    // reflow that is still in flight into account.
    function captureTiles() {
        const h = list.height
        const offset = layoutOffset()
        const top = list.contentY
        const tiles = tilesIn(top - offset - h, top - offset + 2 * h, offset - top)
        if (reflowing) {
            const p = reflowProgress
            const drift = reflowContentY - top
            for (let i = 0; i < reflowGhosts.length; ++i) {
                const g = reflowGhosts[i]
                if (g.kind === 1)
                    continue
                tiles[g.item] = {
                    x: g.fx + (g.tx - g.fx) * p,
                    y: g.fy + (g.ty - g.fy) * p + drift,
                    w: g.fw + (g.tw - g.fw) * p,
                    h: g.fh + (g.th - g.fh) * p
                }
            }
        }
        return tiles
    }

    function startReflow(before, oldWidth) {
        list.forceLayout()
        const h = list.height
        const offset = layoutOffset()
        const top = list.contentY
        const after = tilesIn(top - offset - 60, top - offset + h + 60, offset - top)
        const wrapDistance = Math.min(oldWidth, list.width) * 0.3
        const gap = spacing

        const rows = {}
        for (const key in before)
            rows[key] = true
        for (const key in after)
            rows[key] = true
        const items = Object.keys(rows).map(Number).sort(function(a, b) { return a - b })

        const target = function(item) {
            if (after[item] !== undefined)
                return after[item]
            const r = layout.itemRect(item)
            return { x: r.x, y: r.y + offset - top, w: r.width, h: r.height }
        }
        const onScreen = function(r) { return r.y + r.h > 0 && r.y < h }
        const sameRow = function(a, b) { return a && b && Math.abs(a.y - b.y) < 1 }

        // Every visible tile either glides (kind 0) or, when it changes rows,
        // leaves its old row (kind 1) and enters the new one (kind 2).
        const from = {}
        const to = {}
        const wraps = {}
        const exits = {}
        const enters = {}
        let forward = 0
        for (let n = 0; n < items.length; ++n) {
            const item = items[n]
            const b = before[item]
            const a = target(item)
            to[item] = a
            if (b !== undefined) {
                from[item] = b
                if (Math.abs(a.x - b.x) > wrapDistance && Math.abs(a.y - b.y) > b.h * 0.5) {
                    wraps[item] = a.x < b.x ? 1 : -1
                    forward += wraps[item]
                }
            }
        }

        // Exiting cards stay attached to their old row-mates, so they are pushed
        // off (or pulled off) the row's end exactly as the neighbours move.
        const pushOut = function(item, dir) {
            const b = from[item]
            const mate = item - dir
            const mateFrom = from[mate]
            if (sameRow(mateFrom, b)) {
                const m = exits[mate] !== undefined ? exits[mate] : to[mate]
                const x = dir > 0 ? m.x + m.w + gap : m.x - b.w - gap
                return { x: dir > 0 ? Math.max(x, b.x + 24) : Math.min(x, b.x - 24),
                         y: b.y + (m.y - mateFrom.y), w: b.w, h: b.h }
            }
            return { x: b.x + dir * (b.w + gap), y: b.y, w: b.w, h: b.h }
        }
        // Entering cards arrive attached to their new row-mates.
        const pullIn = function(item, dir) {
            const a = to[item]
            const mate = item + dir
            if (sameRow(to[mate], a)) {
                const m = enters[mate] !== undefined ? enters[mate]
                        : (from[mate] !== undefined ? from[mate] : to[mate])
                const x = dir > 0 ? m.x - a.w - gap : m.x + m.w + gap
                return { x: dir > 0 ? Math.min(x, a.x - 24) : Math.max(x, a.x + 24),
                         y: a.y + (m.y - to[mate].y), w: a.w, h: a.h }
            }
            return { x: a.x - dir * (a.w + gap), y: a.y, w: a.w, h: a.h }
        }
        const down = forward >= 0
        for (let n = 0; n < items.length; ++n) {
            const item = items[down ? n : items.length - 1 - n]
            if (wraps[item] !== undefined)
                exits[item] = pushOut(item, wraps[item])
        }
        for (let n = 0; n < items.length; ++n) {
            const item = items[down ? items.length - 1 - n : n]
            if (wraps[item] !== undefined)
                enters[item] = pullIn(item, wraps[item])
        }

        const ghosts = []
        const add = function(item, kind, f, t, size) {
            ghosts.push({ item: item, kind: kind, size: size,
                          fx: f.x, fy: f.y, fw: f.w, fh: f.h,
                          tx: t.x, ty: t.y, tw: t.w, th: t.h })
        }
        for (let n = 0; n < items.length; ++n) {
            const item = items[n]
            const b = from[item]
            const a = to[item]
            if (b === undefined) {
                if (onScreen(a))
                    add(item, 2, a, a, a)
            } else if (wraps[item] !== undefined) {
                if (onScreen(b))
                    add(item, 1, b, exits[item], b)
                if (onScreen(a))
                    add(item, 2, enters[item], a, b)
            } else if (onScreen(a) || onScreen(b)) {
                add(item, 0, b, a, b)
            }
        }

        reflowContentY = top
        reflowClipWidth = Math.max(oldWidth, list.width)
        reflowProgress = 0
        reflowGhosts = ghosts
        reflowAnimation.restart()
    }

    NumberAnimation {
        id: reflowAnimation
        objectName: "reflowAnimation"
        target: root
        property: "reflowProgress"
        from: 0
        to: 1
        duration: 400
        // Soft start, long gentle landing.
        easing.type: Easing.BezierSpline
        easing.bezierCurve: [0.2, 0.0, 0.0, 1.0, 1.0, 1.0]
        onFinished: root.finishReflow()
    }

    signal itemActivated(int row)
    signal itemContextMenu(int row, var position)
    signal infoRequested(int row)
    signal favoriteRequested(int row)

    JustifiedLayout {
        id: layout
    }

    // Offset that moves a tile's selection circle just below the floating bar
    // when the bar covers it, so it stays clickable even without scrolling.
    function markerOffsetFor(cellLeft, cellTop, cellWidth, cellHeight) {
        const o = occlusion
        if (o.width <= 0 || o.height <= 0)
            return 0
        const markerRight = cellLeft + cellWidth
        const markerLeft = markerRight - 40
        if (markerRight <= o.x || markerLeft >= o.x + o.width)
            return 0
        const markerTop = cellTop + 8
        const bottom = o.y + o.height
        if (markerTop >= bottom + 4 || cellTop + cellHeight <= bottom)
            return 0
        return Math.max(0, Math.min(bottom + 6 - markerTop, cellHeight - 46))
    }

    // Thumbnails are cached at 320 or 640 px (longest side). Pick the size that
    // still covers the tile after cropping, at the screen's pixel density.
    function thumbSizeFor(tileWidth, tileHeight, aspect) {
        const dpr = Screen.devicePixelRatio > 0 ? Screen.devicePixelRatio : 1
        const r = aspect > 0 ? aspect : tileWidth / Math.max(1, tileHeight)
        const need = Math.max(tileWidth * dpr / Math.min(1, r),
                              tileHeight * dpr / Math.min(1, 1 / r))
        return need > 400 ? 640 : 320
    }

    // ------------------------------------------------------------------
    // Layout
    // ------------------------------------------------------------------
    function relayout() {
        const animate = pendingReflowAt > 0 && Date.now() - pendingReflowAt < 3000
                        && layout.rowCount > 0 && count > 0 && width > 0
                        && availableWidth !== laidOutWidth
        if (animate || Date.now() - pendingReflowAt >= 3000)
            pendingReflowAt = 0
        const before = animate ? captureTiles() : null
        const oldWidth = laidOutWidth > 0 ? laidOutWidth : list.width
        finishReflow()

        // Keep the tile at the top of the viewport in place across re-layouts.
        let keepItem = -1
        let keepHeader = false
        let keepOffset = 0
        if (layout.rowCount > 0 && list.contentY + topInset > list.originY + 1) {
            const top = topDisplayRow()
            const r = layout.row(top)
            const delegate = list.itemAtIndex(top)
            keepItem = r.start
            keepHeader = r.header
            keepOffset = delegate ? Math.max(0, list.contentY + topInset - delegate.y) : 0
        }
        // After a deletion or a reload the indices have shifted, so the tile is
        // looked up by its path; when that file is the one that went away, the
        // item that took its place keeps the viewport where it was.
        if (removalPending && pendingTopPath.length > 0
                && model && model.rowOfPath) {
            const mapped = model.rowOfPath(pendingTopPath)
            keepItem = mapped >= 0 ? mapped
                       : Math.min(Math.max(0, pendingTopIndex), Math.max(0, count - 1))
            keepHeader = false
            keepOffset = pendingTopOffset
        }

        relayouting = true
        if (!model || width <= 0)
            layout.clear()
        else
            layout.compute(model, grouped, availableWidth, rowHeight, spacing, headerHeight,
                           hideFirstHeader, keepItem, list.height)
        laidOutWidth = availableWidth
        groups = grouped ? layout.groups() : []

        if (keepItem >= 0 && keepItem < count) {
            let dr = layout.rowOfItem(keepItem)
            if (keepHeader && grouped && dr > 0 && layout.row(dr - 1).header)
                dr = dr - 1
            list.positionViewAtIndex(dr, ListView.Beginning)
            const delegate = list.itemAtIndex(dr)
            if (delegate) {
                const maxY = list.originY + Math.max(0, list.contentHeight - list.height)
                list.contentY = Math.max(list.originY, Math.min(maxY,
                                         delegate.y + Math.min(keepOffset, delegate.height - 1) - topInset))
            }
        }
        relayouting = false
        updateSticky()
        scheduleRealize()

        if (animate && layout.rowCount > 0)
            startReflow(before, oldWidth)
    }

    function scheduleRelayout() {
        Qt.callLater(root.relayout)
    }

    // Only the rows around the viewport are laid out; the layout extends them
    // as the view scrolls.
    property bool relayouting: false

    function realizeView() {
        if (!model || layout.rowCount === 0 || relayouting)
            return
        const top = root.layoutTop()
        layout.realize(top, top + list.height)
    }

    function scheduleRealize() {
        Qt.callLater(root.realizeView)
    }

    // Rows changed on their own (items added or removed, sizes read, rows
    // realized above the viewport): keep the tile at the top where it was.
    Connections {
        target: layout
        function onLayoutChanged() {
            if (root.relayouting || root.removalPending)
                return
            root.groups = root.grouped ? layout.groups() : []
            list.forceLayout()
            const anchorY = layout.anchorY()
            if (!root.jumping && anchorY >= 0 && list.contentY > list.originY + 0.5) {
                // Never leave the viewport outside the rows: with an offset
                // taken from a list that is still re-laying out, the target can
                // land above the first row.
                const maxY = list.originY + Math.max(0, list.contentHeight - list.height)
                const want = Math.max(list.originY,
                                      Math.min(maxY, root.layoutOffset() + anchorY))
                if (Math.abs(want - list.contentY) > 1)
                    list.contentY = want
            }
            root.updateSticky()
            root.scheduleRealize()
        }
    }

    onGroupedChanged: scheduleRelayout()
    onAvailableWidthChanged: scheduleRelayout()
    onRowHeightChanged: scheduleRelayout()
    onHideFirstHeaderChanged: scheduleRelayout()

    Connections {
        target: root.model
        ignoreUnknownSignals: true
        function onModelReset() {
            // New contents (another folder) never inherit an empty selection mode.
            if (root.model && root.model.selectedCount === 0 && !root.sweepActive)
                root.selectionLatched = false
            // The zoom window belongs to the dates that were on screen.
            timeline.resetZoom()
            // Rows are laid out again for the new contents, so the timeline and
            // the headers are rebuilt for this folder rather than the previous.
            root.scheduleRelayout()
        }
        function onSelectionChanged() {
            root.selectionRevision++
            if (root.selectable && root.model && root.model.selectedCount > 0)
                root.selectionLatched = true
        }
        // A new sort order re-orders the groups; read them again from the model
        // instead of waiting for the layout to report a change, or the timeline
        // (and the date headers) can keep the previous direction.
        function onSortChanged() {
            root.scheduleRelayout()
        }
    }

    function displayRowOfItem(row) {
        return Math.max(0, layout.rowOfItem(row))
    }

    function topDisplayRow() {
        const index = list.indexAt(10, list.contentY + root.topInset + 2)
        // While the list is still laying out after a jump it reports nothing;
        // keeping the last known row stops the position marker from flashing to
        // the top of the timeline on its way to the new date.
        return index < 0 ? topDisplayRowCache : index
    }

    // ------------------------------------------------------------------
    // Selection / navigation
    // ------------------------------------------------------------------
    // positionViewAtIndex() ignores the area covered by the floating command
    // bar; nudge the item down so it is not hidden underneath it.
    function revealIndex(flick, index, mode) {
        flick.positionViewAtIndex(index, mode)
        if (topInset <= 0)
            return
        const item = flick.itemAtIndex(index)
        if (item && item.y < flick.contentY + topInset)
            flick.contentY = Math.max(flick.originY - flick.topMargin, item.y - topInset)
    }

    function ensureVisible(row) {
        if (layout.rowCount === 0)
            return
        layout.ensureItem(row)
        revealIndex(list, displayRowOfItem(row), ListView.Contain)
    }

    function setCurrentRow(row, select) {
        if (!model || model.count === 0) {
            currentRow = -1
            return
        }
        const clamped = Math.max(0, Math.min(model.count - 1, row))
        currentRow = clamped
        ensureVisible(clamped)
        if (select && selectable && typeof model.selectRow === "function")
            model.selectRow(clamped)
    }

    function moveBy(delta) {
        if (!model || model.count === 0)
            return
        const start = currentRow < 0 ? 0 : currentRow
        setCurrentRow(start + delta, true)
    }

    // Up / Down go to the tile in the neighbouring row closest to this one.
    function moveVertically(down) {
        if (!model || model.count === 0)
            return
        if (currentRow < 0) {
            setCurrentRow(0, true)
            return
        }
        const target = down ? layout.itemBelow(currentRow) : layout.itemAbove(currentRow)
        if (target >= 0)
            setCurrentRow(target, true)
    }

    function handleTap(row, mouse) {
        if (!model)
            return
        root.forceActiveFocus()
        if (!selectable) {
            currentRow = row
            root.itemActivated(row)
            return
        }
        if (mouse.modifiers & Qt.ShiftModifier) {
            model.selectRange(anchorRow, row)
        } else if (mouse.modifiers & Qt.ControlModifier || root.selectionMode) {
            // In selection mode a plain click toggles, like Windows Photos.
            model.toggleRow(row)
            anchorRow = row
        } else {
            anchorRow = row
            root.itemActivated(row)
        }
        currentRow = row
    }

    function handleToggle(row) {
        model.toggleRow(row)
        anchorRow = row
        currentRow = row
        root.forceActiveFocus()
    }

    function handleContextMenu(row, position) {
        if (!model)
            return
        currentRow = row
        root.itemContextMenu(row, position)
    }

    function exitSelectionMode() {
        endDragSelect()
        selectionLatched = false
        if (model && typeof model.clearSelection === "function" && model.selectedCount > 0)
            model.clearSelection()
    }

    function clearSelectionFromBlank() {
        root.forceActiveFocus()
        if (root.selectionMode)
            exitSelectionMode()
    }

    // ------------------------------------------------------------------
    // Drag-to-select: pressing a tile in selection mode and sweeping across the
    // grid applies the anchor tile's new state to the whole swept range, so a
    // sweep either selects or deselects depending on the tile it started on.
    // Rows that leave the range get their pre-drag state back.
    // ------------------------------------------------------------------
    property int dragAnchorRow: -1
    property int dragRangeStart: -1
    property int dragRangeEnd: -1
    property bool dragTargetState: true
    property var dragOriginalStates: ({})
    // From a press on a tile in selection mode until the button is let go.
    property bool sweepActive: false
    // The press moved far enough to count as a sweep, so the tile's click is
    // swallowed. Clicks arrive after the release, so this is only reset by the
    // next press (or by leaving selection mode).
    property bool sweepDragged: false
    property point sweepPressPoint: Qt.point(0, 0)
    property point sweepPointer: Qt.point(0, 0)

    // Auto-scroll works like text editors and file managers: a band along the
    // top/bottom edge of the viewport (and everything beyond it) is the hot
    // zone. How deep the pointer is in it sets a target speed (quadratic, so
    // fine control near the edge and fast travel further out), and each frame
    // eases the real speed toward that target using the elapsed time. That
    // gives smooth acceleration, braking when the pointer comes back, and a
    // stop at the ends of the list. It keeps running while the pointer rests in
    // the zone; it does not need mouse motion.
    readonly property real sweepEdgeBand: 64
    readonly property real sweepMinSpeed: 120      // px/s right at the band's inner edge
    readonly property real sweepMaxSpeed: 3600     // px/s at full depth
    readonly property real sweepFullDepth: 260     // depth (px) that reaches full speed
    property real sweepVelocity: 0                 // px/s, negative scrolls up
    property double sweepLastTick: 0

    // Tile under a press, ignoring the part covered by the floating command bar.
    function sweepRowAtPress(scenePoint) {
        const local = root.mapFromItem(null, scenePoint.x, scenePoint.y)
        const o = occlusion
        if (o.width > 0 && o.height > 0 && local.x >= o.x && local.x < o.x + o.width
                && local.y >= o.y && local.y < o.y + o.height)
            return -1
        return rowAtScenePoint(scenePoint)
    }

    function beginDragSelect(row, scenePoint) {
        endDragSelect()
        sweepDragged = false
        if (!selectionMode || !model || row < 0)
            return
        dragAnchorRow = row
        dragRangeStart = row
        dragRangeEnd = row
        dragTargetState = !model.isRowSelected(row)
        dragOriginalStates = {}
        dragOriginalStates[row] = model.isRowSelected(row)
        sweepPressPoint = Qt.point(scenePoint.x, scenePoint.y)
        sweepPointer = sweepPressPoint
        sweepActive = true
    }

    // Pointer moved while the button is held (it may be far outside the grid,
    // even outside the window: the press keeps the mouse grabbed).
    function handleSweepPointer(scenePoint) {
        if (!sweepActive)
            return
        sweepPointer = Qt.point(scenePoint.x, scenePoint.y)
        if (!sweepDragged) {
            if (Math.abs(scenePoint.x - sweepPressPoint.x)
                    + Math.abs(scenePoint.y - sweepPressPoint.y) < 6)
                return
            sweepDragged = true
        }
        updateDragSelectAtPointer()
        syncSweepScroll()
    }

    // Points outside the viewport resolve to its closest edge, so a pointer
    // held past the bottom keeps acting on the last visible row while scrolling.
    function updateDragSelectAtPointer() {
        const origin = list.mapToItem(null, 0, 0)
        const y = Math.max(origin.y + topInset + 2,
                           Math.min(origin.y + list.height - 2, sweepPointer.y))
        const x = Math.max(origin.x + 1, Math.min(origin.x + list.width - 1, sweepPointer.x))
        updateDragSelect(rowAtScenePoint(Qt.point(x, y)))
    }
    function applyDragRange(lo, hi) {
        for (let r = lo; r <= hi; ++r) {
            if (dragOriginalStates[r] === undefined)
                dragOriginalStates[r] = model.isRowSelected(r)
            if (model.isRowSelected(r) !== dragTargetState)
                model.toggleRow(r)
        }
    }

    function restoreDragRange(lo, hi) {
        for (let r = lo; r <= hi; ++r) {
            const original = dragOriginalStates[r]
            if (original !== undefined && model.isRowSelected(r) !== original)
                model.toggleRow(r)
        }
    }

    function updateDragSelect(row) {
        if (dragAnchorRow < 0 || !model || row < 0)
            return
        const lo = Math.min(dragAnchorRow, row)
        const hi = Math.max(dragAnchorRow, row)
        if (lo === dragRangeStart && hi === dragRangeEnd)
            return
        if (lo > dragRangeStart)
            restoreDragRange(dragRangeStart, lo - 1)
        if (hi < dragRangeEnd)
            restoreDragRange(hi + 1, dragRangeEnd)
        dragRangeStart = lo
        dragRangeEnd = hi
        applyDragRange(lo, hi)
        currentRow = row
    }

    // Signed depth of the pointer in the top (< 0) or bottom (> 0) hot zone.
    function sweepEdgeDepth() {
        const origin = list.mapToItem(null, 0, 0)
        const top = origin.y + topInset
        const bottom = origin.y + list.height
        const band = Math.min(sweepEdgeBand, Math.max(8, (bottom - top) / 4))
        if (sweepPointer.y < top + band)
            return -(top + band - sweepPointer.y)
        if (sweepPointer.y > bottom - band)
            return sweepPointer.y - (bottom - band)
        return 0
    }

    function sweepTargetVelocity() {
        const depth = sweepEdgeDepth()
        if (depth === 0)
            return 0
        const t = Math.min(1, Math.abs(depth) / sweepFullDepth)
        const speed = sweepMinSpeed + (sweepMaxSpeed - sweepMinSpeed) * t * t
        return depth < 0 ? -speed : speed
    }

    function syncSweepScroll() {
        if (!sweepActive || !sweepDragged) {
            stopSweepScroll()
            return
        }
        if (!sweepScroll.running && sweepTargetVelocity() !== 0) {
            sweepLastTick = Date.now()
            sweepScroll.start()
        }
    }

    function stopSweepScroll() {
        sweepScroll.stop()
        sweepVelocity = 0
    }

    function stepSweepScroll() {
        if (!sweepActive || !sweepDragged) {
            stopSweepScroll()
            return
        }
        const now = Date.now()
        const dt = Math.max(0.001, Math.min(0.05, (now - sweepLastTick) / 1000))
        sweepLastTick = now
        const target = sweepTargetVelocity()
        // Speeding up eases in (~150 ms); slowing down or reversing brakes harder.
        const speedingUp = target !== 0 && Math.abs(target) > Math.abs(sweepVelocity)
                           && (sweepVelocity === 0 || (target > 0) === (sweepVelocity > 0))
        const tau = speedingUp ? 0.15 : 0.07
        sweepVelocity += (target - sweepVelocity) * (1 - Math.exp(-dt / tau))
        if (target === 0 && Math.abs(sweepVelocity) < sweepMinSpeed / 2) {
            stopSweepScroll()
            return
        }
        const minY = list.originY
        const maxY = list.originY + Math.max(0, list.contentHeight - list.height)
        const next = Math.max(minY, Math.min(maxY, list.contentY + sweepVelocity * dt))
        if (Math.abs(next - list.contentY) < 0.01) {
            // Reached the end of the list; the next pointer move re-arms it.
            stopSweepScroll()
            return
        }
        list.contentY = next
        updateDragSelectAtPointer()
    }

    function endDragSelect() {
        sweepActive = false
        stopSweepScroll()
        dragAnchorRow = -1
        dragRangeStart = -1
        dragRangeEnd = -1
        dragOriginalStates = ({})
    }

    Timer {
        id: sweepScroll
        objectName: "dragSelectAutoScroll"
        interval: 16
        repeat: true
        running: false
        onTriggered: root.stepSweepScroll()
    }

    // Maps a scene point to the item index under it.
    function rowAtScenePoint(scenePoint) {
        if (!model)
            return -1
        const local = list.mapFromItem(null, scenePoint.x, scenePoint.y)
        if (local.x < 0 || local.y < 0 || local.x > list.width || local.y > list.height)
            return -1
        const contentY = local.y + list.contentY
        const dr = list.indexAt(local.x, contentY)
        const delegate = dr >= 0 ? list.itemAtIndex(dr) : null
        if (!delegate || contentY - delegate.y >= delegate.rowData.tileHeight)
            return -1
        return layout.itemInRowAtX(dr, local.x)
    }

    // Scene rectangle of a tile (zero when it is not instantiated).
    function itemRect(row) {
        const delegate = list.itemAtIndex(layout.rowOfItem(row))
        if (!delegate)
            return Qt.rect(0, 0, 0, 0)
        const r = layout.itemRect(row)
        const p = delegate.mapToItem(null, r.x, 0)
        return Qt.rect(p.x, p.y, r.width, r.height)
    }

    // Screen-independent position of a tile, used for keyboard-invoked context
    // menus (Shift+F10).
    function itemPoint(row) {
        const r = itemRect(row)
        return Qt.point(r.x, r.y)
    }

    onModelChanged: {
        finishRemovalTransition()
        endDragSelect()
        selectionLatched = false
        currentRow = -1
        sticky.text = ""
        scheduleRelayout()
    }

    // ------------------------------------------------------------------
    // Rows (date headers + justified tile rows)
    // ------------------------------------------------------------------
    ListView {
        id: list
        objectName: "groupedList"
        x: 0
        y: 0
        width: root.availableWidth
        height: parent.height
        model: layout.rows
        boundsBehavior: Flickable.StopAtBounds
        clip: true
        cacheBuffer: 1200
        reuseItems: true

        ScrollBar.vertical: ScrollBar {
            parent: root
            visible: !root.grouped
            x: root.width - width
            y: root.topInset
            height: root.height - root.topInset
            policy: ScrollBar.AsNeeded
        }

        onContentYChanged: {
            root.updateSticky()
            root.scheduleRealize()
        }
        onHeightChanged: root.scheduleRealize()

        // Windows Photos scrolls about 0.4 rows per wheel notch. Handling the
        // wheel here (and accepting it, so Flickable does not scroll too) keeps
        // that speed independent of the platform's scroll-lines setting and
        // scales it with the thumbnail size.
        readonly property real wheelRowsPerNotch: 0.4
        property real wheelRemainder: 0

        WheelHandler {
            onWheel: function(event) {
                // Positive deltas mean the wheel turned away from the user, so
                // the content has to move back towards the start of the list.
                let step = -event.pixelDelta.y
                if (step === 0)
                    step = -event.angleDelta.y / 120 * root.rowHeight * list.wheelRowsPerNotch
                if (Math.abs(step) >= 0.01) {
                    list.wheelRemainder += step
                    const whole = Math.trunc(list.wheelRemainder)
                    if (whole !== 0) {
                        list.wheelRemainder -= whole
                        const minY = list.originY
                        const maxY = list.originY + Math.max(0, list.contentHeight - list.height)
                        list.contentY = Math.max(minY, Math.min(maxY, list.contentY + whole))
                    }
                }
                event.accepted = true
            }
        }

        // Clicking empty space leaves selection mode.
        MouseArea {
            parent: list.contentItem
            z: -1
            y: Math.min(0, list.originY) - list.height
            width: list.width
            height: Math.max(list.contentHeight, list.height) + list.height * 3
            onClicked: root.clearSelectionFromBlank()
        }

        delegate: Item {
            id: rowItem
            required property int index
            readonly property var rowData: (layout.revision, layout.row(index))
            width: list.width
            height: rowData.h

            Text {
                visible: rowItem.rowData.header && rowItem.height > 0
                anchors.left: parent.left
                anchors.leftMargin: 2
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 12
                text: rowItem.rowData.header && root.groups[rowItem.rowData.group]
                      ? root.groups[rowItem.rowData.group].label + "  ·  "
                        + root.groups[rowItem.rowData.group].count + " 项"
                      : ""
                color: Theme.text
                font.pixelSize: 15
                font.bold: true
            }

            Repeater {
                // Placeholder rows only hold the place of items not laid out yet.
                model: rowItem.rowData.header || rowItem.rowData.placeholder
                       ? 0 : rowItem.rowData.count

                ThumbCell {
                    id: cell
                    required property int index
                    readonly property int row: rowItem.rowData.start + index
                    readonly property var entry: {
                        if (!root.model)
                            return ({})
                        // Re-read the entry when fields outside the thumbnail
                        // change (e.g. a video duration arriving later).
                        root.model.dataRevision
                        return root.model.entryAt(row)
                    }
                    readonly property int thumbSize: root.thumbSizeFor(width, height,
                                                                       rowItem.rowData.aspects[index])

                    x: rowItem.rowData.xs[index]
                    width: rowItem.rowData.ws[index]
                    height: rowItem.rowData.tileHeight
                    // The reflow and deletion ghosts stand in for the cells
                    // until they land.
                    opacity: root.reflowing || root.removalPaths[filePath] === true ? 0 : 1
                    markerOffset: root.markerOffsetFor(list.x + x,
                                                       rowItem.y + list.y - list.contentY,
                                                       width, height)
                    itemKey: entry.path !== undefined ? entry.path : ""
                    filePath: entry.path !== undefined ? entry.path : ""
                    thumbSource: {
                        if (!root.model)
                            return ""
                        root.model.thumbVersion
                        const url = root.model.thumbUrlAt(row, thumbSize)
                        // A smaller cached picture fills in meanwhile, without
                        // queuing a second decode of the same file.
                        return url.length > 0 || thumbSize === 320
                               ? url : root.model.thumbUrlAt(row, 320, false)
                    }
                    isVideo: entry.isVideo === true
                    durationMs: entry.durationMs === undefined ? 0 : entry.durationMs
                    favorited: root.favoritesMode
                    isFolder: entry.isFolder === true
                    exists: entry.exists !== false
                    selected: (root.selectionRevision, root.model.isRowSelected(row))
                    selectable: root.selectable
                    selectionMode: root.selectionMode

                    onTapped: function(mouse) { root.handleTap(cell.row, mouse) }
                    onSelectionToggled: root.handleToggle(cell.row)
                    sweepConsumed: root.sweepDragged
                    onRightClicked: function(mouse) {
                        root.handleContextMenu(cell.row, mapToItem(null, mouse.x, mouse.y))
                    }
                    onInfoClicked: root.infoRequested(cell.row)
                    onFavoriteClicked: root.favoriteRequested(cell.row)
                }
            }
        }
    }

    // ------------------------------------------------------------------
    // Reflow ghosts: stand-ins gliding from the old tile rectangles to the new
    // ones while the real cells (already re-bound) wait hidden underneath.
    // ------------------------------------------------------------------
    Item {
        id: reflowLayer
        objectName: "reflowLayer"
        x: list.x
        y: list.y
        // The old, wider arrangement must not be cut off on its first frame.
        width: Math.max(list.width, root.reflowClipWidth)
        height: list.height
        clip: true
        enabled: false
        visible: root.reflowing

        Item {
            // Follows scrolling that happens mid-transition.
            y: root.reflowContentY - list.contentY
            width: parent.width
            height: parent.height

            Repeater {
                model: root.reflowGhosts

                ThumbCell {
                    id: ghost
                    required property var modelData
                    readonly property int row: modelData.item
                    readonly property var entry: {
                        if (!root.model)
                            return ({})
                        root.model.dataRevision
                        return root.model.entryAt(row)
                    }
                    readonly property real p: root.reflowProgress
                    // Exiting cards fade early, entering ones late, so a card
                    // that wraps never shows twice at full strength.
                    readonly property real fade: {
                        if (modelData.kind === 1)
                            return 1 - Math.min(1, p / 0.55)
                        if (modelData.kind === 2)
                            return Math.max(0, Math.min(1, (p - 0.15) / 0.55))
                        return 1
                    }

                    objectName: "reflowGhost"
                    x: modelData.fx + (modelData.tx - modelData.fx) * p
                    y: modelData.fy + (modelData.ty - modelData.fy) * p
                       + root.removalContentY - list.contentY
                    width: modelData.fw + (modelData.tw - modelData.fw) * p
                    height: modelData.fh + (modelData.th - modelData.fh) * p
                    opacity: fade
                    itemKey: entry.path !== undefined ? entry.path : ""
                    filePath: ""
                    // The size the visible cell used, so the picture is already
                    // in the pixmap cache and shows on the very first frame.
                    thumbSource: {
                        if (!root.model)
                            return ""
                        root.model.thumbVersion
                        const s = modelData.size
                        const size = root.thumbSizeFor(s.w, s.h, s.a === undefined ? 0 : s.a)
                        const url = root.model.thumbUrlAt(row, size)
                        return url.length > 0 || size === 320 ? url
                                                              : root.model.thumbUrlAt(row, 320, false)
                    }
                    isVideo: entry.isVideo === true
                    durationMs: entry.durationMs === undefined ? 0 : entry.durationMs
                    favorited: root.favoritesMode
                    isFolder: entry.isFolder === true
                    exists: entry.exists !== false
                    selected: (root.selectionRevision, root.model.isRowSelected(row))
                    selectable: root.selectable
                    selectionMode: root.selectionMode
                }
            }
        }
    }

    // ------------------------------------------------------------------
    // Deletion transition: the tiles that stay glide into their new places
    // while the deleted ones fade out, instead of the list snapping.
    // ------------------------------------------------------------------
    Item {
        id: removalLayer
        objectName: "removalLayer"
        x: list.x
        y: list.y
        width: list.width
        height: list.height
        clip: true
        enabled: false
        visible: root.removalActive

        Repeater {
            model: root.removalGhosts

            ThumbCell {
                required property var modelData
                readonly property real p: root.removalProgress

                objectName: "removalGhost"
                x: modelData.fx + (modelData.tx - modelData.fx) * p
                y: modelData.fy + (modelData.ty - modelData.fy) * p
                width: modelData.fw + (modelData.tw - modelData.fw) * p
                height: modelData.fh + (modelData.th - modelData.fh) * p
                // Gone already: fade out in place while the rest close the gap.
                opacity: modelData.kind === 1 ? Math.max(0, 1 - p * 1.8) : 1
                itemKey: modelData.path
                filePath: ""
                thumbSource: modelData.thumb
                exists: true
            }
        }
    }

    // ------------------------------------------------------------------
    // Timeline (grouped mode): year / month marks, drag to jump to a date
    // ------------------------------------------------------------------
    Item {
        id: timeline
        objectName: "dateTimeline"
        visible: root.grouped && timeline.dated
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.topMargin: root.topInset
        anchors.bottom: parent.bottom
        width: root.rightReserve - 4

        readonly property real usable: Math.max(1, height - 16)
        // The ends are the first and last *dated* group: a folder whose oldest
        // (or newest) files carry no date must not lose the whole timeline just
        // because that group happens to sort to an end.
        readonly property int firstDay: {
            for (let i = 0; i < root.groups.length; ++i) {
                if (root.groups[i].day > 0)
                    return root.groups[i].day
            }
            return 0
        }
        readonly property int lastDay: {
            for (let i = root.groups.length - 1; i >= 0; --i) {
                if (root.groups[i].day > 0)
                    return root.groups[i].day
            }
            return 0
        }
        readonly property bool dated: firstDay > 0 && lastDay > 0

        // Both scales use normalized positions so panning moves the whole strip.
        property real viewFrom: 0
        property real viewSpan: 1

        readonly property bool zoomed: viewSpan < 0.9999
        // Pixels per unit of u, and how far the strip is slid up.
        readonly property real pxPerU: usable / Math.max(0.000001, viewSpan)
        readonly property real offset: viewFrom * pxPerU

        // Dated groups laid out by file count alone, before any easing into
        // equal date steps.
        readonly property var weightedLayout: {
            const out = { ticks: [], total: 1, months: {}, years: {} }
            if (!dated || root.groups.length === 0)
                return out
            let total = 0
            for (let i = 0; i < root.groups.length; ++i) {
                if (root.groups[i].day > 0)
                    total += root.groups[i].count
            }
            if (total <= 0)
                return out
            let acc = 0
            for (let i = 0; i < root.groups.length; ++i) {
                const group = root.groups[i]
                if (!(group.day > 0))
                    continue
                out.ticks.push({ day: group.day, year: group.year, month: group.month,
                                 u: acc / total })
                // Months and years the axis may name: the ones with pictures.
                const month = group.year * 12 + group.month
                if (out.months[month] === undefined)
                    out.months[month] = group.day
                if (out.years[group.year] === undefined)
                    out.years[group.year] = group.day
                acc += group.count
            }
            out.total = total
            return out
        }

        // Equal date steps keep one step before the first date, for the year
        // and month it starts in.
        readonly property real pictureDaySpacing: usable / ((weightedLayout.ticks.length + 1)
                                                            * Math.max(0.000001, viewSpan))
        // Pixels per calendar day while the strip is laid out by file count.
        readonly property real calendarDaySpacing: {
            const list = weightedLayout.ticks
            if (list.length === 0)
                return 0
            const a = stampAtU(viewFrom, list)
            const b = stampAtU(viewFrom + viewSpan, list)
            return usable / Math.max(1 / 24, Math.abs(b - a))
        }
        // The axis is either led by years/months (spacing follows file counts)
        // or by dates (picture days equally spaced). One measure decides both
        // which labels are used and how far the strip has eased into equal
        // date steps: it reaches 1 where three weeks or three picture days get
        // a label's room, and the easing starts there from zero, so the switch
        // is smooth and year/month labels never sit on an evened-out strip.
        readonly property real dateDetail: Math.max(21 * calendarDaySpacing,
                                                    3 * pictureDaySpacing) / minLabelGap
        readonly property bool dateMode: dateDetail >= 1
        // Fully even by the deepest zoom, where picture days are 60 px apart.
        readonly property real dateLayoutBlend: {
            if (!dateMode)
                return 0
            const t = Math.max(0, Math.min(1, (dateDetail - 1) / (3 * 58 / minLabelGap - 1)))
            return t * t * (3 - 2 * t)
        }

        // Coarse periods share space by file count; detailed dates share it equally.
        readonly property real stripDays: stripLayout.total
        readonly property var ticks: stripLayout.ticks
        readonly property var monthsWithPictures: weightedLayout.months
        readonly property var yearsWithPictures: weightedLayout.years

        readonly property var stripLayout: {
            const base = weightedLayout
            const out = { ticks: [], total: base.total }
            const count = base.ticks.length
            // A date-level axis keeps two rows at the top for the year and the
            // month the view is in, so the newest year is never cut off by the
            // edge. The room is fixed in screen pixels and taken out of the
            // strip itself, whatever the file-count weighting still leaves.
            const pad = dateMode ? Math.min(0.45, 44 / Math.max(1, pxPerU)) : 0
            for (let i = 0; i < count; ++i) {
                const tick = base.ticks[i]
                const inner = (1 - dateLayoutBlend) * tick.u
                              + dateLayoutBlend * (i + 1) / (count + 1)
                const u = pad + inner * (1 - pad)
                // y is the position with the whole folder on screen.
                out.ticks.push({ day: tick.day, year: tick.year, month: tick.month,
                                 u: u, y: 8 + u * usable })
            }
            return out
        }

        function yForU(u) {
            return 8 + u * pxPerU - offset
        }

        function uAtY(mouseY) {
            const y = Math.max(8, Math.min(8 + usable, mouseY))
            return viewFrom + (y - 8) / pxPerU
        }

        function uForDay(day) {
            const t = ticks
            if (t.length === 0)
                return 0
            const ascending = t[t.length - 1].day >= t[0].day
            if (ascending ? day <= t[0].day : day >= t[0].day)
                return t[0].u
            let lo = 0
            let hi = t.length - 1
            while (lo < hi) {
                const mid = Math.floor((lo + hi + 1) / 2)
                if (ascending ? t[mid].day <= day : t[mid].day >= day)
                    lo = mid
                else
                    hi = mid - 1
            }
            const endTick = t[t.length - 1]
            if (lo + 1 >= t.length) {
                // The strip keeps a day of room after its last group, so dates
                // just past that group still have a place on it.
                const over = Math.abs(day - endTick.day)
                if (over > 1)
                    return endTick.u
                return endTick.u + over * (1 - endTick.u)
            }
            const a = t[lo]
            const b = t[lo + 1]
            const span = Math.max(1, Math.abs(b.day - a.day))
            return a.u + Math.min(1, Math.abs(day - a.day) / span) * (b.u - a.u)
        }

        function dayAtU(u) {
            const t = ticks
            if (t.length === 0)
                return 0
            if (u <= t[0].u)
                return t[0].day
            let lo = 0
            let hi = t.length - 1
            while (lo < hi) {
                const mid = Math.floor((lo + hi + 1) / 2)
                if (t[mid].u <= u)
                    lo = mid
                else
                    hi = mid - 1
            }
            if (lo + 1 >= t.length)
                return t[lo].day
            const a = t[lo]
            const b = t[lo + 1]
            const span = Math.max(0.000000001, b.u - a.u)
            return Math.round(a.day + Math.min(1, (u - a.u) / span) * (b.day - a.day))
        }

        // Same as dayAtU but without rounding to a whole day: labels are whole
        // days, but the strip between two of them still maps continuously.
        function stampAtU(u, list) {
            const t = list === undefined ? ticks : list
            if (t.length === 0)
                return 0
            if (u <= t[0].u)
                return t[0].day
            let lo = 0
            let hi = t.length - 1
            while (lo < hi) {
                const mid = Math.floor((lo + hi + 1) / 2)
                if (t[mid].u <= u)
                    lo = mid
                else
                    hi = mid - 1
            }
            if (lo + 1 >= t.length) {
                // The strip keeps a day of room after its last group, and a
                // folder of a single day has only that room.
                const endTick = t[lo]
                const ascending = t[t.length - 1].day >= t[0].day
                const room = 1 - endTick.u
                if (room <= 0.000000001)
                    return endTick.day
                const over = Math.max(0, Math.min(1, (u - endTick.u) / room))
                return endTick.day + (ascending ? over : -over)
            }
            const a = t[lo]
            const b = t[lo + 1]
            const span = Math.max(0.000000001, b.u - a.u)
            return a.day + Math.min(1, (u - a.u) / span) * (b.day - a.day)
        }

        // Position of a date in the column; dates outside the zoomed range sit
        // on the edge they are beyond.
        function yForDay(day) {
            if (ticks.length === 0)
                return 8
            return Math.max(8, Math.min(8 + usable, yForU(uForDay(day))))
        }

        function dayAtY(mouseY) {
            if (ticks.length === 0)
                return fromDay
            return dayAtU(uAtY(mouseY))
        }

        readonly property int fromDay: {
            const a = dayAtU(viewFrom)
            const b = dayAtU(viewFrom + viewSpan)
            return Math.min(a, b)
        }
        readonly property int toDay: {
            const a = dayAtU(viewFrom)
            const b = dayAtU(viewFrom + viewSpan)
            return Math.max(a, b)
        }

        // Slides the zoomed strip by some pixels (positive: the strip moves
        // down, the way the pointer dragged it). Returns false once it has hit
        // an end and could not move.
        function panBy(pixels) {
            if (!zoomed || pixels === 0)
                return false
            const before = viewFrom
            viewFrom = Math.max(0, Math.min(1 - viewSpan, viewFrom - pixels / pxPerU))
            return viewFrom !== before
        }

        // The finest labels are single picture days, so zooming past the point
        // where they are already about 60 px apart only spreads a handful of
        // days over the whole column; the zoom stops there. Counting picture
        // days (not calendar days) matters: in a folder with pictures every
        // third day the labels would otherwise be three times further apart
        // than asked for, and the zoom would keep going past the useful range.
        readonly property real minZoomSpan: {
            const count = Math.max(1, ticks.length) + 1
            // A date-level axis spends the two header rows from the column; the
            // dates keep their 60 px next to them.
            return Math.min(1, usable / (60 * count + (dateMode ? 44 : 0)))
        }

        // Zooms around a point of the column, keeping the date under it there.
        function zoomAt(mouseY, factor) {
            const fraction = Math.max(0, Math.min(1, (mouseY - 8) / usable))
            const anchorDay = stampAtU(uAtY(mouseY))
            const span = Math.max(minZoomSpan, Math.min(1, viewSpan * factor))
            if (Math.abs(span - viewSpan) < 0.000000001)
                return
            viewSpan = span
            viewFrom = Math.max(0, Math.min(1 - span, uForDay(anchorDay) - fraction * span))
        }

        function resetZoom() {
            viewFrom = 0
            viewSpan = 1
        }

        // Nearest group to a date: inside a stretch without pictures the click
        // goes to whichever side is closer.
        function groupAtDay(day) {
            const count = root.groups.length
            if (count === 0)
                return 0
            const ascending = root.groups[count - 1].day >= root.groups[0].day
            let lo = 0
            let hi = count - 1
            while (lo < hi) {
                const mid = Math.floor((lo + hi) / 2)
                if (ascending ? root.groups[mid].day < day : root.groups[mid].day > day)
                    lo = mid + 1
                else
                    hi = mid
            }
            if (lo > 0 && Math.abs(root.groups[lo - 1].day - day)
                          <= Math.abs(root.groups[lo].day - day))
                return lo - 1
            return lo
        }

        // Julian day → { year, month, day }.
        function dateOf(julian) {
            const a = julian + 32044
            const b = Math.floor((4 * a + 3) / 146097)
            const c = a - Math.floor(146097 * b / 4)
            const d = Math.floor((4 * c + 3) / 1461)
            const e = c - Math.floor(1461 * d / 4)
            const m = Math.floor((5 * e + 2) / 153)
            return { day: e - Math.floor((153 * m + 2) / 5) + 1,
                     month: m + 3 - 12 * Math.floor(m / 10),
                     year: 100 * b + d - 4800 + Math.floor(m / 10) }
        }

        function julianOf(year, month, day) {
            const a = Math.floor((14 - month) / 12)
            const y = year + 4800 - a
            const m = month + 12 * a - 3
            return day + Math.floor((153 * m + 2) / 5) + 365 * y
                     + Math.floor(y / 4) - Math.floor(y / 100) + Math.floor(y / 400) - 32045
        }

        // Julian day → "yyyy-MM-dd", for the zoom hint.
        function dayText(day) {
            const date = dateOf(day)
            return date.year + "-" + (date.month < 10 ? "0" : "") + date.month
                   + "-" + (date.day < 10 ? "0" : "") + date.day
        }

        // Labels along the strip. The spacing is picked from this ladder, finest
        // first, so the axis refines one small step at a time as the view zooms
        // in: every 3rd month, then every month, then every 3rd day, then every
        // day — instead of jumping from a month straight to 30 day labels.
        // Days are the finest step there is: the grid groups by day, so hours
        // would put several marks on the same group.
        readonly property var labelLadder: [
            { unit: "day", step: 1, days: 1 },
            { unit: "day", step: 2, days: 2 },
            { unit: "day", step: 3, days: 3 },
            { unit: "day", step: 5, days: 5 },
            { unit: "day", step: 7, days: 7 },
            { unit: "day", step: 10, days: 10 },
            { unit: "day", step: 14, days: 14 },
            { unit: "day", step: 21, days: 21 },
            { unit: "month", step: 1, days: 30 },
            { unit: "month", step: 2, days: 61 },
            { unit: "month", step: 3, days: 91 },
            { unit: "month", step: 4, days: 122 },
            { unit: "month", step: 6, days: 183 },
            { unit: "year", step: 1, days: 365 },
            { unit: "year", step: 2, days: 730 },
            { unit: "year", step: 3, days: 1095 },
            { unit: "year", step: 5, days: 1827 },
            { unit: "year", step: 10, days: 3653 },
            { unit: "year", step: 20, days: 7305 },
            { unit: "year", step: 50, days: 18263 },
            { unit: "year", step: 100, days: 36525 }
        ]
        // Labels closer than this would touch; the ladder keeps them above it so
        // the density grows evenly instead of in one jump.
        readonly property real minLabelGap: 22

        property var marks: []
        property string marksKey: ""
        // What the axis settled on, for the tests: "day/3", "month/2", "year/1", …
        property string labelLevel: ""
        property real labelSpacing: 0

        function refreshMarks() {
            if (!root.grouped || ticks.length === 0) {
                if (marksKey.length > 0) {
                    marksKey = ""
                    marks = []
                }
                return
            }
            // Read the range from the strip itself: the fromDay/toDay bindings
            // are cached against viewFrom/viewSpan only, so they still hold the
            // empty range from before the folder was laid out.
            const endA = stampAtU(viewFrom)
            const endB = stampAtU(viewFrom + viewSpan)
            const stampFrom = Math.min(endA, endB)
            const stampTo = Math.max(endA, endB)
            const days = Math.max(1 / 24, stampTo - stampFrom)
            const from = Math.floor(stampFrom)
            const to = Math.ceil(stampTo)
            // Pixels one calendar day gets, for the month and year labels, and
            // pixels one *picture* day gets, for the day labels: only days with
            // pictures are named, so their own spacing is what decides how fine
            // the axis may be.
            const spanPixels = Math.abs(uForDay(stampTo) - uForDay(stampFrom)) * pxPerU
            const pxPerDay = spanPixels / days
            const pxPerPictureDay = pictureDaySpacing

            // Date mode names every k-th picture day; otherwise months and
            // years take the calendar spacing of the file-count layout.
            let level = dateMode ? labelLadder[7] : labelLadder[labelLadder.length - 1]
            let spacing = 0
            for (let i = 0; i < labelLadder.length; ++i) {
                const candidate = labelLadder[i]
                if ((candidate.unit === "day") !== dateMode)
                    continue
                const px = candidate.unit === "day" ? pxPerPictureDay : pxPerDay
                if (candidate.days * px >= minLabelGap) {
                    level = candidate
                    spacing = candidate.days * px
                    break
                }
            }
            if (!(spacing > 0))
                spacing = level.days * (dateMode ? pxPerPictureDay : pxPerDay)
            const gap = minLabelGap
            labelLevel = level.unit + "/" + level.step
            labelSpacing = spacing

            // The strip can run newest-first; `top` is whatever the column shows
            // at its top.
            const ascending = ticks[ticks.length - 1].day >= ticks[0].day
            const dataFirst = Math.min(ticks[0].day, ticks[ticks.length - 1].day)
            const dataLast = Math.max(ticks[0].day, ticks[ticks.length - 1].day)
            const top = Math.max(dataFirst,
                                 Math.min(dataLast, ascending ? from : to))
            const topDate = dateOf(top)
            // Labels just outside the window are still generated, so they do not
            // pop in at its edges while it slides; but a month or year is never
            // labelled outside the ones the folder has pictures in - a folder
            // ending in December used to label the next January as 2027.
            const pad = Math.max(level.days * 2, 2)
            const first = from - pad
            const last = to + pad

            const candidates = []
            const addLabel = function(day, priority, pinned, positionDay, caption, pinRow) {
                const date = dateOf(day)
                const text = caption !== undefined ? caption
                           : date.month === 1 && date.day === 1 ? String(date.year)
                           : date.day === 1 ? date.month + "月" : date.day + "日"
                // y is where the label sits with the strip slid to its start;
                // the delegate subtracts the offset, so dragging moves it.
                candidates.push({ day: day,
                                  y: pinned ? 8 + (pinRow || 0) * 20
                                            : 8 + uForDay(positionDay === undefined ? day : positionDay) * pxPerU,
                                  text: text, pinned: !!pinned, pinRow: pinRow || 0,
                                  priority: priority, tight: !!pinned,
                                  isYear: date.month === 1 && date.day === 1 })
            }
            const monthsIn = function(priority) {
                for (const key in monthsWithPictures) {
                    const position = monthsWithPictures[key]
                    const date = dateOf(position)
                    if (date.month === 1)
                        continue
                    if (level.unit === "month" && (date.month - 1) % level.step !== 0)
                        continue
                    const y = yForU(uForDay(position))
                    if (y >= -gap * 2 && y <= usable + gap * 2)
                        addLabel(julianOf(date.year, date.month, 1), priority, false, position)
                }
            }
            const yearsIn = function(priority) {
                for (const key in yearsWithPictures) {
                    const year = Number(key)
                    if (level.unit === "year" && year % level.step !== 0)
                        continue
                    const position = yearsWithPictures[key]
                    const y = yForU(uForDay(position))
                    if (y >= -gap * 2 && y <= usable + gap * 2)
                        addLabel(julianOf(year, 1, 1), priority, false, position)
                }
            }

            if (level.unit === "day") {
                // Only days that really hold pictures are named. The strip
                // already squeezes the stretches between them, so naming every
                // calendar day piled "日" marks onto stretches with nothing
                // behind them. The step counts picture days: every other (or
                // third, ...) date with pictures is named, counted from the
                // start of the strip so panning never shifts the labels.
                // A new month or year gets its own label halfway between the
                // last date before it and its first date, so it neither moves
                // the equally spaced dates nor takes the place of one.
                const size = level.step
                // The year and the month the view starts in are shown as a
                // header at the very top; the strip keeps room for them.
                const headerBottom = 8 + 44
                if (yearsWithPictures[topDate.year])
                    addLabel(julianOf(topDate.year, 1, 1), 5, true,
                             undefined, String(topDate.year), 0)
                if (monthsWithPictures[topDate.year * 12 + topDate.month])
                    addLabel(julianOf(topDate.year, topDate.month, 1), 4, true,
                             undefined, topDate.month + "月", 1)
                for (let i = 0; i < ticks.length; ++i) {
                    const day = ticks[i].day
                    if (day < first || day > last)
                        continue
                    const date = dateOf(day)
                    if (i % size === 0)
                        addLabel(day, 1, false, day, date.day + "日")
                    // A new month or year gets its own label halfway between the
                    // last date before it and its first date, so it neither
                    // moves the equally spaced dates nor takes the place of one.
                    const previous = i === 0 ? null : dateOf(ticks[i - 1].day)
                    if (previous && previous.year === date.year && previous.month === date.month)
                        continue
                    const mid = ((i === 0 ? 0 : ticks[i - 1].u) + ticks[i].u) / 2
                    // The header already names the month and year the view
                    // starts in, and an insertion there would overlap it.
                    if (i === 0 || 8 + mid * pxPerU - offset < headerBottom)
                        continue
                    const yearChanged = !previous || previous.year !== date.year
                    const tight = minLabelGap - 2
                    if (yearChanged)
                        candidates.push({ day: day,
                                          y: 8 + mid * pxPerU - tight / 2,
                                          text: String(date.year), pinned: false,
                                          priority: 4, isYear: true, tight: true })
                    candidates.push({ day: day,
                                      y: 8 + mid * pxPerU + (yearChanged ? tight / 2 : 0),
                                      text: date.month + "月", pinned: false,
                                      priority: yearChanged ? 3 : 2, isYear: false, tight: true })
                }
            } else if (level.unit === "month") {
                monthsIn(1)
                yearsIn(4)
            } else {
                yearsIn(1)
            }

            // What the view is inside is named on the top edge, like a header, so
            // the column is never left without context. A day-level axis needs no
            // such header: its labels are dates already. Like every other label,
            // it only names a month or year the folder has pictures in.
            if (level.unit === "year") {
                if (yearsWithPictures[topDate.year])
                    addLabel(julianOf(topDate.year, 1, 1), 5, true)
            } else if (level.unit === "month") {
                if (monthsWithPictures[topDate.year * 12 + topDate.month])
                    addLabel(julianOf(topDate.year, topDate.month, 1), 3, true)
            }

            candidates.sort(function(a, b) {
                return a.y === b.y ? b.priority - a.priority : a.y - b.y
            })
            // Month and year labels between two dates may sit a little closer
            // to their neighbours than labels usually do, so the dates around
            // them keep their places.
            const apart = function(a, b) {
                return b.y - a.y >= (a.tight || b.tight ? minLabelGap - 2 : gap) - 0.01
            }
            const kept = []
            for (let i = 0; i < candidates.length; ++i) {
                const candidate = candidates[i]
                if (kept.length === 0) {
                    kept.push(candidate)
                    continue
                }
                if (apart(kept[kept.length - 1], candidate)) {
                    kept.push(candidate)
                    continue
                }
                // Too close: the coarser label wins (year over month over day),
                // as long as it does not crowd the one before it.
                if (candidate.priority > kept[kept.length - 1].priority
                        && (kept.length < 2 || apart(kept[kept.length - 2], candidate))) {
                    kept.pop()
                    kept.push(candidate)
                }
            }

            const key = labelLevel + "|" + JSON.stringify(kept)
            if (key === marksKey)
                return
            marksKey = key
            marks = kept
        }

        onViewFromChanged: refreshMarks()
        onViewSpanChanged: refreshMarks()
        onUsableChanged: refreshMarks()
        onTicksChanged: refreshMarks()
        Component.onCompleted: refreshMarks()
        Connections {
            target: root
            function onGroupedChanged() { timeline.refreshMarks() }
            // A different sort order reverses the strip; the labels are rebuilt
            // from it, never kept from the previous direction.
            function onGroupsChanged() { timeline.refreshMarks() }
        }

        // Labels slide with the strip, so they are clipped to the column.
        Item {
            anchors.fill: parent
            clip: true

            Repeater {
                model: timeline.marks
                Item {
                    required property var modelData
                    // Whole pixels: a label resting between two pixels while the
                    // strip slides looks doubled. The label of the month or year
                    // the view is inside stays on the top edge instead.
                    readonly property real stripY: Math.round(modelData.y - timeline.offset) - 8
                    y: modelData.pinned ? (modelData.pinRow || 0) * 20 : stripY
                    visible: y > -16 && y < timeline.height
                    width: timeline.width
                    height: 16

                    // The bars share the label column, so a label fades out
                    // while a bar (current position or hover) covers its date.
                    readonly property real barDistance: {
                        const at = y + 8
                        let distance = Math.abs(at - positionIndicator.y
                                                - positionIndicator.height / 2)
                        if (hoverMarker.visible)
                            distance = Math.min(distance, Math.abs(at - timelineArea.mouseY))
                        return distance
                    }
                    opacity: Math.max(0, Math.min(1, (barDistance - 3) / 9))

                    Text {
                        objectName: "timelineLabel"
                        anchors.centerIn: parent
                        text: modelData.text
                        color: modelData.isYear ? Theme.text : Theme.secondaryText
                        font.pixelSize: modelData.isYear ? 11 : 10
                        font.bold: modelData.isYear
                    }
                }
            }
        }

        // Current viewport position: a short horizontal bar, like the Photos
        // timeline, sitting on the mark of the date at the top of the grid.
        Rectangle {
            id: positionIndicator
            objectName: "timelinePositionIndicator"
            anchors.horizontalCenter: parent.horizontalCenter
            width: 16
            height: 3
            radius: 1.5
            color: Theme.accent
            y: (layout.revision, timeline.yForDay(root.topGroupDay())) - height / 2
        }

        // Hover marker: a white bar for the date under the pointer, showing where
        // a click would land. Not while the strip is being dragged or gliding.
        Rectangle {
            id: hoverMarker
            objectName: "timelineHoverMarker"
            visible: timelineArea.containsMouse && !timelineArea.pressed
                     && !timelineArea.coasting
            anchors.horizontalCenter: parent.horizontalCenter
            width: 16
            height: 3
            radius: 1.5
            color: Theme.dark ? "#ffffff" : "#1a1a1a"
            y: Math.max(0, Math.min(timeline.height - height,
                                    timelineArea.mouseY - height / 2))
        }

        MouseArea {
            id: timelineArea
            objectName: "timelineDragArea"
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: timelineArea.dragged || timelineArea.coasting
                         ? Qt.ClosedHandCursor
                         : (timeline.zoomed ? Qt.OpenHandCursor : Qt.PointingHandCursor)
            preventStealing: true

            // Zoomed strip drag: a press is decided on release. A drag slides
            // the strip, and a quick one leaves it gliding like the filmstrip; a
            // plain click jumps to the date.
            property bool panning: false
            property bool dragged: false
            property real dragStartY: 0
            property real lastPanY: 0

            // Flick state: pointer speed in px/s, read from the last moves.
            property bool coasting: false
            property real flickVelocity: 0
            property var flickRates: []
            property real sampleY: 0
            property real sampleMs: 0
            property int samples: 0

            function trackFlick(y) {
                const now = Date.now()
                // A clamped interval keeps a stalled frame from reading as "the
                // pointer was barely moving" and a burst of coalesced moves from
                // reading as a wild flick.
                const dt = Math.max(8, Math.min(40, now - sampleMs))
                const dy = y - sampleY
                sampleY = y
                sampleMs = now
                ++samples
                // The median of the last three moves, so one odd sample cannot
                // start a glide on its own.
                const rates = flickRates.slice()
                rates.push(dy / dt * 1000)
                while (rates.length > 3)
                    rates.shift()
                flickRates = rates
                const sorted = rates.slice().sort(function(a, b) { return a - b })
                flickVelocity = sorted[Math.floor(sorted.length / 2)]
            }

            function stopCoast() {
                coastAnimation.stop()
                coasting = false
            }

            function startCoast() {
                // Let go after holding still, or after barely moving: it stays
                // where it is.
                if (samples < 3 || Date.now() - sampleMs > 80
                        || Math.abs(flickVelocity) < 300)
                    return
                // The filmstrip's own Flickable limits.
                coastVelocity = Math.max(-2500, Math.min(2500, flickVelocity))
                coasting = true
                coastAnimation.start()
            }

            property real coastVelocity: 0
            property real pendingJumpY: -1

            Timer {
                id: jumpTimer
                interval: 0
                onTriggered: {
                    if (timelineArea.pendingJumpY < 0)
                        return
                    const y = timelineArea.pendingJumpY
                    timelineArea.pendingJumpY = -1
                    timelineArea.jump(y)
                }
            }

            FrameAnimation {
                id: coastAnimation
                onTriggered: {
                    const dt = Math.min(0.05, frameTime)
                    const decel = 1500
                    const v = timelineArea.coastVelocity
                    const slower = Math.abs(v) - decel * dt
                    if (slower <= 0 || !timeline.panBy(v * dt)) {
                        timelineArea.stopCoast()
                        return
                    }
                    timelineArea.coastVelocity = (v > 0 ? 1 : -1) * slower
                }
            }

            function jump(mouseY) {
                if (!timeline.dated || layout.rowCount === 0 || root.groups.length === 0)
                    return
                const day = timeline.dayAtY(mouseY)
                const group = timeline.groupAtDay(day)
                // Dragging across the same group again would only lay the same
                // rows out over and over.
                if (group === root.lastJumpGroup && root.lastJumpDay === day)
                    return
                root.lastJumpGroup = group
                root.lastJumpDay = day
                const item = Math.max(0, root.groups[group].start)
                // Laying the far rows out must not drag the old view along.
                root.jumping = true
                layout.ensureItem(item)
                // Start the view at the group's header row, so the date the
                // pointer landed on is the first thing on screen. The layout
                // refreshes the groups while it realises the rows.
                const info = root.groups[group]
                const headerRow = info && info.displayRow !== undefined ? info.displayRow : -1
                const dr = headerRow >= 0 ? headerRow : layout.rowOfItem(item)
                // Move the position marker right away; the list needs a moment
                // before it can tell which row ended up at the top.
                root.topDisplayRowCache = Math.max(0, dr)
                if (dr <= 0) {
                    list.positionViewAtBeginning()
                } else {
                    // The list places rows it has not created yet with
                    // estimated heights, so a content y taken from the layout
                    // lands on some other row (and its estimated content height
                    // clamps it). Let the list put the row at the top itself;
                    // everything else follows the list's own coordinates.
                    list.positionViewAtIndex(dr, ListView.Beginning)
                    const delegate = list.itemAtIndex(dr)
                    if (delegate && root.topInset > 0)
                        list.contentY = Math.max(list.originY, delegate.y - root.topInset)
                }
                root.jumping = false
                root.updateSticky()
                root.scheduleRealize()
            }

            onPressed: function(mouse) {
                stopCoast()
                dragged = false
                pendingJumpY = -1
                if (timeline.zoomed) {
                    panning = true
                    dragStartY = mouse.y
                    lastPanY = mouse.y
                    flickVelocity = 0
                    flickRates = []
                    samples = 0
                    sampleY = mouse.y
                    sampleMs = Date.now()
                    return
                }
                jump(mouse.y)
            }
            onPositionChanged: function(mouse) {
                if (!pressed)
                    return
                if (!panning) {
                    // One jump lays rows out and can take a tenth of a second on
                    // a big folder; moves that arrive meanwhile are merged into
                    // the next jump instead of queueing up behind each other.
                    pendingJumpY = mouse.y
                    if (!jumpTimer.running)
                        jumpTimer.start()
                    return
                }
                trackFlick(mouse.y)
                if (!dragged && Math.abs(mouse.y - dragStartY) < 3)
                    return
                dragged = true
                timeline.panBy(mouse.y - lastPanY)
                lastPanY = mouse.y
            }
            onReleased: function(mouse) {
                if (!panning)
                    return
                const wasDrag = dragged
                panning = false
                dragged = false
                if (!wasDrag) {
                    jump(mouse.y)
                    return
                }
                startCoast()
            }
            onCanceled: {
                panning = false
                dragged = false
            }
            onDoubleClicked: {
                stopCoast()
                timeline.resetZoom()
            }
        }

        // Wheel over the timeline zooms it around the pointer, so a range full of
        // pictures can be spread over the whole strip; a double click restores
        // the whole folder.
        WheelHandler {
            objectName: "timelineZoom"
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: function(event) {
                if (!timeline.dated || event.angleDelta.y === 0)
                    return
                timelineArea.stopCoast()
                timeline.zoomAt(timelineArea.mouseY, event.angleDelta.y > 0 ? 0.6 : 1.67)
                event.accepted = true
            }
        }

        // Where the zoom currently is, and how to get back.
        Text {
            objectName: "timelineZoomHint"
            visible: timeline.zoomed
            anchors.right: parent.left
            anchors.rightMargin: 6
            anchors.bottom: parent.bottom
            text: {
                if (!timeline.zoomed)
                    return ""
                const a = timeline.stampAtU(timeline.viewFrom)
                const b = timeline.stampAtU(timeline.viewFrom + timeline.viewSpan)
                const from = Math.min(a, b)
                const to = Math.max(a, b)
                const range = timeline.dayText(Math.floor(from)) + " ~ "
                              + timeline.dayText(Math.ceil(to))
                return range + "（双击复位）"
            }
            color: Theme.secondaryText
            font.pixelSize: 10
        }

        // Date bubble while hovering / dragging; not while the strip glides on
        // its own, when the date under the pointer changes every frame.
        Rectangle {
            visible: (timelineArea.containsMouse || timelineArea.pressed)
                     && !timelineArea.coasting
            readonly property var hoverGroup: {
                if (!visible || !timeline.dated || root.groups.length === 0)
                    return null
                return root.groups[timeline.groupAtDay(timeline.dayAtY(timelineArea.mouseY))]
            }
            anchors.right: parent.left
            anchors.rightMargin: 6
            y: Math.max(0, Math.min(timeline.height - height - 38,
                                    timelineArea.mouseY - height / 2))
            width: bubbleText.implicitWidth + 20
            height: 30
            radius: 6
            color: Theme.elevated
            border.width: 1
            border.color: Theme.border
            Text {
                id: bubbleText
                anchors.centerIn: parent
                text: parent.hoverGroup ? parent.hoverGroup.label : ""
                color: Theme.text
                font.pixelSize: 12
            }
        }
    }

    property int topDisplayRowCache: 0
    // Group the timeline last jumped to, so dragging inside one group does not
    // re-lay the same rows out over and over.
    property int lastJumpGroup: -1
    property real lastJumpDay: 0
    property bool jumping: false
    // Date (Julian day) at the top of the viewport; the timeline marks the
    // position with it, so it never drifts as rows are laid out. Right after a
    // timeline click it is the clicked date itself, so the blue bar stays exactly
    // where the pointer was (the group shown may be a few days off it).
    function topGroupDay() {
        if (layout.rowCount === 0 || root.groups.length === 0)
            return 0
        const r = layout.row(Math.min(Math.max(0, topDisplayRowCache), layout.rowCount - 1))
        const index = Math.max(0, Math.min(root.groups.length - 1, r.group))
        if (lastJumpGroup >= 0 && lastJumpDay > 0 && (index === lastJumpGroup || list.atYEnd))
            return lastJumpDay
        const g = root.groups[index]
        return g ? g.day : 0
    }

    // Tracks drag-to-select at grid level. Sitting above every tile, its
    // PointHandler only takes a passive grab, so the press still reaches the
    // tile, yet it keeps receiving the moves and the release even after the
    // pressed tile scrolls away and is recycled by the list.
    Item {
        anchors.fill: parent
        z: 1000
        PointHandler {
            id: sweepHandler
            objectName: "sweepPointHandler"
            acceptedButtons: Qt.LeftButton
            enabled: root.selectable
            onActiveChanged: {
                if (active) {
                    const p = point.scenePressPosition
                    root.beginDragSelect(root.selectionMode ? root.sweepRowAtPress(p) : -1, p)
                } else {
                    root.endDragSelect()
                }
            }
            onPointChanged: {
                if (active)
                    root.handleSweepPointer(point.scenePosition)
            }
        }
    }

    Rectangle {
        id: sticky
        property string text: ""
        visible: root.showStickyBadge && text.length > 0 && root.count > 0
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.leftMargin: 4
        anchors.topMargin: 2 + root.topInset
        width: label.implicitWidth + 20
        height: 28
        radius: 14
        color: Theme.dark ? "#e61b1b1b" : "#f2f3f3f3"
        border.width: 1
        border.color: Theme.border

        Text {
            id: label
            anchors.centerIn: parent
            text: sticky.text
            color: Theme.text
            font.pixelSize: 12
            font.bold: true
        }
    }

    // Only in grouped mode: shows the current date once its header has scrolled away.
    function updateSticky() {
        if (!grouped || layout.rowCount === 0) {
            sticky.text = ""
            currentGroupLabel = ""
            return
        }
        const top = topDisplayRow()
        topDisplayRowCache = top
        const r = layout.row(Math.min(top, layout.rowCount - 1))
        // Scrolled away from the date the timeline jumped to: the marker follows
        // the groups again. At the very end the last dates cannot reach the top
        // of the view, so the jumped-to date is still on screen there.
        if (!jumping && lastJumpGroup >= 0 && r.group !== lastJumpGroup && !list.atYEnd)
            lastJumpGroup = -1
        const g = groups[r.group]
        currentGroupLabel = g ? g.label : ""
        const delegate = list.itemAtIndex(top)
        if (r.header && delegate && list.contentY + root.topInset <= delegate.y + 4) {
            sticky.text = ""
            return
        }
        sticky.text = g ? g.label : ""
    }

    Keys.onPressed: function(event) {
        if (!root.model || root.count === 0) {
            event.accepted = false
            return
        }
        switch (event.key) {
        case Qt.Key_Space:
            root.model.toggleRow(Math.max(0, root.currentRow))
            event.accepted = true
            break
        case Qt.Key_Left:
            root.moveBy(-1)
            event.accepted = true
            break
        case Qt.Key_Right:
            root.moveBy(1)
            event.accepted = true
            break
        case Qt.Key_Up:
            root.moveVertically(false)
            event.accepted = true
            break
        case Qt.Key_Down:
            root.moveVertically(true)
            event.accepted = true
            break
        case Qt.Key_Home:
            root.setCurrentRow(0, true)
            event.accepted = true
            break
        case Qt.Key_End:
            root.setCurrentRow(root.count - 1, true)
            event.accepted = true
            break
        case Qt.Key_Return:
        case Qt.Key_Enter:
            root.itemActivated(root.currentRow >= 0 ? root.currentRow : 0)
            event.accepted = true
            break
        default:
            event.accepted = false
        }
    }
}
