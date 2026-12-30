import QtQuick
import QtQuick.Layouts

// 状态带：患者状态大字 + 右侧设备事实 + 底部呼吸线
Rectangle {
    id: root
    property string healthState: "healthy"   // healthy / warning / danger
    property string stateWord: "健康"
    property string note: ""
    property var facts: []
    property int breathPeriodMs: 4000

    height: 128
    color: healthState === "warning" ? "#4C3813"
         : healthState === "danger" ? "#4A1E27"
         : Theme.pine
    Behavior on color { ColorAnimation { duration: 300 } }

    // 呼吸线：周期跟着当前呼吸率走（一行一个来回 = 一次呼吸），唯一的动效
    Canvas {
        id: wave
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 32
        opacity: 0.55
        antialiasing: true

        property real phase: 0
        property color waveColor: root.healthState === "warning" ? "#D8AE5B"
                                : root.healthState === "danger" ? "#DD9AA2"
                                : Theme.jadeBright

        NumberAnimation on phase {
            from: 0
            to: Math.PI * 2
            duration: root.breathPeriodMs
            loops: Animation.Infinite
        }
        onPhaseChanged: requestPaint()
        onWidthChanged: requestPaint()
        onWaveColorChanged: requestPaint()

        onPaint: {
            var ctx = getContext("2d");
            ctx.clearRect(0, 0, width, height);
            ctx.strokeStyle = waveColor;
            ctx.lineWidth = 1.4;
            ctx.beginPath();
            var period = 320;   // 1280 宽下 4 个来回
            var amp = 5;
            var mid = height - 14;
            for (var x = 0; x <= width; x += 4) {
                var y = mid + amp * Math.sin(x / period * Math.PI * 2 + phase);
                if (x === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
            }
            ctx.stroke();
        }
    }

    // 左：患者状态（竖排小字 + 大字 + 说明）
    RowLayout {
        anchors.left: parent.left
        anchors.leftMargin: 32
        anchors.verticalCenter: parent.verticalCenter
        spacing: 18

        Text {
            text: "患\n者\n状\n态"
            font.family: Theme.fontSans
            font.pixelSize: 11
            lineHeight: 1.3
            color: Qt.rgba(226 / 255, 243 / 255, 237 / 255, 0.5)
            Layout.alignment: Qt.AlignVCenter
        }

        Text {
            id: stateWordText
            text: root.stateWord
            font.family: Theme.fontSerif
            font.pixelSize: 66
            font.bold: true
            font.letterSpacing: 8
            color: "#F3FAF7"
            Layout.alignment: Qt.AlignVCenter
        }

        Text {
            text: root.note
            font.family: Theme.fontSans
            font.pixelSize: 13
            color: Qt.rgba(226 / 255, 243 / 255, 237 / 255, 0.68)
            Layout.alignment: Qt.AlignBottom
            Layout.bottomMargin: 1
        }
    }

    // 右：设备事实（连接 / 佩戴 / 电量 / 最后数据）
    RowLayout {
        anchors.right: parent.right
        anchors.rightMargin: 32
        anchors.verticalCenter: parent.verticalCenter
        spacing: 30

        Repeater {
            model: root.facts
            delegate: Column {
                spacing: 3
                Text {
                    text: modelData.k
                    font.family: Theme.fontSans
                    font.pixelSize: 11
                    font.letterSpacing: 0.6
                    color: Qt.rgba(226 / 255, 243 / 255, 237 / 255, 0.45)
                }
                Text {
                    text: modelData.v
                    font.family: Theme.fontSans
                    font.pixelSize: 15
                    color: modelData.tone === "warn" ? "#F0C56A"
                         : modelData.tone === "bad" ? "#F5A4AC"
                         : "#EAF5F0"
                }
            }
        }
    }
}
