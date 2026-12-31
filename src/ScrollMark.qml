import QtQuick

// How far down a list is. Only shows, and never moves by itself.
Rectangle {
    required property Flickable of

    anchors { right: of.right; rightMargin: 1 }
    width: 2
    visible: of.contentHeight > of.height + 1
    height: Math.max(16, of.height * of.visibleArea.heightRatio)
    y: of.y + (of.height - height) * Math.min(1, Math.max(0, of.visibleArea.yPosition / (1 - of.visibleArea.heightRatio)))
    color: theme.dim
    opacity: 0.6
}
