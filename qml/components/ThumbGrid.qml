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
    readonly property bool grouped: model !== null && model.groupByDate === true
                                    && typeof model.groupLayout === "function"
    readonly property int rightReserve: grouped ? 46 : 14
    readonly property int availableWidth: Math.max(60, width - rightReserve)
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
    readonly property real groupedHeight: layout.contentHeight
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

    function finishReflow() {
        reflowAnimation.stop()
        reflowProgress = 1
        if (reflowGhosts.length > 0)
            reflowGhosts = []
    }

    // Content-y offset between the layout and the list's delegates.
    function layoutOffset() {
        const top = list.indexAt(10, list.contentY + 1)
        const index = top >= 0 ? top : 0
        const delegate = list.itemAtIndex(index)
        return delegate ? delegate.y - layout.rowY(index) : 0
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
            if (d.header)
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

        if (!model || width <= 0)
            layout.clear()
        else
            layout.compute(model, grouped, availableWidth, rowHeight, spacing, headerHeight,
                           hideFirstHeader)
        laidOutWidth = availableWidth
        groups = grouped ? layout.groups() : []

        if (keepItem >= 0 && keepItem < count) {
            let dr = layout.rowOfItem(keepItem)
            if (keepHeader && grouped && dr > 0 && layout.row(dr - 1).header)
                dr = dr - 1
            list.positionViewAtIndex(dr, ListView.Beginning)
            const delegate = list.itemAtIndex(dr)
            if (delegate) {
                list.contentY = Math.max(list.originY,
                                         delegate.y + Math.min(keepOffset, delegate.height - 1) - topInset)
            }
        }
        updateSticky()

        if (animate && layout.rowCount > 0)
            startReflow(before, oldWidth)
    }

    function scheduleRelayout() {
        Qt.callLater(root.relayout)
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
            root.scheduleRelayout()
        }
        function onCountChanged() { root.scheduleRelayout() }
        function onAspectsChanged() { root.scheduleRelayout() }
        function onSelectionChanged() {
            root.selectionRevision++
            if (root.selectable && root.model && root.model.selectedCount > 0)
                root.selectionLatched = true
        }
    }

    function displayRowOfItem(row) {
        return Math.max(0, layout.rowOfItem(row))
    }

    function displayRowAtY(y) {
        return Math.max(0, layout.rowAtY(y))
    }

    function topDisplayRow() {
        const index = list.indexAt(10, list.contentY + root.topInset + 2)
        return index < 0 ? 0 : index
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
        if (layout.rowCount > 0)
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
        model: layout.rowCount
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

        onContentYChanged: root.updateSticky()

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
                model: rowItem.rowData.header ? 0 : rowItem.rowData.count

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
                    // The reflow ghosts stand in for the cells until they land.
                    opacity: root.reflowing ? 0 : 1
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
                        return url.length > 0 || thumbSize === 320 ? url
                                                                   : root.model.thumbUrlAt(row, 320)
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
                        return url.length > 0 || size === 320 ? url : root.model.thumbUrlAt(row, 320)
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
    // Timeline (grouped mode): year / month marks, drag to jump to a date
    // ------------------------------------------------------------------
    Item {
        id: timeline
        objectName: "dateTimeline"
        visible: root.grouped && root.groups.length > 0
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.topMargin: root.topInset
        anchors.bottom: parent.bottom
        width: root.rightReserve - 4

        readonly property real usable: Math.max(1, height - 16)
        readonly property real total: Math.max(1, root.groupedHeight)

        function yForContent(contentY) {
            return 8 + Math.min(1, contentY / total) * usable
        }

        // Marks computed from groups; years get labels, months get ticks.
        readonly property var marks: {
            const result = []
            let lastYear = -1
            let lastMonth = -1
            let lastLabelY = -100
            for (let i = 0; i < root.groups.length; ++i) {
                const g = root.groups[i]
                if (g.year === lastYear && g.month === lastMonth)
                    continue
                const y = yForContent(g.y)
                const isYear = g.year !== lastYear
                const showLabel = y - lastLabelY >= (isYear ? 18 : 16)
                result.push({
                    y: y,
                    text: g.year === 0 ? "未知" : (isYear ? String(g.year) : g.month + "月"),
                    isYear: isYear,
                    showLabel: showLabel
                })
                if (showLabel)
                    lastLabelY = y
                if (isYear && showLabel && g.month > 0) {
                    result.push({ y: y + 16, text: g.month + "月", isYear: false, showLabel: true })
                    lastLabelY = y + 16
                }
                lastYear = g.year
                lastMonth = g.month
            }
            return result.filter(function(mark) { return mark.showLabel })
        }

        Repeater {
            model: timeline.marks
            Item {
                id: markItem
                required property var modelData
                y: modelData.y - 8
                width: timeline.width
                height: 16

                // The bars share the label column, so a label fades out while a
                // bar (current position or hover) covers its date.
                readonly property real barDistance: {
                    let distance = Math.abs(modelData.y - positionIndicator.y
                                            - positionIndicator.height / 2)
                    if (timelineArea.containsMouse || timelineArea.pressed) {
                        distance = Math.min(distance,
                                            Math.abs(modelData.y - timelineArea.mouseY))
                    }
                    return distance
                }
                opacity: Math.max(0, Math.min(1, (barDistance - 3) / 9))
                Behavior on opacity { NumberAnimation { duration: 140 } }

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
            y: (layout.revision, timeline.yForContent(layout.rowY(root.topDisplayRowCache))) - height / 2
        }

        // Hover marker: a white bar for the date under the pointer. The timeline
        // itself gets no background highlight.
        Rectangle {
            objectName: "timelineHoverMarker"
            visible: timelineArea.containsMouse || timelineArea.pressed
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
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            preventStealing: true

            function contentYAt(mouseY) {
                const fraction = Math.max(0, Math.min(1, (mouseY - 8) / timeline.usable))
                return fraction * timeline.total
            }
            function jump(mouseY) {
                const dr = root.displayRowAtY(contentYAt(mouseY))
                if (dr <= 0)
                    list.positionViewAtBeginning()
                else
                    root.revealIndex(list, dr, ListView.Beginning)
            }

            onPressed: function(mouse) { jump(mouse.y) }
            onPositionChanged: function(mouse) {
                if (pressed)
                    jump(mouse.y)
            }
        }

        // Date bubble while hovering / dragging.
        Rectangle {
            visible: timelineArea.containsMouse || timelineArea.pressed
            readonly property var hoverGroup: {
                if (!visible || layout.rowCount === 0)
                    return null
                const dr = root.displayRowAtY(timelineArea.contentYAt(timelineArea.mouseY))
                return root.groups[layout.row(dr).group]
            }
            anchors.right: parent.left
            anchors.rightMargin: 6
            y: Math.max(0, Math.min(timeline.height - height, timelineArea.mouseY - height / 2))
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
