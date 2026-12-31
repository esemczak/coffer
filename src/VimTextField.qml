import QtQuick
import Coffer

// A text with nvim's keys and its block cursor. VimField has the text and the
// keyboard; this draws them.
VimField {
    id: field

    property alias font: edit.font
    property alias color: edit.color
    property string label
    // The cursor's line, for the view around this to follow.
    readonly property rect cursorAt: Qt.rect(cursor.x, cursor.y, cursor.width, cursor.height)

    implicitHeight: edit.implicitHeight

    Accessible.role: Accessible.EditableText
    Accessible.name: label

    onChanged: draw()
    onActiveFocusChanged: {
        if (!activeFocus)
            flash.stop()
        draw()
    }
    onFlashed: (start, end) => {
        if (!backend.settings.effects)
            return
        flash.start = start
        flash.end = end
        flash.restart()
        draw()
    }

    function draw() {
        if (edit.length !== shownText.length)
            return // on its way
        const at = edit.positionToRectangle(cursorStart)
        const next = edit.positionToRectangle(cursorEnd)
        cursor.x = at.x
        cursor.y = at.y
        cursor.height = at.height
        // At a line's end there is nothing under it, and at a wrap the next
        // character is on another line.
        const inserting = mode === "insert"
        cursor.width = inserting ? 2 : next.y === at.y && next.x !== at.x ? Math.abs(next.x - at.x) : 8
        if (!inserting && next.y === at.y && next.x < at.x)
            cursor.x = next.x

        const selecting = selectionEnd > selectionStart
        edit.solid = flash.running || !selecting
        if (flash.running)
            edit.select(flash.start, flash.end)
        else if (selecting)
            edit.select(selectionStart, selectionEnd)
        else if (activeFocus && !inserting)
            edit.select(cursorStart, cursorEnd)
        else
            edit.deselect()
    }

    Timer {
        id: flash
        property int start
        property int end
        interval: 180
        onTriggered: field.draw()
    }

    Rectangle {
        id: cursor
        objectName: "textCursor"
        visible: field.activeFocus
        color: Qt.alpha(theme.accent, field.mode === "visual" || field.mode === "visualLine" ? 0.5 : 1)
    }
    TextEdit {
        id: edit
        property bool solid: true
        width: parent.width
        text: field.shownText
        textFormat: TextEdit.PlainText
        wrapMode: TextEdit.WrapAtWordBoundaryOrAnywhere
        readOnly: true
        activeFocusOnPress: false
        persistentSelection: true
        selectByMouse: false
        color: theme.foreground
        selectionColor: solid ? theme.accent : Qt.alpha(theme.accent, 0.35)
        selectedTextColor: solid ? theme.accentForeground : theme.foreground
        Accessible.ignored: true
        onTextChanged: field.draw()
        onContentSizeChanged: field.draw()
        onWidthChanged: field.draw()
    }
    MouseArea {
        anchors.fill: parent
        preventStealing: true // or a drag would scroll
        cursorShape: Qt.IBeamCursor

        // The character under the mouse, not the nearest gap between two.
        function under(mouse) {
            const nearest = edit.positionAt(mouse.x, mouse.y)
            const at = edit.positionToRectangle(nearest)
            return nearest > 0 && at.x > mouse.x && at.y <= mouse.y ? nearest - 1 : nearest
        }
        onPressed: mouse => field.pointAt(under(mouse), false)
        onPositionChanged: mouse => {
            const at = under(mouse)
            if (at !== field.cursorStart)
                field.pointAt(at, true)
        }
    }
}
