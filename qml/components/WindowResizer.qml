import QtQuick
import PicViewer

// Invisible grips along the window frame: the window draws its own caption and
// border, so the edges have to be hit-testable here.
//
// The right and bottom edges ask the window manager to resize, which behaves like
// any other window. A frameless window is a WS_POPUP, and the window manager will
// not resize from the left or the top, so those are resized by the shell object,
// following the pointer in screen coordinates.
Item {
    id: root

    property var target: null
    property int thickness: 5
    // A corner the window controls sit on top of gets a smaller grip, so a click
    // aimed at them never turns into a resize.
    property int cornerThickness: thickness * 2
    // Off while a test drives the grips: a real resize would grab the pointer.
    property bool live: true

    // Edge bits match Qt::Edges: 1 = left, 2 = top, 4 = right, 8 = bottom.
    signal resizeRequested(int edges)

    function request(edges, globalPoint) {
        root.resizeRequested(edges)
        if (!root.live || !root.target)
            return
        if (edges & (1 | 2))
            ShellIntegration.beginManualResize(root.target, edges, globalPoint)
        else
            ShellIntegration.startSystemResize(root.target, edges)
        // The window manager owns the pointer for the native edges, so the
        // release is picked up by watching the button instead of by this grip.
        ShellIntegration.watchResizeRelease()
    }

    component Grip: MouseArea {
        id: grip
        property int edges: 0
        preventStealing: true
        onPressed: root.request(grip.edges, mapToGlobal(mouse.x, mouse.y))
        onReleased: {
            if (grip.edges & (1 | 2))
                ShellIntegration.endManualResize()
        }
        onCanceled: {
            if (grip.edges & (1 | 2))
                ShellIntegration.endManualResize()
        }
    }

    // Edges first: the corners are declared after them and win where they meet.
    Grip {
        objectName: "resizeLeft"
        x: 0
        y: 0
        width: root.thickness
        height: root.height
        edges: 1
        cursorShape: Qt.SizeHorCursor
    }
    Grip {
        objectName: "resizeRight"
        x: root.width - root.thickness
        y: 0
        width: root.thickness
        height: root.height
        edges: 4
        cursorShape: Qt.SizeHorCursor
    }
    Grip {
        objectName: "resizeTop"
        x: 0
        y: 0
        width: root.width
        height: root.thickness
        edges: 2
        cursorShape: Qt.SizeVerCursor
    }
    Grip {
        objectName: "resizeBottom"
        x: 0
        y: root.height - root.thickness
        width: root.width
        height: root.thickness
        edges: 8
        cursorShape: Qt.SizeVerCursor
    }

    Grip {
        objectName: "resizeTopLeft"
        x: 0
        y: 0
        width: root.cornerThickness
        height: root.cornerThickness
        edges: 1 | 2
        cursorShape: Qt.SizeFDiagCursor
    }
    Grip {
        objectName: "resizeBottomLeft"
        x: 0
        y: root.height - root.cornerThickness
        width: root.cornerThickness
        height: root.cornerThickness
        edges: 1 | 8
        cursorShape: Qt.SizeBDiagCursor
    }
    Grip {
        objectName: "resizeBottomRight"
        x: root.width - root.cornerThickness
        y: root.height - root.cornerThickness
        width: root.cornerThickness
        height: root.cornerThickness
        edges: 4 | 8
        cursorShape: Qt.SizeFDiagCursor
    }
    // The close button reaches into the very corner, so its grip is only as wide
    // as the frame: the button keeps the rest of its area.
    Grip {
        objectName: "resizeTopRight"
        x: root.width - root.thickness
        y: 0
        width: root.thickness
        height: root.thickness
        edges: 2 | 4
        cursorShape: Qt.SizeBDiagCursor
    }
}
