import QtQuick
import QtQuick.Controls
import Omanta.Runtime

// Flat square button. Deliberately not a Controls Button — those carry a style
// that fights the rest of the chrome.
Item {
    id: root

    property string symbol: ""
    // Unicode glyphs vary wildly in em coverage ("▾" is a speck at any size);
    // buttons whose symbol misbehaves at 15px set their own.
    property int symbolSize: 15
    // Marks with no decent Unicode codepoint render through the icon
    // provider's flat SVG glyphs instead; set to a glyphForName key.
    property string glyph: ""
    property string tip: ""
    // Toggled-on look (e.g. the search button while the bar is open).
    property bool active: false

    // `enabled` is Item's own property — redeclaring it shadows the base and
    // stops it disabling the MouseArea for us.
    signal triggered()

    implicitWidth: 32
    implicitHeight: 32

    Rectangle {
        anchors.fill: parent
        anchors.margins: 2
        radius: 4
        color: root.active ? Colors.selection
             : mouse.containsMouse && root.enabled ? Colors.hover : "transparent"
    }

    Text {
        textFormat: Text.PlainText
        anchors.centerIn: parent
        visible: root.glyph === ""
        text: root.symbol
        color: root.active ? Colors.selectionText
             : root.enabled ? Colors.text : Colors.textDim
        opacity: root.enabled ? 1.0 : 0.4
        font.pixelSize: root.symbolSize
    }

    Image {
        anchors.centerIn: parent
        visible: root.glyph !== ""
        width: 16
        height: 16
        // The provider already receives physical pixels (sourceSize is
        // scaled by the screen's ratio), so ask for exactly the shown size —
        // 32 here was drawn at 2x and shrunk, softening every edge.
        sourceSize: Qt.size(16, 16)
        source: root.glyph === "" ? ""
              : Colors.tint("image://fileicon/" + root.glyph,
                            root.active ? Colors.selectionText
                                        : root.enabled ? Colors.text : Colors.textDim)
        opacity: root.enabled ? 1.0 : 0.4
    }

    MouseArea {
        id: mouse

        anchors.fill: parent
        hoverEnabled: true
        cursorShape: root.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
        onClicked: {
            root.tipDismissed = true;
            if (root.enabled)
                root.triggered();
        }
        onContainsMouseChanged: if (!containsMouse) root.tipDismissed = false
    }

    // A click dismisses the tip until the pointer leaves, so it never sits
    // on top of the menu or popover the button just opened.
    property bool tipDismissed: false

    OmToolTip {
        visible: mouse.containsMouse && root.tip !== "" && !root.tipDismissed
        text: root.tip
    }
}
