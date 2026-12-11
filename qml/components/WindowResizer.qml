import QtQuick
import PicViewer

Item {
    id: root

    property var target: null
    property int thickness: 5

    // Edge bits match Qt::Edges: 1 = left, 2 = top, 4 = right, 8 = bottom.
    MouseArea {
        x: 0
        y: 0
        width: root.thickness
        height: root.height
        cursorShape: Qt.SizeHorCursor
        onPressed: ShellIntegration.startSystemResize(root.target, 1)
    }
    MouseArea {
        x: root.width - root.thickness
        y: 0
        width: root.thickness
        height: root.height
        cursorShape: Qt.SizeHorCursor
        onPressed: ShellIntegration.startSystemResize(root.target, 4)
    }
    MouseArea {
        x: 0
        y: 0
        width: root.width
        height: root.thickness
        cursorShape: Qt.SizeVerCursor
        onPressed: ShellIntegration.startSystemResize(root.target, 2)
    }
    MouseArea {
        x: 0
        y: root.height - root.thickness
        width: root.width
        height: root.thickness
        cursorShape: Qt.SizeVerCursor
        onPressed: ShellIntegration.startSystemResize(root.target, 8)
    }

    MouseArea {
        x: 0
        y: 0
        width: root.thickness * 2
        height: root.thickness * 2
        cursorShape: Qt.SizeFDiagCursor
        onPressed: ShellIntegration.startSystemResize(root.target, 1 | 2)
    }
    // The top-right corner is intentionally left alone so that clicking the
    // window's close button is never mistaken for a resize.
    MouseArea {
        x: 0
        y: root.height - root.thickness * 2
        width: root.thickness * 2
        height: root.thickness * 2
        cursorShape: Qt.SizeBDiagCursor
        onPressed: ShellIntegration.startSystemResize(root.target, 1 | 8)
    }
    MouseArea {
        x: root.width - root.thickness * 2
        y: root.height - root.thickness * 2
        width: root.thickness * 2
        height: root.thickness * 2
        cursorShape: Qt.SizeFDiagCursor
        onPressed: ShellIntegration.startSystemResize(root.target, 4 | 8)
    }
}
