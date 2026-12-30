pragma Singleton
import QtQuick

// 设计 token —— 与 docs/design/上位机UI设计-v1.html 的 :root 一一对应
QtObject {
    // 颜色
    readonly property color paper: "#EDF2EE"
    readonly property color paper2: "#E4EDE8"
    readonly property color ink: "#142E2B"
    readonly property color ink2: "#3C5652"
    readonly property color ink3: "#6F8580"
    readonly property color line: "#D2DFD9"
    readonly property color line2: "#BCCDC7"
    readonly property color pine: "#0C3B36"
    readonly property color jade: "#0E7A6C"
    readonly property color jadeBright: "#6FD3BC"
    readonly property color amber: "#A8741A"
    readonly property color amberBg: "#F4E8CE"
    readonly property color crimson: "#A5454E"
    readonly property color crimsonBg: "#F4DEE0"

    // 字体（Windows 自带）：宋体 / 微软雅黑 / Bahnschrift
    readonly property string fontSerif: "SimSun"
    readonly property string fontSans: "Microsoft YaHei"
    readonly property string fontNum: "Bahnschrift"
}
