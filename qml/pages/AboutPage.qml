import QtQuick 2.6
import Sailfish.Silica 1.0

Page {
    SilicaFlickable {
        anchors.fill: parent
        contentHeight: content.height + Theme.paddingLarge

        Column {
            id: content
            width: parent.width
            spacing: Theme.paddingMedium

            PageHeader { title: qsTr("About") }
            Image {
                anchors.horizontalCenter: parent.horizontalCenter
                width: Math.min(parent.width - 2 * Theme.horizontalPageMargin, Theme.itemSizeHuge * 1.4)
                height: width
                source: "../harbour-felisradioinfo.png"
                fillMode: Image.PreserveAspectFit
                smooth: true
            }
            SectionHeader { text: "FelisRadioInfo" }
            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * x
                text: qsTr("Version %1").arg(appVersion)
                font.pixelSize: Theme.fontSizeSmall
            }
            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * x
                text: qsTr("A native Sailfish OS diagnostic application for displaying detailed information about mobile networks and Wi-Fi connections.")
                wrapMode: Text.Wrap
                font.pixelSize: Theme.fontSizeSmall
            }
            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * x
                text: qsTr("Created by Michal with the assistance of Klára (AI).")
                wrapMode: Text.Wrap
                font.pixelSize: Theme.fontSizeSmall
            }
            Button {
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("Source code on GitHub")
                onClicked: Qt.openUrlExternally("https://github.com/MiPal666/RadioInfo")
            }
            Button {
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("More Felis applications")
                onClicked: Qt.openUrlExternally("https://apps.feliscatus.cz")
            }
            SectionHeader { text: qsTr("Privacy and system access") }
            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * x
                text: qsTr("All diagnostic data is read locally. The app has no telemetry and does not send collected values anywhere. Normal launches use Sailjail with access to local network diagnostic tools and the system network services.")
                wrapMode: Text.Wrap
                font.pixelSize: Theme.fontSizeSmall
            }
            SectionHeader { text: qsTr("License") }
            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * x
                text: qsTr("This application is free software under the GNU General Public License, version 3 or any later version (GPL-3.0-or-later). It is provided without warranty.")
                wrapMode: Text.Wrap
                font.pixelSize: Theme.fontSizeSmall
            }
            Button {
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("GNU GPL v3")
                onClicked: Qt.openUrlExternally("https://www.gnu.org/licenses/gpl-3.0.html")
            }
        }
        VerticalScrollDecorator {}
    }
}
