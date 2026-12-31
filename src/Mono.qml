import QtQuick

// The app's one kind of text. Plain, so nothing from a server is taken for markup.
Text {
    font.family: "monospace"
    font.pixelSize: 13
    font.features: { "calt": 0 }
    color: theme.foreground
    textFormat: Text.PlainText
}
