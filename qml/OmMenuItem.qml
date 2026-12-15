import QtQuick
import QtQuick.Controls

// A row in an OmMenu: the theme's hover tone, theme text colours, optional
// leading app icon (Open With), and padding for checkmarks / submenu arrows.
MenuItem {
    id: control

    implicitHeight: Colors.rowHeight
    leftPadding: 10
    rightPadding: 10

    background: Rectangle {
        radius: 4
        color: control.highlighted && control.enabled ? Colors.hover : "transparent"
    }

    contentItem: Item {
        readonly property alias color: label.color
        readonly property bool hasIcon: control.icon.source.toString() !== ""
        readonly property real leadPad: control.checkable && control.indicator
                                        ? control.indicator.width + control.spacing : 0
        readonly property real trailPad: control.subMenu && control.arrow
                                         ? control.arrow.width + control.spacing : 0

        implicitWidth: leadPad + (hasIcon ? 24 : 0) + label.implicitWidth + trailPad
        implicitHeight: Math.max(label.implicitHeight, hasIcon ? 16 : 0)

        Image {
            visible: parent.hasIcon
            x: parent.leadPad
            anchors.verticalCenter: parent.verticalCenter
            width: 16
            height: 16
            sourceSize: Qt.size(16, 16)
            source: control.icon.source
            opacity: control.enabled ? 1 : 0.45
        }

        Text {
            id: label
            textFormat: Text.PlainText
            anchors.left: parent.left
            anchors.leftMargin: parent.leadPad + (parent.hasIcon ? 24 : 0)
            anchors.right: parent.right
            anchors.rightMargin: parent.trailPad
            anchors.verticalCenter: parent.verticalCenter
            text: control.text
            color: control.enabled ? Colors.text : Colors.textDim
            font.pixelSize: Colors.sp(13)
            font.bold: control.font.bold
            elide: Text.ElideRight
            verticalAlignment: Text.AlignVCenter
        }
    }
}
