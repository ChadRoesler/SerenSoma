// A port's name for people: "Port A", or "the back socket (Proto)" for the Proto's back door onto Port B.
const portLabel = p => p === "Back" ? "the back socket (Proto)" : `Port ${p}`;
// ── SerenSoma: the bodies, their firmware and parts, and a log for whoever's helping ──
const $ = id => document.getElementById(id);
function why(e) { return /^401/.test(e.message) ? "This page needs the body's token (🔑 Token, top right). It's the file 'token' in the state folder." : e.message; }
function ago(s) { const d = Math.floor(s / 86400), h = Math.floor(s % 86400 / 3600), m = Math.floor(s % 3600 / 60); return d ? `${d}d ${h}h` : h ? `${h}h ${m}m` : `${m}m`; }
// ── The info marker: a short label on the page, the why one look away (docs/ui: Chad's drawings carry no prose).
// One marker everywhere (Chad, 2 Dec 2026: the circled-i glyph "look like poop"): a span the CSS draws as a crisp SVG,
// and one popover for all of them. Hover or focus shows it; a click or a tap pins it; Esc, a click elsewhere,
// a scroll or a second click puts it away. A marker inside a <summary> or a <label> doesn't toggle either.
const tip = text => `<span class="info" role="button" tabindex="0" aria-label="What's this?" data-tip="${escapeHtml(text)}"></span>`;
const TIP = { pop: null, on: null, pinned: false };
function tipShow(m, pinned) {
  if (!TIP.pop) {
    TIP.pop = Object.assign(document.createElement("div"), { id: "tipPop", role: "tooltip" });
    document.body.append(TIP.pop);
  }
  if (TIP.on && TIP.on !== m) TIP.on.classList.remove("on");
  TIP.on = m; TIP.pinned = !!pinned; m.classList.add("on");
  const p = TIP.pop;
  p.textContent = m.dataset.tip || ""; p.classList.add("open"); p.style.left = "0px"; p.style.top = "0px";
  const r = m.getBoundingClientRect(), w = p.offsetWidth, h = p.offsetHeight, pad = 8;
  const left = Math.max(pad, Math.min(innerWidth - w - pad, r.left + r.width / 2 - w / 2));
  const below = r.bottom + 8 + h <= innerHeight - pad;
  p.style.left = `${left}px`; p.style.top = `${below ? r.bottom + 8 : Math.max(pad, r.top - h - 8)}px`;
  p.classList.toggle("above", !below);
  p.style.setProperty("--arrow", `${Math.max(10, Math.min(w - 10, r.left + r.width / 2 - left))}px`);
}
function tipHide() {
  if (TIP.on) TIP.on.classList.remove("on");
  TIP.on = null; TIP.pinned = false;
  if (TIP.pop) TIP.pop.classList.remove("open");
}
const infoOf = t => t && t.closest ? t.closest(".info[data-tip]") : null;
document.addEventListener("mouseover", e => { const m = infoOf(e.target); if (m && !TIP.pinned) tipShow(m); });
document.addEventListener("mouseout", e => {
  const m = infoOf(e.target);
  if (m && !TIP.pinned && TIP.on === m && !m.contains(e.relatedTarget)) tipHide();
});
document.addEventListener("focusin", e => { const m = infoOf(e.target); if (m && !TIP.pinned) tipShow(m); });
document.addEventListener("focusout", e => { const m = infoOf(e.target); if (m && TIP.on === m && !TIP.pinned) tipHide(); });
document.addEventListener("click", e => {
  const m = infoOf(e.target);
  if (m) {   // capture: stop a <summary> folding or a <label> ticking its box
    e.preventDefault(); e.stopPropagation();
    if (TIP.on === m && TIP.pinned) tipHide(); else tipShow(m, true);
    return;
  }
  if (TIP.on && !(e.target.closest && e.target.closest("#tipPop"))) tipHide();
}, true);
document.addEventListener("keydown", e => {
  const m = infoOf(e.target);
  if (m && (e.key === "Enter" || e.key === " ")) {
    e.preventDefault(); e.stopPropagation();
    if (TIP.on === m && TIP.pinned) tipHide(); else tipShow(m, true);
  } else if (e.key === "Escape" && TIP.on) { e.stopPropagation(); tipHide(); }
}, true);
// The page repaints itself (Status every 10 s), which replaces the marker a tip hangs from: find its twin and
// stay. A scroll or a resize moves the tip with its marker; a marker that's gone for good takes the tip with it.
function tipFollow() {
  if (!TIP.on) return;
  if (!TIP.on.isConnected) {
    const twin = [...document.querySelectorAll(".info[data-tip]")].find(m => m.dataset.tip === TIP.on.dataset.tip && m.offsetParent);
    if (!twin) return tipHide();
    TIP.on = twin;
  }
  if (!TIP.on.offsetParent) return tipHide();      // its tab or fold closed
  tipShow(TIP.on, TIP.pinned);
}
new MutationObserver(() => { if (TIP.on && !TIP.on.isConnected) tipFollow(); })
  .observe(document.documentElement, { childList: true, subtree: true });
addEventListener("scroll", tipFollow, true);
addEventListener("resize", tipFollow);

function paintAbout(a) {
  ST.about = a;
  const rows = [
    ["Version", a.version], ["Up", ago(a.up_seconds)], ["Robot", a.robot], ["Tells it to call", a.advertise],
    ["Voice channel", a.channel_open ? (a.speaking ? "open, speaking" : a.deaf ? "open, not listening" : "open, listening") : "closed"],
    ["Night", a.night_now ? "on" : "off"],
    ["Hand on the head", a.hand && a.hand.down ? `yes, ${((a.hand.to_ms - a.hand.from_ms) / 1000).toFixed(1)} s so far` : "no"],
    ["State folder", a.state],
  ];
  $("facts").innerHTML = rows.map(([k, v]) => `<span>${escapeHtml(k)}</span><b>${escapeHtml(v)}</b>`).join("");
}

// ── Modals: open, close, Esc. Closed by ✖ or Esc only, never by a stray click outside (a half-typed
// Wi-Fi password, or a USB write, shouldn't vanish because the mouse slipped). ──
function modalOpen(id) { $(id).classList.add("open"); }
function modalClose(id) {
  $(id).classList.remove("open");
  if (id === "setModal") forgetSecrets();
  if (id === "addModal") { $("usbPass").value = ""; $("bdPass").value = ""; }
  if (id === "fwModal") { $("fwmPass").value = ""; clearTimeout(FW.timer); }
  if (id === "apPutModal" || id === "apDiagModal") apOpen();
}
document.addEventListener("keydown", e => {
  if (e.key === "Escape") document.querySelectorAll(".modal-back.open").forEach(m => { if (m.id !== "tokenModal") modalClose(m.id); });
});

// ── One log panel, used wherever a log shows: the Logs tab (this box) and a body's Logs (docs/ui/logs.txt) ──
// makeLog(el, {title(), fetch(lines) -> [line, ...], note?}) draws Copy / Refresh / Last N lines / Export and the box.
function makeLog(el, o) {
  el.innerHTML = `<div class="row logbar">
      <button class="btn primary" data-a="copy">Copy</button>
      <button class="btn" data-a="refresh">Refresh</button>
      <label class="muted tiny">Last <select data-a="lines"><option>100</option><option selected>200</option><option>500</option><option>2000</option></select> lines</label>
      ${o.note ? tip(o.note) : ""}
      <span class="muted tiny" data-a="msg"></span>
      <span class="spacer"></span>
      <button class="btn" data-a="export">Export</button>
    </div>
    <pre class="log">…</pre>`;
  const q = a => el.querySelector(`[data-a="${a}"]`), pre = el.querySelector("pre");
  const panel = { lines: [] };
  const text = () => `${o.title()}, ${new Date().toISOString()}\n` + panel.lines.join("\n");
  panel.load = async () => {
    q("msg").textContent = "";
    try {
      panel.lines = await o.fetch(Number(q("lines").value));
      pre.textContent = panel.lines.join("\n") || (o.empty || "(the log is empty)");
      pre.scrollTop = pre.scrollHeight;
    } catch (e) { panel.lines = []; pre.textContent = why(e); }
  };
  q("refresh").onclick = panel.load;
  q("lines").onchange = panel.load;
  q("copy").onclick = async () => {
    if (!panel.lines.length) await panel.load();
    try { await navigator.clipboard.writeText(text()); q("msg").textContent = `Copied ${panel.lines.length} lines.`; }
    catch (e) {   // no clipboard without https on some browsers: select it so ctrl+c works
      const r = document.createRange(); r.selectNodeContents(pre);
      const sel = getSelection(); sel.removeAllRanges(); sel.addRange(r);
      q("msg").textContent = "Selected: press Ctrl+C.";
    }
  };
  q("export").onclick = async () => {
    if (!panel.lines.length) await panel.load();
    const stamp = new Date().toISOString().slice(0, 19).replace(/[:T]/g, "-");
    download(`${o.title().toLowerCase().replace(/[^a-z0-9]+/g, "-")}-${stamp}.txt`, text(), "text/plain");
  };
  return panel;
}

// A robot's own recent log, asked through this box (which adds the robot's token). Plain text, no line count:
// the last n are cut here. `keep` narrows it to lines that name something (an appendage's modal).
async function robotLog(name, n, keep) {
  let lines = (await getText(`/robots/${encodeURIComponent(name)}/api/log`)).split(/\r?\n/);
  if (lines.length && !lines[lines.length - 1]) lines.pop();
  if (keep) lines = lines.filter(keep);
  return lines.slice(-n);
}
const ROBOT_LOG_NOTE = "The robot's own recent log, kept in its memory. A restart starts it again.";

// The Logs tab: this box's own log, or any body's, picked at the top (docs/ui/logs.txt).
let SOMA_LOG = null;
async function loadLogs() {
  const pick = $("logSource"), keep = pick.value;
  try {
    const t = await getJson("/bodies");
    pick.innerHTML = '<option value="">Soma (this box)</option>' + t.bodies.filter(b => b.url).map(b =>
      `<option value="${escapeHtml(b.name)}">${escapeHtml(b.name)}${b.driven ? " (driven)" : ""}</option>`).join("");
    pick.value = t.bodies.some(b => b.name === keep && b.url) ? keep : "";
  } catch (e) { /* an older Soma without bodies: this box's log only */ }
  SOMA_LOG = SOMA_LOG || makeLog($("logPanel"), {
    title: () => $("logSource").value ? `${$("logSource").value} log` : "SerenSoma log",
    note: "Soma's own log: what anyone says to it never shows here, each thing it heard is only how many words, and a token shows as <token>. A body's log is the robot's own recent log, kept in its memory; a restart starts it again. Paste what you copy anywhere you like.",
    fetch: async n => $("logSource").value ? robotLog($("logSource").value, n) : (await api(`/api/logs?lines=${n}`)).lines,
  });
  return SOMA_LOG.load();
}

// A body's Logs button: that robot's log in the same panel.
const BODY_LOG = { panel: null, name: null };
function stLogs(name) {
  BODY_LOG.name = name;
  BODY_LOG.panel = BODY_LOG.panel || makeLog($("stLogPanel"), {
    title: () => `${BODY_LOG.name} log`,
    note: ROBOT_LOG_NOTE,
    fetch: n => robotLog(BODY_LOG.name, n),
  });
  $("stLogTitle").textContent = `${name} log`;
  modalOpen("stLogModal");
  BODY_LOG.panel.load();
}

document.addEventListener("DOMContentLoaded", () => {
  watch("/api/about", 5000, paintAbout, e => { $("facts").textContent = why(e); });
  statusOpen();
});

// ── Status: one fold-out card per body (Chad's drawing, docs/ui/status.txt) ──
// The header row says what it is and whether it's well; the card under it says why, and holds its
// buttons. Checkboxes wait for Save. ↺ asks that one body again: it never reboots anything.
const ST = { open: {}, timer: null, list: [], info: {}, pending: {}, msg: {}, about: null };
const stUrl = name => `/bodies/${encodeURIComponent(name)}`;
const hostOf = url => url ? url.replace(/^https?:\/\//, "").replace(/\/$/, "").replace(/:8080$/, "") : "";
const stBody = name => ST.list.find(b => b.name === name);

async function stAsk(b) {
  const status = async () => {
    if (!b.url) return { s: { error: "hasn't checked in yet", offline: true }, ms: null };
    const t0 = performance.now();
    try { const s = await getJson(`${stUrl(b.name)}/status`); return { s, ms: Math.round(performance.now() - t0) }; }
    catch (e) { return { s: { error: e.message, offline: /couldn't reach/.test(e.message) }, ms: null }; }
  };
  const [{ s, ms }, ap] = await Promise.all([status(), getJson(`/appendages?body=${encodeURIComponent(b.name)}`).catch(() => null)]);
  ST.info[b.name] = { s, ms, ap };
}

async function statusOpen() {
  clearTimeout(ST.timer);
  let t;
  try { t = await getJson("/bodies"); } catch (e) { $("stBodies").innerHTML = `<p class="msg tiny bad">${escapeHtml(why(e))}</p>`; return; }
  ST.list = t.bodies;
  // The staged list, for a built firmware's recipe on each card (2 Dec 2026). Never holds the cards up.
  getJson("/firmware").then(f => { FW.data = f; }).catch(() => {});
  await Promise.all(ST.list.map(stAsk));
  stPaint();
  if (document.querySelector('[data-tab="status"].active')) ST.timer = setTimeout(statusOpen, 10000);
}

async function stRefresh(name) {
  const b = stBody(name);
  if (!b) return statusOpen();
  delete ST.info[name]; ST.msg[name] = null; stPaint();
  await stAsk(b); stPaint();
}

// ── Units: a body's parts gathered back into the units they came from ──
// The robot (and the plan) list parts: "key" a button, "key_light" a pixel. Somebody plugged in a Key, so that's
// what the page says: "Key · Port A: button + light". A part no catalogue unit explains is shown on its own.
const shortTitle = t => String(t || "").replace(/^M5 (Unit|Module) /, "").replace(/\s*\(.*$/, "");
const KIND_WORD = { button: "button", pixel: "light", flashlight: "light", fan: "fan" };
const kindWord = k => KIND_WORD[k] || k;
const reEsc = s => s.replace(/[.*+?^${}()|[\]\\]/g, "\\$&");
function partRole(tpl, kind) {
  const suf = tpl.replace("{name}", "").replace(/^_/, ""), w = kindWord(kind);
  return !suf ? w : suf === w ? suf : `${suf} ${w}`;
}
// Which port a unit's parts sit on, from the plan's pins and the port wiring; failing that, the bare GPIOs.
function portOf(ap, names) {
  const ports = ap.ports || {};
  for (const n of names) {
    const e = (ap.plan || []).find(x => x.name === n);
    if (!e) continue;
    const pins = Object.values(e.pins || {});
    // Back (the Proto socket) shares Port B's wires, so a unit on G9/G8 can be in either door (6 Dec 2026).
    for (const g of pins) { const on = Object.entries(ports).filter(([, w]) => Object.values(w).includes(g)).map(([p]) => p);
      if (on.length) return on.length > 1 ? `Port ${on.filter(p => p !== "Back").join("/")} or Back` : portLabel(on[0]); }
    if (pins.length) return pins.map(g => `G${g}`).join(" ");
  }
  return "";
}
function unitsOf(ap) {
  if (!ap) return [];
  const said = ap.robot && ap.robot.reported ? ap.robot.appendages || [] : null;
  const ticked = (ap.plan || []).filter(a => a.on);
  const parts = said ? said.map(a => ({ name: a.name, kind: a.kind, ok: a.ok, error: a.error, state: a.state }))
    .concat(ticked.filter(a => !said.some(x => x.name === a.name)).map(a => ({ name: a.name, kind: a.kind, ok: true, planned: true })))
    : ticked.map(a => ({ name: a.name, kind: a.kind, ok: true, planned: true }));
  const left = new Map(parts.map(p => [p.name, p])), out = [];
  const add = (unit, u, n, mine) => {
    mine.forEach(x => left.delete(x.p.name));
    const ps = mine.map(x => x.p);
    out.push({ unit, title: u ? u.title : ps[0].kind, short: u ? shortTitle(u.title) : ps[0].name, name: n,
      named: !!u && n !== u.name, roles: mine.map(x => x.role), parts: ps.map(x => x.name), state: ps.map(x => x.state),
      where: u && u.attach === "stack" ? "in the stack" : portOf(ap, ps.map(x => x.name)),
      ok: ps.every(x => x.ok), planned: ps.every(x => x.planned),
      error: ps.filter(x => !x.ok).map(x => `${x.name}: ${x.error || "not working"}`).join("; ") });
  };
  const cat = Object.entries(ap.catalogue || {}).filter(([, u]) => u.parts && u.parts.length)
    .sort((a, b) => b[1].parts.length - a[1].parts.length);
  for (const [id, u] of cat) {
    const first = u.parts[0], re = new RegExp("^" + reEsc(first.name).replace("\\{name\\}", "(.+)") + "$");
    for (const p of [...left.values()]) {
      if (!left.has(p.name) || p.kind !== first.kind) continue;
      const m = p.name.match(re);
      if (!m) continue;
      const mine = u.parts.map(q => ({ q, p: left.get(q.name.replace("{name}", m[1])), role: partRole(q.name, q.kind) }));
      if (mine.every(x => x.p && x.p.kind === x.q.kind)) add(id, u, m[1], mine);
    }
  }
  for (const p of [...left.values()]) add(null, null, p.name, [{ p, role: kindWord(p.kind) }]);
  return out;
}
const unitLabel = x => `${x.short}${x.named ? ` “${x.name}”` : ""}${x.where ? ` · ${x.where}` : ""}: ${x.roles.join(" + ")}`;
const unitMark = x => !x.ok ? "✗" : x.planned ? "○" : "●";
const unitWhy = x => !x.ok ? x.error : x.planned ? "In the list here, but the robot hasn't got it yet: Send it from the Appendages tab." : "Working.";

// A firmware built here is "<base>+<hash>" (builds.py); the staged list knows its recipe, so the card can say
// "1.0.0 + fan, light" instead of a hash. Anything else is shown as the robot says it.
function fwRecipe(v) {
  const st = (FW.data && FW.data.staged) || [];
  const row = st.find(x => x.version === v);
  return row && row.recipe ? row.recipe : null;
}
function fwLabel(v) {
  const r = fwRecipe(v);
  if (!r) return v;
  const ks = Object.keys(r.kinds || {});
  return `${r.base_version} + ${ks.length ? ks.join(", ") : "no appendages"}`;
}
function fwRecipeWhy(v) {
  const r = fwRecipe(v);
  if (!r) return "";
  const ks = Object.entries(r.kinds || {}).map(([k, ver]) => `${k} ${ver}`).join(", ") || "none";
  return `Built on this box as ${v}: ${r.base} (${String(r.commit || "").slice(0, 7)}) with ${ks}.`;
}

// The network a robot is on and how well it hears it (/api/status "wifi", firmware of 2 Dec 2026 on). The words use
// the robot's own signal-icon thresholds (hal_network.cpp): -65 dBm and up good, -75 and up ok, below that weak.
const wifiStrength = rssi => rssi >= -65 ? "good" : rssi >= -75 ? "ok" : "weak";
function wifiLabel(w) {
  if (!w || typeof w.rssi !== "number") return "—";
  return `${w.ssid || "?"} · ${String(w.rssi).replace("-", "−")} dBm (${wifiStrength(w.rssi)})`;
}
function wifiWhy(on, w) {
  if (!on) return "It isn't answering, so there's nothing to read.";
  if (!w) return "This robot's firmware doesn't say which network it's on: it needs a newer firmware (2 Dec 2026 on).";
  return "The network it's on, and how well it hears it: -65 dBm and up is good, -75 and up is ok, below that is weak.";
}

function stState(i) {
  if (!i) return { cls: "wait", label: "… asking", why: "" };
  if (i.s.error) return i.s.offline ? { cls: "off", label: "⭘ offline", why: i.s.error } : { cls: "bad", label: "⮾ error", why: i.s.error };
  const broken = unitsOf(i.ap).filter(a => !a.ok);
  if (broken.length) return { cls: "bad", label: "⮾ error", why: broken.map(a => a.error).join("; ") };
  return { cls: "ok", label: "⏺ online", why: "" };
}

function stCard(b) {
  const i = ST.info[b.name], s = (i && i.s) || {}, on = !!i && !s.error, st = stState(i);
  const p = s.power || {}, pend = ST.pending[b.name] || {}, n = b.name;   // names are a-z, 0-9 and dashes: safe in an onclick
  const open = ST.open[n] ?? (b.driven || ST.list.length === 1);
  const flags = [b.driven && "driven", b.bench && "bench"].filter(Boolean).join(", ");
  // The firmware doesn't report camera or microphone switches yet; when /api/status carries
  // privacy: {cameraOff, micOff}, the icons show by themselves.
  const priv = s.privacy || {};
  const icons = (priv.cameraOff ? '<span title="Camera off">🎥🚫</span>' : "") + (priv.micOff ? '<span title="Microphone off">🎙️🚫</span>' : "");
  const val = v => on ? (v ?? "?") : "—";
  const units = unitsOf(i && i.ap);
  const inv = units.map(x => `<li class="${x.ok ? (x.planned ? "muted" : "") : "bad"}" title="${escapeHtml(unitWhy(x))}">${unitMark(x)} ${escapeHtml(unitLabel(x))}</li>`).join("")
            || '<li class="muted">nothing attached</li>';
  // No catalogue unit says it's one-only, so every kind stays on offer: two flashlights is fine.
  const can = Object.values((i && i.ap && i.ap.catalogue) || {}).map(u =>
    `<li class="muted"${u.addable ? "" : ` title="${escapeHtml(u.why || "")}"`}>○ ${escapeHtml(shortTitle(u.title))}</li>`).join("");
  const bench = pend.bench ?? b.bench, drive = b.driven || !!pend.driven;
  const dirty = (pend.bench !== undefined && pend.bench !== b.bench) || (!!pend.driven && !b.driven);
  const voice = b.driven ? `this box${ST.about ? ", " + ST.about.advertise : ""}` : "none yet";
  const m = ST.msg[n];
  return `<details class="card stbody" ${open ? "open" : ""} ontoggle="ST.open['${n}'] = this.open">
    <summary class="sthead">
      <b class="name">${escapeHtml(n)}</b>
      <span class="ip">${escapeHtml(hostOf(b.url) || "no address yet")}</span>
      <span class="who">${b.vacant ? '<span class="muted">vacant</span>' : escapeHtml(b.occupant)}</span>
      <span class="flags muted">${escapeHtml(flags)}</span>
      <span class="priv">${icons}</span>
      <span class="state ${st.cls}" title="${escapeHtml(st.why)}">${st.label}</span>
      <button class="btn ghost small" title="Ask it again (never reboots)" onclick="event.preventDefault(); event.stopPropagation(); stRefresh('${n}')">↺</button>
    </summary>
    <div class="stgrid">
      <div class="facts">
        <span>Firmware${fwRecipe(s.firmware) ? " " + tip(fwRecipeWhy(s.firmware)) : ""}</span><b>${escapeHtml(val(fwLabel(s.firmware)))}</b>
        <span>MAC</span><b>${escapeHtml(b.mac || "?")}</b>
        <span>Address</span><b>${escapeHtml(b.url || "none yet")}</b>
      </div>
      <div class="facts">
        <span>Temp ${tip("The power chip's temperature.")}</span><b>${escapeHtml(on && p.chipTempC != null ? p.chipTempC + " °C" : "—")}</b>
        <span>Ping ${tip("How long this box took to get its status back.")}</span><b>${escapeHtml(i && i.ms != null ? i.ms + " ms" : "—")}</b>
        <span>Wi-Fi ${tip(wifiWhy(on, s.wifi))}</span><b>${escapeHtml(on ? wifiLabel(s.wifi) : "—")}</b>
      </div>
      <div class="stparts">
        <h4>Appendages ${tip("What's attached, by unit and port: ● working, ✗ in trouble, ○ in the list but not on the robot yet (hover a line for why). Below it, the units this box knows. To change them, use the Appendages tab.")}</h4>
        <ul class="inv">${inv}</ul>
        ${can ? `<div class="tiny muted">Can add</div><ul class="inv">${can}</ul>` : ""}
      </div>
      <div class="facts stwide">
        <span>Voice server ${tip(b.driven ? "The box it talks and listens through. Change it in Settings." : "Only the driven body has a voice today. A voice server per body comes later (docs/bodies.md, step 4).")}</span><b>${escapeHtml(voice)}</b>
        <span>Driver ${tip("Which mind wears this body. Change it in Settings.")}</span><b>${b.vacant ? '<span class="muted">nobody (vacant)</span>' : escapeHtml(b.occupant)}</b>
      </div>
      <div class="stflags">
        <label><input type="checkbox" ${drive ? "checked" : ""} ${b.driven ? "disabled" : ""} onchange="stStage('${n}', 'driven', this.checked)"> Driven
          ${tip(b.driven ? "This is the robot Soma talks to. To change that, tick Driven on another body." : "Tick and Save to make this the robot Soma talks to. Only one body is driven at a time.")}</label>
        <label><input type="checkbox" disabled> Disable camera ${tip("Coming: the robot can't switch its camera off yet.")}</label>
        <label><input type="checkbox" ${bench ? "checked" : ""} onchange="stStage('${n}', 'bench', this.checked)"> Bench
          ${tip("A body for testing and appendage work: no build-ups, no touch reading, kept out of the mic-light history.")}</label>
        <label><input type="checkbox" disabled> Disable microphone ${tip("Coming: the robot can't switch its microphone off yet.")}</label>
      </div>
    </div>
    ${on ? `<details class="stmore"><summary class="tiny muted">More about it</summary><div class="facts tiny">
      <span>Battery</span><b>${escapeHtml(`${s.batteryLevel ?? "?"}%${s.charging ? ", charging" : ""}`)}</b>
      <span>Up</span><b>${escapeHtml(ago(Math.round((s.uptimeMs || 0) / 1000)))}</b>
      <span>USB power</span><b>${escapeHtml(p.usbGood ? `${(p.usbMv / 1000).toFixed(2)} V` : "no")}</b>
      <span>Free memory</span><b>${escapeHtml(`${Math.round((s.freeInternalHeap || 0) / 1024)} KB inside`)}</b>
      <span>Last restart</span><b>${escapeHtml(s.resetReason || "?")}</b></div></details>` : ""}
    ${st.why ? `<p class="sterr tiny">${escapeHtml(st.why)}</p>` : ""}
    <div class="stfoot">
      <button class="btn danger" ${b.driven ? 'disabled title="The driven body can\'t be removed: make another one driven first"' : ""} onclick="bodiesRemove('${n}')">Remove</button>
      <span class="spacer"></span>
      <button class="btn" onclick="stSettings('${n}')">Settings</button>
      <button class="btn" ${b.url ? "" : 'disabled title="It hasn\'t checked in yet"'} onclick="stLogs('${n}')">Logs</button>
      <button class="btn primary" id="stSave-${n}" ${dirty ? "" : "disabled"} onclick="stSave('${n}')">Save</button>
    </div>
    ${m ? `<div class="msg tiny ${m.bad ? "bad" : "ok"}">${escapeHtml(m.text)}</div>` : ""}
  </details>`;
}

function stPaint() {
  keepingScroll("#stBodies", () => {
    $("stBodies").innerHTML = ST.list.length ? ST.list.map(stCard).join("")
      : '<div class="card"><p class="muted tiny">No bodies yet. Use ＋ Add a body, below.</p></div>';
  });
}

function stStage(name, what, value) {
  const b = stBody(name), pend = ST.pending[name] = ST.pending[name] || {};
  if (value === (what === "driven" ? b.driven : b.bench)) delete pend[what]; else pend[what] = value;
  const dirty = (pend.bench !== undefined && pend.bench !== b.bench) || (!!pend.driven && !b.driven);
  const btn = $(`stSave-${name}`); if (btn) btn.disabled = !dirty;
}

async function stSave(name) {
  const b = stBody(name), pend = ST.pending[name] || {};
  if (pend.driven && !b.driven && !confirm(`Make ${name} the robot Soma talks to? Its token becomes Soma's robot token, and the one ` +
      "driven now keeps its own as a listed body. Anything holding the old robot token directly needs it again.")) return;
  try {
    if (pend.bench !== undefined && pend.bench !== b.bench) await post(stUrl(name), { bench: pend.bench });
    if (pend.driven && !b.driven) await post(stUrl(name), { driven: true });
    delete ST.pending[name];
    ST.msg[name] = { text: "Saved." };
  } catch (e) { ST.msg[name] = { text: e.message, bad: true }; }
  statusOpen();
}

// ── Set up and Firmware: this box's own routes ──────────────────────
// Their own fetch: api() keeps only the status, and here the reason is the useful part
// ("this robot's firmware has no /api/config yet: ..."). This server answers a no in plain text.
function say(id, text, bad) { const m = $(id); m.textContent = text || ""; m.className = "msg tiny" + (text ? (bad ? " bad" : " ok") : ""); }

async function call(path, opts) {
  const headers = Object.assign({}, opts.headers || {}), tok = getToken();
  if (tok) headers.Authorization = "Bearer " + tok;
  const r = await fetch(path, Object.assign({}, opts, { headers }));
  if (!r.ok) {
    const text = (await r.text()).trim();
    throw new Error(r.status === 401 ? "This page needs the body's token (🔑 Token, top right)." : text || `${r.status} ${r.statusText}`);
  }
  return r;
}
const post = (path, body) => call(path, { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify(body) });

function setupKeys() {
  const v = id => $(id).value.trim(), keys = {};
  if (v("suSsid")) keys.wifi = { ssid: v("suSsid"), password: $("suPass").value };
  keys.voice = v("suVoice") || "auto";
  if (v("suTsKey") || v("suTsName")) {
    keys.tailnet = {};
    if (v("suTsKey")) keys.tailnet.key = v("suTsKey");
    if (v("suTsName")) keys.tailnet.name = v("suTsName");
  }
  return keys;
}
function forgetSecrets() { $("suPass").value = ""; $("suTsKey").value = ""; }

// The Settings modal on a body's card. Send goes to the driven robot only (/robot/config: Soma keeps the
// driven robot's token, and rotates it); any body can have its card made.
const SET = { name: null };
function stSettings(name) {
  const b = stBody(name); if (!b) return;
  SET.name = name;
  $("setTitle").textContent = `Settings: ${name}`;
  $("setName").value = name; $("setOccupant").value = b.occupant || "";
  ["suSsid", "suPass", "suVoice", "suTsKey", "suTsName"].forEach(id => { $(id).value = ""; });
  $("suRotate").checked = false;
  $("suSend").disabled = !b.driven; $("suRotate").disabled = !b.driven;
  $("suWhich").textContent = b.driven ? "" : "Soma can only send settings to the robot it drives. For this one, download its card and put it on its SD card.";
  say("setMsg", ""); say("suMsg", "");
  modalOpen("setModal");
}
async function setSaveBody() {
  const b = stBody(SET.name); if (!b) return;
  const to = $("setName").value.trim(), who = $("setOccupant").value.trim() || null, change = {};
  if (to && to !== b.name) change.rename = to;
  if (who !== (b.occupant || null)) change.occupant = who;
  if (!Object.keys(change).length) { say("setMsg", "Nothing changed."); return; }
  try {
    await post(stUrl(b.name), change);
    if (change.rename) { ST.open[to] = ST.open[b.name]; SET.name = to; $("setTitle").textContent = `Settings: ${to}`; }
    say("setMsg", "Saved.");
    statusOpen();
  } catch (e) { say("setMsg", e.message, true); }
}

async function setupSend() {
  const b = stBody(SET.name);
  if (!b || !b.driven) { say("suMsg", "Soma can only send settings to the robot it drives.", true); return; }
  const keys = setupKeys(), rotate = $("suRotate").checked;
  const what = [keys.wifi && `Wi-Fi to ${keys.wifi.ssid}`, `voice server ${keys.voice}`,
                keys.tailnet && "the tailnet", rotate && "a new token"].filter(Boolean).join(", ");
  if (!confirm(`Send ${what} to the robot? It saves them and reboots.` +
               (keys.wifi ? "\n\nA wrong Wi-Fi password takes it off the network until it gets a soma.yaml card." : ""))) return;
  say("suMsg", "Sending...");
  try {
    const r = await (await post("/robot/config", { ...keys, rotate_token: rotate })).json();
    forgetSecrets(); $("suRotate").checked = false;
    say("suMsg", `The robot saved: ${r.changed.join(", ") || "nothing new"}.` +
        (r.rebooting ? " It's rebooting; give it half a minute." : "") + (r.token_rotated ? " New token written down here." : ""));
  } catch (e) { say("suMsg", e.message, true); }
}

async function setupCard() {
  const b = stBody(SET.name);
  const path = !b || b.driven ? "/robot/soma.yaml" : `${stUrl(b.name)}/soma.yaml`;   // the driven body's card, or that body's own
  say("suMsg", "Making it...");
  try {
    const text = await (await post(path, setupKeys())).text();
    const a = Object.assign(document.createElement("a"),
                            { href: URL.createObjectURL(new Blob([text], { type: "text/yaml" })), download: "soma.yaml" });
    document.body.append(a); a.click(); a.remove(); setTimeout(() => URL.revokeObjectURL(a.href), 1000);
    forgetSecrets();
    say("suMsg", "Downloaded. Copy it to the root of the robot's microSD card and boot it; it reads it and deletes it. " +
                 "It holds the robot's token, so don't leave it lying around.");
  } catch (e) { say("suMsg", e.message, true); }
}

// ── Firmware (docs/ui/firmware.txt): the list, newest few first, the rest under Previous releases ──
const FW = { data: null, bodies: [], usb: null, version: null, probe: null, timer: null };
const FW_SHOWN = 3;
const isDev = v => /dev/i.test(v || "");
// "release fw-v0.1.1" from the repo in use links to that release; "uploaded" is a build of your own.
function fwFrom(s, repo) {
  const m = /^release (\S+)/.exec(s.source || "");
  if (!m) return escapeHtml(s.source || "?");
  if (!repo) return `release <span class="muted tiny">${escapeHtml(m[1])}</span>`;
  return `${escapeHtml(repo.split("/").pop())}<br><a class="tiny" href="https://github.com/${encodeURI(repo)}/releases/tag/${encodeURIComponent(m[1])}" ` +
         `target="_blank" rel="noopener">${escapeHtml(m[1])} on GitHub</a>`;
}
async function loadFirmware() {
  let f;
  try { f = await (await call("/firmware", {})).json(); } catch (e) { say("fwMsg", e.message, true); return; }
  FW.data = f;
  if (document.activeElement !== $("fwRepo")) $("fwRepo").value = f.repo || "";
  const bodies = f.bodies || [], armedFor = f.armed_for || {};
  const staged = f.staged || [], armed = f.armed ? f.armed.version : null;
  const row = s => {
    const on = bodies.filter(b => b.firmware === s.version).map(b => b.name);
    if (!on.length && !bodies.length && s.version === f.robot) on.push("the robot");
    const armedOn = Object.entries(armedFor).filter(([, a]) => a.version === s.version).map(([n]) => n || "the robot");
    const note = [on.length && `on ${on.join(", ")}`, armedOn.length && `armed for ${armedOn.join(", ")}`].filter(Boolean).join(" · ");
    const isArmed = s.version === armed || armedOn.length;
    return `<tr><td><b>${escapeHtml(s.version)}</b>${isDev(s.version) ? ' <span class="pill">dev</span>' : ""}` +
      `${note ? `<br><span class="muted tiny">${escapeHtml(note)}</span>` : ""}</td>` +
      `<td>${fwFrom(s, f.repo)}</td><td class="num">${Math.round(s.size / 1024).toLocaleString()} KB</td>` +
      `<td class="num">${new Date(s.staged_at * 1000).toLocaleDateString([], { dateStyle: "medium" })}</td>` +
      `<td class="acts"><button class="btn danger" data-fwdrop="${escapeHtml(s.version)}"` +
      `${isArmed ? ' disabled title="It\'s armed for a robot\'s next check-in"' : ""}>Remove</button>` +
      `<button class="btn primary" data-fw="${escapeHtml(s.version)}">Install</button></td></tr>`;
  };
  $("fwRows").innerHTML = staged.slice(0, FW_SHOWN).map(row).join("") ||
    `<tr><td colspan="5" class="muted tiny">Nothing here yet: Fetch Latest, or upload a build.</td></tr>`;
  const older = staged.slice(FW_SHOWN);
  $("fwOlder").hidden = !older.length;
  $("fwOlderCount").textContent = older.length;
  $("fwOldRows").innerHTML = older.map(row).join("");
  document.querySelectorAll("#firmware button[data-fw]").forEach(b => b.onclick = () => installFirmware(b.dataset.fw));
  document.querySelectorAll("#firmware button[data-fwdrop]").forEach(b => b.onclick = () => removeFirmware(b.dataset.fwdrop));
}

async function fwRepoSave() {
  try {
    const r = await (await post("/firmware/repo", { repo: $("fwRepo").value.trim() })).json();
    say("fwMsg", r.custom ? `Releases come from ${r.repo} now.` : `Back to the config's: ${r.repo}.`);
    loadFirmware();
  } catch (e) { say("fwMsg", e.message, true); }
}

async function removeFirmware(version) {
  const on = ((FW.data && FW.data.bodies) || []).filter(b => b.firmware === version).map(b => b.name);
  const running = on.length ? `\n\n${on.join(", ")} ${on.length > 1 ? "are running it and keep" : "is running it and keeps"} running it; ` +
                              "you just can't install it again from here." : "";
  if (!confirm(`Remove ${version} from this box?${running}\n\nA release can be fetched again; a build of your own is gone ` +
               "unless you still have the file.")) return;
  try {
    await call(`/firmware/staged/${encodeURIComponent(version)}`, { method: "DELETE" });
    say("fwMsg", `Removed ${version}.`); loadFirmware();
  } catch (e) { say("fwMsg", e.message, true); }
}

async function fetchFirmware() {
  say("fwMsg", "Fetching the latest release and checking it...");
  try {
    const s = await (await post("/firmware/fetch", { version: "latest" })).json();
    say("fwMsg", `Got ${s.version} (${s.source}), checked.`); loadFirmware();
  } catch (e) { say("fwMsg", e.message, true); }
}

async function uploadFirmware() {
  const file = $("fwFile").files[0], version = $("fwVersion").value.trim();
  if (!file || !version) { say("fwMsg", "Pick the .bin and say its version.", true); return; }
  say("fwMsg", "Uploading it...");
  try {
    const s = await (await call(`/firmware/upload?version=${encodeURIComponent(version)}`,
                                { method: "PUT", headers: { "Content-Type": "application/octet-stream" }, body: file })).json();
    say("fwMsg", `Added ${s.version}.`); $("fwFile").value = ""; $("fwVersion").value = ""; loadFirmware();
  } catch (e) { say("fwMsg", e.message, true); }
}

// ── Install: where it goes. A body on the network is offered it on its next check-in (and rebooted so that's
// now); a robot on USB is set up with it from scratch, the same way as ＋ Add a body. ──
// ── Build: the firmware compiled with the appendages a robot carries (builds.py, 2 Dec 2026). Units are ticked;
// what goes to the build is their parts' kinds. Install sends whatever FW.version is: the row's, or the build's. ──
const FWB = { can: false, why: "", bases: [], kinds: {}, tick: new Set(), touched: false, dirty: false, timer: null, building: false };
const fwmUnits = () => Object.entries((AP.data && AP.data.catalogue) || {}).filter(([, u]) => u.addable && u.parts.length);
const unitKinds = u => [...new Set(u.parts.map(p => p.kind))];
function fwmTicked() {
  const out = new Set();
  fwmUnits().forEach(([id, u]) => { if (FWB.tick.has(id)) unitKinds(u).forEach(k => out.add(k)); });
  return [...out].sort();
}
function fwmPartsPaint() {
  const units = fwmUnits();
  if (!units.length) { $("fwmParts").innerHTML = '<li class="muted">no units in the catalogue</li>'; fwmBuildSay(); return; }
  $("fwmParts").innerHTML = units.map(([id, u]) => {
    const ks = unitKinds(u), have = FWB.can && ks.every(k => FWB.kinds[k]);
    const vers = ks.map(k => `${k} ${(FWB.kinds[k] || {}).version || "?"}`).join(" + ");
    const why = !FWB.can ? FWB.why : have ? vers : `not in ${$("fwmBase").value || "this base"}`;
    return `<li title="${escapeHtml(why)}"><label><input type="checkbox" data-unit="${escapeHtml(id)}"${have ? "" : " disabled"}` +
      `${FWB.tick.has(id) && have ? " checked" : ""}> ${escapeHtml(shortTitle(u.title))}` +
      ` <span class="muted tiny">${escapeHtml(have ? vers : (FWB.can ? why : ""))}</span></label></li>`;
  }).join("");
  $("fwmParts").querySelectorAll("input[data-unit]").forEach(el => el.onchange = () => {
    el.checked ? FWB.tick.add(el.dataset.unit) : FWB.tick.delete(el.dataset.unit);
    FWB.touched = true;
    fwmBuildSay();
  });
  fwmBuildSay();
}
// What the version Install would send carries, when this box knows (a build of its own); null when it doesn't.
function fwmCarries(v) {
  const row = ((FW.data && FW.data.staged) || []).find(x => x.version === v);
  return row && row.recipe ? Object.keys(row.recipe.kinds || {}).sort() : null;
}
function fwmBuildSay() {
  const want = fwmTicked(), has = fwmCarries(FW.version);
  const same = !!has && has.join() === want.join();
  $("fwmBuildGo").hidden = !FWB.can;
  $("fwmBuildGo").disabled = FWB.building || !$("fwmBase").value;
  // A changed list has to be built before Install can send it; an unchanged one goes as it is.
  FWB.dirty = FWB.can && FWB.touched && !same;
  $("fwmGo").disabled = !$("fwmTo").value || FWB.building || FWB.dirty;
  $("fwmGo").title = FWB.dirty ? "Build it first: the ticked appendages aren't in this firmware yet" : "";
  $("fwmBuildSays").textContent = !FWB.can ? `This box can't build: ${FWB.why}`
    : FWB.building ? "Building..."
    : FWB.dirty ? `Build it to put ${want.length ? want.join(", ") : "no appendages"} in.`
    : has ? `${FW.version} carries ${has.length ? has.join(", ") : "no appendages"}.` : "";
}
async function fwmBuildOpen() {
  FWB.tick = new Set(); FWB.touched = false; FWB.kinds = {}; $("fwmBuildJob").innerHTML = "";
  try {
    const b = await getJson("/firmware/builds");
    FWB.can = !!b.can; FWB.why = b.why || ""; FWB.bases = b.bases || [];
    if (b.job && !["done", "failed"].includes(b.job.state)) fwmBuildWatch();
  } catch (e) { FWB.can = false; FWB.why = why(e); FWB.bases = []; }
  // The base: the one this version was built on, or the release it is, or the newest.
  const row = ((FW.data && FW.data.staged) || []).find(x => x.version === FW.version);
  const want = row && row.recipe ? row.recipe.base : `fw-v${FW.version}`;
  $("fwmBase").innerHTML = FWB.bases.map(x => `<option value="${escapeHtml(x.ref)}">${escapeHtml(x.ref === "HEAD" ? `newest work (${x.version})` : x.version)}</option>`).join("")
    || '<option value="">none</option>';
  $("fwmBase").value = FWB.bases.some(x => x.ref === want) ? want : (FWB.bases[0] || {}).ref || "";
  $("fwmBase").disabled = !FWB.can;
  // Ticked to start with: what this version carries, else what's on the robot's list.
  const has = row && row.recipe ? Object.keys(row.recipe.kinds || {}) : null;
  if (has) fwmUnits().forEach(([id, u]) => { if (unitKinds(u).every(k => has.includes(k))) FWB.tick.add(id); });
  await fwmKinds();
  if (!has) fwmTickFromBody();
}
async function fwmTickFromBody() {
  const body = $("fwmTo").value;
  if (!FWB.can || !body || body.startsWith("usb:") || FWB.touched) return;
  try {
    const d = await getJson(`/appendages${apQ(body)}`);
    FWB.tick = new Set(unitsOf(d).filter(x => x.unit).map(x => x.unit));
    FWB.touched = FWB.tick.size > 0;    // a release carries every kind; the robot's list is a build of its own
    fwmPartsPaint();
  } catch (e) { /* the list stays empty */ }
}
async function fwmKinds() {
  FWB.kinds = {};
  const base = $("fwmBase").value;
  if (FWB.can && base) {
    try { FWB.kinds = (await getJson(`/firmware/builds/kinds?base=${encodeURIComponent(base)}`)).kinds || {}; }
    catch (e) { FWB.can = false; FWB.why = why(e); }
  }
  fwmPartsPaint();
}
async function fwmBuild() {
  const kinds = fwmTicked(), base = $("fwmBase").value;
  FWB.building = true; fwmBuildSay(); say("fwmMsg", "");
  try {
    const d = await (await post("/firmware/builds", { base, kinds })).json();
    if (d.cached) {
      FWB.building = false;
      fwmBuilt(d.staged.version, `Already built here: ${d.staged.version}. Install sends it.`);
      return;
    }
    fwmBuildWatch();
  } catch (e) { FWB.building = false; say("fwmMsg", e.message, true); fwmBuildSay(); }
}
async function fwmBuildWatch() {
  clearTimeout(FWB.timer);
  FWB.building = true;
  fwmBuildSay();
  let j = null;
  try { j = (await getJson("/firmware/builds/job?tail=14")).job; } catch (e) { /* the next look */ }
  if (j) {
    const done = j.state === "done", failed = j.state === "failed";
    $("fwmBuildJob").innerHTML = `<div class="tiny">${done ? `Built ${escapeHtml(j.version)}.` : failed ? `It didn't build: ${escapeHtml(j.error)}`
        : `${escapeHtml(j.step || j.state)}: ${j.progress}%`}</div>` +
      `<progress max="100" value="${j.progress}" style="width:100%"></progress>` +
      (j.log && j.log.length ? `<pre class="log tiny">${escapeHtml(j.log.join("\n"))}</pre>` : "");
    if (done) { FWB.building = false; fwmBuilt(j.version, `Built ${j.version}. Install sends it.`); return; }
    if (failed) { FWB.building = false; fwmBuildSay(); return; }
  }
  if ($("fwModal").classList.contains("open")) FWB.timer = setTimeout(fwmBuildWatch, 1500);
  else FWB.building = false;
}
async function fwmBuilt(version, msg) {
  FW.version = version; FWB.touched = false;
  $("fwmTitle").textContent = `Install ${version}`;
  say("fwmMsg", msg);
  await loadFirmware();
  fwmPaint();
}
async function installFirmware(version) {
  FW.version = version; FW.probe = null;
  $("fwmTitle").textContent = `Install ${version}`;
  ["fwmName", "fwmSsid", "fwmPass"].forEach(id => { $(id).value = ""; });
  ["fwmBench", "fwmReplace", "fwmSure"].forEach(id => { $(id).checked = false; });
  $("fwmJob").innerHTML = ""; say("fwmMsg", "");
  modalOpen("fwModal");
  const [t, u] = await Promise.all([getJson("/bodies").catch(() => ({ bodies: [] })), getJson("/usb").catch(() => null)]);
  FW.bodies = t.bodies || []; FW.usb = u;
  const run = Object.fromEntries(((FW.data && FW.data.bodies) || []).map(b => [b.name, b]));
  const ports = u && u.available ? u.ports || [] : [];   // USB shows only when one is plugged in
  const pick = $("fwmTo"), keep = pick.value;
  pick.innerHTML = FW.bodies.map(b => {
    const r = run[b.name], state = !b.url ? "hasn't checked in" : r && r.online ? `on ${r.firmware}` : "not answering";
    return `<option value="${escapeHtml(b.name)}"${b.url ? "" : " disabled"}>${escapeHtml(b.name)}${b.driven ? " (driven)" : ""} · ${escapeHtml(state)}</option>`;
  }).join("") + ports.map(p => `<option value="usb:${escapeHtml(p.port)}">USB ${escapeHtml(p.port)} · ${p.body ? escapeHtml(p.body) : "new"}</option>`).join("");
  const can = [...pick.options].filter(o => !o.disabled).map(o => o.value);
  pick.value = can.includes(keep) ? keep : (FW.bodies.find(b => b.driven && b.url) || {}).name || can[0] || "";
  if (!AP.data) AP.data = await getJson("/appendages").catch(() => null);
  fwmPaint();
  fwmBuildOpen();
}

const fwmUsb = () => $("fwmTo").value.startsWith("usb:") ? $("fwmTo").value.slice(4) : null;
async function fwmPaint() {
  const port = fwmUsb(), v = FW.version;
  $("fwmNet").hidden = !!port; $("fwmUsb").hidden = !port;
  $("fwmGo").textContent = port ? "Set it up" : "Install";
  $("fwmGo").disabled = !$("fwmTo").value;
  let bench = false, who = "";
  if (port) {
    bench = $("fwmBench").checked; who = $("fwmName").value.trim() || "this robot";
    if (!FW.probe || FW.probe.port !== port) {
      FW.probe = { port }; $("fwmChip").innerHTML = ""; $("fwmReplaceRow").hidden = true; $("fwmSureRow").hidden = true;
      say("fwmMsg", `Reading ${port}; nothing is written...`);
      try {
        const p = await usbProbeCall(port);
        if (fwmUsb() !== port) return;
        FW.probe = { port, p };
        $("fwmChip").innerHTML = facts([["Chip", p.chip || "?"], ["Flash", p.flash_mb ? p.flash_mb + " MB" : "?"],
          ["PSRAM", p.psram_mb ? p.psram_mb + " MB" : "not reported"], ["MAC", p.mac || "?"]]);
        $("fwmSureRow").hidden = p.looks_like_cores3;
        $("fwmReplaceRow").hidden = !p.body;     // "Replace existing config": only a robot that's already a body
        if (p.body && !$("fwmName").value) $("fwmName").value = p.body;
        say("fwmMsg", p.looks_like_cores3 ? (p.body ? `That's ${p.body}, already a body here.` : "That's a CoreS3. Name it and give it your Wi-Fi.")
                                          : "This doesn't look like a CoreS3: " + p.problems.join("; "), !p.looks_like_cores3);
      } catch (e) { say("fwmMsg", e.message, true); }
    }
  } else {
    const b = FW.bodies.find(x => x.name === $("fwmTo").value);
    const r = b && ((FW.data && FW.data.bodies) || []).find(x => x.name === b.name);
    bench = !!(b && b.bench); who = b ? b.name : "";
    $("fwmFacts").innerHTML = b ? facts([["Running now", r && r.online ? r.firmware : "not answering: it gets it on its next check-in"],
                                         ["Address", b.url || "none yet"]]) : "";
    say("fwmMsg", "");
  }
  // Chad, 1 Dec 2026: the bench bodies are the dev ones. Say so when a build goes the other way; don't stop it.
  const warn = !$("fwmTo").value ? "" : isDev(v) && !bench ? `${v} is a dev build, and ${who} isn't a bench body.`
             : !isDev(v) && bench ? `${v} is a release build, and ${who} is a bench body.` : "";
  $("fwmWarn").textContent = warn; $("fwmWarn").hidden = !warn;
  if ($("fwmBuildSays")) fwmBuildSay();
}

async function fwmInstall() {
  const port = fwmUsb(), v = FW.version;
  if (port) {
    const name = $("fwmName").value.trim();
    if (!confirm(`Set up the robot on ${port} as ${name} with ${v}? Everything on it is wiped and replaced. ` +
                 "Leave it plugged in until it says it's done.")) return;
    try {
      const r = await usbSetupCall({ port, name, version: v, bench: $("fwmBench").checked,
        wifi: { ssid: $("fwmSsid").value.trim(), password: $("fwmPass").value },
        sure: $("fwmSure").checked, rewipe: $("fwmReplace").checked });
      $("fwmPass").value = "";
      say("fwmMsg", `Writing firmware ${r.firmware} to ${r.body}. Leave it plugged in.`);
      fwmWatch(r.job);
    } catch (e) { say("fwmMsg", e.message, true); }
    return;
  }
  const body = $("fwmTo").value, b = FW.bodies.find(x => x.name === body);
  if (!confirm(`Install firmware ${v} on ${body}? It reboots, downloads it, and reboots again into it. ` +
               "Leave it plugged in until its face is back.")) return;
  try {
    const r = await (await post("/firmware/install", b && !b.driven ? { version: v, body } : { version: v })).json();
    say("fwmMsg", r.rebooting ? `${v} is armed for ${body}, and it's rebooting to take it. Give it a couple of minutes.`
                              : `${v} is armed for ${body}'s next check-in (it didn't take the reboot: restart it by hand).`);
    say("fwMsg", `${v} armed for ${body}.`);
    loadFirmware();
  } catch (e) { say("fwmMsg", e.message, true); }
}
// A USB write in progress, shown in the Install modal until it's done.
async function fwmWatch(job) {
  clearTimeout(FW.timer);
  if (job) {
    const pct = Math.round(job.percent);
    $("fwmJob").innerHTML = `<div class="tiny">${job.state === "writing" ? `Writing ${escapeHtml(job.body)}: ${pct}%`
      : job.state === "done" ? `${escapeHtml(job.body)} is written. It's rebooting, joining the Wi-Fi and checking in; watch for it on Status.`
      : `It stopped: ${escapeHtml(job.error || "unknown")}`}</div><progress max="100" value="${pct}" style="width:100%"></progress>`;
    if (job.state === "done") bodiesRefreshSoon();
    if (job.state !== "writing") return;
  }
  FW.timer = setTimeout(async () => { try { fwmWatch((await getJson("/usb")).job); } catch (e) { /* the next look */ } }, 1000);
}

// ── The dead-air timer: a live setting ──────────────────────────────
function secs(n) { return n >= 60 ? `${Math.floor(n / 60)}m${n % 60 ? " " + (n % 60) + "s" : ""}` : `${n}s`; }
async function loadDeadAir() {
  let s;
  try { s = await (await call("/settings", {})).json(); } catch (e) { say("deadAirMsg", e.message, true); return; }
  const v = s.channel.dead_air_seconds, el = $("deadAir");
  el.value = v; $("deadAirOut").textContent = secs(v);
  el.oninput = () => { $("deadAirOut").textContent = secs(Number(el.value)); };
  el.onchange = async () => {
    try {
      const r = await (await post("/settings", { channel: { dead_air_seconds: Number(el.value) } })).json();
      say("deadAirMsg", `Saved: ${secs(r.channel.dead_air_seconds)} of dead air hangs up.`);
    } catch (e) { say("deadAirMsg", e.message, true); }
  };
}

document.addEventListener("DOMContentLoaded", () => {
  loadDeadAir();
  $("suSend").onclick = setupSend; $("suCard").onclick = setupCard;
  $("fwFetch").onclick = fetchFirmware; $("fwUpload").onclick = uploadFirmware;
});

// ── The bench: the touch chip and the neck as they are ──────────────
// Everything goes through this box's /bench routes, which pass a short list of the robot's own
// routes through; the page never holds the robot's token. Loops run only while their tab is showing.
const getJson = async path => (await call(path, {})).json();
const sleep = ms => new Promise(r => setTimeout(r, ms));
// A diagnostics panel is showing only while it is the chosen one *and* Diagnostics is the open tab.
const showing = id => {
  const el = $(id), tab = el.closest(".view");
  return el.classList.contains("active") && (!tab || tab === el || tab.classList.contains("active"));
};
const hue = c => `hsl(${(c * 47) % 360} 75% 60%)`;     // one colour per channel, the same everywhere
const ZONE = ["back", "middle", "front"];
const facts = rows => rows.map(([k, v]) => `<span>${escapeHtml(k)}</span><b>${escapeHtml(v)}</b>`).join("");
function download(name, text, type) {
  const a = Object.assign(document.createElement("a"), { href: URL.createObjectURL(new Blob([text], { type })), download: name });
  document.body.append(a); a.click(); a.remove(); setTimeout(() => URL.revokeObjectURL(a.href), 1000);
}

// -- touch, live --
// Two sources, on purpose. The cells are the chip asked right now (/bench/touch-probe), about seven
// times a second. The strip and the chart are the robot's own record (/bench/touch-raw): every reading
// it took while something was touching, one each 50 ms, on its own clock. A quick tap falls between two
// of this page's questions, but the robot saw it, so it's in the record and it shows here.
const TB = { on: false, feed: [], since: 0, clock: null, last: null, flash: [null, null, null], stray: new Set(),
             recording: null, chart: { points: [], note: "", leds: Array(12).fill("") }, pin: null };
const STRIP_MS = 20000, SAMPLE_MS = 50, PADS = 3;
const getText = async path => (await call(path, {})).text();
const robotNow = () => TB.clock ? TB.clock.ms + (Date.now() - TB.clock.at) : 0;

function takeFeed(text) {
  // lines of "ms back middle front gesture"; gestures 10 and up are taps on the screen, not the pads
  const rows = text.split("\n").map(l => l.trim().split(/\s+/).map(Number))
    .filter(r => r.length === 5 && r.every(Number.isFinite) && r[4] < 10)
    .map(r => ({ ms: r[0], z: [r[1], r[2], r[3]], g: r[4] }));
  if (!rows.length) return;
  TB.since = rows[rows.length - 1].ms;
  TB.feed.push(...rows);
  if (TB.recording) TB.recording.rows.push(...rows);
  const until = Date.now() + 700;      // a tap shorter than one look still lights its cell for a moment
  rows.forEach(r => r.z.forEach((v, i) => { if (v && (!TB.flash[i] || v >= TB.flash[i].v)) TB.flash[i] = { v, until }; }));
}

function lastTouch() {
  // the most recent unbroken touch in the record: how long it was and which pads it crossed
  const rows = TB.feed.filter(r => r.z.some(Boolean));
  if (!rows.length) return null;
  let start = rows.length - 1;
  while (start > 0 && rows[start].ms - rows[start - 1].ms <= 120) start--;
  const run = rows.slice(start), pads = ZONE.filter((_, i) => run.some(r => r.z[i]));
  return { ms: run[run.length - 1].ms - run[0].ms + SAMPLE_MS, pads, ago: robotNow() - run[run.length - 1].ms };
}

function paintCells(p) {
  const now = Date.now();
  $("tbCells").innerHTML = ZONE.map((name, i) => {
    const f = TB.flash[i] && TB.flash[i].until > now ? TB.flash[i].v : 0, v = Math.max(p.channels[i], f);
    return `<div class="cell used" data-v="${v}"><b>${p.channels[i]}</b>${name}<br>channel ${i + 1}</div>`;
  }).join("");
  p.channels.slice(PADS).forEach((v, i) => { if (v) TB.stray.add(i + PADS + 1); });
  const [b, m, f] = p.channels, total = b + m + f, t = lastTouch();
  const hex = n => "0x" + n.toString(16).padStart(2, "0");
  $("tbFacts").innerHTML = facts([
    ["Position", total ? Math.round((f - b) * 100 / total) + " (-100 back, +100 front)" : "nothing touching"],
    ["Last touch", t ? `${t.ms} ms on ${t.pads.join(", ")}, ${(Math.max(0, t.ago) / 1000).toFixed(1)} s ago` : "none in the last 20 s"],
    ["Channels 4 to 12", TB.stray.size ? `channel ${[...TB.stray].join(", ")} read something, which the board's drawing says can't happen`
                                       : "no pad on them: grounded or unconnected on the board"],
    ["Sensitivity asked for", `${p.sensitivity.type}, level ${p.sensitivity.level}`],
    ["Sensitivity registers", p.sensitivity.registers.map(hex).join(" ")],
    ["Control 1, 2", `${hex(p.ctrl1)} ${hex(p.ctrl2)}`],
  ]);
}

function paintStrip() {
  const cv = $("tbStrip"), g = cv.getContext("2d"), now = robotNow(), rowH = cv.height / PADS, left = 56;
  const css = getComputedStyle(document.documentElement);
  g.clearRect(0, 0, cv.width, cv.height);
  g.font = "11px " + css.getPropertyValue("--mono"); g.textBaseline = "middle";
  g.fillStyle = css.getPropertyValue("--text-dim");
  ZONE.forEach((name, i) => g.fillText(name, 4, i * rowH + rowH / 2));
  const x = ms => left + (cv.width - left) * (1 - (now - ms) / STRIP_MS), w = Math.max(2, (cv.width - left) * SAMPLE_MS / STRIP_MS);
  TB.feed.forEach(r => {
    r.z.forEach((v, i) => {
      if (!v) return;
      g.globalAlpha = v / 3; g.fillStyle = hue(i);
      g.fillRect(x(r.ms) - w, i * rowH + 2, w, rowH - 4);
    });
    if (r.g === 3 || r.g === 4) {      // the robot read a swipe here: toward the front, or toward the back
      g.globalAlpha = 1; g.fillStyle = css.getPropertyValue("--text");
      g.fillText(r.g === 3 ? "↓" : "↑", x(r.ms) - 3, 7);
    }
  });
  g.globalAlpha = 1;
}

async function touchLoop() {
  let count = 0, since = Date.now();
  while (TB.on && showing("touch")) {
    const started = Date.now();
    try {
      // the first look only sets the clock, so the record can be asked for the last 20 s and no more
      const [p, raw] = await Promise.all([getJson(bp("touch-probe")),
                                          TB.clock ? getText(`${bp("touch-raw")}?since=${TB.since}`) : "", screenRound()]);
      if (!TB.clock || p.uptimeMs < TB.clock.ms) {      // first look, or the robot rebooted and its clock with it
        TB.feed = []; TB.since = Math.max(0, p.uptimeMs - STRIP_MS);
      } else takeFeed(raw);
      TB.clock = { ms: p.uptimeMs, at: Date.now() };
      TB.last = p; count++;
      TB.feed = TB.feed.filter(r => r.ms > p.uptimeMs - STRIP_MS);
      if (TB.recording) TB.recording.looks++;
      paintCells(p); paintStrip();
      if (Date.now() - since > 2000) {
        $("tbRate").textContent = `asking ${(count * 1000 / (Date.now() - since)).toFixed(1)} times a second; the strip is the robot's own 20 a second`;
        count = 0; since = Date.now();
      }
      say("tbMsg", "");
    } catch (e) { say("tbMsg", e.message, true); await sleep(1500); }
    await sleep(Math.max(0, 150 - (Date.now() - started)));
  }
  TB.on = false; TB.clock = null; $("tbWatch").textContent = "Start watching"; $("tbRate").textContent = "";
}
function touchWatch(on) {
  if (on === TB.on) return;
  TB.on = on;
  if (on) { TB.stray = new Set(); $("tbWatch").textContent = "Stop watching"; touchLoop(); }
}

async function touchTune() {
  try {
    const p = await (await post(bp("touch-probe"), { type: $("tbType").value, level: Number($("tbLevel").value) })).json();
    paintCells(p); TB.last = p;
    say("tbMsg", `Running at ${p.sensitivity.type}, level ${p.sensitivity.level} until the next boot.`);
  } catch (e) { say("tbMsg", e.message, true); }
}

// -- touch, the chart --
function paintMap() {
  const dot = (p, i) => {
    const on = p.share.map((s, c) => [c, s]).filter(([, s]) => s > 0).sort((a, b) => b[1] - a[1]);
    const fill = on.length ? hue(on[0][0]) : "none";
    return `<g><circle cx="${p.x * 300}" cy="${p.y * 300}" r="9" fill="${fill}" fill-opacity="${on.length ? 0.35 + 0.65 * on[0][1] : 0}"` +
      ` stroke="${on.length ? fill : "var(--text-dim)"}" stroke-dasharray="${on.length ? "" : "2 2"}"/>` +
      `<text x="${p.x * 300}" y="${p.y * 300 + 3}" text-anchor="middle" font-size="9" fill="var(--text)">${on.map(([c]) => c + 1).join(",") || "–"}</text>` +
      `<title>${escapeHtml(p.label || "spot " + (i + 1))}</title></g>`;
  };
  $("tbMap").innerHTML =
    `<rect x="30" y="40" width="240" height="210" rx="34" fill="none" stroke="var(--border)" stroke-width="2"/>` +
    `<text x="150" y="24" text-anchor="middle" font-size="11" fill="var(--text-dim)">back</text>` +
    `<text x="150" y="282" text-anchor="middle" font-size="11" fill="var(--text-dim)">front (the face, toward you)</text>` +
    TB.chart.points.map(dot).join("") +
    (TB.pin ? `<circle cx="${TB.pin.x * 300}" cy="${TB.pin.y * 300}" r="11" fill="none" stroke="var(--accent)" stroke-width="2"/>` +
              `<circle cx="${TB.pin.x * 300}" cy="${TB.pin.y * 300}" r="2" fill="var(--accent)"/>` : "");
}

function paintChart(channels) {
  const names = Object.keys(channels || {});
  $("tbChannels").innerHTML = names.length ? names.map(n => {
    const c = channels[n];
    const where = `${c.y < 0.4 ? "back" : c.y > 0.6 ? "front" : "middle"}${c.x < 0.4 ? ", left" : c.x > 0.6 ? ", right" : ""}`;
    return `<span style="color:${hue(n - 1)}">${ZONE[n - 1] || "channel " + n}</span><b>${c.points} spot${c.points === 1 ? "" : "s"}, centred ${where} of the drawing, up to ${c.peak}</b>`;
  }).join("") : `<span class="muted">Nothing charted yet.</span><b></b>`;
  $("tbPoints").innerHTML = TB.chart.points.map((p, i) => {
    const on = p.share.map((s, c) => s > 0 ? `<span style="color:${hue(c)}">${ZONE[c] || c + 1}</span> ${Math.round(s * 100)}%` : "").filter(Boolean).join(", ");
    return `<tr><td>${escapeHtml(p.label || "spot " + (i + 1))}</td><td>${on || "<span class='muted'>none answered</span>"}</td>` +
      `<td class="tiny muted">${p.sensitivity ? p.sensitivity.type + " " + p.sensitivity.level : ""}</td>` +
      `<td><button class="btn" data-drop="${i}">Remove</button></td></tr>`;
  }).join("") || `<tr><td colspan="4" class="muted tiny">No spots yet.</td></tr>`;
  $("tbPoints").querySelectorAll("button[data-drop]").forEach(b => b.onclick = () => {
    TB.chart.points.splice(Number(b.dataset.drop), 1); saveChart();
  });
  paintMap();
}

async function loadChart() {
  try { const m = await getJson("/bench/map"); TB.chart = { points: m.points, note: m.note, leds: m.leds }; paintChart(m.channels); paintLeds(); }
  catch (e) { say("tbMapMsg", e.message, true); paintChart({}); }
}
async function saveChart() {
  try {
    const m = await (await call("/bench/map", { method: "PUT", headers: { "Content-Type": "application/json" }, body: JSON.stringify(TB.chart) })).json();
    TB.chart = { points: m.points, note: m.note, leds: m.leds }; paintChart(m.channels);
  } catch (e) { say("tbMapMsg", e.message, true); }
}

async function recordSpot() {
  if (!TB.pin) { say("tbMapMsg", "Click the drawing first, where your finger is going to be.", true); return; }
  if (TB.recording) return;
  touchWatch(true);
  $("tbRecord").disabled = true;
  // the window starts on the robot's own clock, as of its last answer: this page's clock is only a guess at it
  for (let waited = 0; !TB.clock && waited < 3000; waited += 100) await sleep(100);
  if (!TB.clock) { $("tbRecord").disabled = false; say("tbMapMsg", "The robot isn't answering. Is it on, with bench firmware?", true); return; }
  const ms = Number($("tbSecs").value);
  TB.recording = { rows: [], looks: 0, from: TB.clock.ms };
  for (let left = ms; left > 0; left -= 250) {
    say("tbMapMsg", `Recording: keep your finger there, ${(left / 1000).toFixed(1)} s...`); await sleep(250);
  }
  await sleep(350);      // one more look, so the last readings of the window have arrived
  const rec = TB.recording; TB.recording = null; $("tbRecord").disabled = false;
  if (rec.looks < 2) { say("tbMapMsg", "The robot didn't answer often enough to record that. Is it on, with bench firmware?", true); return; }
  // the robot's own readings, one each 50 ms while touched: a pad's share is how much of the window it was on
  const rows = rec.rows.filter(r => r.ms >= rec.from), expected = Math.round(ms / SAMPLE_MS);
  const on = c => c < PADS ? rows.filter(r => r.z[c] > 0) : [];
  const share = Array.from({ length: 12 }, (_, c) => Math.min(1, on(c).length / expected));
  const peak = Array.from({ length: 12 }, (_, c) => Math.max(0, ...on(c).map(r => r.z[c])));
  const point = { x: TB.pin.x, y: TB.pin.y, label: $("tbLabel").value.trim(), share, peak, samples: expected, at: Date.now() / 1000 };
  if (TB.last) point.sensitivity = { type: TB.last.sensitivity.type, level: TB.last.sensitivity.level };
  TB.chart.points.push(point);
  const pads = ZONE.filter((_, c) => share[c] > 0);
  say("tbMapMsg", pads.length ? `Kept: the ${pads.join(" and ")} pad${pads.length > 1 ? "s" : ""} answered there.` : "Kept: nothing answered there.");
  TB.pin = null; $("tbLabel").value = "";
  await saveChart();
}

// -- servos, live --
const SV = { on: false, last: null, sweep: null, running: false };
const AXES = ["yaw", "pitch"];

function paintServos(s) {
  const n = (v, d = 0) => v == null ? "–" : Number(v).toFixed(d);
  $("svRows").innerHTML = AXES.map(a => {
    const v = s[a];
    if (!v.ok) return `<tr><td>${a}</td><td class="num">${n(v.angle, 1)}°</td><td colspan="11" class="muted">the servo didn't answer</td></tr>`;
    const r = reach(v);
    return `<tr><td>${a}</td><td class="num">${n(v.angle, 1)}°</td><td class="num">${n(v.rawAngle, 1)}°</td><td class="num">${v.raw}</td>` +
      `<td class="num">${v.zero}</td><td class="num">${n(v.angleMin)}° to ${n(v.angleMax)}°<br><span class="muted">${v.rawMin} to ${v.rawMax}</span></td>` +
      `<td class="num"${r.short ? ' style="color:var(--danger)"' : ""}>${n(r.low, 1)}° to ${n(r.high, 1)}°<br><span class="muted">${r.why}</span></td>` +
      `<td class="num">${v.load}</td><td class="num">${v.current}</td><td class="num">${n(v.voltage, 1)}</td><td class="num">${v.temperature}</td>` +
      `<td>${v.torque ? "on" : "off"}</td><td>${v.moving ? "yes" : "no"}</td></tr>`;
  }).join("");
  $("svLock").checked = s.locked;
  $("svHold").checked = !s.yaw.autoRelease;
}

// How far a servo can really be sent each way from its zero. Three things hold it: the firmware's
// angle limits, the raw limits in force (0 to 1000 steps, less after a stall), and the limits the servo
// keeps in its own memory. Whichever is nearest wins, and `why` names it for the upper end.
function reach(v) {
  const deg = raw => (raw - v.zero) * 5 / 16, has = v.servoMin >= 0 && v.servoMax > v.servoMin;
  const lows = [[v.angleMin, "firmware limit"], [deg(v.rawMin), "step range"]], highs = [[v.angleMax, "firmware limit"], [deg(v.rawMax), "step range"]];
  if (has) { lows.push([deg(v.servoMin), "servo's own limit"]); highs.push([deg(v.servoMax), "servo's own limit"]); }
  const low = lows.reduce((a, b) => b[0] > a[0] ? b : a), high = highs.reduce((a, b) => b[0] < a[0] ? b : a);
  const short = high[0] < v.angleMax - 0.5 || low[0] > v.angleMin + 0.5;
  return { low: low[0], high: high[0], short, why: short ? `held by the ${high[0] < v.angleMax - 0.5 ? high[1] : low[1]}` : "the full range" };
}

async function setZero(servo, zero) {
  const what = zero === "here" ? `Make where the ${servo} servo is right now its 0°? The robot keeps this.`
                               : `Put the ${servo} servo's 0° back to the build's default? The robot keeps this.`;
  if (!confirm(what)) return;
  try {
    SV.last = await (await post(bp("servo"), { servo, zero })).json(); paintServos(SV.last);
    say("svZeroMsg", `${servo}: 0° is now step ${SV.last[servo].zero}.`);
  } catch (e) { say("svZeroMsg", e.message, true); }
}

async function servoLoop() {
  while (SV.on && showing("servos")) {
    const started = Date.now();
    if (!SV.running) {    // a sweep reads the servos itself; two readers would only slow it
      try { SV.last = await getJson(bp("servo")); paintServos(SV.last); say("svMsg", ""); }
      catch (e) { say("svMsg", e.message, true); await sleep(1500); }
    }
    await sleep(Math.max(0, 250 - (Date.now() - started)));
  }
  SV.on = false; $("svWatch").textContent = "Start watching";
}
function servoWatch(on) {
  if (on === SV.on) return;
  SV.on = on;
  if (on) { $("svWatch").textContent = "Stop watching"; servoLoop(); }
}

async function servoSet(change) {
  try { SV.last = await (await post(bp("servo"), change)).json(); paintServos(SV.last); say("svMsg", ""); return true; }
  catch (e) { say("svMsg", e.message, true); return false; }
}
async function headTo(body) {
  try { await post(bp("head"), body); say("svMsg", ""); return true; }
  catch (e) { say("svMsg", e.message, true); return false; }
}
function sliderBody() { return { yaw: Number($("svYaw").value), pitch: Number($("svPitch").value), speed: Number($("svSpeed").value) }; }
function paintSliders() {
  $("svYawOut").textContent = $("svYaw").value + "°"; $("svPitchOut").textContent = $("svPitch").value + "°";
  $("svSpeedOut").textContent = $("svSpeed").value;
}

// -- servos, the sweep --
async function settle(axis, timeout) {
  // wait for the servo to say it has stopped, twice running, or give up at the timeout
  const end = Date.now() + timeout; let still = 0, v = null;
  await sleep(250);
  while (Date.now() < end) {
    v = (await getJson(bp("servo")))[axis];
    if (!v.ok) throw new Error(`the ${axis} servo didn't answer`);
    still = v.moving ? 0 : still + 1;
    if (still >= 2) break;
    await sleep(120);
  }
  return v;
}

function sweepTargets(from, to, step) {
  // out from `from` to `to`, then back the same way: the same angle reached from both sides
  const out = [];
  for (let a = from; from < to ? a <= to : a >= to; a += from < to ? step : -step) out.push(a);
  if (out[out.length - 1] !== to) out.push(to);
  return { out: out.length, all: out.concat(out.slice(0, -1).reverse()) };
}

async function runSweep() {
  if (SV.running) { SV.running = false; return; }    // the button is Stop while it runs
  const axis = $("swAxis").value, lim = axis === "yaw" ? [-128, 128] : [0, 90];
  const held = v => Math.max(lim[0], Math.min(lim[1], v));
  const from = held(Number($("swFrom").value)), to = held(Number($("swTo").value));
  const step = Math.max(1, Math.abs(Number($("swStep").value) || 15)), speed = Number($("swSpeed").value) || 300;
  if (from === to) { say("swMsg", "From and to are the same angle.", true); return; }
  const targets = sweepTargets(from, to, step);
  SV.running = true; SV.sweep = { axis, rows: [] }; $("swRun").textContent = "Stop";
  try {
    if (!await servoSet({ lock: true, hold: true })) throw new Error($("svMsg").textContent);
    for (let i = 0; i < targets.all.length && SV.running; i++) {
      say("swMsg", `${axis} to ${targets.all[i]}° (${i + 1} of ${targets.all.length})...`);
      if (!await headTo({ [axis]: targets.all[i], speed })) throw new Error($("svMsg").textContent);
      const v = await settle(axis, 4000);
      SV.sweep.rows.push({ target: targets.all[i], back: i >= targets.out, angle: v.rawAngle, raw: v.raw, load: v.load,
                           current: v.current, moving: v.moving });
      paintSweep();
    }
    say("swMsg", SV.running ? "Done." : "Stopped.");
  } catch (e) { say("swMsg", e.message, true); }
  SV.running = false; $("swRun").textContent = "Run";
  await servoSet({ hold: false, lock: $("svLock").checked });
}

function paintSweep() {
  const cv = $("swChart"), g = cv.getContext("2d"), rows = SV.sweep ? SV.sweep.rows : [];
  const css = getComputedStyle(document.documentElement), dim = css.getPropertyValue("--text-dim");
  g.clearRect(0, 0, cv.width, cv.height);
  if (!rows.length) { $("swFacts").innerHTML = ""; return; }
  const ts = rows.map(r => r.target), lo = Math.min(...ts), hi = Math.max(...ts);
  const errs = rows.map(r => r.angle - r.target), maxErr = Math.max(2, ...errs.map(Math.abs));
  const maxLoad = Math.max(100, ...rows.map(r => Math.abs(r.load)));
  const x = t => 40 + (cv.width - 60) * (hi === lo ? 0.5 : (t - lo) / (hi - lo)), mid = cv.height / 2, half = mid - 22;
  g.strokeStyle = dim; g.lineWidth = 1; g.beginPath(); g.moveTo(40, mid); g.lineTo(cv.width - 20, mid); g.stroke();
  g.fillStyle = dim; g.font = "10px " + css.getPropertyValue("--mono");
  g.fillText(`+${maxErr.toFixed(1)}°`, 2, mid - half + 4); g.fillText(`-${maxErr.toFixed(1)}°`, 2, mid + half + 4);
  g.fillText(`${lo}°`, 40, cv.height - 4); g.fillText(`${hi}°`, cv.width - 44, cv.height - 4);
  rows.forEach((r, i) => {
    g.fillStyle = r.back ? hue(4) : hue(0); g.globalAlpha = 0.8;
    g.fillRect(x(r.target) + (r.back ? 1 : -7), mid, 6, -errs[i] / maxErr * half);
  });
  g.globalAlpha = 1; g.strokeStyle = css.getPropertyValue("--ok"); g.beginPath();
  rows.forEach((r, i) => {
    const y = mid + half - Math.abs(r.load) / maxLoad * 2 * half;
    if (i) g.lineTo(x(r.target), y); else g.moveTo(x(r.target), y);
  });
  g.stroke();
  const worst = rows.reduce((a, r) => Math.abs(r.angle - r.target) > Math.abs(a.angle - a.target) ? r : a);
  const heavy = rows.reduce((a, r) => Math.abs(r.load) > Math.abs(a.load) ? r : a);
  $("swFacts").innerHTML = facts([
    ["Steps", `${rows.length} on ${SV.sweep.axis}`],
    ["Furthest off", `${(worst.angle - worst.target).toFixed(1)}° at ${worst.target}°${worst.back ? " (coming back)" : ""}`],
    ["Heaviest load", `${heavy.load} at ${heavy.target}°${heavy.back ? " (coming back)" : ""}`],
    ["Still moving when read", String(rows.filter(r => r.moving).length)],
  ]);
}

function sweepCsv() {
  if (!SV.sweep || !SV.sweep.rows.length) { say("swMsg", "Run a sweep first.", true); return; }
  download(`sweep-${SV.sweep.axis}.csv`, "axis,target,direction,angle,raw,load,current,moving\n" + SV.sweep.rows.map(r =>
    [SV.sweep.axis, r.target, r.back ? "back" : "out", r.angle.toFixed(2), r.raw, r.load, r.current, r.moving ? 1 : 0].join(",")).join("\n") + "\n", "text/csv");
}

// A tab was opened: its chart, if it has one. The live loops wait for their button, so opening the
// page never starts calling the robot by itself.
function benchOpen() {
  if (showing("touch")) loadChart();
  if (showing("lights")) { loadChart(); readLeds(); }
}

document.addEventListener("DOMContentLoaded", () => {
  $("tbLevel").innerHTML = [0, 1, 2, 3, 4, 5, 6, 7].map(n => `<option${n === 3 ? " selected" : ""}>${n}</option>`).join("");
  $("tbCells").innerHTML = ZONE.map((name, i) => `<div class="cell used"><b>–</b>${name}<br>channel ${i + 1}</div>`).join("");
  $("tbWatch").onclick = () => touchWatch(!TB.on);
  $("tbTune").onclick = touchTune; $("tbRecord").onclick = recordSpot;
  $("tbExport").onclick = () => download("touch_map.json", JSON.stringify(TB.chart, null, 1), "application/json");
  $("tbClear").onclick = () => {
    if (TB.chart.points.length && confirm(`Clear all ${TB.chart.points.length} charted spots?`)) { TB.chart.points = []; saveChart(); }
  };
  $("tbMap").addEventListener("pointerdown", e => {
    const r = $("tbMap").getBoundingClientRect(), unit = v => Math.max(0, Math.min(1, v));
    TB.pin = { x: unit((e.clientX - r.left) / r.width), y: unit((e.clientY - r.top) / r.height) };
    paintMap();
  });
  paintMap();

  $("svWatch").onclick = () => servoWatch(!SV.on);
  $("svLock").onchange = () => servoSet({ lock: $("svLock").checked });
  $("svHold").onchange = () => servoSet({ hold: $("svHold").checked });
  $("svRelease").onclick = () => servoSet({ hold: false, torque: false });
  $("svZeroYaw").onclick = () => setZero("yaw", "here"); $("svZeroPitch").onclick = () => setZero("pitch", "here");
  $("svZeroYawDef").onclick = () => setZero("yaw", "default"); $("svZeroPitchDef").onclick = () => setZero("pitch", "default");
  ["svYaw", "svPitch", "svSpeed"].forEach(id => $(id).oninput = () => {
    paintSliders(); if ($("svFollow").checked && id !== "svSpeed") headTo(sliderBody());
  });
  $("svGo").onclick = () => headTo(sliderBody());
  $("svCentre").onclick = () => { $("svYaw").value = 0; $("svPitch").value = 20; paintSliders(); headTo(sliderBody()); };
  $("swAxis").onchange = () => { const yaw = $("swAxis").value === "yaw"; $("swFrom").value = yaw ? -90 : 5; $("swTo").value = yaw ? 90 : 85; };
  $("swRun").onclick = runSweep; $("swCsv").onclick = sweepCsv;
  paintSliders();
});

// -- the screen, live: runs inside the touch loop --
const SC = { trail: [], none: false };

function paintScreen(s) {
  const w = s.width || 320, h = s.height || 240, now = Date.now();
  if (s.down) SC.trail.push({ t: now, x: s.x, y: s.y });
  SC.trail = SC.trail.filter(p => now - p.t < 3000);
  const trail = SC.trail.map(p => `<circle cx="${p.x}" cy="${p.y}" r="3" fill="var(--accent)" fill-opacity="${(1 - (now - p.t) / 3000).toFixed(2)}"/>`).join("");
  const kept = s.touches.map((t, i) => {
    const o = (0.25 + 0.75 * (i + 1) / s.touches.length).toFixed(2);
    return `<g opacity="${o}"><line x1="${t.x}" y1="${t.y}" x2="${t.x1}" y2="${t.y1}" stroke="${hue(3)}" stroke-width="1.5"/>` +
      `<circle cx="${t.x}" cy="${t.y}" r="4" fill="${hue(3)}"/><circle cx="${t.x1}" cy="${t.y1}" r="2" fill="none" stroke="${hue(3)}"/></g>`;
  }).join("");
  const ring = s.down ? `<circle cx="${s.x}" cy="${s.y}" r="14" fill="none" stroke="var(--accent)" stroke-width="2"/>` +
    `<line x1="${s.x - 20}" y1="${s.y}" x2="${s.x + 20}" y2="${s.y}" stroke="var(--accent)"/><line x1="${s.x}" y1="${s.y - 20}" x2="${s.x}" y2="${s.y + 20}" stroke="var(--accent)"/>` : "";
  $("scMap").setAttribute("viewBox", `0 0 ${w} ${h}`);
  $("scMap").innerHTML = `<line x1="${w / 2}" y1="0" x2="${w / 2}" y2="${h}" stroke="#333"/><line x1="0" y1="${h / 2}" x2="${w}" y2="${h / 2}" stroke="#333"/>` + kept + trail + ring;
  $("scFacts").innerHTML = facts([
    ["Finger", s.down ? `down at ${s.x}, ${s.y}` : "up"],
    ["Screen", `${w} by ${h}`],
  ]);
  $("scRows").innerHTML = s.touches.slice().reverse().map(t =>
    `<tr><td>${escapeHtml(t.gesture)}</td><td class="num">${t.x}, ${t.y}</td><td class="num">${t.x1}, ${t.y1}</td>` +
    `<td class="num">${Math.max(0, (s.uptimeMs - t.ms) / 1000).toFixed(0)} s</td></tr>`).join("") ||
    `<tr><td colspan="4" class="muted tiny">No touches on the face since it booted.</td></tr>`;
}

async function screenRound() {
  if (SC.none) return;
  try { paintScreen(await getJson(bp("screen-touch"))); }
  catch (e) {
    // firmware from before the screen feed: say so once and stop asking, the pads still work
    SC.none = /no \/api\/screen-touch/.test(e.message);
    $("scFacts").innerHTML = facts([["Screen", e.message]]);
  }
}

// -- the lights --
const LD = { shown: Array(12).fill("000000"), walking: false };
const KEPT = [0, 1, 10, 11];  // the robot's own, the front two on each side: microphone, reply and camera lights

function ledColor() {
  const v = $("ldColor").value, part = i => Math.min(168, parseInt(v.slice(i, i + 2), 16));
  return [part(1), part(3), part(5)];
}

function paintLeds() {
  const labels = TB.chart.leds || Array(12).fill("");
  $("ldCells").innerHTML = LD.shown.map((hex, i) =>
    `<div class="led${KEPT.includes(i) ? " kept" : ""}" data-led="${i}"><i style="background:#${hex}"></i>${i}` +
    `<input data-label="${i}" maxlength="60" placeholder="where it sits" value="${escapeHtml(labels[i] || "")}"></div>`).join("");
  $("ldCells").querySelectorAll(".led").forEach(c => c.onclick = e => {
    if (e.target.tagName !== "INPUT") lightOnly(Number(c.dataset.led));
  });
  $("ldCells").querySelectorAll("input[data-label]").forEach(inp => inp.onchange = () => {
    const leds = (TB.chart.leds || Array(12).fill("")).slice();
    leds[Number(inp.dataset.label)] = inp.value.trim();
    TB.chart.leds = leds; saveChart();
  });
}

async function sendFrame(frame) {
  try {
    await post(bp("leds"), { frame });
    LD.shown = frame.map(c => c.map(v => v.toString(16).padStart(2, "0")).join(""));
    // only the swatches: redrawing the cells would take a label being typed with it
    $("ldCells").querySelectorAll(".led i").forEach((sw, i) => { sw.style.background = "#" + LD.shown[i]; });
    return true;
  } catch (e) { say("ldMsg", e.message, true); return false; }
}
const frameOf = lit => Array.from({ length: 12 }, (_, i) => lit(i) ? ledColor() : [0, 0, 0]);

async function lightOnly(i) {
  if (await sendFrame(frameOf(n => n === i))) say("ldMsg", `Only LED ${i} is lit.`);
}

async function walkLeds() {
  if (LD.walking) { LD.walking = false; return; }
  LD.walking = true; $("ldWalk").textContent = "Stop";
  for (let i = 0; i < 12 && LD.walking && showing("lights"); i++) {
    if (!await sendFrame(frameOf(n => n === i))) break;
    say("ldMsg", `LED ${i}`);
    await sleep(1000);
  }
  if (LD.walking) { await sendFrame(frameOf(() => false)); say("ldMsg", "Walked all twelve."); }
  LD.walking = false; $("ldWalk").textContent = "Walk them";
}

async function readLeds() {
  try {
    const s = await getJson(bp("status"));
    LD.shown = Array.from({ length: 12 }, (_, i) => (s.leds || "").slice(i * 6, i * 6 + 6) || "000000");
    paintLeds(); say("ldMsg", "");
  } catch (e) { say("ldMsg", e.message, true); }
}

document.addEventListener("DOMContentLoaded", () => {
  paintScreen({ down: false, touches: [], uptimeMs: 0 });
  paintLeds();
  $("ldWalk").onclick = walkLeds; $("ldRead").onclick = readLeds;
  $("ldAll").onclick = async () => { if (await sendFrame(frameOf(() => true))) say("ldMsg", "All twelve lit."); };
  $("ldOff").onclick = async () => { if (await sendFrame(frameOf(() => false))) say("ldMsg", "All off."); };
});

// ── Voice: where the time in a turn goes ────────────────────────────
const LEGS = [["wait_for_quiet_ms", "waiting for quiet"], ["transcribe_ms", "transcribing"], ["mind_ms", "the mind"],
              ["render_first_ms", "rendering the first sentence"], ["open_channel_ms", "opening the channel"]];
const dur = ms => ms >= 1000 ? (ms / 1000).toFixed(1) + " s" : ms + " ms";
const median = a => { const s = a.slice().sort((x, y) => x - y); return s.length ? s[Math.floor((s.length - 1) / 2)] : null; };

function paintVoice(v) {
  const bySeq = Object.fromEntries(v.turns.map(t => [t.seq, t]));
  // a reply and the words it answers are one bar: the heard turn's legs, then the said turn's
  const whole = t => ({ ...(bySeq[t.answers] || {}), ...t });
  const replies = v.turns.filter(t => t.kind === "said" && t.answers).map(whole);
  const mid = k => median(replies.map(t => t[k]).filter(x => x != null));
  $("vcFacts").innerHTML = replies.length ? facts([
    ["Replies timed", String(replies.length)],
    ["Your last word to my first sound, typically", dur(mid("last_word_to_first_sound_ms"))],
    ...LEGS.map(([k, name]) => [`of that, ${name}`, mid(k) == null ? "–" : dur(mid(k))]),
  ]) : `<span class="muted">No reply timed yet.</span><b>${v.turns.length ? "Things were heard and said, but nothing was said in answer to something heard." : "Say something to the robot and have it answer."}</b>`;
  $("vcLogSummary").textContent = `The turns, one by one (${v.turns.length})`;
  $("vcKey").innerHTML = LEGS.map(([, name], i) => `<span><i style="background:${hue(i)}"></i>${name}</span>`).join("");
  const bar = t => {
    const parts = LEGS.map(([k], i) => [t[k] || 0, i]).filter(([ms]) => ms > 0), total = parts.reduce((a, [ms]) => a + ms, 0) || 1;
    return `<div class="legs" title="${LEGS.filter(([k]) => t[k]).map(([k, name]) => `${name} ${dur(t[k])}`).join(", ")}">` +
      parts.map(([ms, i]) => `<i style="width:${(ms * 100 / total).toFixed(1)}%;background:${hue(i)}"></i>`).join("") + `</div>`;
  };
  $("vcRows").innerHTML = v.turns.slice().reverse().map(t => {
    const when = new Date(t.t * 1000).toLocaleTimeString();
    if (t.kind === "heard") {
      const what = t.words ? `heard ${t.words} word${t.words === 1 ? "" : "s"} (${t.audio_s} s)` : `a sound with no words (${t.audio_s} s)`;
      return `<tr><td class="tiny muted">${when}</td><td>${what}</td><td>${bar(t)}<span class="tiny muted">` +
        `quiet ${dur(t.wait_for_quiet_ms)}, transcribing ${dur(t.transcribe_ms)}</span></td><td></td></tr>`;
    }
    const w = t.answers ? whole(t) : t;
    const what = `${t.clip ? "played a clip" : `said ${t.pieces} sentence${t.pieces === 1 ? "" : "s"}`} (${t.audio_s} s)${t.woke ? ", woke the robot for it" : ""}`;
    const legs = `${t.answers ? `the mind ${dur(t.mind_ms)}, ` : ""}rendering ${dur(t.render_first_ms)}, opening ${dur(t.open_channel_ms)}`;
    return `<tr><td class="tiny muted">${when}</td><td>${what}</td><td>${bar(w)}<span class="tiny muted">${legs}</span></td>` +
      `<td class="num">${t.answers ? dur(t.last_word_to_first_sound_ms) : `<span class="muted tiny">not a reply</span>`}</td></tr>`;
  }).join("") || `<tr><td colspan="4" class="muted tiny">Nothing heard or said since this server started.</td></tr>`;
}

async function loadQuiet() {
  let s;
  try { s = await (await call("/settings", {})).json(); } catch (e) { say("vcMsg", e.message, true); return; }
  const el = $("vcQuiet");
  el.value = s.channel.end_silence_ms; $("vcQuietOut").textContent = dur(Number(el.value));
  el.oninput = () => { $("vcQuietOut").textContent = dur(Number(el.value)); };
  el.onchange = async () => {
    try {
      const r = await (await post("/settings", { channel: { end_silence_ms: Number(el.value) } })).json();
      say("vcMsg", `Saved: ${dur(r.channel.end_silence_ms)} of quiet ends a turn.`);
    } catch (e) { say("vcMsg", e.message, true); }
  };
}
function paintTalk(t) {
  const left = t.on ? Math.max(0, Math.round((t.until * 1000 - Date.now()) / 60000)) : 0;
  $("tkFacts").innerHTML = facts([
    ["Back and forth", t.on ? `on, ${left} minute${left === 1 ? "" : "s"} left` : "off"],
    ["The voice", t.on ? (t.voice === "held" ? "loaded and held" : t.voice || "being loaded...") : "put away when idle, as usual"],
    ["The robot", t.channel_open ? (t.listening ? "listening" : "channel open, not listening right now") : "channel closed"],
  ]);
}
async function setTalk(body) {
  try { paintTalk(await (await post("/talk", body)).json()); say("tkMsg", ""); }
  catch (e) { say("tkMsg", e.message, true); }
}
function voiceOpen() { loadQuiet(); loadDeadAir(); }
// whether the list of turns is open is the reader's choice, and is remembered
function keepLogOpen() {
  const log = $("vcLog");
  try { log.open = localStorage.getItem("soma_turns_open") === "1"; } catch (e) { /* no storage: it starts closed */ }
  log.addEventListener("toggle", () => { try { localStorage.setItem("soma_turns_open", log.open ? "1" : "0"); } catch (e) { /* fine */ } });
}

document.addEventListener("DOMContentLoaded", () => {
  watch(() => showing("voice") && DG.driven && "/api/voice-timing", 2000, paintVoice, e => { $("vcFacts").textContent = why(e); });
  watch(() => showing("voice") && DG.driven && "/talk", 2000, paintTalk, e => { $("tkFacts").textContent = why(e); });
  keepLogOpen();
  $("tkOn").onclick = () => setTalk({ minutes: Number($("tkMinutes").value) });
  $("tkOff").onclick = () => setTalk({ on: false });
});

// -- power --
// What the power chip measures, from the robot's /api/status, and how it moves while you watch.
// Two strips and not one chart with two scales: the battery and the USB input sit a volt apart and
// what matters in each is a movement of tens of millivolts.
const PW = { on: false, rows: [], max: 900, hover: null };
const volts = mv => (mv / 1000).toFixed(3) + " V";
const clock = t => new Date(t).toLocaleTimeString([], { hour12: false });
const DIRECTION = { charging: "into the battery", discharging: "out of the battery", standby: "neither way" };
const nearest = (rows, t) => rows.reduce((best, c) => Math.abs(c.t - t) < Math.abs(best.t - t) ? c : best);

function powerTake(s) {
  const p = s.power, row = { t: Date.now(), pct: s.batteryLevel, flag: s.charging, fw: s.firmware };
  if (p) Object.assign(row, { mv: p.batteryMv, usb: p.usbMv, sys: p.systemMv, dir: p.direction, phase: p.phase,
    limited: p.inputLimited, good: p.usbGood, present: p.batteryPresent, temp: p.chipTempC, raw: p.raw });
  // the body's battery monitor, on a firmware and a body that have one: the only current reading
  if (p && p.monitorMa != null) { row.ma = p.monitorMa; row.bodyMv = p.monitorMv; }
  PW.rows.push(row);
  if (PW.rows.length > PW.max) PW.rows.shift();
}

function powerEvents() {
  const out = [], seen = PW.rows;
  for (let i = 1; i < seen.length; i++) {
    const a = seen[i - 1], b = seen[i];
    if (b.miss && !a.miss) out.push([b.t, "the robot did not answer"]);
    if (a.miss && !b.miss) out.push([b.t, "it answered again"]);
    if (a.miss || b.miss) continue;
    if (a.fw !== b.fw) out.push([b.t, `firmware ${a.fw} → ${b.fw}`]);
    if (a.dir !== b.dir) out.push([b.t, `current ${DIRECTION[a.dir] || a.dir} → ${DIRECTION[b.dir] || b.dir}`]);
    if (a.phase !== b.phase) out.push([b.t, `charge phase ${a.phase} → ${b.phase}`]);
    if (a.good !== b.good) out.push([b.t, b.good ? "USB input became usable" : "USB input stopped being usable"]);
    if (a.limited !== b.limited) out.push([b.t, b.limited ? "the chip started holding back" : "the chip stopped holding back"]);
    if (a.pct !== b.pct) out.push([b.t, `gauge ${a.pct}% → ${b.pct}%`]);
  }
  return out;
}

const TREND = { left: 56, right: 12, top: 10, bottom: 18 };
// floor: the least height the strip shows (noise is not news); label: how a value on the axis reads.
function drawTrend(id, key, floor = 60, label = v => (v / 1000).toFixed(3)) {
  const cv = $(id), g = cv.getContext("2d"), css = getComputedStyle(document.documentElement);
  const dim = css.getPropertyValue("--text-dim"), { left, right, top, bottom } = TREND;
  g.clearRect(0, 0, cv.width, cv.height);
  g.font = "10px " + css.getPropertyValue("--mono"); g.fillStyle = dim;
  const rows = PW.rows, pts = rows.filter(r => r[key] != null);
  if (pts.length < 2) { g.fillText(pts.length ? "one reading so far" : "no readings yet", left, cv.height / 2); return; }
  const t0 = rows[0].t, t1 = rows[rows.length - 1].t, span = Math.max(t1 - t0, 1000);
  let lo = Math.min(...pts.map(r => r[key])), hi = Math.max(...pts.map(r => r[key]));
  const pad = Math.max((floor - (hi - lo)) / 2, (hi - lo) * 0.1);
  lo -= pad; hi += pad;
  const x = t => left + (t - t0) / span * (cv.width - left - right);
  const y = v => top + (hi - v) / (hi - lo) * (cv.height - top - bottom);
  g.strokeStyle = css.getPropertyValue("--border"); g.lineWidth = 1;
  [hi, (hi + lo) / 2, lo].forEach(v => {
    g.beginPath(); g.moveTo(left, y(v)); g.lineTo(cv.width - right, y(v)); g.stroke();
    g.fillText(label(v), 4, y(v) + 3);
  });
  const end = clock(t1);
  g.fillText(clock(t0), left, cv.height - 4); g.fillText(end, cv.width - right - g.measureText(end).width, cv.height - 4);
  g.strokeStyle = css.getPropertyValue("--accent"); g.lineWidth = 2; g.lineJoin = "round"; g.beginPath();
  let pen = false;                                                // lifted where a reading is missing
  rows.forEach(r => {
    if (r[key] == null) { pen = false; return; }
    if (pen) g.lineTo(x(r.t), y(r[key])); else g.moveTo(x(r.t), y(r[key]));
    pen = true;
  });
  g.stroke();
  if (PW.hover != null) {
    const r = nearest(pts, PW.hover);
    g.strokeStyle = dim; g.lineWidth = 1; g.beginPath(); g.moveTo(x(r.t), top); g.lineTo(x(r.t), cv.height - bottom); g.stroke();
    g.fillStyle = css.getPropertyValue("--accent"); g.beginPath(); g.arc(x(r.t), y(r[key]), 4, 0, 2 * Math.PI); g.fill();
  }
}
const drawTrends = () => {
  drawTrend("pwBatt", "mv"); drawTrend("pwUsb", "usb");
  const has = PW.rows.some(r => r.ma != null);
  $("pwAmpsWrap").hidden = !has;
  if (has) drawTrend("pwAmps", "ma", 40, v => v.toFixed(0));
};

function paintPower() {
  const last = PW.rows.filter(r => !r.miss).pop(), first = PW.rows.find(r => r.mv != null);
  if (!last) { $("pwFacts").innerHTML = ""; }
  else if (last.mv == null) {
    $("pwFacts").innerHTML = facts([["Battery", `${last.pct}% by the chip's gauge`], ["Charging flag", last.flag ? "yes" : "no"],
      ["Firmware", last.fw]]);
    say("pwMsg", "This robot's firmware reports only the percentage and the flag. It needs a build with the power readings.", true);
  } else {
    const moved = last.mv - first.mv, secs = Math.round((last.t - first.t) / 1000);
    $("pwFacts").innerHTML = facts([
      ["Battery", `${volts(last.mv)}, ${last.pct}% by the chip's gauge${last.present ? "" : ", and the chip sees no battery"}`],
      ["USB in", `${volts(last.usb)}, ${last.good ? "usable" : "not usable"}`],
      ["System", volts(last.sys)],
      ...(last.ma == null ? [["Battery current", "this body or firmware has no monitor to read it from"]] : [
        // the sign was settled on the robot, 19 Nov 2026: negative is current into the battery
        ["Battery current", `${Math.abs(last.ma).toFixed(1)} mA ${last.ma < 0 ? "into the battery" : last.ma > 0 ? "out of the battery" : "either way"}, by the body's monitor`],
        ["Battery, at the body", volts(last.bodyMv)]]),
      ["Current", DIRECTION[last.dir] || last.dir],
      ["Charge phase", last.phase],
      ["Held back", last.limited ? "yes: the input sags or is at its limit" : "no"],
      ["Chip", `${last.temp.toFixed(1)} °C`],
      ["Since you started", secs < 4 ? "just now"
        : `battery ${moved >= 0 ? "+" : "−"}${Math.abs(moved)} mV in ${secs < 120 ? secs + " s" : ago(secs)}`],
      ["Raw", last.raw],
    ]);
  }
  drawTrends();
  const ev = powerEvents().slice(-12).reverse();
  $("pwEvents").innerHTML = ev.map(([t, what]) => `<div><span>${clock(t)}</span>${escapeHtml(what)}</div>`).join("")
    || `<span>Nothing yet.</span>`;
  const misses = PW.rows.filter(r => r.miss).length;
  $("pwRate").textContent = PW.rows.length ? `${PW.rows.length} readings${misses ? `, ${misses} missed` : ""}` : "";
}

async function powerLoop() {
  while (PW.on && showing("power")) {
    const began = Date.now();
    let failed = "";
    try { powerTake(await getJson(bp("status"))); }
    catch (e) { PW.rows.push({ t: Date.now(), miss: true }); failed = e.message; }
    if (failed) say("pwMsg", failed, true); else say("pwMsg", "");
    paintPower();
    await sleep(Math.max(0, 2000 - (Date.now() - began)));
  }
  PW.on = false; $("pwWatch").textContent = "Start watching";
}

function powerCsv() {
  if (!PW.rows.length) { say("pwMsg", "Watch for a while first.", true); return; }
  const cell = v => v == null ? "" : v, flag = v => v == null ? "" : (v ? 1 : 0);
  download("power.csv", "time,battery_mv,usb_mv,system_mv,body_battery_mv,body_battery_ma,gauge_percent,current,charge_phase,held_back,usb_usable,chip_c,firmware\n" +
    PW.rows.map(r => [new Date(r.t).toISOString(), cell(r.mv), cell(r.usb), cell(r.sys), cell(r.bodyMv), cell(r.ma), cell(r.pct), cell(r.dir), cell(r.phase),
      flag(r.limited), flag(r.good), cell(r.temp), cell(r.fw)].join(",")).join("\n") + "\n", "text/csv");
}

document.addEventListener("DOMContentLoaded", () => {
  $("pwWatch").onclick = () => {
    PW.on = !PW.on; $("pwWatch").textContent = PW.on ? "Stop watching" : "Start watching";
    if (PW.on) powerLoop();
  };
  $("pwCsv").onclick = powerCsv;
  ["pwBatt", "pwUsb", "pwAmps"].forEach(id => {
    const cv = $(id);
    cv.onmousemove = e => {
      const rows = PW.rows, pts = rows.filter(r => r.mv != null);
      if (pts.length < 2) return;
      const px = e.offsetX * cv.width / cv.clientWidth, t0 = rows[0].t, span = Math.max(rows[rows.length - 1].t - t0, 1000);
      PW.hover = t0 + Math.min(1, Math.max(0, (px - TREND.left) / (cv.width - TREND.left - TREND.right))) * span;
      const r = nearest(pts, PW.hover);
      $("pwHover").textContent = `${clock(r.t)}: battery ${volts(r.mv)}, USB in ${volts(r.usb)}, gauge ${r.pct}%, current ${DIRECTION[r.dir] || r.dir}` +
        (r.ma == null ? "" : `, ${r.ma.toFixed(1)} mA at the body`);
      drawTrends();
    };
    cv.onmouseleave = () => { PW.hover = null; $("pwHover").textContent = "Point at a line to read it."; drawTrends(); };
  });
});

// ── Diagnostics: the stock body's five benches under one tab ─────────
// Which one was open last is the reader's choice, and is remembered.
const SUBS = ["voice", "servos", "lights", "camera", "touch", "power"];
function showSub(id) {
  document.querySelectorAll(".subtabs .subtab").forEach(b => b.classList.toggle("active", b.dataset.sub === id));
  document.querySelectorAll(".subview").forEach(v => v.classList.toggle("active", v.id === id));
  try { localStorage.setItem("soma_diag_sub", id); } catch (e) { /* fine */ }
  dgNote(id);
  if (id === "voice") { if (DG.driven) voiceOpen(); } else if (id === "camera") camOpen(); else benchOpen();
}

// Which body the benches talk to (docs/ui/diagnostics.txt: "Body ⏷"). The driven one goes through /bench, as
// it always has; any other through /robots/<name>/api, which adds that robot's own token. The touch chart and
// the LED labels are this box's (/bench/map), and the fan bench card only reaches the driven robot.
const DG = { body: "", driven: true };
const bp = what => DG.driven || !DG.body ? `/bench/${what}` : `/robots/${encodeURIComponent(DG.body)}/api/${what}`;
function dgNote(id) {
  const voiceOff = id === "voice" && !DG.driven;
  $("dgNote").hidden = !voiceOff;
  $("dgNote").textContent = voiceOff ? `Voice runs through the driven body only, for now: pick it above to see its voice. ${DG.body} has none yet.` : "";
  document.querySelectorAll("#voice > .card").forEach(c => { c.hidden = voiceOff; });
}
// Stop every live loop: a loop started for one body mustn't carry on asking another.
function dgStop() {
  touchWatch(false); TB.on = false; TB.clock = null; TB.feed = []; SC.none = false; SC.trail = [];
  if (SV.on) servoWatch(false);
  if (PW.on) { PW.on = false; $("pwWatch").textContent = "Start watching"; }
  PW.rows = [];
  if (typeof camForget === "function") camForget();   // a picture of one body never shows under another
}
// quiet: diagOpen is choosing the body and shows the section itself.
function dgPick(name, quiet) {
  const b = (DG.list || []).find(x => x.name === name);
  if (!b || name === DG.body) return;
  dgStop();
  DG.body = name; DG.driven = !!b.driven;
  try { localStorage.setItem("soma_diag_body", name); } catch (e) { /* fine */ }
  $("dgWho").textContent = b.driven ? "the driven body" : b.bench ? "a bench body" : "";
  if (quiet) return;
  const sub = document.querySelector(".subtabs .subtab.active");
  showSub(sub ? sub.dataset.sub : "voice");
}
async function diagOpen() {
  let id = "voice";
  try { const kept = localStorage.getItem("soma_diag_sub"); if (SUBS.includes(kept)) id = kept; } catch (e) { /* fine */ }
  // Offline bodies are listed, greyed, and can't be picked: there'd be nothing to ask.
  try {
    const t = await getJson("/bodies");
    DG.list = t.bodies;
    await Promise.all(t.bodies.filter(b => !ST.info[b.name]).map(stAsk));
    const up = b => b.url && ST.info[b.name] && !ST.info[b.name].s.offline;
    let kept = ""; try { kept = localStorage.getItem("soma_diag_body") || ""; } catch (e) { /* fine */ }
    $("dgBody").innerHTML = t.bodies.map(b => `<option value="${escapeHtml(b.name)}"${up(b) ? "" : " disabled"}>` +
      `${escapeHtml(b.name)}${b.driven ? " (driven)" : ""}${up(b) ? "" : " · offline"}</option>`).join("");
    const pick = [DG.body, kept, (t.bodies.find(b => b.driven) || {}).name].find(n => n && t.bodies.some(b => b.name === n && up(b)))
              || ((t.bodies.find(up) || {}).name) || "";
    if (pick && pick !== DG.body) dgPick(pick, true);
    $("dgBody").value = DG.body;
  } catch (e) { DG.list = []; DG.body = ""; DG.driven = true; $("dgBody").innerHTML = '<option>the robot</option>'; }
  showSub(id);
}

// ── Diagnostics: the camera (7 Dec 2026) ─────────────────────────────
// Through /robots/<name>/api/photo, which adds that robot's token. ?probe=1 measures a frame and sends none.
// A picture lives only in this page (an object URL) until Save; Soma keeps nothing. If the body has a working
// flashlight (the headlight), it can light the shot: on for a few seconds at the level asked, then off by itself.
const CM = { url: null, light: null };
const camPath = q => DG.body ? `/robots/${encodeURIComponent(DG.body)}/api/photo${q || ""}` : `/bench/photo${q || ""}`;
const kb = n => `${(n / 1024).toFixed(1)} KB`;
async function camOpen() {
  CM.light = null;
  $("cmLightRow").hidden = true;
  if (!DG.body) return;
  try {
    const d = await getJson(`/appendages${apQ(DG.body)}`);
    const lit = ((d.robot || {}).appendages || []).find(a => a.kind === "flashlight" && a.ok);
    if (lit) { CM.light = lit.name; $("cmLightRow").hidden = false; $("cmLightRow").title = `${lit.name}, a flashlight on ${DG.body}`; }
  } catch (e) { /* no list, no light: the camera still works */ }
}
function camForget() {
  if (CM.url) URL.revokeObjectURL(CM.url);
  CM.url = null; $("cmImg").removeAttribute("src"); $("cmShot").hidden = true; $("cmSeen").innerHTML = "";
}
async function camProbe() {
  say("cmMsg", "Testing: the red lights are on for a moment…");
  try {
    const p = await getJson(camPath("?probe=1"));
    $("cmFacts").innerHTML = facts([
      ["Works", p.ok ? "yes" : "no"], ["Size", `${p.width} × ${p.height}`], ["One frame", kb(p.jpegBytes)],
      ["Memory while on", kb(p.heapWhileOn)], ["Memory after", kb(p.heapAfter)]]);
    say("cmMsg", p.jpegBytes < 4000 ? "It works. That frame was tiny, which usually means it's dark in front of it." : "It works.");
  } catch (e) { say("cmMsg", why(e), true); }
}
async function camShoot() {
  const lightIt = CM.light && $("cmLight").checked;
  const level = Math.max(1, Math.min(100, Number($("cmLevel").value) || 20));
  try {
    if (lightIt) {
      say("cmMsg", `Headlight on at ${level}…`);
      await call(`/appendages/${encodeURIComponent(CM.light)}${apQ(DG.body)}`, { method: "POST",
        headers: { "Content-Type": "application/json" }, body: JSON.stringify({ action: "on", level, ms: 6000 }) });
      await new Promise(r => setTimeout(r, 400));        // let the light settle before the frame
    }
    say("cmMsg", "Taking it: the red lights are on…");
    const blob = await (await call(camPath(""), {})).blob();
    camForget();
    CM.url = URL.createObjectURL(blob);
    const img = $("cmImg");
    img.onload = () => {
      // How bright the frame is, by eye: the mean of its pixels, read from the picture in this page.
      const c = document.createElement("canvas"); c.width = img.naturalWidth; c.height = img.naturalHeight;
      const g = c.getContext("2d"); g.drawImage(img, 0, 0);
      const px = g.getImageData(0, 0, c.width, c.height).data; let sum = 0;
      for (let i = 0; i < px.length; i += 4) sum += 0.2126 * px[i] + 0.7152 * px[i + 1] + 0.0722 * px[i + 2];
      const mean = sum / (px.length / 4), pct = Math.round(mean / 255 * 100);
      $("cmSeen").innerHTML = facts([["Size", `${img.naturalWidth} × ${img.naturalHeight}, ${kb(blob.size)}`],
        ["Brightness", `${pct}% ${pct < 8 ? "(too dark to see much)" : pct < 25 ? "(dim)" : pct > 80 ? "(washed out)" : "(fine)"}`],
        ["Light", lightIt ? `${CM.light} at ${level}` : "none"], ["Taken", new Date().toLocaleTimeString()]]);
    };
    img.src = CM.url; $("cmShot").hidden = false;
    say("cmMsg", "Here it is. It's only in this page: Save it to keep it.");
    if (lightIt) call(`/appendages/${encodeURIComponent(CM.light)}${apQ(DG.body)}`, { method: "POST",
      headers: { "Content-Type": "application/json" }, body: JSON.stringify({ action: "off" }) }).catch(() => {});
  } catch (e) { say("cmMsg", why(e), true); }
}
document.addEventListener("DOMContentLoaded", () => {
  $("cmProbe").onclick = camProbe; $("cmShoot").onclick = camShoot; $("cmForget").onclick = camForget;
  $("cmSave").onclick = () => {
    if (!CM.url) return;
    const a = Object.assign(document.createElement("a"), { href: CM.url,
      download: `${DG.body || "robot"}-${new Date().toISOString().replace(/[:.]/g, "-")}.jpg` });
    document.body.append(a); a.click(); a.remove();
  };
});

// ── Appendages (docs/ui/appendages.txt): the kinds on the left; what one is and every body it's on, on the right ──
// firmware/docs/appendages.md is the design. Each body has its own list here (?body=); "Send to the robot" makes
// that list the robot's, and it restarts to read it. A list with pin problems is kept, so you can see what's
// wrong, but it can't be sent. Against firmware from before the registry the robot reports nothing, and says why.
const AP = { data: null, sel: null, level: 20, secs: 5, bodies: [], per: {}, diag: null, log: null, put: null, kv: null };
// 20: 1.6% of torch, inside what was comfortable in a dark room
const apQ = body => body ? `?body=${encodeURIComponent(body)}` : "";
const apUnit = id => ((AP.data && AP.data.catalogue) || {})[id];
const isFan = u => !!u && u.name === "fan" && u.attach === "stack";   // driven by the bench card until the i2c kind

async function apOpen() {
  try {
    const t = await getJson("/bodies");
    AP.bodies = t.bodies;
  } catch (e) { AP.bodies = [{ name: "", driven: true, url: "?" }]; }   // an older Soma without bodies: the driven robot
  const got = await Promise.all(AP.bodies.map(b => getJson(`/appendages${apQ(b.name)}`).catch(e => ({ error: why(e) }))));
  AP.per = Object.fromEntries(AP.bodies.map((b, i) => [b.name, got[i]]));
  const any = AP.per[(AP.bodies.find(b => b.driven) || {}).name] || got.find(d => d && !d.error);
  if (!any || any.error) { say("apMsg", (any && any.error) || "No body answered.", true); return; }
  AP.data = any; say("apMsg", "");
  if (!AP.sel || (!apUnit(AP.sel) && AP.sel !== "_other")) AP.sel = Object.keys(AP.data.catalogue)[0] || null;
  apPaint();
  if (!AP.kv) apLoadKindVersions();
}

// Each kind is a component of the firmware with its own version (2 Dec 2026): the newest base this box can build
// says which version it would put in, and each robot's own builtIn says what it carries now.
async function apLoadKindVersions() {
  try {
    const b = await getJson("/firmware/builds");
    if (b.can && b.bases.length) {
      const base = b.bases[0], k = await getJson(`/firmware/builds/kinds?base=${encodeURIComponent(base.ref)}`);
      AP.kv = { base: base.ref, kinds: k.kinds };
    } else AP.kv = { why: b.why || "no base to build from" };
  } catch (e) { AP.kv = { why: why(e) }; }
  apPaint();
}
function apKindVersions(u) {
  const kinds = [...new Set(u.parts.map(p => p.kind))];
  if (!kinds.length) return "—";
  const here = AP.kv && AP.kv.kinds
    ? `${kinds.map(k => `${k} ${(AP.kv.kinds[k] || {}).version || "(not in it)"}`).join(", ")} in ${AP.kv.base}` : "";
  const on = AP.bodies.map(b => {
    const d = AP.per[b.name], bi = d && d.robot && d.robot.builtIn;
    if (!Array.isArray(bi)) return null;
    const got = kinds.map(k => { const x = bi.find(y => y.kind === k); return x ? `${k} ${x.version}` : null; }).filter(Boolean);
    return `${b.name || "the robot"}: ${got.length ? got.join(", ") : "not built in"}`;
  }).filter(Boolean);
  return [here, on.length ? `on ${on.join("; ")}` : ""].filter(Boolean).join(" · ") || "comes with the firmware";
}

// Every body's units of one kind: [{body, x (from unitsOf)}].
function apInstalled(id) {
  const out = [];
  AP.bodies.forEach(b => {
    const d = AP.per[b.name];
    if (d && !d.error) unitsOf(d).forEach(x => { if (id === "_other" ? !x.unit : x.unit === id) out.push({ b, x }); });
  });
  return out;
}

function apPaint() {
  const d = AP.data; if (!d) return;
  const cat = d.catalogue;
  const others = apInstalled("_other");
  $("apKinds").innerHTML = Object.entries(cat).map(([id, u]) => {
    const n = apInstalled(id).length;
    return `<div class="apitem${id === AP.sel ? " sel" : ""}" data-id="${escapeHtml(id)}"><span>${escapeHtml(shortTitle(u.title))}<br>` +
      `<span class="muted tiny">${u.attach === "stack" ? "in the stack" : "on a port"}${n ? ` · on ${n} bod${n > 1 ? "ies" : "y"}` : ""}</span></span></div>`;
  }).join("") + (others.length ? `<div class="apitem${AP.sel === "_other" ? " sel" : ""}" data-id="_other"><span>Other parts<br>` +
    `<span class="muted tiny">not from a unit here</span></span></div>` : "");
  $("apKinds").querySelectorAll(".apitem").forEach(el => el.onclick = () => { AP.sel = el.dataset.id; apPaint(); });

  const u = apUnit(AP.sel);
  if (AP.sel === "_other" || !u) {
    $("apTitle").textContent = "Other parts";
    $("apInfo").innerHTML = facts([["What they are", "Parts in a body's list that no unit here explains: added by hand, or by an older Soma."]]);
    $("apWiresT").hidden = true;
  } else {
    $("apTitle").innerHTML = `${escapeHtml(u.title)}`;
    const kinds = d.kinds || {};
    const acts = [...new Set(u.parts.flatMap(p => (kinds[p.kind] || {}).actions || []))];
    const built = u.parts.length && u.parts.every(p => (kinds[p.kind] || {}).built);
    $("apInfo").innerHTML = facts([
      ["Plugs into", u.attach === "stack" ? "the stack, between the core and the body: no port, no pins" : u.ports.map(portLabel).join(" or ")],
      ["Its parts", u.parts.length ? u.parts.map(p => partRole(p.name, p.kind)).join(" + ") : "none the firmware drives"],
      ["Gives the robot", [...new Set([...(u.provides || []), ...u.parts.flatMap(p => p.provides || [])])].join(", ") || "—"],
      ["Diagnostics", acts.length ? (built ? acts.join(", ") : `${acts.join(", ")}, once the firmware has it`) : "none yet"],
      ["Version", apKindVersions(u)],
      ["Can be added", u.addable ? "yes" : u.why || "not yet"],
    ]);
    const ports = d.ports || {};
    $("apWiresT").hidden = !u.parts.length;
    $("apWires").innerHTML = u.parts.map(p => `<tr><td>${escapeHtml(p.name.replace("{name}", u.name))}</td>` +
      `<td>${escapeHtml(partRole(p.name, p.kind))}</td><td>${escapeHtml(p.wire || (u.attach === "stack" ? "the bus" : "—"))}</td>` +
      `<td class="num">${ports.A && ports.A[p.wire] != null ? "G" + ports.A[p.wire] : "—"}</td>` +
      `<td class="num">${ports.B && ports.B[p.wire] != null ? "G" + ports.B[p.wire] : "—"}</td></tr>`).join("");
  }

  // Installed on: every body with one, and where. The fan isn't in any robot's list yet: the bench card reaches
  // it on the driven body, so that's its row.
  let rows = apInstalled(AP.sel);
  const driven = AP.bodies.find(b => b.driven);
  const fanRow = isFan(u) && driven && !rows.length;   // the bench card, until a body's list carries the fan
  $("apOn").innerHTML = rows.map(({ b, x }, i) => `<tr>
      <td>${escapeHtml(b.name || "the robot")}${b.driven ? ' <span class="muted tiny">driven</span>' : ""}</td>
      <td>${escapeHtml(x.name)}</td><td>${escapeHtml(x.where || "—")}</td>
      <td class="${x.ok ? (x.planned ? "muted" : "") : "bad"}" title="${escapeHtml(unitWhy(x))}">${unitMark(x)} ${x.ok ? (x.planned ? "not sent yet" : "working") : "refused"}</td>
      <td class="acts"><button class="btn danger small" onclick="apTakeOff(${i})">Take off</button>
        <button class="btn small" onclick="apDiag(${i})">Diagnostics</button></td></tr>`).join("") +
    (fanRow ? `<tr><td>${escapeHtml(driven.name)} <span class="muted tiny">driven</span></td><td>fan</td><td>the stack, 0x18</td>
      <td class="muted" title="The robot's list can't hold a fan until the firmware has its i2c kind; the bench card talks to it directly.">○ not in its list</td>
      <td class="acts"><button class="btn small" onclick="apDiag(-1)">Diagnostics</button></td></tr>` : "");
  if (!rows.length && !fanRow) {
    $("apOn").innerHTML = `<tr><td colspan="5" class="muted tiny">${escapeHtml(u && u.why && !u.addable && !isFan(u) ? u.why : "Not on any body yet.")}</td></tr>`;
  }
  AP.rows = rows;
  // Bodies with this unit whose list here isn't what their robot carries: say so, and offer Send (blocked by pin
  // problems). Only those with this unit, so the note sits under the thing it's about.
  const here = new Set(rows.map(r => r.b.name));
  $("apSync").innerHTML = AP.bodies.filter(b => here.has(b.name) || AP.sel === "_other").map(b => {
    const x = AP.per[b.name];
    if (!x || x.error) return "";
    const ticked = x.plan.filter(a => a.on).map(a => a.name).sort().join(", ");
    const carried = x.robot.reported ? (x.robot.appendages || []).map(a => a.name).sort().join(", ") : null;
    if (carried === null || carried === ticked) return "";
    const bad = x.check.problems;
    return `<div class="sync"><span>${escapeHtml(b.name || "the robot")}'s list has changes the robot hasn't got.</span>` +
      (bad.length ? ` <span class="bad tiny">${escapeHtml(bad.join(" · "))}</span>` : "") +
      `<span class="spacer"></span><button class="btn primary small" ${bad.length ? 'disabled title="Fix the pin problems first"' : ""} ` +
      `onclick="apApply('${escapeHtml(b.name)}')">Send to ${escapeHtml(b.name || "the robot")}</button></div>`;
  }).join("");
  $("apPutBtn").disabled = !(u && u.addable);
  $("apPutBtn").title = u && !u.addable ? (u.why || "This one can't be added") : "";
  if (AP.diag && $("apDiagModal").classList.contains("open")) apDiagPaint();
}

// Take a unit off a body's list here. The robot keeps it until that body gets a Send.
async function apTakeOff(i) {
  const { b, x } = AP.rows[i];
  const d = AP.per[b.name];
  await apSave(b.name, d.plan.filter(a => !x.parts.includes(a.name)));
  say("apMsg", `${x.short} is off ${b.name || "the robot"}'s list here. Send it to the robot to take it off there too.`);
}
async function apSave(body, plan) {
  try {
    AP.per[body] = await (await call(`/appendages${apQ(body)}`, { method: "PUT", headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ appendages: plan }) })).json();
  } catch (e) { say("apMsg", e.message, true); }
  apPaint();
}

// A body's list becomes the robot's whole list, and it restarts to read it.
async function apApply(body) {
  body = body ?? (AP.put && AP.put.body) ?? "";
  if (!confirm(`Send the list to ${body || "the robot"}? It becomes the robot's whole list, and it restarts to read it, which takes about a minute.`)) return;
  try {
    const ans = await (await call(`/appendages/apply${apQ(body)}`, { method: "POST" })).json();
    const names = Object.keys(ans.sent);
    const text = `Sent ${names.length ? names.join(", ") : "an empty list"} to ${body || "the robot"}. It's restarting; look again in a minute.`;
    say("apMsg", text);
    if ($("apPutModal").classList.contains("open")) say("apPutMsg", text);
  } catch (e) { say($("apPutModal").classList.contains("open") ? "apPutMsg" : "apMsg", e.message, true); }
}

// ── One appendage on one body: its actions, its state, and the robot's log lines that name it ──
function apDiag(i) {
  AP.diag = i < 0 ? { fan: true, body: (AP.bodies.find(b => b.driven) || {}).name || "" } : { body: AP.rows[i].b.name, x: AP.rows[i].x };
  say("adMsg", "");
  const names = AP.diag.fan ? ["fan", "0x18", "i2c"] : AP.diag.x.parts;
  AP.log = makeLog($("adLog"), {
    title: () => `${AP.diag.fan ? "fan" : AP.diag.x.name} on ${AP.diag.body || "the robot"}`,
    note: "The lines of the robot's own log that name it. The whole log is the Logs button on its card, on Status.",
    empty: "(nothing in the robot's recent log names it)",
    fetch: n => robotLog(AP.diag.body || "driven", n, line => names.some(w => line.toLowerCase().includes(w.toLowerCase()))),
  });
  apDiagPaint();
  modalOpen("apDiagModal");
  AP.log.load();
  if (AP.diag.fan) fanRead();
}
function apDiagPaint() {
  const g = AP.diag, body = g.body || "the robot";
  if (g.fan) {
    $("adTitle").textContent = `Fan on ${body}`;
    $("adFacts").innerHTML = facts([["Reached by", "the robot's I2C bench route, at 0x18"], ["Running", "…"]]);
    $("adActions").innerHTML = `<p class="tiny warn">It stays at whatever you set until you set it again: no timer yet, no night ceiling.
        ${tip("M5 Module Fan v1.1, driven straight through the robot's I2C bench route until the firmware's i2c kind is built. It can reach the fan's on/off, speed and readings, nothing else.")}</p>
      <div class="bar"><label class="tiny">Speed <input type="range" id="fanSpeed" min="0" max="100" step="5" value="20"></label>
        <span class="tiny" id="fanSpeedText">20%</span><span class="spacer"></span>
        <button class="btn" id="fanRead">Read</button><button class="btn" id="fanStop">Stop</button><button class="btn primary" id="fanSet">Set</button></div>
      <div class="facts" id="fanFacts"></div>`;
    $("adState").hidden = true;
    $("fanSpeed").oninput = () => { $("fanSpeedText").textContent = $("fanSpeed").value + "%"; };
    $("fanSet").onclick = () => fanSet(Number($("fanSpeed").value));
    $("fanStop").onclick = () => fanSet(0);
    $("fanRead").onclick = fanRead;
    return;
  }
  const d = AP.per[g.body], kinds = (d && d.kinds) || {};
  const x = (d && unitsOf(d).find(y => y.unit === g.x.unit && y.name === g.x.name)) || g.x;
  g.x = x;
  $("adTitle").textContent = `${unitLabel(x)} on ${body}`;
  const said = d && d.robot.reported ? d.robot.appendages || [] : null;
  const parts = x.parts.map(n => ({ n, a: d.plan.find(p => p.name === n), there: said && said.find(p => p.name === n) }));
  $("adFacts").innerHTML = facts([
    ...parts.map(({ n, there }) => [n, !said ? d.robot.why : there ? (there.ok ? "the robot carries it" : `refused: ${there.error || "no reason given"}`) : "not on the robot yet: Send it"]),
    ["Self-test", [...new Set(parts.map(({ a, there }) => (kinds[(a || there || {}).kind] || {}).test).filter(Boolean))].join(" ") || "—"],
  ]);
  // A flashlight that's working gets its own controls: level 1 to 100 and how long. Every on ends by itself on the
  // robot, so there is no "on until I say". Anything else shows its actions, greyed, with why not.
  $("adActions").innerHTML = parts.map(({ n, a, there }) => {
    const kind = kinds[(a || there || {}).kind] || { actions: [] };
    if (there && there.ok && (a || there).kind === "flashlight") {
      return `<div class="bar" data-part="${escapeHtml(n)}"><b class="tiny">${escapeHtml(n)}</b>
        <label class="tiny">Level <input type="number" class="appin" data-k="level" min="1" max="100" value="${AP.level}"></label>
        <label class="tiny">Seconds <input type="number" class="appin" data-k="secs" min="1" max="600" value="${AP.secs}"></label>
        <span class="spacer"></span><button class="btn" data-a="off">Off</button><button class="btn primary" data-a="on">On</button></div>`;
    }
    // A pixel (the Key's light) that's working: a colour and how long. It means something, it isn't a lamp,
    // and every on ends by itself on the robot (2 Dec 2026: before this its buttons were drawn greyed, always).
    if (there && there.ok && (a || there).kind === "pixel") {
      return `<div class="bar" data-part="${escapeHtml(n)}" data-kind="pixel"><b class="tiny">${escapeHtml(n)}</b>
        <label class="tiny">Colour <input type="color" data-k="colour" value="${AP.colour || "#c9a0dc"}"></label>
        <label class="tiny">Seconds <input type="number" class="appin" data-k="secs" min="1" max="600" value="${AP.secs}"></label>
        <span class="spacer"></span><button class="btn" data-a="off">Off</button><button class="btn primary" data-a="on">On</button></div>`;
    }
    const whyNot = !kind.built ? `The firmware has no ${(a || there || {}).kind} yet`
      : there && there.ok ? "Works on the robot; this page has no controls for it yet"
      : there ? "The robot refused it" : "The robot doesn't carry it: send it the list";
    return kind.actions.length ? `<div class="bar"><b class="tiny">${escapeHtml(n)}</b><span class="spacer"></span>` +
      kind.actions.map(k => `<button class="btn" disabled title="${escapeHtml(whyNot)}">${escapeHtml(k)}</button>`).join("") + "</div>" : "";
  }).join("");
  $("adActions").querySelectorAll(".bar[data-part]").forEach(row => {
    const v = k => row.querySelector(`[data-k="${k}"]`);
    const pixel = row.dataset.kind === "pixel";
    const read = () => {
      if (!pixel) AP.level = Math.max(1, Math.min(100, Number(v("level").value) || 1));
      else AP.colour = v("colour").value;
      AP.secs = Math.max(1, Math.min(600, Number(v("secs").value) || 5));
    };
    const onBody = () => {
      if (!pixel) return { action: "on", level: AP.level, ms: AP.secs * 1000 };
      const hex = (AP.colour || "#c9a0dc").replace("#", ""), c = i => parseInt(hex.slice(i, i + 2), 16) || 0;
      return { action: "on", r: c(0), g: c(2), b: c(4), ms: AP.secs * 1000 };
    };
    row.querySelector('[data-a="on"]').onclick = () => { read(); apAct(row.dataset.part, onBody()); };
    row.querySelector('[data-a="off"]').onclick = () => apAct(row.dataset.part, { action: "off" });
  });
  const states = parts.filter(p => p.there).map(p => ({ [p.n]: p.there.state || p.there }));
  $("adState").hidden = !states.length;
  if (states.length) $("adState").textContent = JSON.stringify(Object.assign({}, ...states), null, 1);
}
// One of an appendage's own actions, passed through to the robot. Its answer is its new state.
async function apAct(name, payload) {
  const body = AP.diag.body;
  try {
    const ans = await (await call(`/appendages/${encodeURIComponent(name)}${apQ(body)}`, { method: "POST",
      headers: { "Content-Type": "application/json" }, body: JSON.stringify(payload) })).json();
    const there = ((AP.per[body].robot || {}).appendages || []).find(x => x.name === name);
    if (there && ans.state) there.state = ans.state;
    say("adMsg", payload.action === "off" ? "Off." : `On at level ${ans.state.level}${ans.state.asked ? ` (asked ${ans.state.asked}; the night ceiling held it)` : ""}, ${ans.state.lightPercent ?? ans.state.onPercent}% of torch's light.`);
  } catch (e) {
    let text = e.message;
    try { text = JSON.parse(text).error || text; } catch (_) { /* plain text already */ }
    say("adMsg", text, true);
  }
  apDiagPaint();
}
// The fan on the bench: /bench/fan names its registers itself, so this can't reach anything else on the bus.
function fanShow(s) {
  if (!$("fanFacts")) return;
  $("adFacts").innerHTML = facts([["Reached by", "the robot's I2C bench route, at 0x18"],
    ["Running", s.enabled && s.speed > 0 ? `yes, at ${s.speed}%` : "no"]]);
  $("fanFacts").innerHTML = facts([["Speed read back", `${s.rpm.toLocaleString()} RPM`], ["Drive", s.pwmHz ? `${s.pwmHz / 1000} kHz` : "unknown"]]);
}
async function fanRead() {
  try { fanShow(await getJson("/bench/fan")); say("adMsg", ""); }
  catch (e) { say("adMsg", why(e), true); }
}
async function fanSet(speed) {
  try {
    const s = await (await call("/bench/fan", { method: "POST", headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ speed }) })).json();
    fanShow(s);
    say("adMsg", speed ? `Set to ${speed}%. The RPM settles in a second or two: Read again.` : "Stopped.");
  } catch (e) { say("adMsg", why(e), true); }
}

// ── ＋ Put it on a body: a unit, the port it's in, a name; then Send. Port C is never offered (the LLM module's
// serial link), and a list with pin problems can't be sent. ──
function apPutOpen() {
  const first = AP.bodies.find(b => b.driven) || AP.bodies[0] || { name: "" };
  AP.put = { body: (AP.put && AP.bodies.some(b => b.name === AP.put.body)) ? AP.put.body : first.name };
  $("apPutBody").innerHTML = AP.bodies.map(b => `<option value="${escapeHtml(b.name)}">${escapeHtml(b.name || "the robot")}` +
    `${b.driven ? " (driven)" : ""}${b.bench ? " (bench)" : ""}</option>`).join("");
  $("apPutBody").value = AP.put.body;
  const cat = (AP.data && AP.data.catalogue) || {};
  $("apUnit").innerHTML = Object.entries(cat).map(([id, u]) =>
    `<option value="${escapeHtml(id)}"${u.addable ? "" : " disabled"}>${escapeHtml(shortTitle(u.title))}${u.addable ? "" : " — " + escapeHtml(u.why || "not addable")}</option>`).join("");
  const firstOk = Object.entries(cat).find(([, u]) => u.addable);
  $("apUnit").value = cat[AP.sel] && cat[AP.sel].addable ? AP.sel : firstOk ? firstOk[0] : "";
  $("apUnitName").value = "";
  $("apPutTitle").textContent = "Put it on a body";
  say("apPutMsg", ""); apPutUnitPaint(); apPutBodyPaint();
  modalOpen("apPutModal");
}
function apPutUnitPaint() {
  const u = apUnit($("apUnit").value);
  $("apPort").innerHTML = u && u.attach === "stack" ? '<option value="">the stack (no port)</option>'
    : (u ? u.ports : []).filter(p => p !== "C").map(p => `<option value="${escapeHtml(p)}">${escapeHtml(portLabel(p))}</option>`).join("");
  $("apUnitName").placeholder = u ? `${u.name} (its parts: ${u.parts.map(x => x.name.replace("{name}", u.name)).join(", ")})` : "";
}
function apPutBodyPaint() {
  AP.put.body = $("apPutBody").value;
  const d = AP.per[AP.put.body];
  if (!d || d.error) { $("apPutPlan").innerHTML = ""; say("apPutProblems", (d && d.error) || "", true); $("apApply").disabled = true; return; }
  const units = unitsOf(d);
  $("apPutPlan").innerHTML = facts([["Its list", units.map(x => `${unitMark(x)} ${unitLabel(x)}`).join(" · ") || "nothing yet"],
    ["Free pins", `${d.check.budget.used} of ${d.check.budget.free} used`]]);
  const bad = d.check.problems;
  say("apPutProblems", bad.length ? bad.join(" · ") : "Its pins are clear.", !!bad.length);
  $("apApply").disabled = !d.robot.reported || !!bad.length;
  $("apApply").title = !d.robot.reported ? d.robot.why : bad.length ? "Fix the pin problems first" : "";
  $("apApply").textContent = `Send to ${AP.put.body || "the robot"}`;
}
async function apAddUnit() {
  const body = AP.put.body, unit = $("apUnit").value, port = $("apPort").value, name = $("apUnitName").value.trim();
  try {
    AP.per[body] = await (await post(`/appendages/catalogue${apQ(body)}`, { unit, port, name })).json();
    say("apPutMsg", `Added to ${body || "the robot"}'s list${port ? ` on ${portLabel(port)}` : ", in the stack"}. Nothing reaches the robot until you Send.`);
    $("apUnitName").value = "";
    apPutBodyPaint(); apPaint();
  } catch (e) { say("apPutMsg", e.message, true); }
}

// ── Bodies (docs/bodies.md): the table behind Status. Add, remove, wipe; the rest is on each card. ──

// ＋ Add a body: USB first, the SD card way behind a link.
function addOpen() { addSd(false); say("usbMsg", ""); say("bdCardMsg", ""); modalOpen("addModal"); usbLook(); }
function addSd(on) {
  $("addUsb").hidden = on; $("addSd").hidden = !on;
  if (on) addCardList();
  return false;
}
function addCardList(pick) {
  $("bdCardFor").innerHTML = ST.list.filter(b => !b.driven).map(b => `<option>${escapeHtml(b.name)}</option>`).join("") ||
    "<option disabled>add a body first</option>";
  if (pick) $("bdCardFor").value = pick;
}

// ── A new robot over USB (seren_soma/usb.py) ──
const USB = { port: null, timer: null };

async function usbLook() {
  clearTimeout(USB.timer);
  let u;
  try { u = await getJson("/usb"); } catch (e) { say("usbMsg", e.message, true); return; }
  if (!u.available) {
    $("usbPorts").innerHTML = `<p class="muted tiny">${escapeHtml(u.why || "USB setup isn't available here")}</p>`;
  } else if (!u.ports.length) {
    $("usbPorts").innerHTML = '<p class="muted tiny">Nothing plugged in. Plug a StackChan in by USB; this looks again every few seconds.</p>';
  } else {
    $("usbPorts").innerHTML = u.ports.map(p => `<div class="row">
        <b>${escapeHtml(p.port)}</b>
        <span class="muted tiny">${escapeHtml(p.description)}${p.serial ? " · " + escapeHtml(p.serial) : ""}${p.body ? " · already the body " + escapeHtml(p.body) : " · new"}</span>
        <button class="btn" onclick="usbProbe('${escapeHtml(p.port)}')">Check it</button></div>`).join("");
  }
  if (u.base && u.base.missing.length) {
    $("usbPorts").innerHTML += `<p class="muted tiny">Before a first flash, this Soma needs the base images: ${escapeHtml(u.base.missing.join(", "))}.</p>`;
  }
  usbJob(u.job);
  if ($("addModal").classList.contains("open") || (u.job && u.job.state === "writing")) {
    USB.timer = setTimeout(usbLook, u.job && u.job.state === "writing" ? 1000 : 4000);
  }
}

function usbJob(job) {
  if (!job) { $("usbJob").innerHTML = ""; return; }
  const pct = Math.round(job.percent);
  const what = job.state === "writing" ? `Writing ${escapeHtml(job.body)} on ${escapeHtml(job.port)}: ${pct}%`
             : job.state === "done" ? `${escapeHtml(job.body)} is written. It's rebooting, joining the Wi-Fi and checking in; watch for it on Status.`
             : `It stopped: ${escapeHtml(job.error || "unknown")}`;
  $("usbJob").innerHTML = `<div class="tiny">${what}</div><progress max="100" value="${pct}" style="width:100%"></progress>`;
  if (job.state === "done") bodiesRefreshSoon();
}

let _bdRefresh = null;
function bodiesRefreshSoon() {
  clearTimeout(_bdRefresh);
  _bdRefresh = setTimeout(() => { statusOpen().catch(() => {}); }, 5000);
}

// The two USB calls, shared by ＋ Add a body and the Firmware tab's Install: read a robot (writes nothing), and set
// one up (wipes it). Each form keeps its own fields and every one of its own safety ticks.
const usbProbeCall = async port => (await post("/usb/probe", { port })).json();
const usbSetupCall = async body => (await post("/usb/setup", body)).json();

async function usbProbe(port) {
  say("usbMsg", `Reading ${port}; nothing is written...`);
  try {
    const p = await usbProbeCall(port);
    USB.port = port;
    $("usbChip").innerHTML = [["Chip", p.chip], ["Flash", p.flash_mb ? p.flash_mb + " MB" : "?"],
                              ["PSRAM", p.psram_mb ? p.psram_mb + " MB" : "not reported"], ["MAC", p.mac]]
      .map(([k, v]) => `<span>${escapeHtml(k)}</span><b>${escapeHtml(v || "?")}</b>`).join("");
    $("usbSureRow").hidden = p.looks_like_cores3;
    $("usbRewipeRow").hidden = !p.body;
    if (p.body) $("usbName").value = p.body;
    $("usbForm").hidden = false;
    say("usbMsg", p.looks_like_cores3 ? (p.body ? `That's ${p.body}, already a body here.` : "That's a CoreS3. Name it and give it your Wi-Fi.")
                                      : "This doesn't look like a CoreS3: " + p.problems.join("; "), !p.looks_like_cores3);
  } catch (e) { say("usbMsg", e.message, true); }
}

async function usbSetup() {
  const name = $("usbName").value.trim();
  if (!confirm(`Set up the robot on ${USB.port} as ${name}? Everything on it is wiped and replaced. Leave it plugged in until it says it's done.`)) return;
  try {
    const r = await usbSetupCall({ port: USB.port, name, bench: $("usbBench").checked,
      wifi: { ssid: $("usbSsid").value.trim(), password: $("usbPass").value },
      sure: $("usbSure").checked, rewipe: $("usbRewipe").checked });
    $("usbPass").value = ""; $("usbForm").hidden = true;
    say("usbMsg", `Writing firmware ${r.firmware} to ${r.body}. Leave it plugged in.`);
    usbJob(r.job); usbLook();
  } catch (e) { say("usbMsg", e.message, true); }
}

async function bodiesWipe() {
  const typed = prompt("This forgets every body and every body's token. Firmware and base images stay. " +
                       'Type "wipe every body" to go ahead.');
  if (typed === null) return;
  try {
    await call("/bodies", { method: "DELETE", headers: { "Content-Type": "application/json" },
                            body: JSON.stringify({ confirm: typed.trim() }) });
    ST.info = {}; ST.pending = {}; ST.msg = {};
    say("bdMsg", "Every body is forgotten. Plug each head in and set it up again, then make one driven.");
  } catch (e) { say("bdMsg", e.message, true); }
  statusOpen();
}
async function bodiesRemove(name) {
  if (!confirm(`Take ${name} off the list? Its token goes too, so its card stops working here.`)) return;
  try {
    await call(stUrl(name), { method: "DELETE" });
    delete ST.info[name]; delete ST.pending[name]; delete ST.msg[name];
    say("bdMsg", `${name} is off the list.`);
  } catch (e) { ST.msg[name] = { text: e.message, bad: true }; }
  statusOpen();
}
async function bodiesAdd() {
  const name = $("bdName").value.trim(), occupant = $("bdOccupant").value.trim() || null;
  try {
    const d = await (await post("/bodies", { name, bench: $("bdBench").checked, occupant })).json();
    ST.list = d.bodies;
    $("bdName").value = ""; $("bdOccupant").value = ""; $("bdBench").checked = false;
    addCardList(name);
    say("bdCardMsg", `${name} is listed with a token of its own. Next: its card.`);
    statusOpen();
  } catch (e) { say("bdCardMsg", e.message, true); }
}
async function bodiesCard() {
  const name = $("bdCardFor").value, keys = {};
  if ($("bdSsid").value.trim()) keys.wifi = { ssid: $("bdSsid").value.trim(), password: $("bdPass").value };
  try {
    const text = await (await post(`/bodies/${encodeURIComponent(name)}/soma.yaml`, keys)).text();
    const a = Object.assign(document.createElement("a"),
                            { href: URL.createObjectURL(new Blob([text], { type: "text/yaml" })), download: "soma.yaml" });
    document.body.append(a); a.click(); a.remove(); setTimeout(() => URL.revokeObjectURL(a.href), 1000);
    $("bdPass").value = "";
    say("bdCardMsg", `Downloaded ${name}'s soma.yaml. Copy it to the root of that robot's SD card and boot it. ` +
                     "It holds that robot's token, so don't leave it lying around.");
  } catch (e) { say("bdCardMsg", e.message, true); }
}
