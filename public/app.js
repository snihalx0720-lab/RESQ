/* ===================== ReliefNet front end ===================== */
// Opened through the C++ server (port 8080 or 8081) -> relative URLs.
// Opened any other way (e.g. VS Code Live Server) -> talk to the backend directly.
const BASE = location.port === "8080" || location.port === "8081" ? "" : "http://localhost:8080";
const ITEM_LABELS = ["Food", "Blankets", "First-Aid"];
const ITEM_ICONS = ["🍞", "🛏️", "🩹"];
const TYPES = ["Flood", "Wildfire", "Cyclone", "Earthquake", "Landslide"];
const IMG = { Flood: "flood", Wildfire: "wildfire", Cyclone: "cyclone", Earthquake: "earthquake", Landslide: "landslide" };
const CAPTIONS = [
  "Floods: coordinate boats, shelters and clean water where rivers have burst their banks.",
  "Wildfires: warn villages early and keep evacuation routes supplied.",
  "Cyclones: pre-position food, blankets and first-aid before landfall.",
  "Volunteers: every skill counts - medics, drivers, cooks and boat crews."
];

const $ = (s, r = document) => r.querySelector(s);
const $$ = (s, r = document) => [...r.querySelectorAll(s)];
const h = (s) => String(s ?? "").replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c]));
const imgFor = (type) => `img/${IMG[type] || "flood"}.svg`;
const reduceMotion = matchMedia("(prefers-reduced-motion: reduce)").matches;

/* ---------------- API ---------------- */
const getToken = () => localStorage.getItem("rn_token") || sessionStorage.getItem("rn_token");
function leave(msg) {
  localStorage.removeItem("rn_token"); sessionStorage.removeItem("rn_token");
  location.replace("login.html" + (msg ? "?msg=" + msg : ""));
}
let me = null;                                   // the signed-in account (set in boot())
const isAdmin = () => me && me.role === "admin";
async function api(path, method = "GET", body) {
  let res;
  try {
    res = await fetch(`${BASE}/api/${path}`, { method, headers: { "Content-Type": "application/json", Authorization: "Bearer " + getToken() }, body: body ? JSON.stringify(body) : undefined });
  } catch (e) {
    setLive(false);
    throw new Error("Cannot reach the C++ server. Is it running on port 8080?");
  }
  setLive(true);
  const data = await res.json().catch(() => ({}));
  if (res.status === 401 && path !== "logout") { leave("expired"); throw new Error(data.error || "Please sign in again"); }
  if (!res.ok) throw new Error(data.error || "Request failed");
  return data;
}
function setLive(ok) {
  $("#live").classList.toggle("off", !ok);
  $("#liveText").textContent = ok ? "LIVE" : "OFFLINE";
}
function toast(msg, bad = false) {
  const t = document.createElement("div");
  t.className = "toast" + (bad ? " bad" : "");
  t.textContent = msg;
  $("#toasts").appendChild(t);
  setTimeout(() => { t.classList.add("out"); setTimeout(() => t.remove(), 400); }, 3400);
}
async function run(fn, btn) {
  if (btn) btn.classList.add("busy");
  try { await fn(); } catch (e) { toast(e.message, true); }
  finally { if (btn) btn.classList.remove("busy"); }
}
function askConfirm(msg) {
  return new Promise((resolve) => {
    const d = $("#confirmBox");
    $("#confirmMsg").textContent = msg;
    const done = (v) => { d.close(); resolve(v); };
    $("#confirmYes").onclick = () => done(true);
    $("#confirmNo").onclick = () => done(false);
    d.oncancel = () => resolve(false);
    d.showModal();
  });
}

/* ---------------- state ---------------- */
const state = { alerts: [], areas: [], vols: [], reqs: [], dash: null, hist: [], dons: [], users: [], acts: [] };
const cache = {};
const changed = (k, data) => { const s = JSON.stringify(data); if (cache[k] === s) return false; cache[k] = s; return true; };
const filt = { alertType: "All", volQ: "", volStatus: "", reqStatus: "", usQ: "", usRole: "" };

/* ---------------- tabs ---------------- */
function activate(name) {
  $$(".tab").forEach((b) => { const on = b.dataset.tab === name; b.classList.toggle("active", on); b.setAttribute("aria-selected", on); });
  $$(".page").forEach((p) => p.classList.toggle("active", p.id === "page-" + name));
}
const tabAllowed = (name) => { const p = $("#page-" + name); return !!p && !p.hidden; };
function showTab(name, scroll = true) {
  if (!tabAllowed(name)) name = "alerts";
  activate(name);
  history.replaceState(null, "", "#" + name);
  if (name === "dashboard") renderDashboard();
  if (name === "admin") renderAdmin();
  if (scroll) { const t = $(".ticker"); window.scrollTo({ top: t.offsetTop + t.offsetHeight - 70, behavior: "smooth" }); }
  $$(".tab.active").forEach((b) => b.scrollIntoView({ block: "nearest", inline: "center" }));
}
$$("[data-tab]").forEach((el) => el.addEventListener("click", (e) => { e.preventDefault(); showTab(el.dataset.tab); }));
window.addEventListener("scroll", () => $("#nav").classList.toggle("scrolled", scrollY > 50), { passive: true });

/* ---------------- hero slideshow ---------------- */
const slides = $$(".slide"), dots = $("#heroDots");
let cur = 0, timer;
slides.forEach((_, i) => { const d = document.createElement("i"); d.onclick = () => { go(i); restart(); }; dots.appendChild(d); });
function go(i) {
  slides[cur].classList.remove("active");
  cur = i;
  slides[cur].style.animation = "none"; void slides[cur].offsetWidth; slides[cur].style.animation = "";
  slides[cur].classList.add("active");
  $$("i", dots).forEach((d, k) => d.classList.toggle("on", k === cur));
  const cap = $("#heroCaption");
  cap.classList.add("swap");
  setTimeout(() => { cap.textContent = CAPTIONS[cur % CAPTIONS.length]; cap.classList.remove("swap"); }, 350);
}
function restart() { clearInterval(timer); timer = setInterval(() => go((cur + 1) % slides.length), 6500); }
go(0); restart();
$(".hero").addEventListener("mouseenter", () => clearInterval(timer));
$(".hero").addEventListener("mouseleave", restart);

/* ---------------- hero particles (embers / dust) ---------------- */
(function particles() {
  const cv = $("#fx"); if (!cv || reduceMotion) return;
  const ctx = cv.getContext("2d");
  let w, hh, ps = [];
  const size = () => { w = cv.width = cv.offsetWidth; hh = cv.height = cv.offsetHeight; ps = Array.from({ length: Math.min(70, Math.round(w / 22)) }, spawn); };
  function spawn() { return { x: Math.random() * w, y: Math.random() * hh, r: Math.random() * 2 + .5, vy: -(Math.random() * .6 + .2), vx: Math.random() * .4 - .2, a: Math.random() * .6 + .2 }; }
  size(); addEventListener("resize", size);
  (function tick() {
    if (!document.hidden && scrollY < hh) {
      ctx.clearRect(0, 0, w, hh);
      for (const p of ps) {
        p.x += p.vx; p.y += p.vy;
        if (p.y < -10) { p.y = hh + 10; p.x = Math.random() * w; }
        ctx.beginPath(); ctx.arc(p.x, p.y, p.r, 0, 6.283);
        ctx.fillStyle = `rgba(255,${150 + p.r * 30 | 0},80,${p.a})`; ctx.fill();
      }
    }
    requestAnimationFrame(tick);
  })();
})();

/* ---------------- carousel arrows ---------------- */
$$("[data-scroll]").forEach((b) => b.addEventListener("click", () => {
  const [id, dir] = b.dataset.scroll.split(":");
  $("#" + id).scrollBy({ left: dir * 640, behavior: "smooth" });
}));

/* ---------------- effects: ripple, tilt, reveal ---------------- */
document.addEventListener("click", (e) => {
  const b = e.target.closest(".btn"); if (!b || reduceMotion) return;
  const r = b.getBoundingClientRect(), s = Math.max(r.width, r.height) / 4, el = document.createElement("span");
  el.className = "ripple"; el.style.cssText = `width:${s}px;height:${s}px;left:${e.clientX - r.left - s / 2}px;top:${e.clientY - r.top - s / 2}px`;
  b.appendChild(el); setTimeout(() => el.remove(), 650);
});
if (matchMedia("(hover:hover)").matches && !reduceMotion) {
  document.addEventListener("pointermove", (e) => {
    const c = e.target.closest && e.target.closest(".card"); if (!c) return;
    const r = c.getBoundingClientRect();
    c.style.setProperty("--ry", ((e.clientX - r.left) / r.width - .5) * 8 + "deg");
    c.style.setProperty("--rx", (.5 - (e.clientY - r.top) / r.height) * 8 + "deg");
  });
  document.addEventListener("pointerout", (e) => { const c = e.target.closest && e.target.closest(".card"); if (c) { c.style.removeProperty("--rx"); c.style.removeProperty("--ry"); } });
}
const io = "IntersectionObserver" in window ? new IntersectionObserver((es) => es.forEach((en) => { if (en.isIntersecting) { en.target.classList.add("in"); io.unobserve(en.target); } }), { threshold: .12 }) : null;
$$(".reveal").forEach((el) => io ? io.observe(el) : el.classList.add("in"));

// Press Enter inside a form panel = click its main button
$$(".panel").forEach((p) => p.addEventListener("keydown", (e) => {
  if (e.key === "Enter" && e.target.tagName !== "TEXTAREA" && e.target.tagName !== "BUTTON") { e.preventDefault(); const b = $(".btn-red", p); if (b) b.click(); }
}));

/* ---------------- renderers ---------------- */
function renderChips() {
  const opts = ["All", ...TYPES];
  $("#alertFilter").innerHTML = opts.map((t) => `<button class="${filt.alertType === t ? "on" : ""}" data-type="${t}">${t}${t === "All" ? ` (${state.alerts.length})` : ` (${state.alerts.filter((a) => a.type === t).length})`}</button>`).join("");
}
function renderAlerts() {
  renderChips();
  const list = state.alerts.filter((a) => filt.alertType === "All" || a.type === filt.alertType);
  $("#alertRow").innerHTML = list.length ? list.map((a, i) => `
    <article class="card" style="animation-delay:${i * 60}ms">
      ${isAdmin() ? `<button class="icon-btn" data-del="alerts" data-id="${a.id}" title="Delete alert" aria-label="Delete alert">✕</button>` : ""}
      <div class="card-img" style="--img:url('${imgFor(a.type)}');--pos:${(a.id * 37) % 100}%"></div>
      <span class="badge lv-${h(a.level)}">${h(a.level)}</span>
      <div class="card-body">
        <span class="chip">${h(a.type)}</span>
        <h4>${h(a.title)}</h4>
        <p>${h(a.message)}</p>
        <div class="time">🕒 ${h(a.time)}</div>
      </div>
    </article>`).join("") : `<p class="muted empty">No alerts${filt.alertType === "All" ? " yet" : " of this type"}.</p>`;
  const txt = state.alerts.map((a) => `⚠ ${a.level.toUpperCase()}: ${a.title}`).join("     •     ");
  $("#tickerMove").textContent = txt || "No active alerts";
}

const meter = (label, got, need) => {
  const pct = need ? Math.min(100, Math.round((got / need) * 100)) : 100;
  return `<div class="meter"><div class="meter-top"><span>${label}</span><span>${got.toLocaleString()} / ${need.toLocaleString()} (${pct}%)</span></div>
          <div class="bar"><i class="${pct >= 100 ? "full" : ""}" style="--w:${pct}%"></i></div></div>`;
};
const sevLevel = (s) => (s >= 5 ? "Critical" : s >= 4 ? "High" : s >= 3 ? "Medium" : "Low");

function renderAreas() {
  const list = state.areas, names = list.map((a) => a.name);
  $("#areaGrid").innerHTML = list.map((a, i) => `
    <article class="card" style="animation-delay:${i * 60}ms">
      ${isAdmin() ? `<button class="icon-btn" data-del="areas" data-id="${a.id}" title="Remove area" aria-label="Remove area">✕</button>` : ""}
      <div class="card-img" style="--img:url('${imgFor(a.type)}');--pos:${(a.id * 41) % 100}%"></div>
      <span class="badge lv-${sevLevel(a.severity)}">${h(a.type)}</span>
      <div class="card-body">
        <h4>${h(a.name)}</h4>
        <p>👥 ${a.population.toLocaleString()} people &nbsp;·&nbsp; Severity
          <span class="pips">${[1, 2, 3, 4, 5].map((n) => `<b class="${n <= a.severity ? "on" : ""}"></b>`).join("")}</span></p>
        ${[0, 1, 2].map((k) => meter(`${ITEM_ICONS[k]} ${ITEM_LABELS[k]}`, a.got[k], a.need[k])).join("")}
      </div>
    </article>`).join("") || `<p class="muted empty">No affected areas reported.</p>`;
  fillSelect("#rqArea", names);
}
function fillSelect(sel, options) {
  const el = $(sel), old = el.value;
  el.innerHTML = options.map((o) => `<option>${h(o)}</option>`).join("");
  if (options.includes(old)) el.value = old;
}

function renderVolunteers() {
  const q = filt.volQ.toLowerCase();
  const list = state.vols.filter((v) => (!filt.volStatus || v.status === filt.volStatus) &&
    (!q || [v.name, v.phone, v.area, v.skill, v.email].some((x) => (x || "").toLowerCase().includes(q))));
  $("#volGrid").innerHTML = list.map((v, i) => `
    <article class="card" style="animation-delay:${i * 50}ms">
      ${isAdmin() ? `<button class="icon-btn" data-del="admin/users" data-id="${v.id}" title="Delete account" aria-label="Delete account">✕</button>` : ""}
      <div class="avatar">${h(v.name.trim()[0] || "?").toUpperCase()}</div>
      <div class="card-body">
        <h4>${h(v.name)}</h4>
        <span class="chip">${h(v.skill)}</span>
        <p>📍 ${h(v.area)}</p><p>📞 ${h(v.phone)}</p><p style="word-break:break-all">✉️ ${h(v.email)}</p>
        <p style="margin:8px 0 10px">Status: <b class="st-${h(v.status)}">● ${h(v.status)}</b></p>
        ${isAdmin() || v.id === me.id ? `<button class="btn btn-ghost btn-sm" data-toggle="${v.id}">Switch to ${v.status === "Available" ? "Deployed" : "Available"}</button>` : ""}
      </div>
    </article>`).join("") || `<p class="muted empty">${state.vols.length ? "No volunteers match your search." : "No volunteers yet - be the first!"}</p>`;
}

function renderRequests() {
  const list = state.reqs.filter((r) => !filt.reqStatus || r.status === filt.reqStatus);
  $("#rqCount").textContent = `${list.length} of ${state.reqs.length} requests` + (me.role === "user" ? " (yours)" : "");
  $("#reqBody").innerHTML = list.map((r, i) => `
    <tr style="animation-delay:${Math.min(i, 12) * 35}ms"><td>${r.id}</td><td>${h(r.area)}</td><td>${h(r.item)}</td><td>${r.qty.toLocaleString()}</td>
    <td>${h(r.by) || "-"}</td><td>${h(r.note) || "-"}</td><td class="muted">${h(r.time)}</td><td><span class="pill s-${h(r.status)}">${h(r.status)}</span></td>
    <td>${me.role === "volunteer" && r.status === "Pending"
      ? `<button class="btn btn-ghost btn-sm" data-provide="${r.id}">Provide supply</button>`
      : r.status !== "Fulfilled" && (isAdmin() || r.userId === me.id)
        ? `<button class="link-del" data-del="requests" data-id="${r.id}" title="Cancel request">Cancel</button>`
        : ""}</td></tr>`).join("")
    || `<tr><td colspan="9" class="muted">${me.role === "user" ? "You have not asked for help yet - use the form above." : "No requests to show."}</td></tr>`;
}

function renderShare() {
  const mine = me.role === "volunteer";
  $("#shTitle").textContent = mine ? "My Contributions" : "All Contributions";
  $("#donBody").innerHTML = state.dons.map((d, i) => `
    <tr style="animation-delay:${Math.min(i, 12) * 35}ms"><td>${d.id}</td><td class="muted">${h(d.time)}</td><td>${h(d.by)}</td><td>${h(d.item)}</td><td><b>${d.qty.toLocaleString()}</b></td><td>${h(d.note) || "-"}</td></tr>`).join("")
    || `<tr><td colspan="6" class="muted">Nothing shared yet - every kit and food pack counts.</td></tr>`;
  const v = state.vols.find((x) => x.id === me.id);
  if (v) $("#myStatus").innerHTML = `<p style="font-size:1.4rem;font-weight:800;margin-bottom:6px"><span class="st-${h(v.status)}">● ${h(v.status)}</span></p>
    <p class="muted" style="font-size:.85rem;margin-bottom:12px">${v.status === "Available" ? "You are visible as ready to respond." : "You are marked as deployed on the ground."}</p>
    <button class="btn btn-ghost btn-sm" data-toggle="${v.id}">Switch to ${v.status === "Available" ? "Deployed" : "Available"}</button>`;
}

function renderAdmin() {
  if (!isAdmin()) return;
  const U = state.users, c = (r) => U.filter((u) => u.role === r).length;
  const stats = [["Accounts", U.length], ["Users", c("user")], ["Volunteers", c("volunteer")], ["Disabled", U.filter((u) => !u.active).length], ["Open requests", state.dash ? state.dash.pending : 0], ["Events logged", state.acts.length]];
  $("#adminStats").innerHTML = stats.map(([l, v], i) => `<div class="stat" style="animation-delay:${i * 60}ms"><b data-n="${v}">0</b><span>${l}</span></div>`).join("");
  $$("#adminStats b").forEach((b) => countUp(b, +b.dataset.n));
  const q = filt.usQ.toLowerCase();
  const list = U.filter((u) => (!filt.usRole || u.role === filt.usRole) && (!q || (u.name + " " + u.email).toLowerCase().includes(q)));
  $("#usBody").innerHTML = list.map((u) => `
    <tr><td><b>${h(u.name)}</b></td><td style="word-break:break-all">${h(u.email)}</td><td><span class="rolebadge r-${h(u.role)}">${h(u.role)}</span></td>
    <td>${u.active ? `<span class="pill s-Fulfilled">Active</span>` : `<span class="pill s-Pending">Disabled</span>`}</td>
    <td class="muted">${h(u.created)}</td><td class="muted">${h(u.lastLogin) || "never"}</td>
    <td style="white-space:nowrap">${u.role === "admin" ? `<span class="muted">protected</span>` : `<button class="link-del" data-uact="toggle" data-id="${u.id}">${u.active ? "Disable" : "Enable"}</button> <button class="link-del" data-del="admin/users" data-id="${u.id}">Delete</button>`}</td></tr>`).join("")
    || `<tr><td colspan="7" class="muted">No accounts match.</td></tr>`;
  $("#actBody").innerHTML = state.acts.map((g) => `
    <tr><td class="muted" style="white-space:nowrap">${h(g.time)}</td><td>${h(g.who)}</td><td><span class="rolebadge r-${h(g.role)}">${h(g.role)}</span></td><td>${h(g.action)}</td></tr>`).join("")
    || `<tr><td colspan="4" class="muted">No activity yet.</td></tr>`;
}

function countUp(el, to) {
  if (reduceMotion) { el.textContent = to.toLocaleString(); return; }
  const start = performance.now(), dur = 1000;
  (function step(t) {
    const p = Math.min(1, (t - start) / dur);
    el.textContent = Math.round(to * (1 - Math.pow(1 - p, 3))).toLocaleString();
    if (p < 1) requestAnimationFrame(step);
  })(start);
}

function renderHeroStats() {
  const d = state.dash; if (!d) return;
  const items = [[d.alerts, "Active alerts"], [d.areas, "Areas"], [d.people, "People affected"], [d.available, "Volunteers ready"]];
  $("#heroStats").innerHTML = items.map(([v, l]) => `<div><b data-n="${v}">0</b><span>${l}</span></div>`).join("");
  $$("#heroStats b").forEach((b) => countUp(b, +b.dataset.n));
}

function renderRings(d) {
  const radii = [80, 62, 44], colors = ["#e50914", "#ff9f1c", "#46d369"];
  const pcts = [0, 1, 2].map((k) => (d.need[k] ? Math.min(1, d.got[k] / d.need[k]) : 1));
  const overall = Math.round((pcts.reduce((a, b) => a + b, 0) / 3) * 100);
  $("#rings").innerHTML = `<div class="wrap"><svg viewBox="0 0 200 200">${radii.map((r, i) => {
    const c = 2 * Math.PI * r;
    return `<circle class="t" cx="100" cy="100" r="${r}" stroke-width="12"/><circle class="v" cx="100" cy="100" r="${r}" stroke-width="12" stroke="${colors[i]}" stroke-dasharray="${c}" stroke-dashoffset="${c}" data-off="${c * (1 - pcts[i])}"/>`;
  }).join("")}</svg><div class="center">${overall}%</div></div>
  <div class="lg">${[0, 1, 2].map((k) => `<span><i style="background:${colors[k]}"></i>${ITEM_LABELS[k]} ${Math.round(pcts[k] * 100)}%</span>`).join("")}</div>`;
  requestAnimationFrame(() => requestAnimationFrame(() => $$("#rings .v").forEach((c) => (c.style.strokeDashoffset = c.dataset.off))));
}

function renderDashboard() {
  const d = state.dash; if (!d) return;
  const stats = [["Active Alerts", d.alerts], ["Areas Affected", d.areas], ["People Affected", d.people],
    ["Volunteers", d.volunteers], ["Available Now", d.available], ["Open Requests", d.pending]];
  $("#stats").innerHTML = stats.map(([l, v], i) => `<div class="stat" style="animation-delay:${i * 70}ms"><b data-n="${v}">0</b><span>${l}</span></div>`).join("");
  $$("#stats b").forEach((b) => countUp(b, +b.dataset.n));
  renderRings(d);
  $("#supplyGrid").innerHTML = [0, 1, 2].map((k) => `
    <div class="card" style="animation-delay:${k * 90}ms"><div class="card-body" style="padding-top:18px">
      <h4>${ITEM_ICONS[k]} ${ITEM_LABELS[k]}</h4>
      <p style="font-size:2.2rem;font-weight:800;color:#fff;margin:6px 0">${d.inventory[k].toLocaleString()} <small style="font-size:.8rem;color:var(--muted)">in warehouse</small></p>
      ${meter("Delivered vs total need", d.got[k], d.need[k])}
    </div></div>`).join("");
  renderAlloc(d.last);
  $("#histBody").innerHTML = state.hist.map((r) => `
    <tr><td>#${r.id}</td><td class="muted">${h(r.time)}</td><td>${r.food.toLocaleString()}</td><td>${r.blankets.toLocaleString()}</td><td>${r.aid.toLocaleString()}</td><td><b>${r.total.toLocaleString()}</b></td></tr>`).join("")
    || `<tr><td colspan="6" class="muted">No allocations saved yet.</td></tr>`;
}
function renderAlloc(a) {
  if (!a || !a.results || !a.results.length) return;
  $("#allocTime").textContent = a.time ? `- ${a.time} · ${a.total.toLocaleString()} units` : "";
  $("#allocBody").innerHTML = a.results.map((r) => `
    <tr><td>${h(r.area)}</td><td>${r.severity}/5</td><td>${r.food.toLocaleString()}</td><td>${r.blankets.toLocaleString()}</td><td>${r.aid.toLocaleString()}</td></tr>`).join("");
}

/* ---------------- data loading ---------------- */
async function loadAll() {
  const jobs = { al: api("alerts"), ar: api("areas"), rq: api("requests"), db: api("dashboard") };
  if (me.role !== "user") { jobs.vo = api("volunteers"); jobs.hi = api("history"); jobs.dn = api("donations"); }
  if (isAdmin()) { jobs.us = api("admin/users"); jobs.ac = api("admin/activity"); }
  const keys = Object.keys(jobs), vals = await Promise.all(keys.map((k) => jobs[k]));
  const r = Object.fromEntries(keys.map((k, i) => [k, vals[i]]));
  const ch = {
    alerts: changed("al", r.al), areas: changed("ar", r.ar), vols: changed("vo", r.vo || []),
    reqs: changed("rq", r.rq), dash: changed("db", [r.db, r.hi || []]), dons: changed("dn", [r.dn || [], r.vo || []]),
    admin: changed("ad", [r.us || [], r.ac || [], r.db])
  };
  Object.assign(state, { alerts: r.al, areas: r.ar, vols: r.vo || [], reqs: r.rq, dash: r.db, hist: r.hi || [], dons: r.dn || [], users: r.us || [], acts: r.ac || [] });
  if (ch.alerts) renderAlerts();
  if (ch.areas) renderAreas();
  if (ch.vols) renderVolunteers();
  if (ch.reqs) renderRequests();
  if (ch.dons && me.role !== "user") renderShare();
  if (ch.dash) { renderHeroStats(); if ($("#page-dashboard").classList.contains("active")) renderDashboard(); }
  if (ch.admin && $("#page-admin").classList.contains("active")) renderAdmin();
}

/* ---------------- actions ---------------- */
async function allocate(goDash) {
  const r = await api("allocate", "POST");
  toast(r.total ? `Allocation complete: ${r.total.toLocaleString()} units dispatched` : "Nothing to allocate - add stock or new needs first");
  await loadAll();
  if (goDash) showTab("dashboard"); else renderDashboard();
  if (r.total && $("#page-dashboard").classList.contains("active")) { const tr = $("#histBody tr"); if (tr) tr.classList.add("flash"); }
}
$$(".js-allocate").forEach((b) => b.addEventListener("click", () => run(() => allocate(false), b)));
function bad(id, msg) { const el = $(id); el.classList.remove("shake"); void el.offsetWidth; el.classList.add("shake"); el.focus(); throw new Error(msg); }

$("#alSubmit").addEventListener("click", (e) => run(async () => {
  if (!$("#alTitle").value.trim()) bad("#alTitle", "Please enter an alert title");
  await api("alerts", "POST", { title: $("#alTitle").value, type: $("#alType").value, level: $("#alLevel").value, message: $("#alMsg").value });
  $("#alTitle").value = ""; $("#alMsg").value = "";
  toast("Alert published"); await loadAll();
}, e.currentTarget));

$("#arSubmit").addEventListener("click", (e) => run(async () => {
  if (!$("#arName").value.trim()) bad("#arName", "Please enter the area name");
  if (!(+$("#arPop").value > 0)) bad("#arPop", "Enter the number of people affected");
  await api("areas", "POST", { name: $("#arName").value, type: $("#arType").value, severity: +$("#arSev").value, population: +$("#arPop").value });
  $("#arName").value = ""; $("#arPop").value = "";
  toast("Affected area added"); await loadAll();
}, e.currentTarget));

$("#rqSubmit").addEventListener("click", (e) => run(async () => {
  if (!$("#rqArea").value) bad("#rqArea", "Add an affected area first");
  if (!(+$("#rqQty").value > 0)) bad("#rqQty", "Enter a quantity greater than 0");
  await api("requests", "POST", { area: $("#rqArea").value, item: $("#rqItem").value, qty: +$("#rqQty").value, note: $("#rqNote").value });
  $("#rqQty").value = ""; $("#rqNote").value = "";
  toast("Supply request submitted"); await loadAll();
}, e.currentTarget));

$("#stSubmit").addEventListener("click", (e) => run(async () => {
  if (!(+$("#stQty").value > 0)) bad("#stQty", "Enter a quantity greater than 0");
  await api("inventory", "POST", { item: $("#stItem").value, qty: +$("#stQty").value });
  $("#stQty").value = "";
  toast("Inventory updated"); await loadAll(); renderDashboard();
}, e.currentTarget));

$("#resetBtn").addEventListener("click", (e) => run(async () => {
  if (!(await askConfirm("Reset everything back to the demo data? All alerts, areas, volunteers, requests and history you added will be erased."))) return;
  await api("reset", "POST");
  toast("Demo data restored"); await loadAll(); renderDashboard();
}, e.currentTarget));

$("#shSubmit").addEventListener("click", (e) => run(async () => {
  if (!(+$("#shQty").value > 0)) bad("#shQty", "Enter a quantity greater than 0");
  const q = +$("#shQty").value, it = $("#shItem").value;
  await api("donations", "POST", { item: it, qty: q, note: $("#shNote").value });
  $("#shQty").value = ""; $("#shNote").value = "";
  toast(`Thank you! ${q.toLocaleString()} x ${it} added to the warehouse`); await loadAll();
}, e.currentTarget));

$("#logoutBtn").addEventListener("click", (e) => run(async () => {
  e.currentTarget.textContent = "Signing out...";
  try { await api("logout", "POST"); } catch (err) { /* token may already be invalid */ }
  leave("bye");
}));
$("#pwBtn").addEventListener("click", () => { ["#pwOld", "#pwNew", "#pwNew2"].forEach((i) => ($(i).value = "")); $("#pwBox").showModal(); $("#pwOld").focus(); });
$("#pwCancel").addEventListener("click", () => $("#pwBox").close());
$("#pwSave").addEventListener("click", (e) => run(async () => {
  if ($("#pwNew").value !== $("#pwNew2").value) bad("#pwNew2", "The new passwords do not match");
  await api("password", "POST", { oldPassword: $("#pwOld").value, newPassword: $("#pwNew").value });
  $("#pwBox").close(); toast("Password updated");
}, e.currentTarget));

$("#usSearch").addEventListener("input", (e) => { filt.usQ = e.target.value.trim(); renderAdmin(); });
$("#usFilter").addEventListener("change", (e) => { filt.usRole = e.target.value; renderAdmin(); });

// filters
$("#alertFilter").addEventListener("click", (e) => { const b = e.target.closest("[data-type]"); if (b) { filt.alertType = b.dataset.type; renderAlerts(); } });
$("#voSearch").addEventListener("input", (e) => { filt.volQ = e.target.value.trim(); renderVolunteers(); });
$("#voFilter").addEventListener("change", (e) => { filt.volStatus = e.target.value; renderVolunteers(); });
$("#rqFilter").addEventListener("change", (e) => { filt.reqStatus = e.target.value; renderRequests(); });

// volunteer toggle + delete buttons (event delegation, works after every re-render)
const DEL_TEXT = {
  alerts: "Delete this alert?", "admin/users": "Delete this account permanently? They will be signed out immediately.", requests: "Cancel this supply request?",
  areas: "Remove this area? Its supply requests will be removed too."
};
document.addEventListener("click", (e) => {
  const supply = e.target.closest("[data-provide]");
  if (supply) return run(async () => {
    const request = state.reqs.find((r) => r.id === +supply.dataset.provide);
    if (!request) throw new Error("Request no longer available. Refresh and try again.");
    if (!(await askConfirm(`Confirm you provided ${request.qty.toLocaleString()} x ${request.item} to ${request.by} in ${request.area}?`))) return;
    await api("requests/provide", "POST", { id: request.id });
    toast("Supply delivery confirmed");
    await loadAll();
  }, supply);
  const t = e.target.closest("[data-toggle]");
  if (t) return run(async () => { await api("volunteers/toggle", "POST", { id: +t.dataset.toggle }); toast("Volunteer status updated"); await loadAll(); }, t);
  const ua = e.target.closest("[data-uact]");
  if (ua) return run(async () => { await api("admin/users/toggle", "POST", { id: +ua.dataset.id }); toast("Account updated"); await loadAll(); renderAdmin(); }, ua);
  const d = e.target.closest("[data-del]");
  if (d) run(async () => {
    if (!(await askConfirm(DEL_TEXT[d.dataset.del]))) return;
    await api(`${d.dataset.del}/delete`, "POST", { id: +d.dataset.id });
    toast("Done"); await loadAll(); if ($("#page-dashboard").classList.contains("active")) renderDashboard(); if (isAdmin()) renderAdmin();
  });
});

/* ---------------- sign-in state + start ---------------- */
function applyRole() {
  $$("[data-roles]").forEach((el) => { el.hidden = !el.dataset.roles.split(" ").includes(me.role); });
  document.body.classList.add("role-" + me.role);
  $("#meAvatar").textContent = (me.name.trim()[0] || "?").toUpperCase();
  $("#meName").textContent = me.name;
  const rb = $("#meRole"); rb.textContent = me.role; rb.className = "rolebadge r-" + me.role;
  const P = $("#heroPrimary"), S = $("#heroSecondary");
  if (me.role === "admin") {
    P.innerHTML = "&#9654; Allocate Supplies"; P.onclick = () => run(() => allocate(true), P);
    S.innerHTML = "&#9881; Admin Console"; S.onclick = () => showTab("admin");
  } else if (me.role === "volunteer") {
    P.innerHTML = "🤝 Share Resources"; P.onclick = () => { showTab("share"); setTimeout(() => $("#shQty").focus({ preventScroll: true }), 600); };
    S.innerHTML = "&#9432; Open Requests"; S.onclick = () => showTab("requests");
  } else {
    P.innerHTML = "🆘 Request Help"; P.onclick = () => { showTab("requests"); setTimeout(() => $("#rqQty").focus({ preventScroll: true }), 600); };
    S.innerHTML = "&#9432; View Alerts"; S.onclick = () => showTab("alerts");
    $('.tab[data-tab="requests"]').textContent = "Request Help";
    $("#rqTitle").textContent = "Ask for Help";
    $("#page-requests .row-title").firstChild.textContent = "Request Help ";
  }
}

(async function boot() {
  if (!getToken()) return leave();
  try { me = (await api("me")).user; }
  catch (e) {
    if (!getToken()) return;                      // 401 -> already redirected to login
    document.body.classList.remove("locked");
    document.body.innerHTML = `<div style="padding:60px 6%;font-family:sans-serif;color:#eee"><h2>Cannot reach the ReliefNet server</h2><p style="margin:12px 0 20px">Start the C++ program (it listens on port 8080) and try again.</p><a href="login.html" style="color:#e50914">Back to sign in</a></div>`;
    return;
  }
  applyRole();
  document.body.classList.remove("locked");
  const startTab = location.hash.replace("#", "");
  if (tabAllowed(startTab)) activate(startTab);
  await run(loadAll);
  if ($("#page-dashboard").classList.contains("active")) renderDashboard();
  if ($("#page-admin").classList.contains("active")) renderAdmin();
  addEventListener("hashchange", () => { const n = location.hash.replace("#", ""); if (tabAllowed(n)) showTab(n, false); });
  setInterval(() => loadAll().catch(() => {}), 15000);
})();
