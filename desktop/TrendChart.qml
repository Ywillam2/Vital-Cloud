import QtQuick

// 趋势图：细格纸底 + 个人阈值带（虚线上下界）+ 折线 + 当前点
// 用 Canvas 自绘（Qt Quick 的 2D context）
Item {
    id: root
    property var series: []        // 只有数值的数组（按时间升序）
    property real minValue: 0
    property real maxValue: 1
    property var lo: null
    property var hi: null
    property string leftLabel: ""
    property string midLabel: ""
    property string rightLabel: "现在"

    Canvas {
        id: canvas
        anchors.fill: parent
        antialiasing: true
        onPaint: root.paint(canvas.getContext("2d"), width, height)
        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()
    }

    onSeriesChanged: canvas.requestPaint()
    onMinValueChanged: canvas.requestPaint()
    onMaxValueChanged: canvas.requestPaint()
    onLoChanged: canvas.requestPaint()
    onHiChanged: canvas.requestPaint()
    onLeftLabelChanged: canvas.requestPaint()
    onMidLabelChanged: canvas.requestPaint()

    function niceStep(span) {
        var mag = Math.pow(10, Math.floor(Math.log(span) / Math.LN10));
        var norm = span / mag;
        var s = norm <= 1 ? 1 : norm <= 2 ? 2 : norm <= 5 ? 5 : 10;
        return s * mag;
    }

    function paint(ctx, w, h) {
        if (w <= 0 || h <= 0) return;
        ctx.clearRect(0, 0, w, h);
        var x0 = 42, x1 = w - 10, y0 = 10, y1 = h - 32;
        var n = root.series ? root.series.length : 0;
        var span = root.maxValue - root.minValue;

        if (n < 2 || !(span > 0)) {
            ctx.fillStyle = "#6F8580";
            ctx.font = '12px "Microsoft YaHei"';
            ctx.textAlign = "center";
            ctx.textBaseline = "middle";
            ctx.fillText("还没有足够的数据", w / 2, h / 2);
            return;
        }

        function yFor(v) { return y1 - (v - root.minValue) / span * (y1 - y0); }
        function xFor(i) { return x0 + i / (n - 1) * (x1 - x0); }

        // 横向网格 + 数值刻度
        var step = root.niceStep(span / 6);
        ctx.font = "11px Bahnschrift";
        ctx.textAlign = "right";
        ctx.textBaseline = "middle";
        ctx.lineWidth = 1;
        for (var t = Math.ceil(root.minValue / step) * step; t <= root.maxValue + 1e-9; t += step) {
            var yy = yFor(t);
            ctx.strokeStyle = "#D9E4DF";
            ctx.beginPath(); ctx.moveTo(x0, yy); ctx.lineTo(x1, yy); ctx.stroke();
            ctx.fillStyle = "#6F8580";
            ctx.fillText(String(Math.round(t * 10) / 10), x0 - 8, yy);
        }

        // 纵向分钟网格（10 格）
        ctx.strokeStyle = "#E2EBE6";
        for (var m = 0; m <= 10; m++) {
            var xx = x0 + m / 10 * (x1 - x0);
            ctx.beginPath(); ctx.moveTo(xx, y0); ctx.lineTo(xx, y1); ctx.stroke();
        }

        // 个人阈值带：浅底 + 上下两条虚线（手动画虚线，QML 的 2D context 没有 setLineDash）
        if (root.lo !== null && root.lo !== undefined && root.hi !== null && root.hi !== undefined) {
            ctx.fillStyle = "rgba(14,122,108,0.10)";
            ctx.fillRect(x0, yFor(root.hi), x1 - x0, yFor(root.lo) - yFor(root.hi));
            ctx.strokeStyle = "rgba(14,122,108,0.55)";
            ctx.lineWidth = 1;
            for (var d = 0; d < 2; d++) {
                var dy = yFor(d === 0 ? root.lo : root.hi);
                ctx.beginPath();
                for (var dx = x0; dx < x1; dx += 8) {
                    ctx.moveTo(dx, dy);
                    ctx.lineTo(Math.min(dx + 4, x1), dy);
                }
                ctx.stroke();
            }
        }

        // 面积
        ctx.beginPath();
        ctx.moveTo(x0, y1);
        for (var i = 0; i < n; i++) ctx.lineTo(xFor(i), yFor(root.series[i]));
        ctx.lineTo(x1, y1);
        ctx.closePath();
        ctx.fillStyle = "rgba(14,122,108,0.07)";
        ctx.fill();

        // 折线
        ctx.beginPath();
        for (var j = 0; j < n; j++) {
            var px = xFor(j), py = yFor(root.series[j]);
            if (j === 0) ctx.moveTo(px, py); else ctx.lineTo(px, py);
        }
        ctx.strokeStyle = "#0E7A6C";
        ctx.lineWidth = 2;
        ctx.lineJoin = "round";
        ctx.lineCap = "round";
        ctx.stroke();

        // 当前点
        var ex = xFor(n - 1), ey = yFor(root.series[n - 1]);
        ctx.beginPath(); ctx.arc(ex, ey, 4.5, 0, Math.PI * 2);
        ctx.fillStyle = "#0E7A6C";
        ctx.fill();
        ctx.strokeStyle = "#EDF2EE";
        ctx.lineWidth = 2;
        ctx.stroke();

        // 时间轴标签
        ctx.font = '11px "Microsoft YaHei"';
        ctx.fillStyle = "#6F8580";
        ctx.textBaseline = "alphabetic";
        ctx.textAlign = "left";
        if (root.leftLabel.length > 0) ctx.fillText(root.leftLabel, x0, h - 10);
        ctx.textAlign = "center";
        if (root.midLabel.length > 0) ctx.fillText(root.midLabel, (x0 + x1) / 2, h - 10);
        ctx.textAlign = "right";
        ctx.fillText(root.rightLabel, x1, h - 10);
    }
}
