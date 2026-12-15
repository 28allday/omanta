pragma Singleton

import QtQuick
import Omanta.Runtime

// One place for every colour. When the active Omarchy theme's colors.toml is
// present, all roles come from it — omanta then matches the terminal, the
// bar and every other themed surface, and follows `omarchy theme set` live.
// Without it (non-Omarchy system), the built-in palette below tracks the
// portal's light/dark setting instead.
QtObject {
    readonly property bool dark: Theme.darkMode
    readonly property bool themed: Theme.hasThemeColors

    // The two big surfaces carry the background-opacity preference, the way a
    // terminal's background_opacity works: the backdrop goes translucent while
    // text, icons and controls stay fully opaque.
    // The file chooser sets this: it floats over another app's window, whose
    // content must not show through the list.
    property bool solid: false
    readonly property real surfaceAlpha: solid ? 1 : Settings.backgroundOpacity
    readonly property color window: Qt.alpha(themed ? Theme.windowColor : (dark ? "#101010" : "#fbfbfb"), surfaceAlpha)
    readonly property color chrome: Qt.alpha(themed ? Theme.chromeColor : (dark ? "#161616" : "#f0f0f0"), surfaceAlpha)
    readonly property color border: themed ? Theme.borderColor : (dark ? "#2a2a2a" : "#dcdcdc")

    readonly property color text: themed ? Theme.textColor : (dark ? "#eeeeee" : "#1c1c1c")
    readonly property color textDim: themed ? Theme.textDimColor : (dark ? "#8a8a8a" : "#6b6b6b")

    readonly property color accent: themed ? Theme.accentColor : (dark ? "#7aa2f7" : "#3457d5")
    readonly property color selection: themed ? Theme.selectionColor : (dark ? "#2c3a5a" : "#d3e0ff")
    // What a label sitting on the selection colour must be drawn in — the
    // built-in selections are mid-tones the normal text reads fine on.
    readonly property color selectionText: themed ? Theme.selectionTextColor : (dark ? "#eeeeee" : "#1c1c1c")
    // The theme's own hover tone, carrying the same opacity as the surfaces
    // it sits on — solid, it read as a foreign block on a translucent window.
    readonly property color hover: Qt.alpha(themed ? Theme.hoverColor : (dark ? "#1e1e1e" : "#eaeaea"), surfaceAlpha)

    readonly property color error: themed ? Theme.errorColor : "#f7768e"

    readonly property real textScale: Theme.textScale
    // Scale a base pixel font size with the desktop text-scaling-factor.
    // Exact identity at textScale === 1.0.
    function sp(px) { return Math.max(8, Math.round(px * textScale)); }

    readonly property int radius: 6
    readonly property int rowHeight: Math.round(30 * textScale)

    // Ask the icon provider for the flat theme-coloured glyph instead of the
    // GTK theme icon. The colour rides the URL (minus its '#', which a URL
    // would read as a fragment), so theme switches and selection changes
    // re-render through ordinary bindings.
    function tint(iconSource, color) {
        return iconSource + "?c=" + String(color).substring(1);
    }

    // File-view folders have a front panel and optional location emblem;
    // navigation/chrome continue to use the compact monochrome symbols.
    // With the system-icons preference, no colour is passed, so the provider
    // returns the icon theme's own artwork for the file's GIO icon names.
    function fileIcon(iconSource, color, iconSize) {
        if (Settings.useSystemIcons)
            return iconSource;
        // The provider receives physical pixels. Choose detail from the
        // logical size so a 16px icon stays simple on a high-DPI screen too.
        return tint(iconSource, color) + "&style=content&detail="
            + (iconSize >= 24 ? "full" : "simple");
    }
}
