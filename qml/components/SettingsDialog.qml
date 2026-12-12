import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import PicViewer

Dialog {
    id: root

    // Not modal: the window's floating-layer click catcher closes it, and the
    // caption buttons keep working while it is open.
    modal: false
    focus: true
    anchors.centerIn: parent
    width: 760
    height: 560
    padding: 0
    closePolicy: Popup.CloseOnEscape

    // Item whose pixels are blurred behind the glass surface.
    property Item blurTarget: null

    property int currentTab: 0
    property var selectedSuffixes: []
    property string associationStatus: ""
    property string indexSizeText: ""
    property string indexStatus: ""
    property bool confirmClearIndex: false

    function refreshIndexSize() {
        const bytes = MediaIndex.sizeOnDisk()
        indexSizeText = bytes >= 1024 * 1024 ? (bytes / 1024 / 1024).toFixed(1) + " MB"
                                             : Math.ceil(bytes / 1024) + " KB"
    }

    readonly property var tabs: [
        { key: "appearance", label: "外观", glyph: "\uE790" },
        { key: "browsing", label: "浏览", glyph: "\uE8B7" },
        { key: "playback", label: "播放", glyph: "\uE768" },
        { key: "association", label: "文件关联", glyph: "\uE8A5" },
        { key: "about", label: "关于", glyph: "\uE946" }
    ]

    function refreshAssociation() {
        selectedSuffixes = FileAssociation.registeredSuffixes()
    }

    function isSelected(suffix) {
        return root.selectedSuffixes.indexOf(suffix) >= 0
    }

    function setFormat(suffix, on) {
        const set = root.selectedSuffixes.slice()
        const index = set.indexOf(suffix)
        if (on && index < 0)
            set.push(suffix)
        else if (!on && index >= 0)
            set.splice(index, 1)
        root.selectedSuffixes = set
    }

    function setGroup(suffixes, on) {
        const set = root.selectedSuffixes.slice()
        for (let i = 0; i < suffixes.length; ++i) {
            const index = set.indexOf(suffixes[i])
            if (on && index < 0)
                set.push(suffixes[i])
            else if (!on && index >= 0)
                set.splice(index, 1)
        }
        root.selectedSuffixes = set
    }

    function groupState(suffixes) {
        const count = suffixes.filter(function(suffix) { return root.isSelected(suffix) }).length
        return count === suffixes.length ? Qt.Checked : count > 0 ? Qt.PartiallyChecked : Qt.Unchecked
    }

    function applyAssociation() {
        if (root.selectedSuffixes.length === 0) {
            if (!FileAssociation.unregisterAll()) {
                root.associationStatus = FileAssociation.lastError
                return false
            }
            root.associationStatus = "已移除 Glance 的文件关联"
            root.refreshAssociation()
            return true
        }
        const all = FileAssociation.imageSuffixes().concat(FileAssociation.videoSuffixes())
        const remove = all.filter(function(suffix) {
            return root.selectedSuffixes.indexOf(suffix) < 0
        })
        if (remove.length > 0 && FileAssociation.unregisterExtensions(remove) < 0) {
            root.associationStatus = FileAssociation.lastError
            return false
        }
        const count = FileAssociation.registerExtensions(root.selectedSuffixes)
        if (count < 0) {
            root.associationStatus = FileAssociation.lastError
            return false
        }
        root.associationStatus = "已保存 " + count + " 种格式；默认打开方式以 Windows 设置为准"
        root.refreshAssociation()
        return true
    }

    component AssociationButton: Button {
        id: control
        property bool primary: false
        implicitHeight: 36
        horizontalPadding: 16
        background: Rectangle {
            radius: Theme.radius
            color: !control.enabled ? Theme.elevated
                  : control.down ? Theme.pressed
                  : control.primary ? Theme.accent
                  : control.hovered ? Theme.hover : Theme.elevated
            border.width: 1
            border.color: control.visualFocus ? Theme.accent : Theme.border
        }
        contentItem: Text {
            text: control.text
            font.pixelSize: 13
            color: !control.enabled ? Theme.secondaryText
                  : control.primary && !control.down ? Theme.accentText : Theme.text
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    onOpened: {
        refreshAssociation()
        refreshIndexSize()
        indexStatus = ""
        confirmClearIndex = false
    }

    background: FrostedPanel {
        radius: 12
        backdropSource: root.blurTarget
        tint: Theme.dark ? Qt.rgba(0.12, 0.12, 0.14, 0.78)
                         : Qt.rgba(0.985, 0.985, 0.99, 0.76)
    }

    contentItem: Item {
        Row {
            anchors.fill: parent
            spacing: 0

            // ---------------------------------------------------------------
            // Left tab column
            // ---------------------------------------------------------------
            Item {
                width: 176
                height: parent.height

                Column {
                    anchors.fill: parent
                    anchors.margins: 10
                    spacing: 2

                    Text {
                        width: parent.width
                        text: "设置"
                        color: Theme.text
                        font.pixelSize: 18
                        font.bold: true
                        leftPadding: 8
                        topPadding: 6
                        bottomPadding: 10
                    }

                    Repeater {
                        model: root.tabs
                        delegate: Rectangle {
                            required property var modelData
                            required property int index
                            width: 176 - 20
                            height: 36
                            radius: 6
                            color: root.currentTab === index ? Theme.selection
                                                             : (tabMouse.containsMouse ? Theme.hover
                                                                                       : "transparent")

                            Row {
                                anchors.left: parent.left
                                anchors.leftMargin: 10
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 10

                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: modelData.glyph
                                    font.family: Theme.iconFont
                                    font.pixelSize: 14
                                    color: root.currentTab === index ? Theme.accent : Theme.secondaryText
                                }
                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: modelData.label
                                    color: Theme.text
                                    font.pixelSize: 13
                                }
                            }

                            Rectangle {
                                visible: root.currentTab === index
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                width: 3
                                height: 16
                                radius: 1.5
                                color: Theme.accent
                            }

                            MouseArea {
                                id: tabMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: root.currentTab = index
                            }
                        }
                    }
                }
            }

            Rectangle {
                width: 1
                height: parent.height
                color: Theme.border
            }

            // ---------------------------------------------------------------
            // Right content
            // ---------------------------------------------------------------
            Item {
                width: parent.width - 177
                height: parent.height

                IconButton {
                    anchors.right: parent.right
                    anchors.rightMargin: 12
                    anchors.top: parent.top
                    anchors.topMargin: 12
                    glyph: "\uE711"
                    tooltip: "关闭 (Esc)"
                    onClicked: root.close()
                }

                Flickable {
                    id: flick
                    visible: root.currentTab !== 3
                    anchors.fill: parent
                    anchors.margins: 16
                    anchors.topMargin: 46
                    clip: true
                    contentHeight: pageColumn.implicitHeight
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                    Column {
                        id: pageColumn
                        width: flick.width - 10
                        spacing: 2

                        Column {
                            width: parent.width
                            spacing: 2
                            visible: root.currentTab === 0

                            Text {
                                text: "外观与缩略图"
                                color: Theme.text
                                font.pixelSize: 15
                                font.bold: true
                                bottomPadding: 8
                            }

                            RowLayout {
                                width: parent.width
                                height: 40
                                Text {
                                    text: "主题"
                                    color: Theme.text
                                    font.pixelSize: 13
                                    Layout.fillWidth: true
                                }
                                AppComboBox {
                                    objectName: "themeCombo"
                                    Layout.preferredWidth: 160
                                    model: ["跟随系统", "浅色", "深色"]
                                    currentIndex: AppSettings.themeMode === "light" ? 1
                                                : (AppSettings.themeMode === "dark" ? 2 : 0)
                                    onActivated: function(index) {
                                        AppSettings.themeMode = index === 1 ? "light"
                                                           : (index === 2 ? "dark" : "system")
                                    }
                                }
                            }

                            RowLayout {
                                width: parent.width
                                height: 40
                                Text {
                                    text: "缩略图行高"
                                    color: Theme.text
                                    font.pixelSize: 13
                                    Layout.preferredWidth: 140
                                }
                                MediaSlider {
                                    objectName: "thumbRowHeightSlider"
                                    Layout.fillWidth: true
                                    from: 120
                                    to: 360
                                    stepSize: 10
                                    value: AppSettings.thumbRowHeight
                                    trackColor: Theme.dark ? "#3f3f3f" : "#d4d4d4"
                                    progressColor: Theme.accent
                                    handleDiameter: 14
                                    onMoved: AppSettings.thumbRowHeight = Math.round(value / 10) * 10
                                }
                                Text {
                                    Layout.preferredWidth: 52
                                    text: AppSettings.thumbRowHeight + " px"
                                    color: Theme.secondaryText
                                    font.pixelSize: 12
                                }
                            }

                            RowLayout {
                                width: parent.width
                                height: 40
                                Text {
                                    text: "固定侧边栏"
                                    color: Theme.text
                                    font.pixelSize: 13
                                    Layout.fillWidth: true
                                }
                                AppSwitch {
                                    objectName: "sidebarPinnedSwitch"
                                    checked: AppSettings.sidebarPinned
                                    onToggled: AppSettings.sidebarPinned = checked
                                }
                            }
                        }

                        Column {
                            width: parent.width
                            spacing: 2
                            visible: root.currentTab === 1

                            Text {
                                text: "浏览"
                                color: Theme.text
                                font.pixelSize: 15
                                font.bold: true
                                bottomPadding: 8
                            }

                            RowLayout {
                                width: parent.width
                                height: 40
                                Text {
                                    text: "显示隐藏文件"
                                    color: Theme.text
                                    font.pixelSize: 13
                                    Layout.fillWidth: true
                                }
                                AppSwitch {
                                    objectName: "includeHiddenSwitch"
                                    checked: AppSettings.includeHidden
                                    onToggled: AppSettings.includeHidden = checked
                                }
                            }

                            RowLayout {
                                width: parent.width
                                height: 40
                                Text {
                                    text: "包含子文件夹"
                                    color: Theme.text
                                    font.pixelSize: 13
                                    Layout.fillWidth: true
                                }
                                AppSwitch {
                                    objectName: "recursiveSwitch"
                                    checked: AppSettings.recursive
                                    onToggled: AppSettings.recursive = checked
                                }
                            }

                            Text {
                                text: "打开文件"
                                color: Theme.text
                                font.pixelSize: 15
                                font.bold: true
                                topPadding: 12
                                bottomPadding: 8
                            }

                            RowLayout {
                                width: parent.width
                                height: 44
                                Column {
                                    Layout.fillWidth: true
                                    spacing: 2
                                    Text {
                                        text: "用新窗口打开"
                                        color: Theme.text
                                        font.pixelSize: 13
                                    }
                                    Text {
                                        text: "关闭时在已运行的窗口里打开（从资源管理器双击图片）"
                                        color: Theme.secondaryText
                                        font.pixelSize: 11
                                    }
                                }
                                AppSwitch {
                                    objectName: "openInNewWindowSwitch"
                                    checked: AppSettings.openInNewWindow
                                    onToggled: AppSettings.openInNewWindow = checked
                                }
                            }

                            RowLayout {
                                width: parent.width
                                height: 44
                                Column {
                                    Layout.fillWidth: true
                                    spacing: 2
                                    Text {
                                        text: "把打开的文件夹加入文件夹列表"
                                        color: Theme.text
                                        font.pixelSize: 13
                                    }
                                    Text {
                                        text: "关闭时只放进侧边栏的「临时文件夹」，不会保存"
                                        color: Theme.secondaryText
                                        font.pixelSize: 11
                                    }
                                }
                                AppSwitch {
                                    objectName: "rememberFolderSwitch"
                                    checked: AppSettings.rememberOpenedFolder
                                    onToggled: AppSettings.rememberOpenedFolder = checked
                                }
                            }
                        }

                        Column {
                            width: parent.width
                            spacing: 2
                            visible: root.currentTab === 2

                            Text {
                                text: "查看与播放"
                                color: Theme.text
                                font.pixelSize: 15
                                font.bold: true
                                bottomPadding: 8
                            }

                            RowLayout {
                                width: parent.width
                                height: 40
                                Text {
                                    text: "幻灯片间隔"
                                    color: Theme.text
                                    font.pixelSize: 13
                                    Layout.preferredWidth: 140
                                }
                                MediaSlider {
                                    Layout.fillWidth: true
                                    from: 1
                                    to: 15
                                    stepSize: 1
                                    value: AppSettings.slideshowIntervalMs / 1000
                                    trackColor: Theme.dark ? "#3f3f3f" : "#d4d4d4"
                                    progressColor: Theme.accent
                                    handleDiameter: 14
                                    onMoved: AppSettings.slideshowIntervalMs = Math.round(value) * 1000
                                }
                                Text {
                                    Layout.preferredWidth: 52
                                    text: Math.round(AppSettings.slideshowIntervalMs / 1000) + " 秒"
                                    color: Theme.secondaryText
                                    font.pixelSize: 12
                                }
                            }

                            RowLayout {
                                width: parent.width
                                height: 40
                                Text {
                                    text: "视频音量"
                                    color: Theme.text
                                    font.pixelSize: 13
                                    Layout.preferredWidth: 140
                                }
                                MediaSlider {
                                    objectName: "settingsVolumeSlider"
                                    Layout.fillWidth: true
                                    from: 0
                                    to: 200
                                    stepSize: 1
                                    value: AppSettings.videoVolume
                                    trackColor: Theme.dark ? "#3f3f3f" : "#d4d4d4"
                                    progressColor: Theme.accent
                                    handleDiameter: 14
                                    onMoved: AppSettings.videoVolume = Math.round(value)
                                }
                                Text {
                                    Layout.preferredWidth: 52
                                    text: AppSettings.videoVolume + "%"
                                    color: Theme.secondaryText
                                    font.pixelSize: 12
                                }
                            }

                            RowLayout {
                                width: parent.width
                                height: 40
                                Text {
                                    text: "播放结束后"
                                    color: Theme.text
                                    font.pixelSize: 13
                                    Layout.fillWidth: true
                                }
                                AppComboBox {
                                    objectName: "videoEndActionCombo"
                                    Layout.preferredWidth: 180
                                    readonly property var values: ["stop", "loop", "nextVideo", "next"]
                                    model: ["停止", "循环播放", "播放下一个视频", "切换到下一个文件"]
                                    currentIndex: Math.max(0, values.indexOf(AppSettings.videoEndAction))
                                    onActivated: function(index) { AppSettings.videoEndAction = values[index] }
                                }
                            }

                            RowLayout {
                                width: parent.width
                                height: 40
                                Text {
                                    text: "显示底部胶片条"
                                    color: Theme.text
                                    font.pixelSize: 13
                                    Layout.fillWidth: true
                                }
                                AppSwitch {
                                    objectName: "filmstripSwitch"
                                    checked: AppSettings.showFilmstrip
                                    onToggled: AppSettings.showFilmstrip = checked
                                }
                            }
                        }

                        Column {
                            width: parent.width
                            spacing: 6
                            visible: root.currentTab === 4

                            Text {
                                text: "数据"
                                color: Theme.text
                                font.pixelSize: 15
                                font.bold: true
                                bottomPadding: 4
                            }

                            Text {
                                width: parent.width
                                text: (AppSettings.portableMode ? "便携模式 · " : "用户数据 · ")
                                      + FavoritesManager.databasePath()
                                color: Theme.secondaryText
                                font.pixelSize: 12
                                wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                            }

                            Item { width: 1; height: 6 }

                            Text {
                                objectName: "indexInfo"
                                width: parent.width
                                text: "文件夹索引记录了打开过的文件夹内容和图片尺寸，再次打开大文件夹时可以立即显示。"
                                      + "90 天未打开的文件夹会自动从索引中移除。当前占用 "
                                      + root.indexSizeText
                                color: Theme.secondaryText
                                font.pixelSize: 12
                                wrapMode: Text.Wrap
                            }

                            RowLayout {
                                spacing: 8
                                Button {
                                    objectName: "clearIndexButton"
                                    visible: !root.confirmClearIndex
                                    text: "清除索引"
                                    onClicked: root.confirmClearIndex = true
                                }
                                Text {
                                    visible: root.confirmClearIndex
                                    text: "清除后文件夹需要重新读取，确定吗？"
                                    color: Theme.text
                                    font.pixelSize: 12
                                }
                                Button {
                                    objectName: "confirmClearIndexButton"
                                    visible: root.confirmClearIndex
                                    text: "清除"
                                    onClicked: {
                                        root.confirmClearIndex = false
                                        MediaIndex.clear()
                                        root.refreshIndexSize()
                                        root.indexStatus = "索引已清除"
                                    }
                                }
                                Button {
                                    visible: root.confirmClearIndex
                                    text: "取消"
                                    onClicked: root.confirmClearIndex = false
                                }
                                Text {
                                    visible: !root.confirmClearIndex && root.indexStatus.length > 0
                                    text: root.indexStatus
                                    color: Theme.secondaryText
                                    font.pixelSize: 12
                                }
                            }

                            Item { width: 1; height: 12 }

                            Text {
                                text: "关于"
                                color: Theme.text
                                font.pixelSize: 15
                                font.bold: true
                                bottomPadding: 4
                            }

                            Row {
                                spacing: 10

                                Image {
                                    objectName: "aboutLogo"
                                    width: 44
                                    height: 44
                                    anchors.verticalCenter: parent.verticalCenter
                                    source: Theme.dark ? "../../resources/icons/glance-dark.svg"
                                                       : "../../resources/icons/glance-light.svg"
                                    sourceSize: Qt.size(width * Screen.devicePixelRatio,
                                                        height * Screen.devicePixelRatio)
                                    smooth: true
                                }

                                Column {
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: 2

                                    Text {
                                        text: "Glance 一瞥"
                                        color: Theme.text
                                        font.pixelSize: 14
                                        font.bold: true
                                    }

                                    Text {
                                        text: "版本 " + Qt.application.version
                                        color: Theme.secondaryText
                                        font.pixelSize: 12
                                    }
                                }
                            }
                        }

                        Item { width: 1; height: 16 }
                    }
                }

                ColumnLayout {
                    visible: root.currentTab === 3
                    anchors.fill: parent
                    anchors.margins: 16
                    anchors.topMargin: 46
                    spacing: 10

                    Text {
                        text: "文件关联"
                        color: Theme.text
                        font.pixelSize: 15
                        font.bold: true
                    }
                    Text {
                        Layout.fillWidth: true
                        text: "选择 Glance 可打开的格式。「保存关联」更新打开方式列表；"
                              + "「设为默认应用」保存后前往 Windows 确认。"
                        color: Theme.secondaryText
                        font.pixelSize: 12
                        wrapMode: Text.WordWrap
                    }
                    Flickable {
                        id: associationFormats
                        objectName: "associationFormats"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        contentHeight: formatGroups.implicitHeight
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                        Column {
                            id: formatGroups
                            width: associationFormats.width - 12
                            spacing: 10
                            Repeater {
                                model: [
                                    { label: "图片格式", key: "Images", suffixes: FileAssociation.imageSuffixes() },
                                    { label: "视频格式", key: "Videos", suffixes: FileAssociation.videoSuffixes() }
                                ]
                                Column {
                                    required property var modelData
                                    width: formatGroups.width
                                    CheckBox {
                                        objectName: "selectAll" + modelData.key
                                        text: modelData.label + "（全选）"
                                        font.pixelSize: 13
                                        font.bold: true
                                        tristate: true
                                        checkState: root.groupState(modelData.suffixes)
                                        nextCheckState: function() {
                                            return checkState === Qt.Checked ? Qt.Unchecked : Qt.Checked
                                        }
                                        onClicked: root.setGroup(modelData.suffixes, checkState === Qt.Checked)
                                    }
                                    Grid {
                                        width: parent.width
                                        columns: 5
                                        spacing: 2
                                        Repeater {
                                            model: modelData.suffixes
                                            CheckBox {
                                                required property string modelData
                                                objectName: "assocCheck_" + modelData
                                                width: (formatGroups.width - 8) / 5
                                                text: "." + modelData
                                                font.pixelSize: 12
                                                checked: root.isSelected(modelData)
                                                onToggled: root.setFormat(modelData, checked)
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                    Rectangle {
                        Layout.fillWidth: true
                        height: 1
                        color: Theme.border
                    }
                    Text {
                        Layout.fillWidth: true
                        text: root.associationStatus || "取消勾选后保存即可移除关联；全部取消可移除全部关联。"
                        color: Theme.secondaryText
                        font.pixelSize: 12
                        wrapMode: Text.WordWrap
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Text {
                            Layout.fillWidth: true
                            text: "已选择 " + root.selectedSuffixes.length + " 种"
                            color: Theme.secondaryText
                            font.pixelSize: 12
                        }
                        AssociationButton {
                            objectName: "registerSelectedButton"
                            text: "保存关联"
                            onClicked: root.applyAssociation()
                        }
                        AssociationButton {
                            objectName: "defaultAssociationButton"
                            text: "设为默认应用"
                            primary: true
                            enabled: root.selectedSuffixes.length > 0
                            onClicked: {
                                if (root.applyAssociation()) {
                                    if (!FileAssociation.openDefaultAppsSettings())
                                        root.associationStatus = FileAssociation.lastError
                                    else
                                        root.associationStatus = "请在 Windows 中确认默认应用；旧系统可能需要逐项设置"
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
