import QtQuick
import QtQuick.Controls
import QtMultimedia
import PicViewer

Item {
    id: root

    property var model: null
    property int currentIndex: -1
    property bool slideshowActive: false
    property bool chromeVisible: true
    property string errorText: ""
    // The current item only decodes through the system codecs (HEIC and friends),
    // which changes the message shown when it cannot be displayed.
    property bool usesSystemDecoder: false
    property Item blurTarget: null

    readonly property var entry: (model && currentIndex >= 0 && currentIndex < model.count)
                                 ? model.entryAt(currentIndex) : ({})
    readonly property bool isVideo: entry.isVideo === true
    readonly property bool isAnimated: entry.animated === true && !isVideo
    readonly property string mediaPath: entry.path === undefined ? "" : entry.path
    readonly property string fileName: entry.fileName === undefined ? "" : entry.fileName
    readonly property int totalCount: model ? model.count : 0

    property real zoom: 1
    property real panX: 0
    property real panY: 0
    property int rotation: 0
    property bool mirrored: false
    property bool muted: false

    // Double-buffered display. Each media kind has its own layer ("imageA",
    // "imageB", "animated", "videoA", "videoB"); the next item loads into a
    // hidden layer and only replaces displayLayer once it has rendered, so the
    // previous picture or video frame stays on screen with no blank frame.
    property string displayLayer: ""
    property string pendingLayer: ""
    property int videoSlot: 0
    readonly property MediaPlayer player: videoSlot === 1 ? playerB : playerA
    readonly property Image currentImage: displayLayer === "imageB" ? imageB : imageA
    readonly property bool displayIsVideo: displayLayer === "videoA" || displayLayer === "videoB"

    signal closed()
    signal requestDelete(int row)
    signal requestAddToCollection(int row)
    signal infoRequested(string path)

    focus: true
    clip: true

    // Zoom 1 = fit to window. actualZoom() is the zoom where 1 image pixel = 1 screen pixel.
    function actualZoom() {
        const animated = displayLayer === "animated"
        const displayed = animated ? animatedItem.paintedWidth : currentImage.paintedWidth
        const natural = animated ? animatedItem.sourceSize.width : currentImage.sourceSize.width
        if (displayed > 0 && natural > 0)
            return natural / displayed
        return 1
    }

    function clampZoom(value) {
        const actual = actualZoom()
        return Math.max(Math.min(1, actual), Math.min(Math.max(8, actual * 2), value))
    }

    function clampPan() {
        const maxX = Math.max(0, canvas.width * (zoom - 1) / 2 + 2)
        const maxY = Math.max(0, canvas.height * (zoom - 1) / 2 + 2)
        panX = Math.max(-maxX, Math.min(maxX, panX))
        panY = Math.max(-maxY, Math.min(maxY, panY))
    }

    function zoomAt(newZoom, cx, cy) {
        if (root.isVideo)
            return
        const clamped = clampZoom(newZoom)
        if (Math.abs(clamped - zoom) < 0.0001)
            return
        const ratio = clamped / zoom
        const dx = cx - canvas.width / 2
        const dy = cy - canvas.height / 2
        panX = dx - (dx - panX) * ratio
        panY = dy - (dy - panY) * ratio
        zoom = clamped
        clampPan()
        if (zoom <= 1.001) {
            panX = 0
            panY = 0
        }
    }

    function fitToWindow() {
        zoom = 1
        panX = 0
        panY = 0
    }

    readonly property int zoomPercent: Math.round(zoom / Math.max(0.0001, actualZoom()) * 100)

    function resetView() {
        zoom = 1
        panX = 0
        panY = 0
        rotation = 0
        mirrored = false
    }

    function layerItem(layer) {
        switch (layer) {
        case "imageA": return imageA
        case "imageB": return imageB
        case "animated": return animatedItem
        case "videoA": return playerA
        case "videoB": return playerB
        }
        return null
    }

    function releasePlayer(p) {
        if (p.source.toString().length === 0)
            return
        p.stop()
        p.source = ""
    }

    function pauseVideos() {
        if (playerA.playbackState === MediaPlayer.PlayingState)
            playerA.pause()
        if (playerB.playbackState === MediaPlayer.PlayingState)
            playerB.pause()
    }

    // Swaps the fully rendered pending layer in and frees the others.
    function showLayer(layer) {
        displayLayer = layer
        pendingLayer = ""
        if (layer !== "videoA")
            releasePlayer(playerA)
        if (layer !== "videoB")
            releasePlayer(playerB)
        if (layer !== "animated")
            animatedItem.source = ""
    }

    function layerStatusChanged(layer) {
        if (pendingLayer !== layer)
            return
        const item = layerItem(layer)
        if (item.status === Image.Ready) {
            showLayer(layer)
        } else if (item.status === Image.Error) {
            showLayer(layer)
            errorText = usesSystemDecoder
                        ? "无法显示此图片（HEIC/HEIF 需要系统的 HEIF 图像扩展与 HEVC 视频扩展）"
                        : "无法显示此图片"
        }
    }

    function videoFrameArrived(slot) {
        const layer = slot === 1 ? "videoB" : "videoA"
        const p = slot === 1 ? playerB : playerA
        if (pendingLayer !== layer || p.source.toString().length === 0)
            return
        if (p.mediaStatus === MediaPlayer.LoadedMedia || p.mediaStatus === MediaPlayer.BufferingMedia
                || p.mediaStatus === MediaPlayer.BufferedMedia || p.position > 0)
            showLayer(layer)
    }

    // Starts loading the current item into a hidden layer without disturbing
    // what is on screen. The entry is read from the model directly: property
    // bindings derived from currentIndex are not yet re-evaluated inside its
    // change handler.
    function refreshContent() {
        errorText = ""
        const item = (model && currentIndex >= 0 && currentIndex < model.count)
                     ? model.entryAt(currentIndex) : ({})
        // HEIC/HEIF, AVIF and RAW come through the system image provider; every
        // other format loads from the file itself.
        const url = item.viewUrl !== undefined && item.viewUrl.length > 0
                    ? item.viewUrl
                    : (item.fileUrl ? item.fileUrl.toString() : "")
        usesSystemDecoder = item.usesSystemDecoder === true
        pendingLayer = ""
        if (!visible || url.length === 0)
            return
        const video = item.isVideo === true
        const animated = item.animated === true && !video

        if (video) {
            const slot = displayLayer === "videoA" ? 1 : 0
            const p = slot === 1 ? playerB : playerA
            pauseVideos()
            videoSlot = slot
            pendingLayer = slot === 1 ? "videoB" : "videoA"
            if (p.source.toString() === url) {
                p.position = 0
                p.play()
            } else {
                p.source = url
            }
            return
        }

        // Hold the last video frame silently while the next item decodes.
        pauseVideos()
        if (animated) {
            pendingLayer = "animated"
            if (animatedItem.source.toString() === url && animatedItem.status === Image.Ready)
                showLayer("animated")
            else
                animatedItem.source = url
            return
        }

        for (const name of ["imageA", "imageB"]) {
            const img = layerItem(name)
            if (img.source.toString() === url && img.status === Image.Ready) {
                showLayer(name)
                return
            }
        }
        const target = displayLayer === "imageA" ? "imageB" : "imageA"
        pendingLayer = target
        layerItem(target).source = url
        layerStatusChanged(target)
    }

    // Toggles between "fit to window" and "actual size" (100%).
    function toggleZoomTo100() {
        if (isVideo)
            return
        const actual = actualZoom()
        if (Math.abs(zoom - 1) < 0.01 && Math.abs(actual - 1) >= 0.01)
            zoomAt(actual, canvas.width / 2, canvas.height / 2)
        else
            fitToWindow()
    }

    function playNextAfterVideo() {
        const action = AppSettings.videoEndAction
        if (action === "loop") {
            player.position = 0
            player.play()
        } else if (action === "next") {
            if (currentIndex < totalCount - 1)
                currentIndex++
        } else if (action === "nextVideo") {
            let next = -1
            if (typeof model.nextVideoRow === "function") {
                next = model.nextVideoRow(currentIndex)
            } else {
                for (let i = currentIndex + 1; i < totalCount; ++i) {
                    if (model.entryAt(i).isVideo === true) {
                        next = i
                        break
                    }
                }
            }
            if (next >= 0)
                currentIndex = next
        }
    }

    function goPrev() {
        if (currentIndex > 0)
            currentIndex--
    }

    function goNext() {
        if (totalCount === 0)
            return
        if (currentIndex < totalCount - 1) {
            currentIndex++
            return
        }
        if (slideshowActive)
            currentIndex = 0
    }

    function togglePlay() {
        if (!isVideo)
            return
        if (player.playbackState === MediaPlayer.PlayingState)
            player.pause()
        else
            player.play()
        wakeChrome()
    }

    function seekTo(position) {
        if (!isVideo)
            return
        player.position = Math.max(0, Math.min(player.duration, position))
        player.play()
        wakeChrome()
    }

    function toggleSlideshow() {
        slideshowActive = !slideshowActive
        if (slideshowActive) {
            chromeVisible = false
        } else {
            chromeVisible = true
        }
    }

    function wakeChrome() {
        chromeVisible = true
        if (!visible || slideshowActive)
            return
        // Images count down as well, so the filmstrip auto-hides like it does
        // while a video plays.
        if (!isVideo || player.playbackState === MediaPlayer.PlayingState)
            chromeTimer.restart()
    }

    function advanceSlideshow() {
        if (isVideo && player.playbackState !== MediaPlayer.StoppedState)
            return
        goNext()
    }

    onCurrentIndexChanged: {
        resetView()
        // The slideshow keeps the chrome hidden while stepping through images.
        if (!slideshowActive)
            wakeChrome()
        refreshContent()
        if (slideshowActive)
            slideshowTimer.restart()
    }

    onTotalCountChanged: {
        if (totalCount === 0)
            currentIndex = -1
        else if (currentIndex >= totalCount)
            currentIndex = totalCount - 1
    }

    onVisibleChanged: {
        if (visible) {
            wakeChrome()
            refreshContent()
            if (isVideo)
                Qt.callLater(function() { if (root.visible && root.isVideo) player.play() })
        } else {
            chromeTimer.stop()
            pendingLayer = ""
            displayLayer = ""
            releasePlayer(playerA)
            releasePlayer(playerB)
            animatedItem.source = ""
        }
    }
    onSlideshowActiveChanged: {
        if (slideshowActive) {
            chromeVisible = false
        } else {
            chromeVisible = true
        }
    }

    Rectangle {
        anchors.fill: parent
        color: Theme.viewerBackground
    }

    Item {
        id: canvas
        objectName: "mediaCanvas"
        anchors.fill: parent
        clip: true

        // Only displayLayer is visible; the other layers load the next item
        // off-screen and are swapped in within a single frame once rendered.
        VideoOutput {
            id: videoOutputA
            anchors.fill: parent
            fillMode: VideoOutput.PreserveAspectFit
            visible: root.displayLayer === "videoA"
        }

        VideoOutput {
            id: videoOutputB
            anchors.fill: parent
            fillMode: VideoOutput.PreserveAspectFit
            visible: root.displayLayer === "videoB"
        }

        Connections {
            target: videoOutputA.videoSink
            function onVideoFrameChanged() { root.videoFrameArrived(0) }
        }

        Connections {
            target: videoOutputB.videoSink
            function onVideoFrameChanged() { root.videoFrameArrived(1) }
        }

        component BufferImage: Image {
            id: bufferImage
            required property string bufferName
            anchors.centerIn: parent
            width: canvas.width
            height: canvas.height
            fillMode: Image.PreserveAspectFit
            asynchronous: true
            cache: false
            smooth: true
            mirror: root.mirrored
            visible: root.displayLayer === bufferName
            scale: root.zoom
            transform: [
                Translate { x: root.panX; y: root.panY },
                Rotation {
                    origin.x: bufferImage.width / 2
                    origin.y: bufferImage.height / 2
                    angle: root.rotation
                }
            ]
            onStatusChanged: root.layerStatusChanged(bufferName)
        }

        BufferImage {
            id: imageA
            objectName: "imageA"
            bufferName: "imageA"
        }

        BufferImage {
            id: imageB
            objectName: "imageB"
            bufferName: "imageB"
        }

        AnimatedImage {
            id: animatedItem
            anchors.centerIn: parent
            width: canvas.width
            height: canvas.height
            fillMode: Image.PreserveAspectFit
            playing: visible
            visible: root.displayLayer === "animated"
            mirror: root.mirrored
            scale: root.zoom
            transform: [
                Translate { x: root.panX; y: root.panY },
                Rotation {
                    origin.x: animatedItem.width / 2
                    origin.y: animatedItem.height / 2
                    angle: root.rotation
                }
            ]
            onStatusChanged: root.layerStatusChanged("animated")
        }

        Column {
            anchors.centerIn: parent
            spacing: 8
            visible: root.errorText.length > 0
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: "\uEB90"
                font.family: Theme.iconFont
                font.pixelSize: 34
                color: "#9a9a9a"
            }
            Text {
                text: root.errorText
                color: "#d0d0d0"
                font.pixelSize: 13
            }
        }

        MouseArea {
            id: canvasArea
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton
            hoverEnabled: true
            cursorShape: root.zoom > 1.01 ? Qt.OpenHandCursor : Qt.ArrowCursor

            property real startX: 0
            property real startY: 0
            property real startPanX: 0
            property real startPanY: 0
            property bool dragging: false

            onPressed: function(mouse) {
                startX = mouse.x
                startY = mouse.y
                startPanX = root.panX
                startPanY = root.panY
                dragging = false
            }
            onPositionChanged: function(mouse) {
                if (!pressed)
                    return
                const dx = mouse.x - startX
                const dy = mouse.y - startY
                if (Math.abs(dx) + Math.abs(dy) > 4)
                    dragging = true
                if (dragging && root.zoom > 1.001 && !root.isVideo) {
                    root.panX = startPanX + dx
                    root.panY = startPanY + dy
                    root.clampPan()
                    cursorShape = Qt.ClosedHandCursor
                }
                root.wakeChrome()
            }
            onReleased: cursorShape = root.zoom > 1.01 ? Qt.OpenHandCursor : Qt.ArrowCursor
            onClicked: function(mouse) {
                if (!dragging)
                    root.chromeVisible = !root.chromeVisible
            }
            onDoubleClicked: {
                if (!root.isVideo)
                    root.toggleZoomTo100()
            }
            onWheel: function(wheel) {
                if (root.isVideo)
                    return
                root.zoomAt(root.zoom * (wheel.angleDelta.y > 0 ? 1.15 : 1 / 1.15), wheel.x,
                             wheel.y)
                root.wakeChrome()
            }
        }
    }

    // Previous / next buttons on the left and right edges (Windows Photos style).
    HoverHandler { id: viewerHover }

    component NavButton: Rectangle {
        id: navButton
        property string glyph: ""
        property string tip: ""
        property bool showing: true
        readonly property bool hovered: navArea.containsMouse
        signal activated()

        z: 2
        width: 40
        height: 64
        radius: 6
        color: navArea.pressed ? "#d9000000" : (navArea.containsMouse ? "#b3000000" : "#73000000")
        border.width: 1
        border.color: "#33ffffff"
        // Hidden as soon as it cannot be used (first/last item), even while the
        // pointer still rests on it.
        opacity: showing ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 150 } }

        Text {
            anchors.centerIn: parent
            text: navButton.glyph
            font.family: Theme.iconFont
            font.pixelSize: 16
            color: "#ffffff"
        }
        MouseArea {
            id: navArea
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: navButton.activated()
        }
        AppToolTip {
            objectName: "navButtonTip"
            visible: navArea.containsMouse
            text: navButton.tip
        }
    }

    readonly property bool navShowing: chromeVisible && !slideshowActive && viewerHover.hovered

    NavButton {
        objectName: "prevButton"
        anchors.left: parent.left
        anchors.leftMargin: 12
        anchors.verticalCenter: canvas.verticalCenter
        glyph: "\uE76B"
        tip: "上一个 (←)"
        enabled: root.currentIndex > 0
        showing: enabled && root.navShowing
        onActivated: { root.goPrev(); root.wakeChrome() }
    }

    NavButton {
        objectName: "nextButton"
        anchors.right: parent.right
        anchors.rightMargin: 12
        anchors.verticalCenter: canvas.verticalCenter
        glyph: "\uE76C"
        tip: "下一个 (→)"
        enabled: root.currentIndex < root.totalCount - 1
        showing: enabled && root.navShowing
        onActivated: { root.goNext(); root.wakeChrome() }
    }

    component BufferPlayer: MediaPlayer {
        id: bufferPlayer
        required property int slot
        readonly property bool active: root.videoSlot === slot
        // Above 100% the samples are amplified by AudioBoostOutput, so the
        // player's own sink is silenced (but kept running, it paces decoding).
        property bool boostAvailable: true
        readonly property bool boostActive: active && !root.muted
                                            && AppSettings.videoVolume > 100
                                            && boostAvailable
        autoPlay: true
        audioOutput: AudioOutput {
            volume: (root.muted || bufferPlayer.boostActive) ? 0
                                                             : AppSettings.videoVolume / 100
            muted: !bufferPlayer.active
        }

        loops: AppSettings.videoEndAction === "loop" && !root.slideshowActive ? MediaPlayer.Infinite : 1
        onSourceChanged: {
            if (active && root.visible && root.isVideo && source.toString().length > 0)
                Qt.callLater(function() {
                    if (bufferPlayer.active && root.visible && root.isVideo)
                        bufferPlayer.play()
                })
        }
        onPositionChanged: {
            if (bufferPlayer.position > 0)
                root.videoFrameArrived(bufferPlayer.slot)
        }
        onPlaybackStateChanged: {
            if (!active)
                return
            if (playbackState === MediaPlayer.PlayingState)
                root.wakeChrome()
            else {
                chromeTimer.stop()
                root.chromeVisible = true
            }
        }
        onErrorOccurred: function(error, errorString) {
            if (!active || error === MediaPlayer.NoError)
                return
            if (root.pendingLayer === (slot === 1 ? "videoB" : "videoA"))
                root.showLayer(root.pendingLayer)
            root.errorText = errorString.length > 0 ? errorString : "无法播放此视频"
        }
        onMediaStatusChanged: {
            if (!active)
                return
            if (mediaStatus === MediaPlayer.LoadedMedia && root.visible && root.isVideo)
                play()
            if (mediaStatus === MediaPlayer.EndOfMedia) {
                if (root.slideshowActive)
                    root.advanceSlideshow()
                else if (root.visible && root.isVideo)
                    Qt.callLater(root.playNextAfterVideo)
            }
        }
    }

    BufferPlayer {
        id: playerA
        objectName: "mediaPlayerA"
        slot: 0
        videoOutput: videoOutputA
    }

    BufferPlayer {
        id: playerB
        objectName: "mediaPlayerB"
        slot: 1
        videoOutput: videoOutputB
    }

    // Amplifies the decoded audio of the active player when the volume goes
    // past 100%; `available` turns false if the extra sink cannot be opened, in
    // which case the player falls back to its own (capped) audio output.
    AudioBoostOutput {
        objectName: "audioBoost0"
        player: playerA
        gain: AppSettings.videoVolume / 100
        active: playerA.boostActive
        onAvailableChanged: playerA.boostAvailable = available
    }

    AudioBoostOutput {
        objectName: "audioBoost1"
        player: playerB
        gain: AppSettings.videoVolume / 100
        active: playerB.boostActive
        onAvailableChanged: playerB.boostAvailable = available
    }

    // ---------------------------------------------------------------------
    // Top command bar
    // ---------------------------------------------------------------------
    Rectangle {
        id: topBar
        anchors.top: parent.top
        width: parent.width
        height: 48
        color: "#b3000000"
        opacity: root.chromeVisible ? 1 : 0
        visible: opacity > 0

        Behavior on opacity { NumberAnimation { duration: 120 } }

        Row {
            anchors.left: parent.left
            anchors.leftMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            spacing: 8

            IconButton {
                glyph: "\uE72B"
                tooltip: "返回 (Esc)"
                glyphColor: "#ffffff"
                onClicked: root.closed()
            }

            Column {
                anchors.verticalCenter: parent.verticalCenter
                spacing: 0
                Text {
                    text: root.fileName
                    color: "#ffffff"
                    font.pixelSize: 13
                    elide: Text.ElideMiddle
                    width: Math.min(implicitWidth, 380)
                }
                Text {
                    text: (root.currentIndex + 1) + " / " + root.totalCount
                    color: "#a0a0a0"
                    font.pixelSize: 11
                    visible: root.totalCount > 0
                }
            }
        }

        Row {
            anchors.right: parent.right
            anchors.rightMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            spacing: 4

            IconButton {
                visible: !root.isVideo
                glyph: "\uE7AD"
                tooltip: "旋转 (Ctrl+R)"
                glyphColor: "#ffffff"
                onClicked: root.rotation = (root.rotation + 90) % 360
            }
            IconButton {
                visible: !root.isVideo
                glyph: "\uE8AB"
                tooltip: "水平翻转"
                glyphColor: "#ffffff"
                onClicked: root.mirrored = !root.mirrored
            }
            IconButton {
                visible: !root.isVideo
                glyph: "\uE71F"
                tooltip: "缩小 (-)"
                glyphColor: "#ffffff"
                enabled: root.zoom > root.clampZoom(0) + 0.001
                onClicked: root.zoomAt(root.zoom / 1.2, canvas.width / 2, canvas.height / 2)
            }
            Text {
                visible: !root.isVideo
                anchors.verticalCenter: parent.verticalCenter
                width: 44
                horizontalAlignment: Text.AlignHCenter
                text: root.zoomPercent + "%"
                color: "#ffffff"
                font.pixelSize: 12
            }
            IconButton {
                visible: !root.isVideo
                glyph: "\uE8A3"
                tooltip: "放大 (+)"
                glyphColor: "#ffffff"
                onClicked: root.zoomAt(root.zoom * 1.2, canvas.width / 2, canvas.height / 2)
            }
            IconButton {
                visible: !root.isVideo
                objectName: "fitButton"
                glyph: Math.abs(root.zoom - 1) < 0.01 ? "\uE9A6" : "\uE740"
                tooltip: Math.abs(root.zoom - 1) < 0.01 ? "实际大小 (1)" : "适应窗口 (0)"
                glyphColor: "#ffffff"
                onClicked: root.toggleZoomTo100()
            }
            IconButton {
                glyph: "\uE734"
                tooltip: "添加到收藏夹"
                glyphColor: "#ffffff"
                onClicked: root.requestAddToCollection(root.currentIndex)
            }
            IconButton {
                objectName: "infoButton"
                glyph: "\uE946"
                tooltip: "信息"
                glyphColor: "#ffffff"
                onClicked: root.infoRequested(root.mediaPath)
            }
            IconButton {
                glyph: "\uE74D"
                tooltip: "删除 (Delete)"
                glyphColor: "#ffffff"
                onClicked: root.requestDelete(root.currentIndex)
            }
            IconButton {
                glyph: "\uE786"
                tooltip: "幻灯片放映 (F5)"
                glyphColor: "#ffffff"
                checked: root.slideshowActive
                onClicked: root.toggleSlideshow()
            }
            IconButton {
                id: moreButton
                objectName: "moreButton"
                glyph: "\uE712"
                tooltip: "更多"
                glyphColor: "#ffffff"
                onClicked: moreMenu.popup(moreButton,
                                          moreButton.width - Math.max(moreMenu.width, moreMenu.implicitWidth),
                                          moreButton.height + 4)
            }
        }
    }

    AppMenu {
        id: moreMenu
        objectName: "moreMenu"
        blurTarget: root.blurTarget

        AppMenuItem {
            text: "添加到收藏夹"
            iconGlyph: "\uE734"
            onTriggered: root.requestAddToCollection(root.currentIndex)
        }
        AppMenuSeparator {}
        AppMenuItem {
            text: "设为桌面背景"
            iconGlyph: "\uE8B9"
            enabled: !root.isVideo
            onTriggered: ShellIntegration.setWallpaper(root.mediaPath)
        }
        AppMenuItem {
            text: "复制"
            iconGlyph: "\uE8C8"
            onTriggered: ShellIntegration.copyToClipboard([root.mediaPath])
        }
        AppMenuItem {
            text: "打印"
            iconGlyph: "\uE749"
            enabled: !root.isVideo
            onTriggered: ShellIntegration.printImage(root.mediaPath)
        }
        AppMenuSeparator {}
        AppMenuItem {
            text: "用其他应用打开"
            iconGlyph: "\uE8E5"
            onTriggered: ShellIntegration.openWithDialog(root.mediaPath)
        }
        AppMenuItem {
            text: "在资源管理器中显示"
            iconGlyph: "\uE838"
            onTriggered: ShellIntegration.revealInExplorer(root.mediaPath)
        }
        AppMenuItem {
            text: "属性"
            iconGlyph: "\uE946"
            onTriggered: ShellIntegration.showProperties(root.mediaPath)
        }
    }

    // ---------------------------------------------------------------------
    // Bottom area: video controls + filmstrip, sharing one translucent panel
    // ---------------------------------------------------------------------
    Item {
        id: bottomArea
        objectName: "playbackOverlay"
        z: 1
        anchors.bottom: parent.bottom
        width: parent.width
        height: bottomColumn.height
        opacity: root.chromeVisible ? 1 : 0
        visible: opacity > 0

        Behavior on opacity { NumberAnimation { duration: 180 } }

        Rectangle {
            anchors.fill: parent
            color: "#b3000000"
        }

        Column {
            id: bottomColumn
            width: parent.width
            spacing: 0

            Item {
                id: videoControls
                width: parent.width
                height: root.isVideo ? 38 : 0
                visible: height > 0
                clip: true

                Row {
                    id: controlRow
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 12
                    anchors.topMargin: 4
                    anchors.bottomMargin: 4
                    spacing: 12

                    IconButton {
                        id: playButton
                        objectName: "playButton"
                        buttonSize: 30
                        height: controlRow.height
                        glyph: player.playbackState === MediaPlayer.PlayingState ? "\uE769" : "\uE768"
                        tooltip: "播放/暂停 (空格)"
                        glyphColor: "#ffffff"
                        onClicked: root.togglePlay()
                    }

                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: ShellIntegration.formatDuration(player.position)
                        color: "#d0d0d0"
                        font.pixelSize: 11
                    }

                    MediaSlider {
                        id: seekSlider
                        objectName: "seekSlider"
                        width: Math.max(120, controlRow.width - 300)
                        anchors.verticalCenter: parent.verticalCenter
                        trackThickness: 4
                        from: 0
                        to: Math.max(1, player.duration)
                        value: player.position
                        onMoved: root.seekTo(value)
                        onPressedChanged: {
                            if (!pressed) {
                                root.forceActiveFocus()
                                root.wakeChrome()
                            }
                        }
                    }

                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: ShellIntegration.formatDuration(player.duration)
                        color: "#d0d0d0"
                        font.pixelSize: 11
                    }

                    IconButton {
                        id: muteButton
                        objectName: "muteButton"
                        buttonSize: 30
                        height: controlRow.height
                        glyph: root.muted || AppSettings.videoVolume === 0 ? "\uE74F" : "\uE767"
                        tooltip: "静音 (M)"
                        glyphColor: "#ffffff"
                        onClicked: root.muted = !root.muted
                    }

                    MediaSlider {
                        id: volumeSlider
                        objectName: "volumeSlider"
                        width: 80
                        anchors.verticalCenter: parent.verticalCenter
                        trackThickness: 4
                        from: 0
                        to: 200
                        stepSize: 1
                        value: root.muted ? 0 : AppSettings.videoVolume
                        onMoved: {
                            root.muted = false
                            AppSettings.videoVolume = Math.round(value)
                            root.wakeChrome()
                        }
                    }
                }
            }

            Filmstrip {
                id: filmstrip
                width: parent.width
                model: root.model
                currentIndex: root.currentIndex
                visibleStrip: AppSettings.showFilmstrip && !root.slideshowActive
                onActivated: function(index) { root.currentIndex = index }
            }
        }
    }

    Timer {
        id: chromeTimer
        interval: 3000
        onTriggered: {
            if (moreMenu.visible || seekSlider.pressed || volumeSlider.pressed) {
                restart()
            } else if (!root.isVideo || player.playbackState === MediaPlayer.PlayingState) {
                root.chromeVisible = false
            }
        }
    }

    HoverHandler {
        enabled: root.visible && !root.slideshowActive
        property point lastPosition: Qt.point(-1, -1)
        onHoveredChanged: if (hovered) root.wakeChrome()
        onPointChanged: {
            if (hovered && (point.scenePosition.x !== lastPosition.x
                            || point.scenePosition.y !== lastPosition.y)) {
                lastPosition = point.scenePosition
                root.wakeChrome()
            }
        }
    }

    Timer {
        id: slideshowTimer
        interval: Math.max(1000, AppSettings.slideshowIntervalMs)
        running: root.slideshowActive && !root.isVideo
        repeat: true
        onTriggered: root.advanceSlideshow()
    }

    Keys.onPressed: function(event) {
        // Navigating a slideshow must not reveal the chrome.
        if (!root.slideshowActive)
            root.wakeChrome()
        switch (event.key) {
        case Qt.Key_Escape:
            if (root.slideshowActive) {
                root.slideshowActive = false
                root.chromeVisible = true
            } else {
                root.closed()
            }
            event.accepted = true
            break
        case Qt.Key_Left:
            if (root.isVideo && (event.modifiers & Qt.AltModifier))
                root.seekTo(player.position - 5000)
            else
                root.goPrev()
            event.accepted = true
            break
        case Qt.Key_PageUp:
            root.goPrev()
            event.accepted = true
            break
        case Qt.Key_Right:
            if (root.isVideo && (event.modifiers & Qt.AltModifier))
                root.seekTo(player.position + 5000)
            else
                root.goNext()
            event.accepted = true
            break
        case Qt.Key_PageDown:
            root.goNext()
            event.accepted = true
            break
        case Qt.Key_Space:
            if (root.isVideo)
                root.togglePlay()
            else
                root.goNext()
            event.accepted = true
            break
        case Qt.Key_Plus:
        case Qt.Key_Equal:
            root.zoomAt(root.zoom * 1.2, canvas.width / 2, canvas.height / 2)
            event.accepted = true
            break
        case Qt.Key_Minus:
            root.zoomAt(root.zoom / 1.2, canvas.width / 2, canvas.height / 2)
            event.accepted = true
            break
        case Qt.Key_0:
            root.zoom = 1
            root.panX = 0
            root.panY = 0
            event.accepted = true
            break
        case Qt.Key_1:
            root.toggleZoomTo100()
            event.accepted = true
            break
        case Qt.Key_R:
            if (event.modifiers & Qt.ControlModifier) {
                root.rotation = (root.rotation + 90) % 360
                event.accepted = true
            }
            break
        case Qt.Key_Delete:
            root.requestDelete(root.currentIndex)
            event.accepted = true
            break
        case Qt.Key_F5:
            root.toggleSlideshow()
            event.accepted = true
            break
        case Qt.Key_M:
            if (root.isVideo) {
                root.muted = !root.muted
                event.accepted = true
            }
            break
        default:
            event.accepted = false
        }
    }
}
