import QtQuick
import QtQuick.Layouts

// vital-desktop · 照护端上位机（Qt Quick）
// 设计稿：docs/design/上位机UI设计-v1.html
// 数据：vital-cloud 的 HTTP 接口（默认 http://127.0.0.1:8080），2 秒轮询一次
Window {
    id: window

    width: 1280
    height: 800
    minimumWidth: 1100
    minimumHeight: 700
    visible: true
    title: "呼吸监护 · 上位机"
    color: Theme.paper

    // ---- 由 main.cpp 通过命令行参数传进来（context property）----
    property string apiBase: initialApiBase
    property string deviceId: initialDevice

    // ---- 云端数据（每次 refresh 整包替换，触发绑定刷新）----
    property var devices: []
    property var latest: ({})
    property var alerts: []
    property var baselines: []
    property var commands: []
    property var history: []
    property bool cloudOk: false
    property string activeMetric: "spo2"

    // ================= 派生数据 =================

    readonly property var device: {
        for (var i = 0; i < devices.length; ++i)
            if (devices[i].deviceId === deviceId) return devices[i];
        return ({});
    }

    readonly property var unackedAlerts: alerts.filter(function(a) { return !a.acknowledged; })
    readonly property var topAlert: unackedAlerts.length > 0 ? unackedAlerts[0] : null

    readonly property var vitalDefs: [
        { key: "spo2", name: "血氧饱和度", short: "血氧", code: "SpO₂",  unit: "%",    dec: 0, min: 85, max: 100 },
        { key: "hr",   name: "心率",       short: "心率", code: "HR",    unit: "bpm",  dec: 0, min: 40, max: 120 },
        { key: "temp", name: "体温",       short: "体温", code: "Temp",  unit: "℃",   dec: 1, min: 35, max: 40 },
        { key: "resp", name: "呼吸",       short: "呼吸", code: "Resp",  unit: "次/分", dec: 0, min: 5,  max: 30 }
    ]

    function lookupBaseline(metric) {
        for (var i = 0; i < baselines.length; ++i)
            if (baselines[i].metric === metric) return baselines[i];
        return null;
    }

    function metricDef(metric) {
        for (var i = 0; i < vitalDefs.length; ++i)
            if (vitalDefs[i].key === metric) return vitalDefs[i];
        return vitalDefs[0];
    }

    function formatTime(sec) {
        if (sec === undefined || sec === null) return "";
        var d = new Date(sec * 1000);
        function p(n) { return n < 10 ? "0" + n : "" + n; }
        return p(d.getHours()) + ":" + p(d.getMinutes()) + ":" + p(d.getSeconds());
    }

    // 四个读数：value 来自 latest，阈值的上下限来自 /api/baseline
    readonly property var vitalsModel: {
        var out = [];
        for (var i = 0; i < vitalDefs.length; ++i) {
            var d = vitalDefs[i];
            var v = latest ? latest[d.key] : null;
            if (v === undefined) v = null;
            var b = lookupBaseline(d.key);
            var lo = b ? b.lowLimit : null;
            var hi = b ? b.highLimit : null;
            var tone = "";
            if (v !== null && lo !== null && hi !== null && (v < lo || v > hi))
                tone = device.health === "danger" ? "bad" : "warn";
            out.push({ key: d.key, name: d.name, code: d.code, unit: d.unit, dec: d.dec,
                       min: d.min, max: d.max, value: v, lo: lo, hi: hi, tone: tone });
        }
        return out;
    }

    readonly property string heroHealth: device.health ? device.health : ""
    readonly property string heroStateWord: device.healthText ? device.healthText : "—"

    readonly property string heroNote: {
        if (device.deviceId === undefined) return "还没有收到设备数据";
        if (device.stale) return "设备 " + (device.dataAgeSec || 0) + " 秒没有数据，可能需要检修";
        if (device.hwState === "finger_off") return "设备未佩戴，已暂停采样";
        if (device.hwState === "sensor_fault") return "传感器故障";
        if (unackedAlerts.length > 0) return unackedAlerts.length + " 条未确认预警";
        return "没有未确认的预警";
    }

    readonly property var heroFacts: {
        var dev = device;
        var out = [];

        var online = dev.online === true ? "在线" : dev.online === false ? "离线" : "—";
        out.push({ k: "连接", v: online, tone: dev.online === false ? "bad" : "" });

        var wear = "—", wearTone = "";
        if (dev.hwState === "ok") wear = "佩戴中";
        else if (dev.hwState === "finger_off") { wear = "未佩戴"; wearTone = "warn"; }
        else if (dev.hwState === "sensor_fault") { wear = "传感器故障"; wearTone = "warn"; }
        out.push({ k: "佩戴", v: wear, tone: wearTone });

        out.push({ k: "电量",
                   v: (latest && latest.battery !== undefined && latest.battery !== null) ? latest.battery + "%" : "—",
                   tone: "" });

        var age = dev.dataAgeSec;
        var ageText = (age === undefined || age === null) ? "—" : (age <= 1 ? "1 秒前" : age + " 秒前");
        out.push({ k: "最后数据", v: ageText, tone: dev.stale ? "bad" : "" });

        return out;
    }

    // 采样间隔：从 history 里相邻两条的 ts 差估出来（默认 1 秒）
    function samplingIntervalText() {
        if (history && history.length >= 2) {
            var n = history.length;
            var dt = history[n - 1].ts - history[n - 2].ts;
            if (dt > 0) return dt + " 秒";
        }
        return "—";
    }

    readonly property var deviceFacts: {
        var dev = device;
        var out = [];

        out.push({ k: "在线", v: dev.online === true ? "在线" : dev.online === false ? "离线" : "—",
                   tone: dev.online === false ? "bad" : "" });

        var wear = "—", wearTone = "";
        if (dev.hwState === "ok") wear = "佩戴中";
        else if (dev.hwState === "finger_off") { wear = "未佩戴"; wearTone = "warn"; }
        else if (dev.hwState === "sensor_fault") { wear = "传感器故障"; wearTone = "warn"; }
        out.push({ k: "佩戴", v: wear, tone: wearTone });

        out.push({ k: "电量",
                   v: (latest && latest.battery !== undefined && latest.battery !== null) ? latest.battery + "%" : "—",
                   tone: "" });

        var age = dev.dataAgeSec;
        out.push({ k: "最后数据",
                   v: (age === undefined || age === null) ? "—" : (age <= 1 ? "1 秒前" : age + " 秒前"),
                   tone: dev.stale ? "bad" : "" });

        out.push({ k: "采样间隔", v: samplingIntervalText(), tone: "" });
        out.push({ k: "检修提示", v: dev.stale ? "需要检修" : "无", tone: dev.stale ? "bad" : "" });

        return out;
    }

    readonly property string ackedNote: {
        var names = { hr: "心率", spo2: "血氧", resp: "呼吸", temp: "体温" };
        for (var i = 0; i < alerts.length; ++i) {
            if (alerts[i].acknowledged) {
                var a = alerts[i];
                return "已确认：" + formatTime(a.ts) + " " + (names[a.metric] || a.metric) + "（" + a.levelText + "）";
            }
        }
        return "";
    }

    // ---- 趋势图数据（当前选中的指标）----
    readonly property var chartSeries: {
        var out = [];
        for (var i = 0; i < history.length; ++i) {
            var v = history[i][activeMetric];
            if (v !== undefined && v !== null) out.push(v);
        }
        return out;
    }

    readonly property var chartBounds: {
        var def = metricDef(activeMetric);
        var s = chartSeries;
        var mn = def.min, mx = def.max;
        if (s.length > 0) {           // 有数据就按数据 + 阈值带收紧，线不会挤在一条缝里
            mn = s[0]; mx = s[0];
            for (var i = 1; i < s.length; ++i) {
                if (s[i] < mn) mn = s[i];
                if (s[i] > mx) mx = s[i];
            }
        }
        var b = lookupBaseline(activeMetric);
        if (b) {
            if (b.lowLimit < mn) mn = b.lowLimit;
            if (b.highLimit > mx) mx = b.highLimit;
        }
        var pad = Math.max(0.5, (mx - mn) * 0.12);
        return { min: mn - pad, max: mx + pad };
    }

    readonly property var chartLo: { var b = lookupBaseline(activeMetric); return b ? b.lowLimit : null; }
    readonly property var chartHi: { var b = lookupBaseline(activeMetric); return b ? b.highLimit : null; }

    readonly property real chartSpanMinutes: {
        if (history.length < 2) return 0;
        return (history[history.length - 1].ts - history[0].ts) / 60;
    }
    readonly property string chartLeftLabel: chartSpanMinutes >= 1 ? Math.round(chartSpanMinutes) + " 分钟前" : ""
    readonly property string chartMidLabel: chartSpanMinutes >= 2 ? Math.round(chartSpanMinutes / 2) + " 分钟前" : ""

    readonly property string chartMeta: {
        var b = lookupBaseline(activeMetric);
        if (!b) return "";
        return "虚线之间 = 个人阈值带 " + b.lowLimit + " – " + b.highLimit + "，圆点 = 当前值";
    }

    // ---- 指令记录（最多显示 6 条）----
    readonly property var commandLogModel: {
        var names = { set_interval: "设定采样间隔", report_now: "立即采样", ping: "检测连接" };
        var out = [];
        for (var i = 0; i < commands.length && i < 6; ++i) {
            var c = commands[i];
            var mark = c.status === "acked" ? "✓"
                     : c.status === "timeout" ? "!"
                     : c.status === "failed" ? "✕" : "…";
            out.push({ name: names[c.type] || c.type, mark: mark,
                       state: c.statusText || c.status,
                       time: formatTime(c.issuedAt), status: c.status });
        }
        return out;
    }

    // ================= 网络（QML 自带 XMLHttpRequest）=================

    function apiGet(path, cb) {
        var xhr = new XMLHttpRequest();
        xhr.onreadystatechange = function() {
            if (xhr.readyState !== XMLHttpRequest.DONE) return;
            if (xhr.status === 200) {
                try { cb(JSON.parse(xhr.responseText)); }
                catch (e) { console.log("响应解析失败 " + path + ": " + e); }
            } else if (path.indexOf("/api/devices") === 0) {
                window.cloudOk = false;
            }
        };
        xhr.open("GET", window.apiBase + path);
        xhr.send();
    }

    function apiPost(path, cb) {
        var xhr = new XMLHttpRequest();
        xhr.onreadystatechange = function() {
            if (xhr.readyState !== XMLHttpRequest.DONE) return;
            if (xhr.status === 200) { if (cb) cb(); }
            else console.log("POST " + path + " 失败：" + xhr.status + " " + xhr.responseText);
        };
        xhr.open("POST", window.apiBase + path);
        xhr.send();
    }

    function refresh() {
        var dev = encodeURIComponent(deviceId);
        apiGet("/api/devices", function(d) { window.cloudOk = true; window.devices = d.devices || []; });
        apiGet("/api/vital/latest?device=" + dev, function(d) { window.latest = d.record || {}; });
        apiGet("/api/alerts?device=" + dev + "&limit=20", function(d) { window.alerts = d.alerts || []; });
        apiGet("/api/baseline?device=" + dev, function(d) { window.baselines = d.baselines || []; });
        apiGet("/api/cmds?device=" + dev + "&limit=6", function(d) { window.commands = d.commands || []; });
        apiGet("/api/vital/history?device=" + dev + "&limit=600", function(d) { window.history = d.records || []; });
    }

    function sendCommand(type) {
        apiPost("/api/cmd?device=" + encodeURIComponent(deviceId) + "&type=" + type,
                function() { refresh(); });
    }

    function setIntervalFromInput() {
        var v = parseInt(intervalInput.text, 10);
        if (isNaN(v) || v < 1 || v > 3600) { intervalInput.text = "1"; return; }
        apiPost("/api/cmd?device=" + encodeURIComponent(deviceId) + "&type=set_interval&interval=" + v,
                function() { refresh(); });
    }

    function ackAlert(id) {
        apiPost("/api/alerts/ack?id=" + id, function() { refresh(); });
    }

    // ================= 界面 =================

    Column {
        anchors.fill: parent
        spacing: 0

        AppBar {
            id: appbar
            width: parent.width
            height: 46
            deviceId: window.deviceId
            cloudOk: window.cloudOk
            apiBase: window.apiBase
        }

        HeroBand {
            id: hero
            width: parent.width
            height: 128
            healthState: window.heroHealth
            stateWord: window.heroStateWord
            note: window.heroNote
            facts: window.heroFacts
            breathPeriodMs: window.latest && window.latest.resp
                            ? Math.max(1500, Math.min(8000, Math.round(60000 / window.latest.resp)))
                            : 4000
        }

        Item {
            id: body
            width: parent.width
            height: parent.height - appbar.height - hero.height

            // ================= 左栏：读数 + 趋势 =================
            Item {
                id: leftPane
                anchors.left: parent.left
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: parent.width - rightPane.width

                Column {
                    anchors.fill: parent
                    anchors.leftMargin: 32
                    anchors.rightMargin: 28
                    anchors.topMargin: 22
                    spacing: 0

                    Row {
                        id: vitalsRow
                        width: parent.width
                        height: 124
                        spacing: 0

                        Repeater {
                            model: window.vitalsModel
                            delegate: VitalSlot {
                                width: vitalsRow.width / window.vitalsModel.length
                                height: 124
                                name: modelData.name
                                code: modelData.code
                                unit: modelData.unit
                                value: modelData.value
                                lo: modelData.lo
                                hi: modelData.hi
                                minVal: modelData.min
                                maxVal: modelData.max
                                tone: modelData.tone
                                dec: modelData.dec
                                dividerLeft: index > 0
                            }
                        }
                    }

                    Item { width: 1; height: 16 }
                    Rectangle { width: parent.width; height: 1; color: Theme.line }
                    Item { width: 1; height: 14 }

                    // 趋势：标题 + 指标切换 + 说明
                    Item {
                        id: trendHead
                        width: parent.width
                        height: 28

                        Text {
                            id: trendTitle
                            anchors.left: parent.left
                            anchors.bottom: parent.bottom
                            text: "最近 10 分钟"
                            font.family: Theme.fontSerif
                            font.pixelSize: 19
                            font.bold: true
                            font.letterSpacing: 1.4
                            color: Theme.ink
                        }

                        Row {
                            id: tabs
                            anchors.left: trendTitle.right
                            anchors.leftMargin: 14
                            anchors.bottom: parent.bottom
                            anchors.bottomMargin: 3
                            spacing: 2

                            Repeater {
                                model: window.vitalDefs
                                delegate: Item {
                                    width: tabText.implicitWidth + 18
                                    height: 22

                                    Text {
                                        id: tabText
                                        anchors.centerIn: parent
                                        text: modelData.short
                                        font.family: Theme.fontSans
                                        font.pixelSize: 12
                                        color: window.activeMetric === modelData.key ? Theme.ink : Theme.ink3
                                    }
                                    Rectangle {
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.bottom: parent.bottom
                                        height: 2
                                        color: Theme.jade
                                        visible: window.activeMetric === modelData.key
                                    }
                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: window.activeMetric = modelData.key
                                    }
                                }
                            }
                        }

                        Text {
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            anchors.bottomMargin: 4
                            text: window.chartMeta
                            font.family: Theme.fontSans
                            font.pixelSize: 12
                            color: Theme.ink3
                        }
                    }

                    TrendChart {
                        width: parent.width
                        // 撑满剩余高度（窗口 800 高时约 400，最小 140）
                        height: Math.max(140, parent.height - vitalsRow.height - 16 - 1 - 14 - trendHead.height)
                        series: window.chartSeries
                        minValue: window.chartBounds.min
                        maxValue: window.chartBounds.max
                        lo: window.chartLo
                        hi: window.chartHi
                        leftLabel: window.chartLeftLabel
                        midLabel: window.chartMidLabel
                    }
                }
            }

            // ================= 右栏：预警 / 设备 / 设备控制 =================
            Item {
                id: rightPane
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: 384

                Rectangle {
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    width: 1
                    color: Theme.line
                }

                Column {
                    anchors.fill: parent
                    anchors.leftMargin: 24
                    anchors.rightMargin: 26
                    anchors.topMargin: 16
                    anchors.bottomMargin: 20
                    spacing: 0

                    // ---- 预警 ----
                    Item {
                        width: parent.width
                        height: 24
                        Text {
                            text: "预警"
                            font.family: Theme.fontSerif
                            font.pixelSize: 19
                            font.bold: true
                            font.letterSpacing: 1.4
                            color: Theme.ink
                        }
                        Text {
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            anchors.bottomMargin: 3
                            text: window.unackedAlerts.length + " 条待确认"
                            font.family: Theme.fontSans
                            font.pixelSize: 12
                            color: Theme.ink3
                        }
                    }

                    Item { width: 1; height: 8 }

                    Text {
                        visible: window.unackedAlerts.length === 0
                        width: parent.width
                        text: "没有待确认的预警。"
                        font.family: Theme.fontSans
                        font.pixelSize: 13
                        color: Theme.ink2
                    }

                    // 最新一条未确认预警
                    Item {
                        visible: window.unackedAlerts.length > 0
                        width: parent.width
                        height: alertCol.height

                        Rectangle {
                            anchors.left: parent.left
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            width: 3
                            color: window.topAlert && window.topAlert.level >= 3 ? Theme.crimson : Theme.amber
                        }

                        Column {
                            id: alertCol
                            anchors.left: parent.left
                            anchors.leftMargin: 16
                            anchors.right: parent.right
                            spacing: 5

                            RowLayout {
                                spacing: 10

                                Rectangle {
                                    implicitHeight: 20
                                    implicitWidth: lvlText.implicitWidth + 16
                                    radius: 3
                                    color: window.topAlert && window.topAlert.level >= 3 ? Theme.crimsonBg : Theme.amberBg
                                    Text {
                                        id: lvlText
                                        anchors.centerIn: parent
                                        text: window.topAlert ? window.topAlert.level + " 级 · " + window.topAlert.levelText : ""
                                        font.family: Theme.fontSans
                                        font.pixelSize: 12
                                        color: window.topAlert && window.topAlert.level >= 3 ? "#7A2C34" : "#6E4C12"
                                    }
                                }
                                Text {
                                    text: window.topAlert ? window.formatTime(window.topAlert.ts) : ""
                                    font.family: Theme.fontNum
                                    font.pixelSize: 12
                                    color: Theme.ink3
                                    Layout.alignment: Qt.AlignVCenter
                                }
                            }

                            Text {
                                width: parent.width
                                text: window.topAlert ? window.topAlert.message : ""
                                wrapMode: Text.Wrap
                                font.family: Theme.fontSans
                                font.pixelSize: 13
                                lineHeight: 1.5
                                color: Theme.ink
                            }

                            Btn {
                                text: "确认预警"
                                onClicked: window.ackAlert(window.topAlert.id)
                            }
                        }
                    }

                    Text {
                        visible: window.ackedNote.length > 0
                        width: parent.width
                        topPadding: 8
                        text: window.ackedNote
                        font.family: Theme.fontSans
                        font.pixelSize: 12
                        color: Theme.ink3
                        wrapMode: Text.Wrap
                    }

                    Item { width: 1; height: 14 }
                    Rectangle { width: parent.width; height: 1; color: Theme.line }
                    Item { width: 1; height: 12 }

                    // ---- 设备 ----
                    Item {
                        width: parent.width
                        height: 24
                        Text {
                            text: "设备"
                            font.family: Theme.fontSerif
                            font.pixelSize: 19
                            font.bold: true
                            font.letterSpacing: 1.4
                            color: Theme.ink
                        }
                        Text {
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            anchors.bottomMargin: 3
                            text: window.deviceId
                            font.family: Theme.fontSans
                            font.pixelSize: 12
                            color: Theme.ink3
                        }
                    }

                    Item { width: 1; height: 8 }

                    Grid {
                        id: devGrid
                        width: parent.width
                        columns: 2
                        columnSpacing: 18
                        rowSpacing: 9

                        Repeater {
                            model: window.deviceFacts
                            delegate: Column {
                                width: (devGrid.width - devGrid.columnSpacing) / 2
                                spacing: 1
                                Text {
                                    text: modelData.k
                                    font.family: Theme.fontSans
                                    font.pixelSize: 11
                                    font.letterSpacing: 0.5
                                    color: Theme.ink3
                                }
                                Text {
                                    text: modelData.v
                                    font.family: Theme.fontSans
                                    font.pixelSize: 15
                                    color: modelData.tone === "warn" ? "#8A5C0E"
                                         : modelData.tone === "bad" ? Theme.crimson
                                         : Theme.ink
                                }
                            }
                        }
                    }

                    Item { width: 1; height: 14 }
                    Rectangle { width: parent.width; height: 1; color: Theme.line }
                    Item { width: 1; height: 12 }

                    // ---- 设备控制 ----
                    Item {
                        width: parent.width
                        height: 24
                        Text {
                            text: "设备控制"
                            font.family: Theme.fontSerif
                            font.pixelSize: 19
                            font.bold: true
                            font.letterSpacing: 1.4
                            color: Theme.ink
                        }
                        Text {
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            anchors.bottomMargin: 3
                            text: "经云端 → MQTT → 设备回执"
                            font.family: Theme.fontSans
                            font.pixelSize: 12
                            color: Theme.ink3
                        }
                    }

                    Item { width: 1; height: 7 }

                    Row {
                        spacing: 8
                        Btn { text: "立即采样"; primary: true; onClicked: window.sendCommand("report_now") }
                        Btn { text: "检测连接"; onClicked: window.sendCommand("ping") }
                    }

                    Item { width: 1; height: 9 }

                    RowLayout {
                        spacing: 7

                        Text {
                            text: "采样间隔"
                            font.family: Theme.fontSans
                            font.pixelSize: 12
                            color: Theme.ink2
                            Layout.alignment: Qt.AlignVCenter
                        }
                        Rectangle {
                            width: 56
                            height: 28
                            radius: 4
                            color: "#FBFDFC"
                            border.color: Theme.line2
                            border.width: 1

                            TextInput {
                                id: intervalInput
                                anchors.fill: parent
                                anchors.leftMargin: 6
                                anchors.rightMargin: 6
                                verticalAlignment: TextInput.AlignVCenter
                                horizontalAlignment: TextInput.AlignRight
                                text: "1"
                                font.family: Theme.fontNum
                                font.pixelSize: 14
                                color: Theme.ink
                                validator: IntValidator { bottom: 1; top: 3600 }
                                selectByMouse: true
                            }
                        }
                        Text {
                            text: "秒"
                            font.family: Theme.fontSans
                            font.pixelSize: 12
                            color: Theme.ink3
                            Layout.alignment: Qt.AlignVCenter
                        }
                        Btn { text: "设定"; quiet: true; onClicked: window.setIntervalFromInput() }
                    }

                    Item { width: 1; height: 8 }

                    // 指令记录
                    Column {
                        width: parent.width
                        spacing: 0

                        Repeater {
                            model: window.commandLogModel
                            delegate: Item {
                                width: parent.width
                                height: 25

                                Rectangle {
                                    anchors.top: parent.top
                                    width: parent.width
                                    height: 1
                                    color: Theme.line
                                    visible: index > 0
                                }

                                RowLayout {
                                    anchors.fill: parent
                                    spacing: 7

                                    Text {
                                        text: modelData.mark
                                        font.family: Theme.fontSans
                                        font.pixelSize: 11
                                        Layout.preferredWidth: 13
                                        horizontalAlignment: Text.AlignHCenter
                                        color: modelData.status === "acked" ? Theme.jade
                                             : modelData.status === "timeout" ? Theme.amber
                                             : modelData.status === "failed" ? Theme.crimson
                                             : Theme.ink3
                                    }
                                    Text {
                                        text: modelData.name
                                        font.family: Theme.fontSans
                                        font.pixelSize: 12
                                        color: Theme.ink
                                    }
                                    Item { Layout.fillWidth: true }
                                    Text {
                                        text: modelData.state
                                        font.family: Theme.fontSans
                                        font.pixelSize: 12
                                        color: modelData.status === "timeout" ? Theme.amber
                                             : modelData.status === "failed" ? Theme.crimson
                                             : Theme.ink3
                                    }
                                    Text {
                                        text: modelData.time
                                        font.family: Theme.fontNum
                                        font.pixelSize: 11
                                        color: Theme.ink3
                                        Layout.preferredWidth: 52
                                        horizontalAlignment: Text.AlignRight
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // 2 秒轮询一次云端
    Timer {
        interval: 2000
        repeat: true
        running: true
        onTriggered: window.refresh()
    }

    Component.onCompleted: window.refresh()
}
