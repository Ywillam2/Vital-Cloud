import QtQuick
import QtQuick.Layouts

// 顶栏：品牌 | 设备号 | 云端连接状态
Item {
    id: root
    property string deviceId: "device001"
    property bool cloudOk: false
    property string apiBase: "http://127.0.0.1:8080"

    height: 46

    Rectangle { anchors.fill: parent; color: "#F3F8F5" }
    Rectangle {
        anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom
        height: 1; color: Theme.line
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 28
        anchors.rightMargin: 28
        spacing: 10

        Text {
            text: "呼吸监护"
            font.family: Theme.fontSerif
            font.pixelSize: 20
            font.bold: true
            font.letterSpacing: 2.8
            color: Theme.ink
            Layout.alignment: Qt.AlignVCenter
        }
        Text {
            text: "vital-cloud · 上位机"
            font.family: Theme.fontSans
            font.pixelSize: 11
            color: Theme.ink3
            Layout.alignment: Qt.AlignVCenter
        }

        Item { Layout.fillWidth: true }

        // 设备号胶囊
        Rectangle {
            Layout.preferredWidth: devText.implicitWidth + 26
            Layout.preferredHeight: 28
            Layout.alignment: Qt.AlignVCenter
            radius: 14
            color: "#FBFDFC"
            border.color: Theme.line2
            border.width: 1

            Text {
                id: devText
                anchors.centerIn: parent
                text: root.deviceId + "  ▾"
                font.family: Theme.fontSans
                font.pixelSize: 12
                font.bold: true
                color: Theme.ink
            }
        }

        Item { Layout.fillWidth: true }

        // 云端状态
        Rectangle {
            width: 6; height: 6; radius: 3
            color: root.cloudOk ? Theme.jade : Theme.crimson
            Layout.alignment: Qt.AlignVCenter
        }
        Text {
            text: root.cloudOk ? "云端已连接" : "云端未连接"
            font.family: Theme.fontSans
            font.pixelSize: 12
            color: root.cloudOk ? Theme.jade : Theme.crimson
            Layout.alignment: Qt.AlignVCenter
        }
        Text {
            text: root.apiBase.replace(/^https?:\/\//, "")
            font.family: Theme.fontNum
            font.pixelSize: 12
            color: Theme.ink3
            Layout.alignment: Qt.AlignVCenter
        }
    }
}
