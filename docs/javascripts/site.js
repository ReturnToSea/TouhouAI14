// Clips that start by themselves and play once, and the charts. Runs again on every page change (navigation.instant).

function setUpClips() {
  const clips = [...document.querySelectorAll(".clip video")].filter((v) => !v.dataset.ready);
  if (!clips.length) return;
  const still = matchMedia("(prefers-reduced-motion: reduce)").matches;
  // Plays while on screen, stops when scrolled away, and starts loading a little before it's reached.
  const load = new IntersectionObserver((entries) => {
    for (const e of entries) if (e.isIntersecting) e.target.preload = "auto";
  }, { rootMargin: "200px" });
  const play = new IntersectionObserver((entries) => {
    for (const e of entries) {
      if (e.isIntersecting) {
        if (!e.target.dataset.paused) e.target.play().catch((why) => {
          if (why.name === "NotAllowedError") e.target.controls = true; // else: scrolled past while loading
        });
      } else {
        e.target.pause();
        e.target.preload = "metadata"; // leaves the connection to the clip being watched
      }
    }
  }, { threshold: 0.35 });
  for (const v of clips) {
    v.dataset.ready = "1";
    v.muted = true;
    if (still) { v.controls = true; continue; }
    load.observe(v);
    play.observe(v);
    const bar = document.createElement("div");
    bar.className = "clip-buttons";
    const pause = document.createElement("button"), b = document.createElement("button");
    pause.type = b.type = "button";
    pause.textContent = "Pause";
    pause.addEventListener("click", () => {
      if (v.paused) { delete v.dataset.paused; v.play(); } else { v.dataset.paused = "1"; v.pause(); }
      pause.textContent = v.dataset.paused ? "Play" : "Pause";
    });
    // Each clip plays once: a page left open would otherwise keep downloading the long ones.
    v.addEventListener("ended", () => { v.dataset.paused = "1"; pause.textContent = "Play again"; });
    const show = () => { b.textContent = v.muted ? "Sound off" : "Sound on"; };
    b.addEventListener("click", () => {
      const on = v.muted;
      document.querySelectorAll(".clip video").forEach((o) => { o.muted = true; });
      v.muted = !on;
      if (on && !v.dataset.paused) v.play();
    });
    v.addEventListener("volumechange", show);
    show();
    bar.append(pause, b);
    v.parentElement.append(bar);
  }
}

const SVG = "http://www.w3.org/2000/svg";
function add(parent, tag, attributes = {}, text) {
  const e = document.createElementNS(SVG, tag);
  for (const [k, v] of Object.entries(attributes)) e.setAttribute(k, v);
  if (text !== undefined) e.textContent = text;
  parent.append(e);
  return e;
}

function tooltip(box) {
  const t = document.createElement("div");
  t.className = "chart-tip";
  t.hidden = true;
  box.append(t);
  return {
    show(x, y, value, label) {
      t.replaceChildren();
      const strong = document.createElement("strong");
      strong.textContent = value;
      const span = document.createElement("span");
      span.textContent = label;
      t.append(strong, span);
      t.hidden = false;
      const half = t.offsetWidth / 2;
      t.style.left = Math.max(half, Math.min(box.clientWidth - half, x)) + "px";
      t.style.top = Math.max(0, y - t.offsetHeight - 12) + "px";
    },
    hide() { t.hidden = true; },
  };
}

// Hides a tooltip when the mouse leaves; on a touch screen it stays until a tap somewhere else.
function hideAfter(target, hide) {
  target.addEventListener("pointerleave", (e) => { if (e.pointerType !== "touch") hide(); });
  document.addEventListener("pointerdown", (e) => { if (target.isConnected && !target.contains(e.target)) hide(); });
}

function dataTable(chart, d) {
  const details = document.createElement("details");
  const summary = document.createElement("summary");
  summary.textContent = "Show the numbers";
  const table = document.createElement("table");
  const row = (cells, tag) => {
    const tr = document.createElement("tr");
    for (const c of cells) { const e = document.createElement(tag); e.textContent = c; tr.append(e); }
    return tr;
  };
  table.append(row(d.columns, "th"));
  for (const p of d.points) table.append(row(p.row || [p.label ?? p.x.toLocaleString("en"), p.y + (d.unit || "")], "td"));
  if (d.reference) table.append(row([d.reference.label, d.reference.y + (d.unit || "")], "td"));
  details.append(summary, table);
  chart.append(details);
}

// One line over a number axis. d: points [{x, y, note}], xLabel, yMax, yTicks, xTicks, reference {y, label}
function lineChart(plot, d) {
  const width = Math.max(300, plot.clientWidth), height = Math.min(360, Math.max(240, width * 0.45));
  const m = { left: 34, right: 16, top: 14, bottom: 42 };
  const svg = add(plot, "svg", { viewBox: `0 0 ${width} ${height}`, width, height, role: "img", tabindex: 0, "aria-label": d.title });
  const xMax = d.xMax, X = (v) => m.left + (v / xMax) * (width - m.left - m.right);
  const Y = (v) => height - m.bottom - (v / d.yMax) * (height - m.top - m.bottom);
  for (const t of d.yTicks) {
    add(svg, "line", { x1: m.left, x2: width - m.right, y1: Y(t), y2: Y(t), class: t ? "grid" : "axis" });
    add(svg, "text", { x: m.left - 8, y: Y(t) + 4, "text-anchor": "end" }, t);
  }
  const every = width < 480 ? 2 : 1;
  d.xTicks.forEach((t, i) => {
    if (i % every === 0) add(svg, "text", { x: X(t), y: height - m.bottom + 18, "text-anchor": t === xMax ? "end" : "middle" }, t.toLocaleString("en"));
  });
  add(svg, "text", { x: (m.left + width - m.right) / 2, y: height - 4, "text-anchor": "middle" }, d.xLabel);
  if (d.reference) {
    add(svg, "line", { x1: m.left, x2: width - m.right, y1: Y(d.reference.y), y2: Y(d.reference.y), class: "reference" });
    add(svg, "text", { x: m.left + 8, y: Y(d.reference.y) - 7, class: "strong halo" }, `${d.reference.label}: ${d.reference.y}`);
  }
  add(svg, "polyline", { points: d.points.map((p) => `${X(p.x)},${Y(p.y)}`).join(" "), class: "series" });
  const dots = d.points.map((p) => add(svg, "circle", { cx: X(p.x), cy: Y(p.y), r: 4.5, class: "dot" }));
  for (const p of d.points) {
    if (p.show) add(svg, "text", { x: X(p.x) + 9, y: Y(p.y) + 4, class: "strong halo" }, p.show);
  }
  const cross = add(svg, "line", { y1: m.top, y2: height - m.bottom, class: "cross", visibility: "hidden" });
  const tip = tooltip(plot);
  let at = d.points.length - 1;
  const show = (i) => {
    at = i;
    const p = d.points[i];
    cross.setAttribute("x1", X(p.x)); cross.setAttribute("x2", X(p.x)); cross.setAttribute("visibility", "visible");
    dots.forEach((c, k) => c.classList.toggle("on", k === i));
    tip.show(X(p.x), Y(p.y), `${p.y}${d.unit || ""} ${d.valueName}`, `after ${p.x.toLocaleString("en")} updates${p.note ? ". " + p.note : ""}`);
  };
  const hide = () => { tip.hide(); cross.setAttribute("visibility", "hidden"); dots.forEach((c) => c.classList.remove("on")); };
  const point = (e) => {
    const x = e.clientX - svg.getBoundingClientRect().left;
    show(d.points.reduce((b, p, i) => (Math.abs(X(p.x) - x) < Math.abs(X(d.points[b].x) - x) ? i : b), 0));
  };
  svg.addEventListener("pointermove", point);
  svg.addEventListener("pointerdown", point);
  hideAfter(svg, hide);
  svg.addEventListener("focus", () => { if (svg.matches(":focus-visible")) show(at); });
  svg.addEventListener("blur", hide);
  svg.addEventListener("keydown", (e) => {
    const step = { ArrowLeft: -1, ArrowRight: 1 }[e.key];
    if (step) { e.preventDefault(); show(Math.max(0, Math.min(d.points.length - 1, at + step))); }
  });
}

// Bars across, one a row. d: points [{label, y, note}], yMax, unit
function barChart(plot, d) {
  const width = Math.max(300, plot.clientWidth), row = 38, left = d.labelWidth || 90;
  const height = d.points.length * row + 6;
  const svg = add(plot, "svg", { viewBox: `0 0 ${width} ${height}`, width, height, role: "group", "aria-label": d.title });
  const X = (v) => left + (v / d.yMax) * (width - left - 56);
  const tip = tooltip(plot);
  d.points.forEach((p, i) => {
    const y = i * row + 9, x = p.y ? Math.max(X(p.y), left + 2) : left, r = Math.min(4, x - left);
    const g = add(svg, "g", { class: "bar", tabindex: 0, role: "img", "aria-label": `${p.label}: ${p.y}${d.unit || ""}. ${p.note || ""}` });
    add(g, "rect", { x: 0, y: i * row, width, height: row, fill: "transparent" });
    add(g, "text", { x: left - 10, y: y + 15, "text-anchor": "end" }, p.label);
    add(g, "path", { class: "fill", d: `M${left},${y}H${x - r}a${r},${r} 0 0 1 ${r},${r}V${y + 20 - r}a${r},${r} 0 0 1 ${-r},${r}H${left}z` });
    add(g, "text", { x: x + 8, y: y + 15, class: "strong" }, p.y + (d.unit || ""));
    const show = () => tip.show((left + x) / 2, y, `${p.y}${d.unit || ""} ${d.valueName}`, `${p.label}${p.note ? ". " + p.note : ""}`);
    g.addEventListener("pointerenter", show);
    g.addEventListener("pointerdown", show);
    hideAfter(g, tip.hide);
    g.addEventListener("focus", () => { if (g.matches(":focus-visible")) show(); });
    g.addEventListener("blur", tip.hide);
  });
  add(svg, "line", { x1: left, x2: left, y1: 0, y2: height, class: "axis" });
}

function setUpCharts() {
  for (const chart of document.querySelectorAll(".chart")) {
    if (chart.dataset.ready) continue;
    chart.dataset.ready = "1";
    const d = JSON.parse(chart.dataset.chart);
    const title = document.createElement("p");
    title.className = "chart-title";
    title.textContent = d.title;
    const plot = document.createElement("div");
    plot.className = "chart-plot";
    chart.append(title, plot);
    let width = 0;
    const draw = () => {
      if (Math.abs(plot.clientWidth - width) < 2) return;
      width = plot.clientWidth;
      plot.replaceChildren();
      (d.kind === "bars" ? barChart : lineChart)(plot, d);
    };
    draw();
    new ResizeObserver(draw).observe(plot);
    dataTable(chart, d);
  }
}

document$.subscribe(() => { setUpClips(); setUpCharts(); });
