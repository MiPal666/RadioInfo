import QtQuick 2.0
import Sailfish.Silica 1.0

// Explicit plain text for external names, without treating markup as HTML.
Item {
    property alias label: keyLabel.text
    property alias value: valueLabel.text
    width: parent.width
    height: Math.max(Theme.itemSizeExtraSmall, Math.max(keyLabel.height, valueLabel.height) + 2 * Theme.paddingSmall)
    Row {
        x: Theme.horizontalPageMargin
        width: parent.width - 2 * Theme.horizontalPageMargin
        spacing: Theme.paddingSmall
        anchors.verticalCenter: parent.verticalCenter
        Label {
            id: keyLabel
            width: (parent.width - parent.spacing) / 2
            horizontalAlignment: Text.AlignRight
            textFormat: Text.PlainText
            color: Theme.secondaryHighlightColor
            font.pixelSize: Theme.fontSizeSmall
            wrapMode: Text.Wrap
        }
        Label {
            id: valueLabel
            width: parent.width - keyLabel.width - parent.spacing
            textFormat: Text.PlainText
            horizontalAlignment: Text.AlignLeft
            color: Theme.highlightColor
            wrapMode: Text.WrapAnywhere
            font.pixelSize: Theme.fontSizeSmall
        }
    }
}
