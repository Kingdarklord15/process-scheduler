#include "metrics/html_report.hpp"

#include <iomanip>
#include <sstream>

#include "metrics/report.hpp"

namespace sched {

namespace {

// The page template is split around the data placeholder. Kept in C++ so
// the report is a single self-contained file with no runtime dependencies.
const char* const kHead = R"__HTML__(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>__TITLE__</title>
<style>
:root{
  --bg:#f6f7fb; --panel:#ffffff; --ink:#1d2230; --muted:#6b7385; --line:#e4e7ef; --accent:#4f6bff;
  --good:#1f9d63; --bad:#d64545; --warn:#c98a00; --chip:#eef1f8; --shadow:0 1px 2px rgba(20,25,40,.06),0 6px 24px rgba(20,25,40,.06);
}
[data-theme="dark"]{
  --bg:#0f1218; --panel:#171b24; --ink:#e7eaf2; --muted:#949cb0; --line:#262c3a; --accent:#7d93ff;
  --good:#3ccf8e; --bad:#ff6b6b; --warn:#ffc94d; --chip:#202636; --shadow:0 1px 2px rgba(0,0,0,.4),0 8px 28px rgba(0,0,0,.35);
}
*{box-sizing:border-box}
body{margin:0;font:15px/1.5 system-ui,-apple-system,"Segoe UI",Roboto,Ubuntu,sans-serif;background:var(--bg);color:var(--ink)}
.wrap{max-width:1200px;margin:0 auto;padding:28px 20px 60px}
header{display:flex;align-items:flex-end;justify-content:space-between;gap:16px;flex-wrap:wrap;margin-bottom:22px}
h1{font-size:28px;margin:0 0 4px;letter-spacing:-.02em}
.sub{color:var(--muted)}
.sub b{color:var(--ink);font-weight:600}
button,select,input{font:inherit;color:inherit}
.btn{background:var(--panel);border:1px solid var(--line);border-radius:10px;padding:7px 12px;cursor:pointer;box-shadow:var(--shadow)}
.btn:hover{border-color:var(--accent)}
.cards{display:grid;grid-template-columns:repeat(auto-fill,minmax(170px,1fr));gap:12px;margin-bottom:18px}
.card{background:var(--panel);border:1px solid var(--line);border-radius:14px;padding:14px 16px;box-shadow:var(--shadow)}
.card .k{color:var(--muted);font-size:12.5px;text-transform:uppercase;letter-spacing:.06em}
.card .v{font-size:26px;font-weight:700;letter-spacing:-.02em;margin-top:2px}
.card .h{color:var(--muted);font-size:12.5px}
.bar{height:6px;border-radius:6px;background:var(--chip);margin-top:8px;overflow:hidden}
.bar>i{display:block;height:100%;border-radius:6px;background:linear-gradient(90deg,var(--accent),#8f6bff)}
section.panel{background:var(--panel);border:1px solid var(--line);border-radius:16px;padding:18px 18px 14px;margin-bottom:18px;box-shadow:var(--shadow)}
.ph{display:flex;align-items:center;justify-content:space-between;gap:12px;flex-wrap:wrap;margin-bottom:10px}
h2{font-size:17px;margin:0}
.hint{color:var(--muted);font-size:13px}
.gantt{overflow-x:auto;border-radius:10px;border:1px solid var(--line);background:var(--bg)}
.gantt svg text{font:12px system-ui,sans-serif}
.legend{display:flex;flex-wrap:wrap;gap:8px 14px;margin-top:10px;font-size:13px;color:var(--muted)}
.legend span{display:inline-flex;align-items:center;gap:6px;cursor:pointer}
.legend i{width:12px;height:12px;border-radius:3px;display:inline-block}
.legend span.off{opacity:.35}
#tip{position:fixed;pointer-events:none;background:#111723;color:#fff;padding:8px 10px;border-radius:8px;font-size:13px;box-shadow:0 8px 24px rgba(0,0,0,.25);opacity:0;transition:opacity .08s;z-index:10}
table{width:100%;border-collapse:collapse;font-variant-numeric:tabular-nums}
th,td{padding:8px 10px;text-align:right;border-bottom:1px solid var(--line);white-space:nowrap}
th{font-size:12.5px;text-transform:uppercase;letter-spacing:.05em;color:var(--muted);cursor:pointer;user-select:none;position:sticky;top:0;background:var(--panel)}
th:first-child,td:first-child,th.l,td.l{text-align:left}
tr:hover td{background:var(--chip)}
.scroll{max-height:460px;overflow:auto}
.pill{display:inline-block;padding:1px 9px;border-radius:99px;font-size:12px;font-weight:600}
.pill.done{background:color-mix(in srgb,var(--good) 16%,transparent);color:var(--good)}
.pill.bad{background:color-mix(in srgb,var(--bad) 16%,transparent);color:var(--bad)}
.pill.warn{background:color-mix(in srgb,var(--warn) 18%,transparent);color:var(--warn)}
.dot{display:inline-block;width:10px;height:10px;border-radius:3px;margin-right:7px;vertical-align:-1px}
input.search{background:var(--bg);border:1px solid var(--line);border-radius:10px;padding:6px 10px;min-width:200px}
select{background:var(--bg);border:1px solid var(--line);border-radius:10px;padding:6px 8px}
.cmp-row{display:grid;grid-template-columns:minmax(160px,280px) 1fr 90px;align-items:center;gap:12px;padding:5px 0}
.cmp-row .name{font-weight:600;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.cmp-row .track{height:14px;background:var(--chip);border-radius:7px;overflow:hidden}
.cmp-row .track i{display:block;height:100%;border-radius:7px;background:#9aa6c4}
.cmp-row.me .track i{background:linear-gradient(90deg,var(--accent),#8f6bff)}
.cmp-row.best .name::after{content:"  best";color:var(--good);font-size:12px;font-weight:700}
.cmp-row .num{text-align:right;font-variant-numeric:tabular-nums}
.kind{font-family:ui-monospace,SFMono-Regular,Menlo,Consolas,monospace;font-size:12.5px;font-weight:600}
.dl{border-left:4px solid var(--bad);padding:8px 12px;margin:8px 0;background:color-mix(in srgb,var(--bad) 8%,transparent);border-radius:8px}
footer{color:var(--muted);font-size:13px;text-align:center;margin-top:26px}
</style>
</head>
<body>
<div class="wrap">
  <header>
    <div>
      <h1 id="title"></h1>
      <div class="sub" id="subtitle"></div>
    </div>
    <button class="btn" id="theme" title="Toggle light/dark">◐ Theme</button>
  </header>

  <div class="cards" id="cards"></div>

  <section class="panel">
    <div class="ph">
      <h2>Gantt chart</h2>
      <div class="hint">Hover a slice for details · click a legend item to highlight a process ·
        zoom <input type="range" id="zoom" min="2" max="60" value="16" style="vertical-align:middle"></div>
    </div>
    <div class="gantt" id="gantt"></div>
    <div class="legend" id="legend"></div>
  </section>

  <section class="panel" id="cmpPanel" hidden>
    <div class="ph">
      <h2>Same workload, other algorithms</h2>
      <select id="cmpMetric">
        <option value="avgWaiting">Average waiting time</option>
        <option value="avgTurnaround">Average turnaround time</option>
        <option value="avgResponse">Average response time</option>
        <option value="maxWaiting">Maximum waiting time</option>
        <option value="contextSwitches">Context switches</option>
        <option value="cpuUtilization">CPU utilization (%)</option>
        <option value="fairness">Fairness (Jain)</option>
      </select>
    </div>
    <div id="cmp"></div>
  </section>

  <section class="panel">
    <div class="ph"><h2>Processes</h2><input class="search" id="psearch" placeholder="Filter by name or category…"></div>
    <div class="scroll"><table id="ptable"></table></div>
  </section>

  <section class="panel" id="dlPanel" hidden>
    <div class="ph"><h2>Deadlocks</h2></div>
    <div id="dl"></div>
  </section>

  <section class="panel">
    <div class="ph">
      <h2>Event history</h2>
      <div><select id="lkind"><option value="">All events</option></select>
        <input class="search" id="lsearch" placeholder="Process name…"></div>
    </div>
    <div class="scroll"><table id="ltable"></table></div>
    <div class="hint" id="lnote"></div>
  </section>

  <footer>Generated by <b>process-scheduler</b>, a deterministic OS scheduling simulator. All values are simulated ticks.</footer>
</div>
<div id="tip"></div>
<script>
const DATA = )__HTML__";
const char* const kTail = R"__HTML__(;
const R = DATA.run;
const PALETTE = ["#0087ff","#ff8700","#00c75a","#ff5faf","#a463ff","#00afaf","#d7af00","#d75f5f","#5fafff","#7fcf4f","#ff87af","#8787af"];
const color = pid => PALETTE[(pid - 1) % PALETTE.length];
const name = pid => (R.processes[pid - 1] || {name: "P" + pid}).name;
const fmt = (v, d = 2) => (typeof v === "number" ? v.toLocaleString(undefined, {minimumFractionDigits: d, maximumFractionDigits: d}) : v);
const $ = id => document.getElementById(id);
const esc = s => String(s).replace(/[&<>"]/g, c => ({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;"}[c]));

// ---- theme
const saved = (() => { try { return localStorage.getItem("sched-theme"); } catch (e) { return null; } })();
const prefersDark = window.matchMedia && window.matchMedia("(prefers-color-scheme: dark)").matches;
document.documentElement.dataset.theme = saved || (prefersDark ? "dark" : "light");
$("theme").onclick = () => {
  const t = document.documentElement.dataset.theme === "dark" ? "light" : "dark";
  document.documentElement.dataset.theme = t;
  try { localStorage.setItem("sched-theme", t); } catch (e) {}
  drawGantt();
};

// ---- header and cards
const S = R.summary;
$("title").textContent = DATA.title;
document.title = DATA.title + " · " + R.algorithm;
$("subtitle").innerHTML = `<b>${esc(R.algorithm)}</b> · ${R.cores} core${R.cores > 1 ? "s" : ""} · context switch ${R.contextSwitchCost} tick(s) · ${S.processes} processes`
  + (R.stoppedOnDeadlock ? ` · <span class="pill bad">stopped on deadlock</span>` : "");
const cards = [
  ["Avg waiting", fmt(S.avgWaiting), "ticks in ready queue"],
  ["Avg turnaround", fmt(S.avgTurnaround), "arrival → completion"],
  ["Avg response", fmt(S.avgResponse), "arrival → first run"],
  ["CPU utilization", fmt(S.cpuUtilization, 1) + "%", "", S.cpuUtilization],
  ["Throughput", fmt(S.throughput, 4), "processes / tick"],
  ["Context switches", S.contextSwitches.toLocaleString(), `${S.preemptions} preemptions · ${S.migrations} migrations`],
  ["Fairness", fmt(S.fairness, 3), "Jain index (1 = equal slowdown)", S.fairness * 100],
  ["Makespan", S.makespan.toLocaleString(), `${S.completed} of ${S.processes} finished` + (S.killed ? ` · ${S.killed} killed` : "")],
];
if (S.switchOverheadPct > 0) cards.splice(4, 0, ["Switch overhead", fmt(S.switchOverheadPct, 1) + "%", "CPU time spent switching", S.switchOverheadPct]);
$("cards").innerHTML = cards.map(([k, v, h, bar]) =>
  `<div class="card"><div class="k">${k}</div><div class="v">${v}</div>${h ? `<div class="h">${h}</div>` : ""}${
    bar !== undefined ? `<div class="bar"><i style="width:${Math.max(0, Math.min(100, bar))}%"></i></div>` : ""}</div>`).join("");

// ---- Gantt
let highlight = null;
const tip = $("tip");
function showTip(e, html) { tip.innerHTML = html; tip.style.opacity = 1; tip.style.left = (e.clientX + 14) + "px"; tip.style.top = (e.clientY + 14) + "px"; }
function hideTip() { tip.style.opacity = 0; }
function drawGantt() {
  const px = +$("zoom").value / 4;
  const span = Math.max(1, S.makespan);
  const left = 64, rowH = 34, top = 10, axisH = 28;
  const width = Math.max(600, left + span * px + 20);
  const height = top + R.cores * rowH + axisH;
  const css = getComputedStyle(document.documentElement);
  const ink = css.getPropertyValue("--muted").trim(), line = css.getPropertyValue("--line").trim();
  let svg = `<svg width="${width}" height="${height}" xmlns="http://www.w3.org/2000/svg">
    <defs><pattern id="hatch" width="6" height="6" patternUnits="userSpaceOnUse" patternTransform="rotate(45)">
    <rect width="6" height="6" fill="${line}"/><line x1="0" y1="0" x2="0" y2="6" stroke="${ink}" stroke-width="2" opacity=".55"/></pattern></defs>`;
  // grid + axis
  const step = [1, 2, 5, 10, 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000, 50000, 1e5, 2e5, 5e5, 1e6].find(s => s * px >= 46) || 1e6;
  for (let t = 0; t <= span; t += step) {
    const x = left + t * px;
    svg += `<line x1="${x}" y1="${top}" x2="${x}" y2="${top + R.cores * rowH}" stroke="${line}"/>`
         + `<text x="${x}" y="${height - 9}" fill="${ink}" text-anchor="middle">${t}</text>`;
  }
  for (let c = 0; c < R.cores; c++) {
    const y = top + c * rowH;
    svg += `<text x="10" y="${y + rowH / 2 + 4}" fill="${ink}" font-weight="600">core ${c}</text>`;
  }
  R.gantt.forEach((g, i) => {
    const x = left + g.start * px, w = Math.max(1, (g.end - g.start) * px), y = top + g.core * rowH + 4, h = rowH - 8;
    const dim = highlight !== null && g.pid !== highlight;
    if (g.kind === "switch") {
      svg += `<rect data-i="${i}" x="${x}" y="${y}" width="${w}" height="${h}" fill="url(#hatch)" rx="3" opacity="${dim ? .25 : 1}"/>`;
    } else {
      svg += `<rect data-i="${i}" x="${x}" y="${y}" width="${w}" height="${h}" fill="${color(g.pid)}" rx="5" opacity="${dim ? .18 : 1}"/>`;
      const label = name(g.pid);
      if (w > label.length * 7.5 + 8) svg += `<text x="${x + w / 2}" y="${y + h / 2 + 4}" fill="#fff" text-anchor="middle" font-weight="600" pointer-events="none" opacity="${dim ? .3 : 1}">${esc(label)}</text>`;
    }
  });
  svg += "</svg>";
  $("gantt").innerHTML = svg;
  $("gantt").querySelectorAll("rect[data-i]").forEach(el => {
    const g = R.gantt[+el.dataset.i];
    el.onmousemove = e => showTip(e, g.kind === "switch"
      ? `<b>Context switch</b> → ${esc(name(g.pid))}<br>core ${g.core} · t=${g.start}–${g.end} (${g.end - g.start} ticks)`
      : `<b>${esc(name(g.pid))}</b> running<br>core ${g.core} · t=${g.start}–${g.end} (${g.end - g.start} ticks)`);
    el.onmouseleave = hideTip;
    if (g.kind === "run") el.onclick = () => { highlight = highlight === g.pid ? null : g.pid; drawGantt(); drawLegend(); };
  });
}
function drawLegend() {
  const shown = R.processes.slice(0, 60);
  $("legend").innerHTML = shown.map(p => `<span data-p="${p.pid}" class="${highlight !== null && highlight !== p.pid ? "off" : ""}"><i style="background:${color(p.pid)}"></i>${esc(p.name)}</span>`).join("")
    + (R.processes.length > 60 ? `<span>… ${R.processes.length - 60} more</span>` : "")
    + `<span><i style="background:repeating-linear-gradient(45deg,var(--muted) 0 2px,transparent 2px 5px)"></i>context switch</span>`;
  $("legend").querySelectorAll("span[data-p]").forEach(el => el.onclick = () => {
    const p = +el.dataset.p; highlight = highlight === p ? null : p; drawGantt(); drawLegend();
  });
}
$("zoom").value = Math.max(2, Math.min(60, Math.round(4 * 1000 / Math.max(1, S.makespan))));
$("zoom").oninput = drawGantt;
drawGantt(); drawLegend();

// ---- comparison
if (DATA.comparison.length) {
  $("cmpPanel").hidden = false;
  const lowBetter = {avgWaiting: 1, avgTurnaround: 1, avgResponse: 1, maxWaiting: 1, contextSwitches: 1};
  const drawCmp = () => {
    const m = $("cmpMetric").value;
    const vals = DATA.comparison.map(c => c[m]);
    const max = Math.max(...vals, 1e-9);
    const best = lowBetter[m] ? Math.min(...vals) : Math.max(...vals);
    $("cmp").innerHTML = DATA.comparison.map(c => `<div class="cmp-row ${c.algorithm === R.algorithm ? "me" : ""} ${c[m] === best ? "best" : ""}">
      <div class="name" title="${esc(c.algorithm)}">${esc(c.algorithm)}${c.algorithm === R.algorithm ? " <span class='hint'>(this run)</span>" : ""}</div>
      <div class="track"><i style="width:${(c[m] / max * 100).toFixed(1)}%"></i></div>
      <div class="num">${fmt(c[m], m === "fairness" ? 3 : (m === "contextSwitches" || m === "maxWaiting") ? 0 : 2)}</div></div>`).join("");
  };
  $("cmpMetric").onchange = drawCmp;
  drawCmp();
}

// ---- process table
const cols = [
  ["PID", p => p.pid], ["Name", p => p.name, "l"], ["Category", p => p.category, "l"], ["Arrive", p => p.arrival],
  ["Priority", p => p.priority], ["CPU", p => p.cpu], ["I/O", p => p.io], ["Finish", p => p.completion],
  ["Turnaround", p => p.turnaround], ["Waiting", p => p.waiting], ["Response", p => p.response],
  ["Switches", p => p.contextSwitches], ["Preempt", p => p.preemptions],
  ["Status", p => p.killed ? 3 : !p.finished ? 2 : p.starved ? 1 : 0, "l"],
];
let sortCol = 0, sortDir = 1;
function drawTable() {
  const q = $("psearch").value.toLowerCase();
  const rows = R.processes.filter(p => !q || p.name.toLowerCase().includes(q) || p.category.toLowerCase().includes(q));
  rows.sort((a, b) => { const x = cols[sortCol][1](a), y = cols[sortCol][1](b); return (x > y ? 1 : x < y ? -1 : 0) * sortDir; });
  const status = p => p.killed ? `<span class="pill bad">killed</span>` : !p.finished ? `<span class="pill bad">unfinished</span>`
    : p.starved ? `<span class="pill warn">starved</span>` : `<span class="pill done">done</span>`;
  $("ptable").innerHTML = `<thead><tr>${cols.map((c, i) => `<th class="${c[2] || ""}" data-c="${i}">${c[0]}${i === sortCol ? (sortDir > 0 ? " ▲" : " ▼") : ""}</th>`).join("")}</tr></thead><tbody>`
    + rows.map(p => `<tr><td>${p.pid}</td><td class="l"><span class="dot" style="background:${color(p.pid)}"></span>${esc(p.name)}</td><td class="l">${esc(p.category)}</td>
      <td>${p.arrival}</td><td>${p.priority}</td><td>${p.cpu}</td><td>${p.io}</td><td>${p.finished ? p.completion : "–"}</td>
      <td>${p.turnaround}</td><td>${p.waiting}</td><td>${p.response}</td><td>${p.contextSwitches}</td><td>${p.preemptions}</td><td class="l">${status(p)}</td></tr>`).join("") + "</tbody>";
  $("ptable").querySelectorAll("th").forEach(th => th.onclick = () => {
    const c = +th.dataset.c; sortDir = c === sortCol ? -sortDir : 1; sortCol = c; drawTable();
  });
}
$("psearch").oninput = drawTable;
drawTable();

// ---- deadlocks
if (R.deadlocks.length) {
  $("dlPanel").hidden = false;
  $("dl").innerHTML = R.deadlocks.map(d => `<div class="dl"><b>t=${d.time}</b>: deadlock among ${d.processes.map(p => esc(name(p))).join(", ")}
    · action: <b>${esc(d.action)}</b>${d.victims.length ? " · victims: " + d.victims.map(p => esc(name(p))).join(", ") : ""}</div>`).join("");
}

// ---- event log
const KIND_COLOR = {ARRIVE:"var(--accent)", RUN:"var(--good)", EXIT:"var(--good)", PREEMPT:"var(--warn)", QUANTUM:"var(--warn)",
  BLOCK:"#4f8cff", IO_DONE:"#4f8cff", DEADLOCK:"var(--bad)", KILLED:"var(--bad)", RES_WAIT:"var(--bad)", INHERIT:"#a463ff", RESTORE:"#a463ff"};
const kinds = [...new Set(R.log.map(e => e.kind))];
$("lkind").innerHTML += kinds.map(k => `<option>${k}</option>`).join("");
function drawLog() {
  const k = $("lkind").value, q = $("lsearch").value.toLowerCase();
  const rows = R.log.filter(e => (!k || e.kind === k) && (!q || name(e.pid).toLowerCase().includes(q)));
  const shown = rows.slice(0, 800);
  $("ltable").innerHTML = `<thead><tr><th>Time</th><th class="l">Event</th><th class="l">Process</th><th>Core</th><th class="l">Detail</th></tr></thead><tbody>`
    + shown.map(e => `<tr><td>${e.t}</td><td class="l"><span class="kind" style="color:${KIND_COLOR[e.kind] || "var(--muted)"}">${e.kind}</span></td>
      <td class="l"><span class="dot" style="background:${color(e.pid)}"></span>${esc(name(e.pid))}</td><td>${e.core === null ? "" : e.core}</td>
      <td class="l hint">${e.kind === "BLOCK" ? "I/O for " + e.value : e.kind === "SWITCH" ? "cost " + e.value : /PRIORITY|INHERIT|RESTORE/.test(e.kind) ? "priority " + e.value : ""}</td></tr>`).join("") + "</tbody>";
  $("lnote").textContent = (rows.length > shown.length ? `Showing first ${shown.length} of ${rows.length} events. ` : `${rows.length} events. `)
    + (R.logTruncated ? "The export keeps the first 20,000 events." : "");
}
$("lkind").onchange = drawLog; $("lsearch").oninput = drawLog;
drawLog();
</script>
</body>
</html>
)__HTML__";

std::string jsonString(const std::string& s) {
    std::string o = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') o += '\\';
        if (static_cast<unsigned char>(c) >= 0x20) o += c;
    }
    return o + "\"";
}

/// Prevent "</script>" inside the JSON from closing the script element.
std::string scriptSafe(std::string json) {
    std::string out;
    out.reserve(json.size());
    for (std::size_t i = 0; i < json.size(); ++i) {
        if (json[i] == '<' && i + 1 < json.size() && json[i + 1] == '/') {
            out += "<\\/";
            ++i;
        } else {
            out += json[i];
        }
    }
    return out;
}

std::string htmlEscape(const std::string& s) {
    std::string o;
    for (char c : s) {
        switch (c) {
            case '&': o += "&amp;"; break;
            case '<': o += "&lt;"; break;
            case '>': o += "&gt;"; break;
            default: o += c;
        }
    }
    return o;
}

}  // namespace

std::string htmlReport(const SimulationResult& run, const std::vector<SimulationResult>& comparison,
                       const std::string& title) {
    std::ostringstream data;
    data << std::setprecision(10);
    data << "{\"title\":" << jsonString(title) << ",\"run\":" << resultJson(run) << ",\"comparison\":[";
    for (std::size_t i = 0; i < comparison.size(); ++i) {
        const Summary& s = comparison[i].summary;
        data << (i ? "," : "") << "{\"algorithm\":" << jsonString(comparison[i].algorithm) << ",\"avgWaiting\":" << s.avgWaiting
             << ",\"avgTurnaround\":" << s.avgTurnaround << ",\"avgResponse\":" << s.avgResponse
             << ",\"maxWaiting\":" << s.maxWaiting << ",\"contextSwitches\":" << s.contextSwitches
             << ",\"cpuUtilization\":" << s.cpuUtilization << ",\"fairness\":" << s.fairness << "}";
    }
    data << "]}";
    std::string head = kHead;
    const std::string marker = "__TITLE__";
    if (const auto pos = head.find(marker); pos != std::string::npos) head.replace(pos, marker.size(), htmlEscape(title));
    return head + scriptSafe(data.str()) + kTail;
}

}  // namespace sched
