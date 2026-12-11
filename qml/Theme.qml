pragma Singleton

import QtQuick
import PicViewer

QtObject {
    readonly property bool dark: AppSettings.dark

    readonly property color window: dark ? "#1b1b1b" : "#f3f3f3"
    readonly property color surface: dark ? "#242424" : "#ffffff"
    readonly property color elevated: dark ? "#2e2e2e" : "#fafafa"
    readonly property color border: dark ? "#3b3b3b" : "#e3e3e3"
    readonly property color text: dark ? "#f5f5f5" : "#1a1a1a"
    readonly property color secondaryText: dark ? "#a3a3a3" : "#616161"
    readonly property color accent: dark ? "#4cc2ff" : "#0067c0"
    readonly property color accentText: dark ? "#0b0b0b" : "#ffffff"
    readonly property color hover: dark ? "#1fffffff" : "#12000000"
    readonly property color pressed: dark ? "#30ffffff" : "#20000000"
    readonly property color selection: dark ? "#334cc2ff" : "#220067c0"
    readonly property color danger: "#d13438"
    readonly property color viewerBackground: "#0d0d0d"

    // Context menu palette: a frosted surface in both themes. The alpha is kept
    // low so the blurred backdrop stays visible through the tint.
    readonly property color menuSurface: dark ? Qt.rgba(0.13, 0.13, 0.15, 0.66)
                                             : Qt.rgba(0.97, 0.97, 0.98, 0.62)
    readonly property color menuBorder: dark ? Qt.rgba(1, 1, 1, 0.10)
                                             : Qt.rgba(0, 0, 0, 0.08)
    readonly property color menuText: dark ? "#f2f2f2" : "#1b1b1b"
    readonly property color menuTextDisabled: dark ? "#7d7d7d" : "#9a9a9a"
    readonly property color menuDanger: dark ? "#ff7a70" : "#c42b1c"
    readonly property color menuHighlight: dark ? "#f3f3f3" : "#1c1c1c"
    readonly property color menuHighlightText: dark ? "#141414" : "#ffffff"
    readonly property color menuHighlightDanger: dark ? "#e81123" : "#c42b1c"

    readonly property int radius: 6
    readonly property int cardRadius: 8
    readonly property int barHeight: 48
    readonly property int iconSize: 15

    readonly property string iconFont: AppSettings.iconFont
}
