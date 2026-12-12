import QtQuick
import QtQuick.Controls
import PicViewer

// The Basic style draws a highlighted row with palette.light (almost white in
// the light theme) but writes its text in palette.highlightedText (white), so
// the selected entry was unreadable. The rows are coloured here instead, using
// the same text and tint as the rest of the app in both themes.
ComboBox {
    id: root

    // Exposed so tests can check the popup rows stay readable.
    readonly property color rowTextColor: Theme.text
    readonly property color rowHighlightColor: Theme.selection

    // The Basic style draws a plain square frame; the rest of the app is rounded.
    background: Rectangle {
        objectName: "comboBoxBackground"
        radius: Theme.radius
        color: Theme.elevated
        border.width: 1
        border.color: root.hovered || root.visualFocus ? Theme.accent : Theme.border
    }

    delegate: ItemDelegate {
        id: row
        width: ListView.view ? ListView.view.width : root.width
        height: 30
        text: modelData
        highlighted: root.highlightedIndex === index
        padding: 0

        contentItem: Text {
            objectName: "comboBoxRowLabel"
            leftPadding: 10
            rightPadding: 10
            text: row.text
            font: row.font
            color: root.rowTextColor
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }

        background: Rectangle {
            objectName: "comboBoxRowBackground"
            radius: 4
            color: row.highlighted ? root.rowHighlightColor
                 : (row.hovered ? Theme.hover : "transparent")
        }
    }

    // The popup is drawn from the theme rather than from the inherited palette,
    // so the list keeps the app's surface colour in both themes. The rows are
    // held a little away from the frame, so nothing square shows through its
    // rounded corners.
    popup: Popup {
        y: root.height + 4
        width: root.width
        implicitHeight: contentItem.implicitHeight + topPadding + bottomPadding
        padding: 4

        background: Rectangle {
            objectName: "comboBoxPopupBackground"
            radius: Theme.cardRadius
            color: Theme.elevated
            border.width: 1
            border.color: Theme.border
        }

        contentItem: ListView {
            clip: true
            implicitHeight: contentHeight
            model: root.delegateModel
            currentIndex: root.highlightedIndex
            highlightMoveDuration: 0
            ScrollIndicator.vertical: ScrollIndicator { }
        }
    }
}
