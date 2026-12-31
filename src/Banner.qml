import QtQuick

Mono {
    property real available // width

    color: theme.ink
    font.pixelSize: Math.max(6, Math.min(15, (available - 8) / 30))
    text: " ██████╗ ██████╗ ███████╗███████╗███████╗██████╗ \n██╔════╝██╔═══██╗██╔════╝██╔════╝██╔════╝██╔══██╗\n██║     ██║   ██║█████╗  █████╗  █████╗  ██████╔╝\n██║     ██║   ██║██╔══╝  ██╔══╝  ██╔══╝  ██╔══██╗\n╚██████╗╚██████╔╝██║     ██║     ███████╗██║  ██║\n ╚═════╝ ╚═════╝ ╚═╝     ╚═╝     ╚══════╝╚═╝  ╚═╝"
    // Block letters, not words: they don't turn around in Arabic.
    horizontalAlignment: Text.AlignLeft
    LayoutMirroring.enabled: false
}
