/* 自绘 SVG 图表（无第三方依赖）：折线 + 个体阈值带 + 悬浮提示；以及迷你走势图 */
(function () {
  var VC = window.VC;
  var SVGNS = 'http://www.w3.org/2000/svg';
  var uid = 0;

  function svgEl(tag, attrs) {
    var el = document.createElementNS(SVGNS, tag);
    if (attrs) Object.keys(attrs).forEach(function (k) { el.setAttribute(k, attrs[k]); });
    return el;
  }

  function niceStep(raw) {
    var mag = Math.pow(10, Math.floor(Math.log10(raw)));
    var norm = raw / mag;
    var step;
    if (norm <= 1) step = 1;
    else if (norm <= 2) step = 2;
    else if (norm <= 2.5) step = 2.5;
    else if (norm <= 5) step = 5;
    else step = 10;
    return step * mag;
  }

  function niceAxis(lo, hi, count) {
    if (!(hi > lo)) {
      hi = lo + Math.max(Math.abs(lo) * 0.1, 1);
    }
    var step = niceStep((hi - lo) / count);
    var start = Math.ceil(lo / step - 1e-9) * step;
    var ticks = [];
    for (var v = start; v <= hi + step * 1e-6; v += step) ticks.push(Math.round(v * 1e6) / 1e6);
    if (!ticks.length) ticks.push(lo);
    return { ticks: ticks, lo: Math.min(lo, ticks[0]), hi: Math.max(hi, ticks[ticks.length - 1]) };
  }

  /**
   * 折线图（带可选阈值带与悬浮提示）
   * opts: { points:[{x,y}], band:{low,high}, color, height, unit, fmt, xFormat, emptyText }
   */
  function lineChart(host, opts) {
    opts = opts || {};
    var pts = (opts.points || []).filter(function (p) { return p && isFinite(p.y); });
    host.innerHTML = '';
    host.classList.add('chart-wrap');

    if (!pts.length) {
      host.onmousemove = null;
      host.onmouseleave = null;
      var empty = document.createElement('div');
      empty.className = 'chart-empty';
      empty.textContent = opts.emptyText || '暂无数据';
      host.appendChild(empty);
      return;
    }

    var width = Math.max(host.clientWidth || 640, 280);
    var height = opts.height || 260;
    var padL = 46, padR = 16, padT = 14, padB = 26;
    var w = width - padL - padR;
    var h = height - padT - padB;

    var vals = pts.map(function (p) { return p.y; });
    var lo = Math.min.apply(null, vals);
    var hi = Math.max.apply(null, vals);
    if (opts.band) {
      lo = Math.min(lo, opts.band.low);
      hi = Math.max(hi, opts.band.high);
    }
    var span = hi - lo || Math.max(Math.abs(hi), 1) * 0.1;
    lo -= span * 0.14;
    hi += span * 0.14;
    var axis = niceAxis(lo, hi, 4);
    lo = axis.lo;
    hi = axis.hi;

    var n = pts.length;
    var xAt = function (i) { return n === 1 ? padL + w / 2 : padL + (i / (n - 1)) * w; };
    var yAt = function (v) { return padT + h - ((v - lo) / (hi - lo)) * h; };
    var fmt = opts.fmt || function (v) { return String(v); };
    var xFmt = opts.xFormat || function (v) { return String(v); };

    var svg = svgEl('svg', {
      viewBox: '0 0 ' + width + ' ' + height, width: '100%', height: height, role: 'img',
      'aria-label': opts.label || '趋势图'
    });

    var defs = svgEl('defs');
    var gid = 'vc-grad-' + (++uid);
    var grad = svgEl('linearGradient', { id: gid, x1: '0', y1: '0', x2: '0', y2: '1' });
    grad.appendChild(svgEl('stop', { offset: '0%', 'stop-color': opts.color || '#0E7A6C', 'stop-opacity': '0.16' }));
    grad.appendChild(svgEl('stop', { offset: '100%', 'stop-color': opts.color || '#0E7A6C', 'stop-opacity': '0' }));
    defs.appendChild(grad);
    svg.appendChild(defs);

    // 横向网格 + y 刻度
    axis.ticks.forEach(function (t) {
      var y = yAt(t);
      svg.appendChild(svgEl('line', { x1: padL, x2: padL + w, y1: y, y2: y, stroke: 'var(--line)', 'stroke-width': 1 }));
      var label = svgEl('text', { x: padL - 8, y: y + 4, 'text-anchor': 'end', class: 'chart-tick' });
      label.textContent = fmt(t);
      svg.appendChild(label);
    });

    // 个体阈值带（横向带）
    if (opts.band) {
      var yHigh = yAt(opts.band.high);
      var yLow = yAt(opts.band.low);
      svg.appendChild(svgEl('rect', {
        x: padL, y: yHigh, width: w, height: Math.max(yLow - yHigh, 1),
        fill: opts.color || '#0E7A6C', 'fill-opacity': '0.07'
      }));
      [yHigh, yLow].forEach(function (yy) {
        svg.appendChild(svgEl('line', {
          x1: padL, x2: padL + w, y1: yy, y2: yy,
          stroke: opts.color || '#0E7A6C', 'stroke-opacity': '0.42',
          'stroke-width': 1, 'stroke-dasharray': '4 5'
        }));
      });
    }

    // 折线 + 面积
    var lineD = '';
    for (var i = 0; i < n; i++) {
      lineD += (i ? 'L' : 'M') + xAt(i).toFixed(1) + ' ' + yAt(pts[i].y).toFixed(1);
    }
    if (n > 1) {
      var areaD = lineD + 'L' + xAt(n - 1).toFixed(1) + ' ' + (padT + h) + 'L' + xAt(0).toFixed(1) + ' ' + (padT + h) + 'Z';
      svg.appendChild(svgEl('path', { d: areaD, fill: 'url(#' + gid + ')' }));
    }
    svg.appendChild(svgEl('path', {
      d: lineD, fill: 'none', stroke: opts.color || '#0E7A6C', 'stroke-width': 2.2,
      'stroke-linejoin': 'round', 'stroke-linecap': 'round'
    }));
    if (n > 1) {
      svg.appendChild(svgEl('circle', {
        cx: xAt(n - 1), cy: yAt(pts[n - 1].y), r: 4,
        fill: opts.color || '#0E7A6C', stroke: 'var(--panel)', 'stroke-width': 2
      }));
    }

    // x 轴刻度（最多 5 个）
    var labelStep = Math.max(1, Math.ceil((n - 1) / 4));
    var used = [];
    for (var j = 0; j < n; j += labelStep) used.push(j);
    if (used[used.length - 1] !== n - 1) {
      if (n - 1 - used[used.length - 1] < labelStep / 2) used.pop();
      used.push(n - 1);
    }
    used.forEach(function (idx) {
      var t = svgEl('text', {
        x: xAt(idx), y: height - 8,
        'text-anchor': idx === 0 ? 'start' : (idx === n - 1 ? 'end' : 'middle'),
        class: 'chart-tick'
      });
      t.textContent = xFmt(pts[idx].x);
      svg.appendChild(t);
    });

    // 悬浮：十字线 + 圆点 + 提示框
    var cross = svgEl('line', { x1: 0, x2: 0, y1: padT, y2: padT + h, stroke: 'var(--ink-3)', 'stroke-width': 1, 'stroke-dasharray': '3 3', opacity: 0 });
    var hoverDot = svgEl('circle', { r: 4.5, fill: opts.color || '#0E7A6C', stroke: 'var(--panel)', 'stroke-width': 2, opacity: 0 });
    svg.appendChild(cross);
    svg.appendChild(hoverDot);
    host.appendChild(svg);

    var tip = document.createElement('div');
    tip.className = 'chart-tip';
    tip.hidden = true;
    host.appendChild(tip);

    host.onmousemove = function (ev) {
      var rect = host.getBoundingClientRect();
      var px = (ev.clientX - rect.left) * (width / rect.width);
      var idx = n === 1 ? 0 : Math.round(((px - padL) / w) * (n - 1));
      idx = Math.max(0, Math.min(n - 1, idx));
      var p = pts[idx];
      cross.setAttribute('x1', xAt(idx));
      cross.setAttribute('x2', xAt(idx));
      cross.setAttribute('opacity', 1);
      hoverDot.setAttribute('cx', xAt(idx));
      hoverDot.setAttribute('cy', yAt(p.y));
      hoverDot.setAttribute('opacity', 1);
      tip.hidden = false;
      tip.innerHTML = '<span class="tip-time">' + VC.fmt.esc(xFmt(p.x)) + '</span>' +
        '<strong>' + VC.fmt.esc(fmt(p.y)) + '</strong>' +
        '<span class="tip-unit">' + (opts.unit ? ' ' + VC.fmt.esc(opts.unit) : '') + '</span>';
      var left = ev.clientX - rect.left + 14;
      if (left > rect.width - 130) left = ev.clientX - rect.left - 130;
      tip.style.left = left + 'px';
      tip.style.top = Math.max(0, ev.clientY - rect.top - 36) + 'px';
    };
    host.onmouseleave = function () {
      cross.setAttribute('opacity', 0);
      hoverDot.setAttribute('opacity', 0);
      tip.hidden = true;
    };
  }

  /** 迷你走势图（无坐标轴） opts: { points, color, height } */
  function sparkline(host, opts) {
    opts = opts || {};
    var pts = (opts.points || []).filter(function (p) { return p && isFinite(p.y); });
    host.innerHTML = '';
    if (!pts.length) {
      var e = document.createElement('div');
      e.className = 'chart-empty chart-empty--mini';
      e.textContent = '—';
      host.appendChild(e);
      return;
    }
    var width = Math.max(host.clientWidth || 180, 80);
    var height = opts.height || 46;
    var n = pts.length;
    var vals = pts.map(function (p) { return p.y; });
    var lo = Math.min.apply(null, vals);
    var hi = Math.max.apply(null, vals);
    var span = hi - lo || Math.max(Math.abs(hi), 1) * 0.1;
    lo -= span * 0.15;
    hi += span * 0.15;

    var xAt = function (i) { return n === 1 ? width / 2 : 3 + (i / (n - 1)) * (width - 6); };
    var yAt = function (v) { return 4 + (height - 8) * (1 - (v - lo) / (hi - lo)); };

    var svg = svgEl('svg', { viewBox: '0 0 ' + width + ' ' + height, width: '100%', height: height, 'aria-hidden': 'true' });
    var d = '';
    for (var i = 0; i < n; i++) d += (i ? 'L' : 'M') + xAt(i).toFixed(1) + ' ' + yAt(pts[i].y).toFixed(1);
    if (n > 1) {
      var area = d + 'L' + xAt(n - 1).toFixed(1) + ' ' + height + 'L' + xAt(0).toFixed(1) + ' ' + height + 'Z';
      svg.appendChild(svgEl('path', { d: area, fill: opts.color || '#0E7A6C', 'fill-opacity': '0.10' }));
    }
    svg.appendChild(svgEl('path', { d: d, fill: 'none', stroke: opts.color || '#0E7A6C', 'stroke-width': 1.8, 'stroke-linejoin': 'round', 'stroke-linecap': 'round' }));
    if (n > 1) {
      svg.appendChild(svgEl('circle', { cx: xAt(n - 1), cy: yAt(pts[n - 1].y), r: 3, fill: opts.color || '#0E7A6C' }));
    }
    host.appendChild(svg);
  }

  VC.charts = { lineChart: lineChart, sparkline: sparkline };
})();
