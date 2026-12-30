import QtQuick

// 小按钮：primary（玉青实底）/ 普通（浅底描边）/ quiet（透明文字按钮）
Rectangle {
    id: root
    property string text: ""
    property bool primary: false
    property bool quiet: false
    signal clicked()

    implicitWidth: label.implicitWidth + 26
    implicitHeight: 30
    radius: 5

    color: primary ? (mouse.pressed ? "#0B6A5F" : Theme.jade)
                   : quiet ? (mouse.containsMouse ? "#E4F0EA" : "transparent")
                           : (mouse.containsMouse ? "#EFF6F2" : "#FBFDFC")
    border.width: quiet ? 0 : 1
    border.color: primary ? Theme.jade : Theme.line2

    Text {
        id: label
        anchors.centerIn: parent
        text: root.text
        font.family: Theme.fontSans
        font.pixelSize: 12
        color: root.primary ? "#F4FBF8" : (root.quiet ? Theme.jade : Theme.ink2)
    }

    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: root.clicked()
    }
}
