import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Omanta.Runtime

// Breadcrumbs, with Ctrl+L flipping to a plain editable path. Both halves are
// always present; only one is visible, so focus handling stays simple.
FocusScope {
    id: root

    property string path: ""
    property bool editing: false
    // The file chooser has no folder actions to offer.
    property bool showMenu: true

    signal navigateRequested(string target)
    // The kebab at the pill's right end — current-folder actions.
    signal menuRequested()

    // The leading glyph names the kind of place, Nautilus-50-style.
    readonly property string placeIcon: {
        const p = root.path;
        if (p.indexOf("trash:") === 0) return "user-trash";
        if (p.indexOf("recent:") === 0) return "document-open-recent";
        if (p.indexOf("starred:") === 0) return "starred";
        if (p.indexOf("://") >= 0) return "network-server";
        const home = Platform.homePath();
        if (p === home || p.indexOf(home + "/") === 0) return "user-home";
        return "drive-harddisk";
    }

    implicitHeight: Math.max(32, Math.round(32 * Colors.textScale))

    function beginEditing() {
        editing = true;
        editor.text = root.path;
        editor.selectAll();
        editor.forceActiveFocus();
    }

    // The file chooser's "start typing a path": "/" or "~" in the file list
    // opens the editor holding just that, cursor after it.
    function beginTyping(text) {
        editing = true;
        editor.text = text;
        editor.cursorPosition = text.length;
        editor.forceActiveFocus();
    }

    function cancelEditing() {
        editing = false;
        crumbFlick.forceActiveFocus();
    }

    Rectangle {
        anchors.fill: parent
        radius: Colors.radius
        color: Colors.window
        border.color: root.editing ? Colors.accent : Colors.border
        border.width: 1
    }

    // GitHub #10: a click on the pill's empty space types a path, as in
    // Nautilus. Starred, Recent and the like are one crumb and nearly all
    // empty space, so without this the bar looked read-only there. This one
    // covers the glyph end; the crumb strip has its own below.
    MouseArea {
        anchors.fill: parent
        visible: !root.editing
        cursorShape: Qt.IBeamCursor
        onClicked: root.beginEditing()
    }

    Image {
        id: placeGlyph

        anchors.left: parent.left
        anchors.leftMargin: 9
        anchors.verticalCenter: parent.verticalCenter
        width: 14
        height: 14
        sourceSize: Qt.size(28, 28)
        visible: !root.editing
        source: Colors.tint("image://fileicon/" + root.placeIcon, Colors.text)
    }

    Flickable {
        id: crumbFlick

        anchors.fill: parent
        anchors.leftMargin: 28
        anchors.rightMargin: 28
        visible: !root.editing
        clip: true
        contentWidth: crumbRow.width
        flickableDirection: Flickable.HorizontalFlick
        boundsBehavior: Flickable.StopAtBounds

        // Keep the deepest crumb in view: that is the one the user is in.
        onContentWidthChanged: contentX = Math.max(0, contentWidth - width)

        // The flickable takes presses over its whole width, so the empty
        // space after the crumbs needs its own edit trigger.
        MouseArea {
            objectName: "pathBarBlank"
            width: Math.max(crumbFlick.width, crumbRow.width)
            height: crumbFlick.height
            cursorShape: Qt.IBeamCursor
            onClicked: root.beginEditing()
        }

        Row {
            id: crumbRow
            height: crumbFlick.height
            spacing: 0

            Repeater {
                id: crumbs

                model: Platform.pathCrumbs(root.path)

                delegate: Row {
                    required property var modelData
                    required property int index

                    height: crumbRow.height

                    Text {
                        textFormat: Text.PlainText
                        anchors.verticalCenter: parent.verticalCenter
                        visible: index > 0
                        text: "/"
                        color: Colors.textDim
                        font.pixelSize: Colors.sp(13)
                        leftPadding: 2
                        rightPadding: 2
                    }

                    Rectangle {
                        height: 24
                        width: crumbLabel.width + 14
                        anchors.verticalCenter: parent.verticalCenter
                        radius: 4
                        color: crumbMouse.containsMouse ? Colors.hover : "transparent"

                        Text {
                            textFormat: Text.PlainText
                            id: crumbLabel
                            anchors.centerIn: parent
                            text: modelData.label
                            // The Repeater already knows how many crumbs there
                            // are; asking Platform again would re-walk the whole
                            // path once per crumb, on every re-evaluation.
                            color: index === crumbs.count - 1 ? Colors.text : Colors.textDim
                            font.pixelSize: Colors.sp(13)
                        }

                        MouseArea {
                            id: crumbMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            // The crumb you are in goes nowhere new — edit
                            // instead, as Nautilus does.
                            onClicked: index === crumbs.count - 1
                                ? root.beginEditing()
                                : root.navigateRequested(modelData.path)
                        }
                    }
                }
            }
        }
    }

    Rectangle {
        id: kebab

        anchors.right: parent.right
        anchors.rightMargin: 5
        anchors.verticalCenter: parent.verticalCenter
        width: 22
        height: 24
        radius: 4
        visible: !root.editing && root.showMenu
        color: kebabMouse.containsMouse ? Colors.hover : "transparent"

        // Three drawn dots rather than "\u22ee": the font glyph's dots snap
        // to the pixel grid one by one and come out unevenly spaced.
        Column {
            anchors.centerIn: parent
            spacing: 2

            Repeater {
                model: 3

                Rectangle {
                    width: 3
                    height: 3
                    radius: 1.5
                    color: Colors.text
                }
            }
        }

        MouseArea {
            id: kebabMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: root.menuRequested()
        }
    }

    TextField {
        id: editor

        anchors.fill: parent
        visible: root.editing
        color: Colors.text
        font.pixelSize: Colors.sp(13)
        leftPadding: 10
        background: null
        selectByMouse: true

        onAccepted: {
            root.editing = false;
            // "~/Documents" and "../src" are what people actually type.
            root.navigateRequested(Platform.resolvePath(text, root.path));
        }

        Keys.onEscapePressed: root.cancelEditing()
        onActiveFocusChanged: if (!activeFocus && root.editing) root.cancelEditing()
    }
}
