/* ===================== ReliefNet login / register ===================== */
const BASE = location.port === "8080" || location.port === "8081" ? "" : "http://localhost:8080";
const $ = (s, r = document) => r.querySelector(s);
const $$ = (s, r = document) => [...r.querySelectorAll(s)];
const reduceMotion = matchMedia("(prefers-reduced-motion: reduce)").matches;
const store = (remember) => (remember ? localStorage : sessionStorage);

const COPY = {
  user:      { login: "Sign in as a User",      reg: "Create a User account",      sub: "Ask for help and track your requests." },
  volunteer: { login: "Sign in as a Volunteer", reg: "Create a Volunteer account", sub: "Share resources and support relief efforts." },
  admin:     { login: "Administrator sign in",  reg: "",                           sub: "Authorized staff only. Admin accounts cannot be self-registered." }
};
const DEMO = {
  user: ["user@reliefnet.com", "User@12345"],
  volunteer: ["volunteer@reliefnet.com", "Volunteer@123"],
  admin: ["admin@reliefnet.com", "Relief@Admin#2026"]
};
let role = "user", mode = "login";

async function api(path, method = "GET", body, token) {
  let res;
  try {
    res = await fetch(`${BASE}/api/${path}`, { method, headers: { "Content-Type": "application/json", ...(token ? { Authorization: "Bearer " + token } : {}) }, body: body ? JSON.stringify(body) : undefined });
  } catch (e) { throw new Error("Cannot reach the server. Is the C++ program running on port 8080?"); }
  const data = await res.json().catch(() => ({}));
  if (!res.ok) throw new Error(data.error || "Request failed");
  return data;
}

/* ---------- already signed in? go straight in ---------- */
(async () => {
  const t = localStorage.getItem("rn_token") || sessionStorage.getItem("rn_token");
  if (t) { try { await api("me", "GET", null, t); location.replace("index.html"); return; } catch (e) { localStorage.removeItem("rn_token"); sessionStorage.removeItem("rn_token"); } }
  const m = new URLSearchParams(location.search).get("msg");
  if (m) notice({ bye: "You have been signed out.", expired: "Your session has ended. Please sign in again." }[m]);
  const r = new URLSearchParams(location.search).get("role");
  if (COPY[r]) setRole(r);
})();

function notice(text) { const n = $("#authNotice"); if (!text) return; n.textContent = text; n.hidden = false; }
function showErr(msg) {
  const e = $("#authErr"); e.textContent = msg; e.hidden = !msg;
  if (msg) { const c = $(".auth-card"); c.classList.remove("shake"); void c.offsetWidth; c.classList.add("shake"); }
}

/* ---------- role tabs + login/register mode ---------- */
function render() {
  const reg = mode === "register";
  $$("#roleTabs button").forEach((b) => { const on = b.dataset.role === role; b.classList.toggle("on", on); b.setAttribute("aria-selected", on); });
  $("#roleTabs").dataset.pos = ["user", "volunteer", "admin"].indexOf(role);
  $("#authTitle").textContent = reg ? COPY[role].reg : COPY[role].login;
  $("#authSub").textContent = COPY[role].sub;
  $$(".reg-only").forEach((e) => (e.hidden = !reg));
  $$(".vol-only").forEach((e) => (e.hidden = !(reg && role === "volunteer")));
  $$(".login-only").forEach((e) => (e.hidden = reg));
  $("#phoneOpt").textContent = role === "volunteer" ? "(required)" : "(optional)";
  $("#authSubmit").textContent = reg ? "Create account" : "Sign in";
  $("#fPass").autocomplete = reg ? "new-password" : "current-password";
  $("#switchRow").hidden = role === "admin";
  $("#demoBox").hidden = role === "admin" || reg;
  $("#switchRow").innerHTML = reg ? `Already have an account? <a href="#" id="modeLink">Sign in</a>` : `New here? <a href="#" id="modeLink">Create an account</a>`;
  $("#modeLink").onclick = (e) => { e.preventDefault(); setMode(reg ? "login" : "register"); };
  showErr("");
}
function setRole(r) { role = r; if (role === "admin") mode = "login"; render(); }
function setMode(m) { mode = m; render(); $("#fEmail").focus(); }
$$("#roleTabs button").forEach((b) => b.addEventListener("click", () => setRole(b.dataset.role)));
$$("[data-demo]").forEach((b) => b.addEventListener("click", () => {
  setRole(b.dataset.demo); $("#fEmail").value = DEMO[b.dataset.demo][0]; $("#fPass").value = DEMO[b.dataset.demo][1]; $("#fPass").focus();
}));
$("#eye").addEventListener("click", () => { const p = $("#fPass"), show = p.type === "password"; p.type = show ? "text" : "password"; $("#eye").textContent = show ? "🙈" : "👁"; });

/* ---------- password strength ---------- */
$("#fPass").addEventListener("input", () => {
  const v = $("#fPass").value;
  const score = (v.length >= 8) + (/[a-z]/i.test(v) && /\d/.test(v)) + (v.length >= 12) + (/[^a-z0-9]/i.test(v));
  $("#strength").dataset.s = v ? score : 0;
});

/* ---------- volunteer sign-up: area list ---------- */
api("public/areas").then((list) => {
  $("#fArea").innerHTML = ["Any area", ...list].map((a) => `<option>${a.replace(/[&<>"']/g, (c) => "&#" + c.charCodeAt(0) + ";")}</option>`).join("");
}).catch(() => {});

/* ---------- submit ---------- */
$("#authForm").addEventListener("submit", async (e) => {
  e.preventDefault();
  const email = $("#fEmail").value.trim(), pw = $("#fPass").value, reg = mode === "register";
  if (!email || !pw) return showErr("Please enter your email and password");
  if (reg) {
    if (!$("#fName").value.trim()) return showErr("Please enter your name");
    if (pw !== $("#fPass2").value) return showErr("The two passwords do not match");
  }
  const btn = $("#authSubmit"); btn.classList.add("busy"); showErr("");
  try {
    const body = reg
      ? { name: $("#fName").value, email, password: pw, role, phone: $("#fPhone").value, skill: $("#fSkill").value, area: $("#fArea").value }
      : { email, password: pw, role };
    const r = await api(reg ? "register" : "login", "POST", body);
    localStorage.removeItem("rn_token"); sessionStorage.removeItem("rn_token");
    store(reg || $("#fRemember").checked).setItem("rn_token", r.token);
    btn.textContent = "Welcome, " + r.user.name.split(" ")[0] + "!";
    setTimeout(() => location.replace("index.html"), 350);
  } catch (err) { showErr(err.message); }
  finally { btn.classList.remove("busy"); }
});

/* ---------- background slideshow + particles ---------- */
const slides = $$(".auth-bg .slide"); let cur = 0;
setInterval(() => { slides[cur].classList.remove("active"); cur = (cur + 1) % slides.length; slides[cur].classList.add("active"); }, 7000);
(function particles() {
  const cv = $("#fx"); if (!cv || reduceMotion) return;
  const ctx = cv.getContext("2d"); let w, h, ps = [];
  const size = () => { w = cv.width = innerWidth; h = cv.height = innerHeight; ps = Array.from({ length: Math.min(60, Math.round(w / 24)) }, spawn); };
  function spawn() { return { x: Math.random() * w, y: Math.random() * h, r: Math.random() * 2 + .5, vy: -(Math.random() * .5 + .15), vx: Math.random() * .3 - .15, a: Math.random() * .5 + .15 }; }
  size(); addEventListener("resize", size);
  (function tick() {
    if (!document.hidden) {
      ctx.clearRect(0, 0, w, h);
      for (const p of ps) { p.x += p.vx; p.y += p.vy; if (p.y < -10) { p.y = h + 10; p.x = Math.random() * w; } ctx.beginPath(); ctx.arc(p.x, p.y, p.r, 0, 6.283); ctx.fillStyle = `rgba(255,${150 + p.r * 30 | 0},80,${p.a})`; ctx.fill(); }
    }
    requestAnimationFrame(tick);
  })();
})();
render();
