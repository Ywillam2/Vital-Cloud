import QtQuick
import QtQuick.Layouts

// 一个读数位：名称 + 大数字 + 个人阈值刻度带（下限 — 当前点 — 上限）
Item {
    id: root
    property string name: ""
    property string code: ""
    property string unit: ""
    property var value: null
    property var lo: null
    property var hi: null
    property real minVal: 0
    property real maxVal: 100
    property string tone: ""      // "" / "warn" / "bad"
    property int dec: 0
    property bool dividerLeft: false

    implicitHeight: 124

    function frac(v) {
        if (v === null || v === undefined) return 0;
        var t = (v - minVal) / (maxVal - minVal);
        if (t < 0) return 0;
        if (t > 1) return 1;
        return t;
    }

    Rectangle {
        visible: root.dividerLeft
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: 1
        color: Theme.line
    }

    Item {
        id: inner
        anchors.fill: parent
        anchors.leftMargin: root.dividerLeft ? 16 : 0
        anchors.rightMargin: 14

        RowLayout {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            spacing: 6

            Text {
                text: root.name
                font.family: Theme.fontSans
                font.pixelSize: 13
                color: Theme.ink2
            }
            Item { Layout.fillWidth: true }
            Text {
                text: root.code
                font.family: Theme.fontSans
                font.pixelSize: 10
                color: Theme.ink3
            }
        }

        Text {
            id: num
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.topMargin: 20
            text: root.value === null || root.value === undefined ? "—"
                  : (root.dec > 0 ? Number(root.value).toFixed(root.dec) : String(Math.round(root.value)))
            font.family: Theme.fontNum
            font.pixelSize: 58
            font.weight: Font.Medium
            color: root.tone === "bad" ? Theme.crimson : root.tone === "warn" ? Theme.amber : Theme.ink
        }

        Text {
            anchors.left: num.right
            anchors.leftMargin: 5
            anchors.bottom: num.bottom
            anchors.bottomMargin: 14
            text: root.unit
            font.family: Theme.fontSans
            font.pixelSize: 15
            color: Theme.ink3
        }

        // 个人阈值刻度带
        Item {
            id: ruler
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 22
            height: 18
            visible: root.lo !== null && root.lo !== undefined && root.hi !== null && root.hi !== undefined

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                height: 2
                color: "#C8D7D1"
            }
            Rectangle {
                height: 8
                radius: 4
                y: (parent.height - height) / 2
                x: parent.width * root.frac(root.lo)
                width: parent.width * Math.max(0, root.frac(root.hi) - root.frac(root.lo))
                color: Qt.rgba(14 / 255, 122 / 255, 108 / 255, 0.18)
            }
            Rectangle {
                visible: root.value !== null && root.value !== undefined
                width: 10
                height: 10
                radius: 5
                border.width: 2
                border.color: Theme.paper
                color: root.tone === "bad" ? Theme.crimson : root.tone === "warn" ? Theme.amber : Theme.jade
                y: (parent.height - height) / 2
                x: parent.width * root.frac(root.value) - width / 2
            }
        }

        RowLayout {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            spacing: 0

            Text {
                text: root.lo === null || root.lo === undefined ? "" : String(root.lo)
                font.family: Theme.fontNum
                font.pixelSize: 11
                color: Theme.ink3
            }
            Item { Layout.fillWidth: true }
            Text {
                text: root.lo === null || root.lo === undefined ? "" : "个人阈值"
                font.family: Theme.fontSans
                font.pixelSize: 10
                color: "#86998F"
            }
            Item { Layout.fillWidth: true }
            Text {
                text: root.hi === null || root.hi === undefined ? "" : String(root.hi)
                font.family: Theme.fontNum
                font.pixelSize: 11
                color: Theme.ink3
            }
        }
    }
}
