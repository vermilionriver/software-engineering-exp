"use strict";

const APP = document.getElementById("app");
const TOAST = document.getElementById("toast");
const DIALOG = document.getElementById("confirm-dialog");

const ROLE_CLASS = { owner: "role-owner", reviewer: "role-reviewer", member: "role-member" };
const ACTIONS = [
  "创建账本",
  "归档",
  "新增分类",
  "邀请",
  "接受邀请",
  "拒绝邀请",
  "角色变更",
  "移交拥有者",
  "移除",
  "退出",
  "新增记录",
  "更正",
  "修改",
  "撤回",
  "审核通过",
  "驳回",
  "作废",
  "重新提交",
  "设置预算",
  "结算",
];
const DEFAULT_CATEGORIES = new Set(["餐饮|expense", "交通|expense", "工资|income", "其他|income"]);

const state = {
  user: null,
  route: null,
  hall: null,
  hallMonth: null,
  meta: null,
  entries: null,
  filters: emptyFilters(),
  selectedEntryId: null,
  selectedEntry: null,
  entryForm: { mode: "add", entryId: null, draft: null },
  budget: emptyBudget(),
  selectedSettlementId: null,
  logFilters: { from: "", to: "", operator: "", action: "" },
  logs: [],
};

let routeToken = 0;
let toastTimer = null;

/* ---------- 基础工具 ---------- */

function esc(value) {
  return String(value ?? "").replace(/[&<>"']/g, (ch) => {
    switch (ch) {
      case "&":
        return "&amp;";
      case "<":
        return "&lt;";
      case ">":
        return "&gt;";
      case '"':
        return "&quot;";
      default:
        return "&#39;";
    }
  });
}

function firstChar(value) {
  const chars = Array.from(String(value || "账"));
  return chars[0] || "账";
}

function emptyFilters() {
  return { kind: "", category: "", member: "", status: "", from: "", to: "", min: "", max: "", page: 1 };
}

function emptyBudget() {
  return { month: currentMonth(), summary: null, report: null, stats: null, sheets: [], detail: null };
}

function currentMonth() {
  const now = new Date();
  return `${now.getFullYear()}-${String(now.getMonth() + 1).padStart(2, "0")}`;
}

function monthLabel(month) {
  const [year, mon] = String(month || currentMonth()).split("-");
  return `${year} 年 ${Number(mon)} 月`;
}

function monthShort(month) {
  const mon = String(month || currentMonth()).split("-")[1];
  return `${Number(mon)}月`;
}

function monthLastDay(month) {
  const [year, mon] = String(month).split("-").map(Number);
  const last = new Date(year, mon, 0).getDate();
  return `${month}-${String(last).padStart(2, "0")}`;
}

function monthRangeText(month = currentMonth()) {
  return `${month}-01 ~ ${monthLastDay(month)}`;
}

function daysLeft(text) {
  const expires = new Date(String(text).replace(" ", "T"));
  if (Number.isNaN(expires.getTime())) {
    return 0;
  }
  return Math.max(0, Math.ceil((expires.getTime() - Date.now()) / 86400000));
}

function requestId() {
  if (window.crypto && typeof window.crypto.randomUUID === "function") {
    return window.crypto.randomUUID();
  }
  return `req-${Date.now()}-${Math.random().toString(16).slice(2)}`;
}

function parseDateRange(value) {
  const parts = String(value || "")
    .split(/[~～至]/)
    .map((part) => part.trim())
    .filter(Boolean);
  return [parts[0] || "", parts[1] || parts[0] || ""];
}

function parseAmountRange(value) {
  const parts = String(value || "")
    .split(/[~～—–-]/)
    .map((part) => part.trim())
    .filter(Boolean);
  return [parts[0] || "", parts[1] || parts[0] || ""];
}

function joinRange(first, second) {
  if (!first && !second) {
    return "";
  }
  return `${first || "…"} ~ ${second || "…"}`;
}

function toast(message, kind = "info") {
  TOAST.textContent = message;
  TOAST.className = `toast show ${kind}`;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => {
    TOAST.className = "toast";
  }, 3200);
}

function showError(err) {
  if (err && err.status === 401) {
    state.user = null;
    state.hall = null;
    state.meta = null;
    if (location.hash !== "#/login") {
      location.hash = "#/login";
    } else {
      renderLogin();
    }
  }
  toast(err && err.message ? err.message : "操作失败", "error");
}

async function call(loader, successMessage) {
  try {
    const result = await loader();
    if (successMessage) {
      toast(typeof successMessage === "function" ? successMessage(result) : successMessage, "success");
    }
    return result;
  } catch (err) {
    showError(err);
    return null;
  }
}

async function api(path, options = {}) {
  const request = {
    method: options.method || "GET",
    credentials: "same-origin",
    headers: {},
  };
  if (options.body !== undefined && options.body !== null) {
    request.headers["Content-Type"] = "application/json";
    request.body = JSON.stringify(options.body);
  }
  const response = await fetch(path, request);
  const text = await response.text();
  let payload = null;
  if (text) {
    try {
      payload = JSON.parse(text);
    } catch (err) {
      payload = { error: text };
    }
  }
  if (!response.ok) {
    if (response.status === 401) {
      state.user = null;
    }
    const error = new Error(payload && payload.error ? payload.error : `请求失败（${response.status}）`);
    error.status = response.status;
    throw error;
  }
  return payload;
}

function confirmAction({ title, body, confirmText = "确认", danger = false }) {
  if (!DIALOG || typeof DIALOG.showModal !== "function") {
    return Promise.resolve(window.confirm(`${title}\n${body}`));
  }
  return new Promise((resolve) => {
    DIALOG.innerHTML = `
      <form method="dialog">
        <div class="modal-body">
          <h3>${esc(title)}</h3>
          <p>${esc(body)}</p>
        </div>
        <div class="modal-actions">
          <button class="btn btn-ghost" value="cancel">取消</button>
          <button class="btn ${danger ? "btn-danger" : "btn-primary"}" value="ok">${esc(confirmText)}</button>
        </div>
      </form>`;
    const finish = () => {
      DIALOG.removeEventListener("close", finish);
      resolve(DIALOG.returnValue === "ok");
    };
    DIALOG.addEventListener("close", finish);
    DIALOG.showModal();
  });
}

function askReason({ title, body, confirmText = "确认" }) {
  if (!DIALOG || typeof DIALOG.showModal !== "function") {
    return Promise.resolve(window.prompt(`${title}\n${body}`));
  }
  return new Promise((resolve) => {
    DIALOG.innerHTML = `
      <div class="modal-body">
        <h3>${esc(title)}</h3>
        <p>${esc(body)}</p>
        <textarea id="modal-reason" maxlength="200" placeholder="原因 10–200 字"></textarea>
      </div>
      <div class="modal-actions">
        <button type="button" class="btn btn-ghost" id="modal-cancel">取消</button>
        <button type="button" class="btn btn-danger" id="modal-ok">${esc(confirmText)}</button>
      </div>`;
    const finish = (value) => {
      DIALOG.oncancel = null;
      if (DIALOG.open) {
        DIALOG.close();
      }
      resolve(value);
    };
    DIALOG.querySelector("#modal-cancel").onclick = () => finish(null);
    DIALOG.querySelector("#modal-ok").onclick = () => {
      const value = DIALOG.querySelector("#modal-reason").value.trim();
      if (value.length < 10 || value.length > 200) {
        toast("原因需要 10–200 字", "error");
        return;
      }
      finish(value);
    };
    DIALOG.oncancel = (event) => {
      event.preventDefault();
      finish(null);
    };
    DIALOG.showModal();
    DIALOG.querySelector("#modal-reason").focus();
  });
}

/* ---------- 路由 ---------- */

function parseRoute() {
  const raw = location.hash.replace(/^#\/?/, "");
  const parts = raw.split("/").filter(Boolean);
  if (parts[0] === "ledger" && parts[1] && Number.isFinite(Number(parts[1]))) {
    const tab = ["entries", "budget", "members"].includes(parts[2]) ? parts[2] : "entries";
    return { name: "ledger", ledgerId: Number(parts[1]), tab };
  }
  if (parts[0] === "hall") {
    return { name: "hall" };
  }
  if (parts[0] === "register") {
    return { name: "register" };
  }
  if (parts[0] === "login") {
    return { name: "login" };
  }
  return { name: state.user ? "hall" : "login" };
}

function navigate(hash) {
  if (location.hash === hash) {
    loadRoute().catch(showError);
    return;
  }
  location.hash = hash;
}

async function boot() {
  try {
    const me = await api("/api/me");
    state.user = me.user;
  } catch (err) {
    state.user = null;
  }
  if (!state.user) {
    if (location.hash === "#/register") {
      state.route = { name: "register" };
      renderRegister();
      return;
    }
    if (location.hash !== "#/login") {
      history.replaceState(null, "", "#/login");
    }
    state.route = { name: "login" };
    renderLogin();
    return;
  }
  if (!location.hash || location.hash === "#" || location.hash === "#/" || location.hash === "#/login" || location.hash === "#/register") {
    history.replaceState(null, "", "#/hall");
  }
  await loadRoute();
}

async function loadRoute() {
  const ticket = ++routeToken;
  const route = parseRoute();
  state.route = route;
  if (!state.user) {
    if (route.name === "register") {
      if (location.hash !== "#/register") {
        history.replaceState(null, "", "#/register");
      }
      state.route = { name: "register" };
      renderRegister();
      return;
    }
    if (location.hash !== "#/login") {
      history.replaceState(null, "", "#/login");
    }
    state.route = { name: "login" };
    renderLogin();
    return;
  }
  if (route.name === "login" || route.name === "register") {
    history.replaceState(null, "", "#/hall");
    await loadRoute();
    return;
  }
  if (route.name === "hall") {
    await loadHall(ticket);
    return;
  }
  try {
    await loadLedger(route, ticket);
  } catch (err) {
    showError(err);
    if (err.status !== 401) {
      location.hash = "#/hall";
    }
  }
}

async function loadHall(ticket) {
  const month = state.hallMonth || currentMonth();
  const data = await api(`/api/ledgers?month=${encodeURIComponent(month)}`);
  if (ticket !== routeToken) {
    return;
  }
  state.hall = data;
  state.hallMonth = data.month;
  renderHall();
}

async function refreshHall() {
  const month = state.hallMonth || currentMonth();
  const data = await api(`/api/ledgers?month=${encodeURIComponent(month)}`);
  state.hall = data;
  state.hallMonth = data.month;
  renderHall();
}

function resetLedgerState() {
  state.entries = null;
  state.filters = emptyFilters();
  state.selectedEntryId = null;
  state.selectedEntry = null;
  state.entryForm = { mode: "add", entryId: null, draft: null };
  state.budget = emptyBudget();
  state.selectedSettlementId = null;
  state.logFilters = { from: "", to: "", operator: "", action: "" };
  state.logs = [];
}

async function loadLedger(route, ticket) {
  const meta = await api(`/api/ledgers/${route.ledgerId}`);
  if (ticket !== routeToken) {
    return;
  }
  if (!state.meta || state.meta.ledger.id !== route.ledgerId) {
    resetLedgerState();
  }
  state.meta = meta;
  if (route.tab === "entries") {
    await fetchEntries(route.ledgerId);
  } else if (route.tab === "budget") {
    await fetchBudget(route.ledgerId);
  } else {
    await fetchLogs(route.ledgerId);
  }
  if (ticket !== routeToken) {
    return;
  }
  renderWorkspace();
}

async function refreshWorkspace() {
  const route = state.route;
  if (!route || route.name !== "ledger") {
    return;
  }
  state.meta = await api(`/api/ledgers/${route.ledgerId}`);
  if (route.tab === "entries") {
    await fetchEntries(route.ledgerId);
  } else if (route.tab === "budget") {
    await fetchBudget(route.ledgerId);
  } else {
    await fetchLogs(route.ledgerId);
  }
  renderWorkspace();
}

async function fetchEntries(ledgerId) {
  const params = new URLSearchParams();
  const f = state.filters;
  if (f.kind) params.set("kind", f.kind);
  if (f.category) params.set("category", f.category);
  if (f.member) params.set("member", f.member);
  if (f.status) params.set("status", f.status);
  if (f.from) params.set("from", f.from);
  if (f.to) params.set("to", f.to);
  if (f.min) params.set("min", f.min);
  if (f.max) params.set("max", f.max);
  params.set("page", String(f.page || 1));
  const data = await api(`/api/ledgers/${ledgerId}/entries?${params.toString()}`);
  state.entries = data;
  if (state.selectedEntryId) {
    const found = (data.items || []).find((item) => item.id === state.selectedEntryId);
    if (found) {
      state.selectedEntry = found;
    } else {
      try {
        state.selectedEntry = await api(`/api/entries/${state.selectedEntryId}`);
      } catch (err) {
        state.selectedEntryId = null;
        state.selectedEntry = null;
      }
    }
  } else {
    state.selectedEntry = null;
  }
}

async function fetchBudget(ledgerId) {
  const month = state.budget.month || currentMonth();
  const start = `${month}-01`;
  const end = monthLastDay(month);
  const [summary, report, stats, sheets] = await Promise.all([
    api(`/api/ledgers/${ledgerId}/summary?month=${encodeURIComponent(month)}`),
    api(`/api/ledgers/${ledgerId}/budgets?month=${encodeURIComponent(month)}`),
    api(`/api/ledgers/${ledgerId}/stats?start=${start}&end=${end}`),
    api(`/api/ledgers/${ledgerId}/settlements`),
  ]);
  state.budget = { month, summary, report, stats, sheets: sheets.items || [], detail: null };
  let selected = state.selectedSettlementId;
  if (!selected || !state.budget.sheets.some((sheet) => sheet.id === selected)) {
    selected = state.budget.sheets.length ? state.budget.sheets[state.budget.sheets.length - 1].id : null;
  }
  state.selectedSettlementId = selected;
  if (selected) {
    state.budget.detail = await api(`/api/settlements/${selected}`);
  }
}

async function fetchLogs(ledgerId) {
  const params = new URLSearchParams();
  Object.entries(state.logFilters).forEach(([key, value]) => {
    if (value) {
      params.set(key === "operator" ? "operator" : key, value);
    }
  });
  const data = await api(`/api/ledgers/${ledgerId}/logs?${params.toString()}`);
  state.logs = data.items || [];
}

/* ---------- 权限 ---------- */

function viewerRole() {
  return state.meta && state.meta.viewer ? state.meta.viewer.role : "";
}

function viewerId() {
  return state.meta && state.meta.viewer ? state.meta.viewer.id : null;
}

function ledgerActive() {
  return !!state.meta && state.meta.ledger.status === "active";
}

function isOwner() {
  return viewerRole() === "owner";
}

function isReviewerRole() {
  return viewerRole() === "owner" || viewerRole() === "reviewer";
}

function canReviewEntry(entry) {
  if (!ledgerActive() || !isReviewerRole() || entry.status !== "pending") {
    return false;
  }
  if (entry.author_id !== viewerId()) {
    return true;
  }
  const others = (state.meta.reviewers || []).filter((id) => id !== entry.author_id);
  if (others.length) {
    return false;
  }
  return viewerRole() === "owner";
}

function canVoidEntry(entry) {
  return ledgerActive() && isReviewerRole() && entry.status === "approved";
}

function canCorrectEntry(entry) {
  return ledgerActive() && entry.status === "approved" && (entry.author_id === viewerId() || isOwner());
}

function canModifyEntry(entry) {
  if (!ledgerActive()) {
    return false;
  }
  if (entry.status === "pending") {
    return entry.author_id === viewerId() || isOwner();
  }
  if (entry.status === "rejected") {
    return entry.author_id === viewerId();
  }
  return false;
}

function canWithdrawEntry(entry) {
  return ledgerActive() && entry.status === "pending" && (entry.author_id === viewerId() || isOwner());
}

function canResubmitEntry(entry) {
  return ledgerActive() && entry.status === "rejected" && entry.author_id === viewerId();
}

/* ---------- 登录页 ---------- */

function renderLogin() {
  APP.innerHTML = `
    <div class="login-page">
      <div class="login-content">
        <h1>多人共享账本</h1>
        <h2>用户登录</h2>
        <form class="login-form" data-form="login">
          <div class="field">
            <label for="login-username">账户名</label>
            <input id="login-username" name="username" autocomplete="username" spellcheck="false"
              minlength="4" maxlength="32" required>
          </div>
          ${passwordField({
            id: "login-password",
            name: "password",
            label: "密码",
            autocomplete: "current-password",
          })}
          <div class="login-actions">
            <button class="login-primary" type="submit">确认</button>
          </div>
        </form>
        <p class="login-switch">没有账号？<a href="#/register">注册用户</a></p>
      </div>
    </div>`;
}

function renderRegister() {
  APP.innerHTML = `
    <div class="login-page is-register">
      <div class="login-content">
        <h1>多人共享账本</h1>
        <h2>注册用户</h2>
        <p class="register-lead">创建账号后会直接进入账本大厅。</p>
        <div class="auth-alert" hidden>
          <div class="auth-alert-card" role="alertdialog" aria-modal="true" aria-labelledby="auth-alert-text">
            <p id="auth-alert-text"></p>
            <button type="button" data-action="dismiss-auth-alert">知道了</button>
          </div>
        </div>
        <form class="login-form" data-form="register">
          <div class="field">
            <label for="register-username">账户名</label>
            <input id="register-username" name="username" autocomplete="username" spellcheck="false"
              minlength="4" maxlength="32" required>
          </div>
          <div class="field">
            <label for="register-display">显示名称</label>
            <input id="register-display" name="display_name" autocomplete="nickname" maxlength="30"
              placeholder="留空则与账户名相同">
          </div>
          ${passwordField({
            id: "register-password",
            name: "password",
            label: "密码",
            autocomplete: "new-password",
          })}
          ${passwordField({
            id: "register-password-confirm",
            name: "confirm_password",
            label: "确认密码",
            autocomplete: "new-password",
          })}
          <div class="login-actions">
            <button class="login-primary" type="submit">注册</button>
          </div>
        </form>
        <p class="login-switch">已有账号？<a href="#/login">返回登录</a></p>
      </div>
    </div>`;
}

function passwordField({ id, name, label, autocomplete }) {
  return `
    <div class="field">
      <label for="${id}">${label}</label>
      <div class="password-field">
        <input id="${id}" name="${name}" type="password" autocomplete="${autocomplete}"
          minlength="8" maxlength="64" required>
        <button class="password-toggle" type="button" data-action="toggle-password"
          aria-label="显示密码" aria-pressed="false">显示</button>
      </div>
    </div>`;
}

function togglePassword(button) {
  const input = button.closest(".password-field").querySelector("input");
  const visible = input.type === "password";
  input.type = visible ? "text" : "password";
  button.textContent = visible ? "隐藏" : "显示";
  button.setAttribute("aria-label", visible ? "隐藏密码" : "显示密码");
  button.setAttribute("aria-pressed", visible ? "true" : "false");
}

// 在屏幕正中显示注册失败，点「知道了」关闭。
function showRegisterError(message) {
  const alert = document.querySelector(".auth-alert");
  if (!alert) {
    toast(message, "error");
    return;
  }
  clearTimeout(toastTimer);
  TOAST.className = "toast";
  alert.querySelector("#auth-alert-text").textContent = message;
  alert.hidden = false;
}

function hideRegisterError() {
  const alert = document.querySelector(".auth-alert");
  if (alert) {
    alert.hidden = true;
  }
}

async function handleLogin(form) {
  const username = form.elements.username.value.trim();
  const password = form.elements.password.value;
  const buttons = Array.from(form.querySelectorAll("button"));
  buttons.forEach((button) => {
    button.disabled = true;
  });
  try {
    const logged = await api("/api/login", { method: "POST", body: { username, password } });
    state.user = logged.user;
    state.hall = null;
    state.hallMonth = null;
    toast("登录成功", "success");
    location.hash = "#/hall";
  } catch (err) {
    showError(err);
  } finally {
    buttons.forEach((button) => {
      button.disabled = false;
    });
  }
}

async function handleRegister(form) {
  const username = form.elements.username.value.trim();
  const password = form.elements.password.value;
  const confirmInput = form.elements.confirm_password;
  const displayName = form.elements.display_name.value.trim();
  // 两次密码不一致就不提交。
  if (password !== confirmInput.value) {
    showRegisterError("两次输入的密码不一致");
    return;
  }
  const buttons = Array.from(form.querySelectorAll("button"));
  buttons.forEach((button) => {
    button.disabled = true;
  });
  try {
    const body = { username, password };
    if (displayName) {
      body.display_name = displayName;
    }
    await api("/api/register", { method: "POST", body });
    const logged = await api("/api/login", { method: "POST", body: { username, password } });
    state.user = logged.user;
    state.hall = null;
    state.hallMonth = null;
    toast("账号已创建，已登录", "success");
    location.hash = "#/hall";
  } catch (err) {
    showRegisterError(err && err.message ? err.message : "注册失败");
  } finally {
    buttons.forEach((button) => {
      button.disabled = false;
    });
  }
}

/* ---------- 账本大厅 ---------- */

function userChip(roleLabel) {
  if (!state.user) {
    return "";
  }
  return `
    <div class="user-chip">
      <div class="user-avatar">${esc(firstChar(state.user.display_name))}</div>
      <div class="user-meta">
        <strong>${esc(state.user.display_name)}</strong>
        <span>${esc(state.user.username)}${roleLabel ? ` · ${esc(roleLabel)}` : ""}</span>
      </div>
    </div>`;
}

function topbar(title, roleLabel) {
  return `
    <header class="topbar">
      <h1>${esc(title)}</h1>
      ${userChip(roleLabel)}
    </header>`;
}

function hallSidebar(hall) {
  const pending = (hall.invitations || []).filter((item) => item.status === "pending");
  const latest = pending[0];
  return `
    <aside class="sidebar">
      <div class="side-view">
        <div class="side-label">当前视图</div>
        <div class="side-title">
          <span>账本大厅</span>
          <span class="count">${hall.items.length} 本账</span>
        </div>
      </div>
      ${latest ? inviteCard(latest) : ""}
      <div class="side-group">
        <div class="side-label">全局入口</div>
        <button class="side-nav active" type="button">
          <span>我的账本</span>
          ${pending.length ? `<span class="badge warn">${pending.length} 待处理</span>` : ""}
        </button>
      </div>
      <div class="sidebar-bottom">
        <button type="button" data-action="logout">退出登录</button>
      </div>
    </aside>`;
}

function inviteCard(invite) {
  const remaining = daysLeft(invite.expires_at);
  return `
    <div class="invite-card">
      <div class="side-label">待处理邀请</div>
      <p><strong>${esc(invite.inviter_display_name || invite.inviter_username || "一位成员")}</strong>${
        invite.inviter_display_name && invite.inviter_username
          ? `（${esc(invite.inviter_username)}）`
          : ""
      } 邀请你加入账本「${esc(invite.ledger_name)}」</p>
      <div class="invite-meta">${esc(invite.role_label)} · ${remaining > 0 ? `剩余 ${remaining} 天` : "今天到期"}</div>
      <div class="invite-meta">${esc(String(invite.created_at).slice(0, 16))}</div>
      <button class="btn btn-primary btn-sm" type="button" data-action="accept-invite" data-id="${invite.id}">
        接受并加入
      </button>
      <button class="btn btn-ghost btn-sm" type="button" data-action="decline-invite" data-id="${invite.id}">
        拒绝邀请
      </button>
    </div>`;
}

function ledgerCard(item) {
  const summary = item.summary || {};
  const archived = item.status === "archived";
  const metaParts = archived
    ? ["已归档 · 只读"]
    : [
        `${summary.member_count ?? 0} 名成员`,
        summary.pending_count ? `${summary.pending_count} 笔待审核` : "",
        summary.overspent && (summary.overspent_categories || []).length
          ? `${summary.overspent_categories.join("、")}本月已超支`
          : "",
      ].filter(Boolean);
  return `
    <article class="ledger-card ${archived ? "is-archived" : ""}" data-action="open-ledger" data-id="${item.id}">
      <div class="ledger-card-top">
        <span class="chip ${archived ? "" : "green"}">${esc(item.status_label)}</span>
        <span class="chip ${ROLE_CLASS[item.role] || ""}">${esc(item.role_label)}</span>
      </div>
      <h3>${esc(item.name)}</h3>
      <p class="ledger-meta">${esc(metaParts.join(" · "))}</p>
      <div class="ledger-stats">
        <div>
          <span class="stat-label">${esc(monthLabel(summary.month || state.hallMonth))}已通过支出</span>
          <strong>¥ ${esc(summary.expense ?? "0.00")}</strong>
        </div>
        <button class="btn ${archived ? "btn-ghost" : "btn-primary"} btn-sm" type="button"
          data-action="open-ledger" data-id="${item.id}">${archived ? "只读查阅" : "进入账本"}</button>
      </div>
    </article>`;
}

function createLedgerCard() {
  const defaults = [
    ["expense", "餐饮"],
    ["expense", "交通"],
    ["income", "工资"],
    ["income", "其他"],
  ];
  return `
    <section class="card create-card">
      <h2>创建新账本</h2>
      <form class="create-form" data-form="create-ledger">
        <label class="field">
          <span>账本名称</span>
          <input name="name" maxlength="30" required placeholder="例如：三号寝室">
        </label>
        <div class="default-categories">
          <span class="form-label">默认分类</span>
          ${defaults
            .map(
              ([kind, name]) =>
                `<span class="default-chip ${kind}">${kind === "expense" ? "支出" : "收入"} ${esc(name)}</span>`
            )
            .join("")}
        </div>
        <button class="btn btn-primary" type="submit">创建账本</button>
      </form>
    </section>`;
}

function renderHall() {
  const hall = state.hall;
  if (!hall) {
    APP.innerHTML = `<div class="boot-screen">正在打开账本…</div>`;
    return;
  }
  const cards = hall.items.length
    ? hall.items.map(ledgerCard).join("")
    : `<div class="empty-state">还没有账本，先在下方创建一个。</div>`;
  APP.innerHTML = `
    <div class="app-shell">
      ${hallSidebar(hall)}
      <main class="main">
        ${topbar("我的账本")}
        <div class="page hall-page">
          <section class="ledger-grid">${cards}</section>
          ${createLedgerCard()}
        </div>
      </main>
    </div>`;
}

/* ---------- 工作台骨架 ---------- */

function workspaceSidebar(meta, tab) {
  const ledger = meta.ledger;
  return `
    <aside class="sidebar">
      <div class="side-ledger">
        <div class="side-label">当前账本</div>
        <div class="side-ledger-name">
          <span>${esc(ledger.name)}</span>
          <span class="chip ${ledger.status === "active" ? "green" : "st-withdrawn"}">${esc(ledger.status_label)}</span>
        </div>
      </div>
      <div class="side-group">
        <div class="side-label">账本功能</div>
        <button class="side-nav ${tab === "entries" ? "active" : ""}" type="button"
          data-action="tab" data-tab="entries">
          <span>收支与审核</span>
          ${meta.pending_count ? `<span class="badge warn">${meta.pending_count} 待审</span>` : ""}
        </button>
        <button class="side-nav ${tab === "budget" ? "active" : ""}" type="button"
          data-action="tab" data-tab="budget">
          <span>预算、统计与结算</span>
        </button>
        <button class="side-nav ${tab === "members" ? "active" : ""}" type="button"
          data-action="tab" data-tab="members">
          <span>成员、设置与日志</span>
        </button>
      </div>
      <div class="sidebar-bottom">
        <button type="button" data-action="hall">← 返回全部账本</button>
        <button type="button" data-action="logout">退出登录</button>
      </div>
    </aside>`;
}

function renderWorkspace() {
  const meta = state.meta;
  if (!meta) {
    APP.innerHTML = `<div class="boot-screen">正在打开账本…</div>`;
    return;
  }
  const tab = state.route.tab;
  const titles = {
    entries: "收支与审核",
    budget: "预算、统计与结算",
    members: "成员、设置与日志",
  };
  let content = "";
  if (tab === "entries") {
    content = renderEntriesTab(meta);
  } else if (tab === "budget") {
    content = renderBudgetTab(meta);
  } else {
    content = renderMembersTab(meta);
  }
  APP.innerHTML = `
    <div class="app-shell">
      ${workspaceSidebar(meta, tab)}
      <main class="main">
        ${topbar(titles[tab], meta.viewer.role_label)}
        <div class="page">
          ${
            meta.ledger.status === "archived"
              ? `<div class="archived-banner">账本已归档，只能查阅收支、统计、结算单和日志，不能再写入。</div>`
              : ""
          }
          ${content}
        </div>
      </main>
    </div>`;
}

/* ---------- 收支与审核 ---------- */

function optionList(items, current, labelFn, emptyLabel) {
  const head = emptyLabel ? `<option value="">${esc(emptyLabel)}</option>` : "";
  return (
    head +
    items
      .map((item) => {
        const value = String(item.value);
        const selected = String(current ?? "") === value ? " selected" : "";
        return `<option value="${value}"${selected}>${esc(labelFn(item))}</option>`;
      })
      .join("")
  );
}

function categoryOptions(meta, kind) {
  return meta.categories
    .filter((category) => !kind || category.kind === kind)
    .map((category) => ({ value: category.id, label: category.name }));
}

function memberOptions(meta, activeOnly) {
  return meta.members
    .filter((member) => !activeOnly || member.active)
    .map((member) => ({
      value: member.user_id,
      label: member.active ? member.display_name : `${member.display_name}（已离开）`,
    }));
}

function renderFilterCard(meta) {
  const f = state.filters;
  return `
    <section class="card filter-card">
      <form class="filter-grid" data-form="entry-filter">
        <label class="field">
          <span>收支类型</span>
          <select name="kind">
            ${optionList(
              [
                { value: "expense", label: "支出" },
                { value: "income", label: "收入" },
              ],
              f.kind,
              (item) => item.label,
              "全部类型"
            )}
          </select>
        </label>
        <label class="field">
          <span>所属分类</span>
          <select name="category">
            ${optionList(categoryOptions(meta), f.category, (item) => item.label, "全部分类")}
          </select>
        </label>
        <label class="field">
          <span>归属成员</span>
          <select name="member">
            ${optionList(memberOptions(meta), f.member, (item) => item.label, "全部成员")}
          </select>
        </label>
        <label class="field">
          <span>记录状态</span>
          <select name="status">
            ${optionList(
              [
                { value: "pending", label: "待审核" },
                { value: "approved", label: "已通过" },
                { value: "rejected", label: "已驳回" },
                { value: "withdrawn", label: "已撤回" },
                { value: "voided", label: "已作废" },
              ],
              f.status,
              (item) => item.label,
              "全部状态"
            )}
          </select>
        </label>
        <label class="field range-field">
          <span>时间范围</span>
          <input type="text" name="date_range" autocomplete="off"
            placeholder="${monthRangeText()}" value="${esc(joinRange(f.from, f.to))}">
        </label>
        <label class="field range-field">
          <span>金额范围（元）</span>
          <input type="text" name="amount_range" inputmode="decimal" autocomplete="off"
            placeholder="下限 — 上限" value="${esc(joinRange(f.min, f.max).replace(" ~ ", " — "))}">
        </label>
        <div class="filter-actions">
          <button class="btn btn-primary" type="submit">查询</button>
          <button class="btn btn-ghost" type="button" data-action="reset-filters">重置</button>
        </div>
      </form>
    </section>`;
}

function entryRowActions(entry) {
  const buttons = [];
  if (entry.status === "approved") {
    if (canCorrectEntry(entry)) {
      buttons.push(`<button class="mini" type="button" data-action="correct-entry" data-id="${entry.id}">更正</button>`);
    }
    if (canVoidEntry(entry)) {
      buttons.push(`<button class="mini danger" type="button" data-action="void-entry" data-id="${entry.id}">作废</button>`);
    }
  } else if (entry.status === "pending") {
    buttons.push(
      canReviewEntry(entry)
        ? `<button class="mini" type="button" data-action="select-entry" data-id="${entry.id}">审核</button>`
        : `<span class="muted">审核中</span>`
    );
  } else if (entry.status === "rejected" && entry.author_id === viewerId()) {
    buttons.push(`<button class="mini" type="button" data-action="modify-entry" data-id="${entry.id}">修改</button>`);
    buttons.push(`<button class="mini" type="button" data-action="select-entry" data-id="${entry.id}">重提</button>`);
  }
  return buttons.join("") || "—";
}

function renderEntryRow(entry) {
  const day = String(entry.occurred_at || "").slice(5, 10);
  const time = String(entry.occurred_at || "").slice(11, 16);
  const selected = state.selectedEntryId === entry.id ? " selected" : "";
  const note = entry.note || "—";
  return `
    <tr class="${selected.trim()}" data-entry-id="${entry.id}">
      <td class="mono">#${entry.id}</td>
      <td class="time-cell">${esc(day)}<span>${esc(time)}</span></td>
      <td><span class="kind-${entry.kind}">${esc(entry.kind_label)}</span></td>
      <td>${esc(entry.category_name)}</td>
      <td class="note-cell" title="${esc(entry.note || "")}">${esc(note)}</td>
      <td>${esc(entry.member_name)}</td>
      <td class="amount-cell">${esc(entry.amount)}</td>
      <td>${entry.kind === "income" ? "—" : entry.shared ? "是" : "否"}</td>
      <td><span class="chip st-${entry.status}">${esc(entry.status_label)}</span></td>
      <td class="actions-cell">${entryRowActions(entry)}</td>
    </tr>`;
}

function renderEntriesCard(meta) {
  const data = state.entries;
  if (!data) {
    return `<section class="card table-card"><div class="empty-state">正在读取收支记录…</div></section>`;
  }
  const items = data.items || [];
  const rows = items.length
    ? items.map(renderEntryRow).join("")
    : `<tr><td colspan="10" class="empty-cell">没有符合条件的记录</td></tr>`;
  const totalPages = Math.max(1, Math.ceil(data.total / data.page_size));
  return `
    <section class="card table-card">
      <div class="card-head">
        <h2>收支记录列表</h2>
        <span class="head-note">第 ${data.page} 页 · 共 ${data.total} 条</span>
      </div>
      <div class="table-wrap">
        <table class="entries-table">
          <thead>
            <tr>
              <th>编号</th><th>发生时间</th><th>类型</th><th>分类</th><th>备注</th>
              <th>归属</th><th>金额</th><th>分摊</th><th>状态</th><th>操作</th>
            </tr>
          </thead>
          <tbody>${rows}</tbody>
        </table>
      </div>
      ${
        totalPages > 1
          ? `<div class="pager">
              <span class="page-info">第 ${data.page} / ${totalPages} 页</span>
              <button class="btn btn-ghost btn-sm" type="button" data-action="entry-page"
                data-page="${Math.max(1, data.page - 1)}" ${data.page <= 1 ? "disabled" : ""}>上一页</button>
              <button class="btn btn-ghost btn-sm" type="button" data-action="entry-page"
                data-page="${Math.min(totalPages, data.page + 1)}" ${data.page >= totalPages ? "disabled" : ""}>下一页</button>
            </div>`
          : ""
      }
    </section>`;
}

function defaultEntryDraft(meta) {
  const active = meta.members.filter((member) => member.active);
  const self = active.find((member) => member.user_id === meta.viewer.id);
  const expense = meta.categories.find((category) => category.kind === "expense");
  const now = meta.now ? String(meta.now).slice(0, 16).replace(" ", "T") : "";
  return {
    kind: "expense",
    category_id: expense ? expense.id : meta.categories[0] ? meta.categories[0].id : "",
    amount: "",
    occurred_at: now,
    member_user_id: self ? self.user_id : active[0] ? active[0].user_id : "",
    note: "",
    shared: true,
  };
}

function renderEntryForm(meta) {
  const editing = state.entryForm.mode !== "add";
  const draft = state.entryForm.draft || defaultEntryDraft(meta);
  const kind = draft.kind || "expense";
  const categories = categoryOptions(meta, kind);
  const members = memberOptions(meta, true);
  const title =
    state.entryForm.mode === "modify"
      ? `修改记录 · #${state.entryForm.entryId}`
      : state.entryForm.mode === "correct"
        ? `更正记录 · #${state.entryForm.entryId}`
        : "记一笔";
  const submitLabel =
    state.entryForm.mode === "modify" ? "保存修改" : state.entryForm.mode === "correct" ? "提交更正" : "提交记录";
  const disabled = ledgerActive() ? "" : " disabled";
  return `
    <section class="card form-card entry-form-card">
      <div class="card-head">
        <h2>${esc(title)}</h2>
        ${
          editing
            ? `<button class="mini" type="button" data-action="cancel-form">取消</button>`
            : `<span class="head-note">${state.entryForm.mode === "correct" ? "更正会新建待审核记录" : ""}</span>`
        }
      </div>
      <form class="form-grid" data-form="entry-form" data-kind="${esc(kind)}">
        <input type="hidden" name="kind" value="${esc(kind)}">
        <div class="two-col">
          <div class="field">
            <span>收支类型</span>
            <div class="segmented">
              <button type="button" class="${kind === "expense" ? "active" : ""}"
                data-action="form-kind" data-kind="expense"${disabled}>支出</button>
              <button type="button" class="${kind === "income" ? "active" : ""}"
                data-action="form-kind" data-kind="income"${disabled}>收入</button>
            </div>
          </div>
          <label class="field">
            <span>分类</span>
            <select name="category_id"${disabled}>
              ${categories
                .map(
                  (item) =>
                    `<option value="${item.value}"${
                      String(item.value) === String(draft.category_id) ? " selected" : ""
                    }>${esc(item.label)}</option>`
                )
                .join("")}
            </select>
          </label>
        </div>
        <div class="two-col">
          <label class="field">
            <span>金额（元）</span>
            <input name="amount" inputmode="decimal" placeholder="0.00" value="${esc(draft.amount)}"${disabled}>
          </label>
          <label class="field">
            <span>发生时间</span>
            <input name="occurred_at" autocomplete="off" placeholder="2026-10-28 20:15"
              value="${esc(String(draft.occurred_at || "").replace("T", " "))}"${disabled}>
          </label>
        </div>
        <div class="two-col">
          <label class="field">
            <span>归属成员</span>
            <select name="member_user_id"${disabled}>
              ${members
                .map(
                  (item) =>
                    `<option value="${item.value}"${
                      String(item.value) === String(draft.member_user_id) ? " selected" : ""
                    }>${esc(item.label)}</option>`
                )
                .join("")}
            </select>
          </label>
          <label class="field">
            <span>备注</span>
            <input name="note" maxlength="200" value="${esc(draft.note)}" placeholder="可以不填"${disabled}>
          </label>
        </div>
        <div class="form-footer">
          <label class="checkbox">
            <input type="checkbox" name="shared" ${draft.shared ? "checked" : ""}
              ${kind === "income" ? "disabled" : ""}${disabled}> 参与分摊
          </label>
          <button class="btn btn-primary" type="submit"${disabled}>${submitLabel}</button>
        </div>
      </form>
    </section>`;
}

function reviewValue(entry, key) {
  const value = entry[key];
  return value ? esc(value) : "—";
}

function renderReviewPanel(meta) {
  const entry = state.selectedEntry;
  if (!entry) {
    return `
      <section class="card review-card">
        <div class="card-head"><h2>记录审核</h2></div>
        <div class="review-empty">在左侧列表选择一条记录<br>这里会显示详情和可执行的操作。</div>
      </section>`;
  }
  const active = ledgerActive();
  const showReason =
    active && ((entry.status === "pending" && canReviewEntry(entry)) || (entry.status === "approved" && canVoidEntry(entry)));
  const left = [];
  const right = [];
  if (entry.status === "pending") {
    if (canModifyEntry(entry)) {
      left.push(`<button class="btn btn-ghost btn-sm" type="button" data-action="review-modify">修改</button>`);
    }
    if (canWithdrawEntry(entry)) {
      left.push(`<button class="btn btn-ghost btn-sm" type="button" data-action="review-withdraw">撤回</button>`);
    }
    if (canReviewEntry(entry)) {
      right.push(`<button class="btn btn-success btn-sm" type="button" data-action="review-approve">审核通过</button>`);
      right.push(`<button class="btn btn-danger btn-sm" type="button" data-action="review-reject">驳回</button>`);
    }
  } else if (entry.status === "approved") {
    if (canCorrectEntry(entry)) {
      left.push(`<button class="btn btn-ghost btn-sm" type="button" data-action="review-correct">更正</button>`);
    }
    if (canVoidEntry(entry)) {
      right.push(`<button class="btn btn-danger btn-sm" type="button" data-action="review-void">作废</button>`);
    }
  } else if (entry.status === "rejected") {
    if (canModifyEntry(entry)) {
      left.push(`<button class="btn btn-ghost btn-sm" type="button" data-action="review-modify">修改</button>`);
    }
    if (canResubmitEntry(entry)) {
      right.push(`<button class="btn btn-primary btn-sm" type="button" data-action="review-resubmit">重新提交</button>`);
    }
  }
  const ownPendingNote =
    entry.status === "pending" && entry.author_id === viewerId() && !canReviewEntry(entry) && active
      ? `<div class="review-row"><span class="review-label">提示</span><span class="review-value">有其他审核成员时，不能审核自己的记录。</span></div>`
      : "";
  const author = meta.members.find((member) => member.user_id === entry.author_id);
  const authorName = author ? author.display_name : entry.author_username;
  return `
    <section class="card review-card">
      <div class="card-head">
        <h2>记录审核 · #${entry.id}</h2>
        <span class="chip st-${entry.status}">${esc(entry.status_label)} · ${esc(authorName)}</span>
      </div>
      <div class="review-details">
        <div class="review-row"><span class="review-label">分类 / 金额</span>
          <span class="review-value">${esc(entry.category_name)} / ${esc(entry.amount)} 元 · ${
            entry.kind === "income" ? "不分摊" : entry.shared ? "参与分摊" : "不分摊"
          }</span></div>
        <div class="review-row"><span class="review-label">归属 / 时间</span>
          <span class="review-value">${esc(entry.member_name)} · ${esc(String(entry.occurred_at).slice(0, 16))}</span></div>
        <div class="review-row"><span class="review-label">备注</span>
          <span class="review-value">${entry.note ? esc(entry.note) : "—"}</span></div>
        ${
          entry.corrects_id
            ? `<div class="review-row"><span class="review-label">更正来源</span><span class="review-value">#${entry.corrects_id}</span></div>`
            : ""
        }
        ${
          entry.rejection_reason
            ? `<div class="review-row"><span class="review-label">驳回原因</span><span class="review-value">${esc(
                entry.rejection_reason
              )}</span></div>`
            : ""
        }
        ${
          entry.void_reason
            ? `<div class="review-row"><span class="review-label">作废原因</span><span class="review-value">${esc(
                entry.void_reason
              )}</span></div>`
            : ""
        }
        ${ownPendingNote}
      </div>
      ${
        showReason
          ? `<div class="review-reason-box field">
              <span>${
                entry.status === "approved" ? "作废原因" : "驳回原因"
              }（10–200 字）</span>
              <textarea id="review-reason" maxlength="200" placeholder="在这里填写原因"></textarea>
            </div>`
          : ""
      }
      ${
        left.length || right.length
          ? `<div class="review-actions">
              <div class="group">${left.join("")}</div>
              <div class="group">${right.join("")}</div>
            </div>`
          : active
            ? ""
            : `<div class="readonly-note">账本已归档，不能修改或审核记录。</div>`
      }
    </section>`;
}

function renderEntriesTab(meta) {
  return `
    ${renderFilterCard(meta)}
    <div class="entries-layout">
      <div class="entries-main">
        ${renderEntriesCard(meta)}
      </div>
      <div class="rail">
        ${renderEntryForm(meta)}
        ${renderReviewPanel(meta)}
      </div>
    </div>`;
}

/* ---------- 预算、统计与结算 ---------- */

function progressRow(label, used, budget, overspent) {
  const hasBudget = budget !== null && budget !== undefined && Number(budget) > 0;
  const percent = hasBudget ? Math.min(100, (Number(used) / Number(budget)) * 100) : 0;
  const percentText = hasBudget ? `${((Number(used) / Number(budget)) * 100).toFixed(1)}%` : "未设置";
  return `
    <div class="progress-row">
      <div class="progress-label">
        <span>${esc(label)}（${hasBudget ? esc(budget) : "未设置"}）</span>
        <span class="progress-value">已用 ${esc(used)}${hasBudget ? ` · ${percentText}` : ""}</span>
      </div>
      <div class="progress ${overspent && hasBudget ? "over" : hasBudget ? "" : "idle"}">
        <i style="width:${percent}%"></i>
      </div>
    </div>`;
}

function kpi(label, value, extra, chipText, chipClass, valueClass = "") {
  return `
    <div class="kpi">
      <div class="kpi-label"><span>${esc(label)}</span>${
        chipText ? `<span class="chip ${chipClass || ""}">${esc(chipText)}</span>` : ""
      }</div>
      <div class="kpi-value ${valueClass}">${value}${extra ? `<small>${extra}</small>` : ""}</div>
    </div>`;
}

function renderBudgetKpis(meta) {
  const budget = state.budget;
  const summary = budget.summary;
  const report = budget.report;
  const month = budget.month;
  if (!summary || !report) {
    return "";
  }
  const total = report.total;
  const featured =
    report.categories.find((item) => item.budget_cents !== null && item.name === "餐饮") ||
    report.categories.find((item) => item.budget_cents !== null) ||
    report.categories[0];
  const totalChip =
    total.budget_cents === null
      ? summary.overspent
        ? ["分类超支", "red"]
        : ["未设预算", ""]
      : total.overspent
        ? ["已超支", "red"]
        : ["预算内", "green"];
  const featuredChip = !featured
    ? ["未设预算", ""]
    : featured.budget_cents === null
      ? ["未设预算", ""]
      : featured.overspent
        ? ["已超支", "red"]
        : ["预算内", "green"];
  const last = summary.last_settlement;
  return `
    <div class="kpi-grid">
      ${kpi(
        `${monthShort(month)}总支出`,
        `¥ ${esc(total.used)}`,
        `/ ${total.budget ? esc(total.budget) : "未设置"}`,
        totalChip[0],
        totalChip[1],
        "expense"
      )}
      ${kpi(
        featured ? `${featured.name}月预算` : "分类预算",
        featured ? `¥ ${esc(featured.used)}` : "—",
        featured && featured.budget ? `/ ${esc(featured.budget)}` : "/ 未设置",
        featuredChip[0],
        featuredChip[1],
        "expense"
      )}
      ${kpi(`${monthShort(month)}总收入`, `¥ ${esc(summary.income)}`, "", "", "", "income")}
      ${kpi(
        "上期结算",
        last ? `¥ ${esc(last.total)}` : "暂无",
        "",
        last ? last.code : "",
        last ? "gold" : "",
        "neutral"
      )}
    </div>`;
}

function renderBudgetCard(meta) {
  const budget = state.budget;
  const report = budget.report;
  if (!report) {
    return `<section class="card"><div class="empty-state">正在读取预算…</div></section>`;
  }
  const total = report.total;
  const budgeted = report.categories.filter((item) => item.budget_cents !== null);
  const rows = [
    progressRow("月度总预算", total.used, total.budget, total.overspent),
    ...budgeted.map((item) => progressRow(`${item.name}预算`, item.used, item.budget, item.overspent)),
  ].join("");
  const month = budget.month;
  const canEdit = isOwner() && ledgerActive();
  return `
    <section class="card">
      <div class="card-head">
        <h2>${esc(monthLabel(month))}预算</h2>
        <span class="head-note">超支只做提醒，不影响继续记账</span>
      </div>
      ${rows}
      ${budgeted.length ? "" : `<div class="budget-hint">还没有分类预算，可以在下方设置。</div>`}
      ${
        canEdit
          ? `<form class="budget-form" data-form="budget">
              <label class="field"><span>月份</span>
                <input type="text" name="month" value="${esc(month)}" autocomplete="off"
                  placeholder="${currentMonth()}" data-change="budget-month">
              </label>
              <label class="field"><span>预算项</span>
                <select name="category_id">
                  <option value="">总预算</option>
                  ${report.categories
                    .map(
                      (item) =>
                        `<option value="${item.category_id}">${esc(item.name)}</option>`
                    )
                    .join("")}
                </select>
              </label>
              <label class="field"><span>额度（元）</span>
                <input name="amount" inputmode="decimal" placeholder="0.00">
              </label>
              <button class="btn btn-primary" type="submit">保存</button>
            </form>`
          : `<div class="readonly-note">只有拥有者可以设置预算。</div>`
      }
    </section>`;
}

function groupStats(stats) {
  const categoryMap = new Map();
  (stats.by_category || []).forEach((item) => {
    categoryMap.set(item.category_id, item);
  });
  const memberMap = new Map();
  (stats.by_member || []).forEach((item) => {
    const row = memberMap.get(item.membership_id) || {
      membership_id: item.membership_id,
      display_name: item.display_name,
      income_cents: 0,
      expense_cents: 0,
    };
    if (item.kind === "income") {
      row.income_cents += item.total_cents;
    } else {
      row.expense_cents += item.total_cents;
    }
    memberMap.set(item.membership_id, row);
  });
  return { categoryMap, members: Array.from(memberMap.values()) };
}

function centsToYuan(cents) {
  const value = Number(cents || 0);
  return `${Math.floor(Math.abs(value) / 100)}.${String(Math.abs(value) % 100).padStart(2, "0")}`;
}

function renderStatsCard() {
  const stats = state.budget.stats;
  if (!stats) {
    return `<section class="card"><div class="empty-state">正在读取统计…</div></section>`;
  }
  const grouped = groupStats(stats);
  let categoryIncome = 0;
  let categoryExpense = 0;
  let memberIncome = 0;
  let memberExpense = 0;
  const categoryRows = (stats.by_category || [])
    .map((item) => {
      const income = item.kind === "income" ? item.total_cents : 0;
      const expense = item.kind === "expense" ? item.total_cents : 0;
      categoryIncome += income;
      categoryExpense += expense;
      return `<tr>
        <td>${esc(item.name)}</td>
        <td class="stat-income">${income ? centsToYuan(income) : "0.00"}</td>
        <td class="stat-expense">${expense ? centsToYuan(expense) : "0.00"}</td>
      </tr>`;
    })
    .join("");
  const memberRowsData = grouped.members.slice();
  const seenMembers = new Set(memberRowsData.map((item) => item.membership_id));
  state.meta.members.forEach((member) => {
    if (member.active && !seenMembers.has(member.id)) {
      memberRowsData.push({ display_name: member.display_name, income_cents: 0, expense_cents: 0 });
    }
  });
  const memberRows = memberRowsData
    .map((item) => {
      memberIncome += item.income_cents;
      memberExpense += item.expense_cents;
      return `<tr>
        <td>${esc(item.display_name)}</td>
        <td class="stat-income">${item.income_cents ? centsToYuan(item.income_cents) : "0.00"}</td>
        <td class="stat-expense">${item.expense_cents ? centsToYuan(item.expense_cents) : "0.00"}</td>
      </tr>`;
    })
    .join("");
  return `
    <section class="card">
      <div class="card-head">
        <h2>收支汇总（${esc(stats.start_date)} ~ ${esc(stats.end_date)}）</h2>
        <span class="head-note">只统计已通过记录</span>
      </div>
      <div class="split-tables">
        <div>
          <h3>按分类</h3>
          <table>
            <thead><tr><th>分类</th><th>收入</th><th>支出</th></tr></thead>
            <tbody>
              ${categoryRows || `<tr><td colspan="3" class="empty-cell">暂无数据</td></tr>`}
              <tr class="total-row"><td>合计</td>
                <td class="stat-income">${centsToYuan(categoryIncome)}</td>
                <td class="stat-expense">${centsToYuan(categoryExpense)}</td></tr>
            </tbody>
          </table>
        </div>
        <div>
          <h3>按成员</h3>
          <table>
            <thead><tr><th>成员</th><th>收入</th><th>支出</th></tr></thead>
            <tbody>
              ${memberRows || `<tr><td colspan="3" class="empty-cell">暂无数据</td></tr>`}
              <tr class="total-row"><td>合计</td>
                <td class="stat-income">${centsToYuan(memberIncome)}</td>
                <td class="stat-expense">${centsToYuan(memberExpense)}</td></tr>
            </tbody>
          </table>
        </div>
      </div>
    </section>`;
}

function renderSettlementForm(meta) {
  const month = state.budget.month;
  const canSettle = isOwner() && ledgerActive();
  return `
    <section class="card">
      <div class="card-head"><h2>发起区间结算</h2></div>
      ${
        canSettle
          ? `<form class="settlement-form" data-form="settlement">
              <label class="field"><span>起始日期</span>
                <input type="text" name="start" value="${month}-01" autocomplete="off"
                  placeholder="${month}-01" required>
              </label>
              <label class="field"><span>结束日期</span>
                <input type="text" name="end" value="${monthLastDay(month)}" autocomplete="off"
                  placeholder="${monthLastDay(month)}" required>
              </label>
              <button class="btn btn-primary" type="submit">发起结算</button>
            </form>`
          : `<div class="readonly-note">${
              ledgerActive() ? "只有拥有者可以发起结算。" : "账本已归档，不能发起结算。"
            }</div>`
      }
    </section>`;
}

function renderSettlementDetail() {
  const sheets = state.budget.sheets || [];
  const detail = state.budget.detail;
  if (!sheets.length) {
    return `<section class="card"><div class="card-head"><h2>结算单</h2></div>
      <div class="settlement-empty">还没有结算单。选定区间发起结算后，这里会显示各成员净额。</div></section>`;
  }
  if (!detail) {
    return `<section class="card"><div class="empty-state">正在读取结算单…</div></section>`;
  }
  let paid = 0;
  let owed = 0;
  let net = 0;
  const rows = detail.nets
    .map((item) => {
      paid += item.paid_cents;
      owed += item.owed_cents;
      net += item.net_cents;
      const chip =
        item.net_cents > 0
          ? `<span class="chip green">应收 ${esc(item.net)}</span>`
          : item.net_cents < 0
            ? `<span class="chip red">应付 ${esc(item.net.replace("-", ""))}</span>`
            : `<span class="muted">—</span>`;
      const netClass = item.net_cents > 0 ? "net-positive" : item.net_cents < 0 ? "net-negative" : "";
      return `<tr>
        <td>${esc(item.display_name)}</td>
        <td>${esc(item.paid)}</td>
        <td>${esc(item.owed)}</td>
        <td class="${netClass}">${item.net_cents > 0 ? "+" : ""}${esc(item.net)}</td>
        <td>${chip}</td>
      </tr>`;
    })
    .join("");
  return `
    <section class="card">
      <div class="settlement-detail-head">
        <div class="settlement-title">
          <h2>结算单 · ${esc(detail.code)}（${esc(detail.start_date)} ~ ${esc(detail.end_date)}）</h2>
          <div class="settlement-meta">共 ${detail.snapshot_count} 笔分摊支出 · ${detail.nets.length} 名成员</div>
        </div>
        <div class="settlement-tools">
          <span class="chip green">已完成</span>
          ${
            sheets.length > 1
              ? `<select class="settlement-select" data-change="settlement-select">
                  ${sheets
                    .map(
                      (sheet) =>
                        `<option value="${sheet.id}"${sheet.id === detail.id ? " selected" : ""}>${esc(
                          sheet.code
                        )} · ${esc(sheet.start_date)}</option>`
                    )
                    .join("")}
                </select>`
              : ""
          }
        </div>
      </div>
      <div class="table-wrap">
        <table class="nets-table">
          <thead><tr><th>成员</th><th>已付</th><th>应付</th><th>净额</th><th>状态</th></tr></thead>
          <tbody>
            ${rows}
            <tr class="total-row"><td>合计</td>
              <td>${centsToYuan(paid)}</td>
              <td>${centsToYuan(owed)}</td>
              <td>${net === 0 ? "0.00" : (net > 0 ? "+" : "") + centsToYuan(net)}</td>
              <td>—</td></tr>
          </tbody>
        </table>
      </div>
    </section>`;
}

function renderBudgetTab(meta) {
  if (!state.budget.summary) {
    return `<div class="empty-state">正在读取预算、统计与结算…</div>`;
  }
  return `
    ${renderBudgetKpis(meta)}
    <div class="budget-layout">
      <div class="budget-col">
        ${renderBudgetCard(meta)}
        ${renderStatsCard()}
      </div>
      <div class="side-col">
        ${renderSettlementForm(meta)}
        ${renderSettlementDetail()}
      </div>
    </div>`;
}

/* ---------- 成员、设置与日志 ---------- */

function memberStatus(member, meta) {
  if (!member.active) {
    return `已离开${member.left_at ? ` · ${esc(String(member.left_at).slice(0, 10))}` : ""}`;
  }
  const pending = (meta.pending_by_member || {})[String(member.user_id)] || 0;
  return `在籍${pending ? ` · ${pending} 条待审` : ""}`;
}

function renderMembersCard(meta) {
  const canManage = isOwner() && ledgerActive();
  const activeCount = meta.members.filter((member) => member.active).length;
  const rows = meta.members
    .map((member) => {
      let actions = "—";
      if (canManage && member.active && member.role !== "owner") {
        const nextRole = member.role === "reviewer" ? "member" : "reviewer";
        const roleText = member.role === "reviewer" ? "设为普通" : "设为审核";
        actions = `
          <div class="member-actions">
            <button class="mini" type="button" data-action="member-role"
              data-user="${member.user_id}" data-role="${nextRole}">${roleText}</button>
            <button class="mini" type="button" data-action="member-transfer" data-user="${member.user_id}">移交拥有者</button>
            <button class="mini danger" type="button" data-action="member-remove" data-user="${member.user_id}">移除</button>
          </div>`;
      }
      return `
        <tr>
          <td>
            <div class="member-name">
              <strong>${esc(member.display_name)}</strong>
              <span>(${esc(member.username)})</span>
            </div>
          </td>
          <td><span class="chip ${ROLE_CLASS[member.role] || ""}">${esc(member.role_label)}</span></td>
          <td class="${member.active ? "" : "muted"}">${memberStatus(member, meta)}</td>
          <td>${actions}</td>
        </tr>`;
    })
    .join("");
  return `
    <section class="card">
      <div class="card-head">
        <h2>账本成员（${activeCount} 人）</h2>
        <span class="head-note">${ledgerActive() ? "拥有者可调整角色、移交或移除成员" : "账本已归档，成员只读"}</span>
      </div>
      <div class="table-wrap">
        <table class="members-table">
          <thead><tr><th>成员</th><th>角色</th><th>状态</th><th style="text-align:right">操作</th></tr></thead>
          <tbody>${rows}</tbody>
        </table>
      </div>
      ${
        canManage
          ? `<form class="inline-form" data-form="invite">
              <label class="field"><span>邀请用户名</span>
                <input name="username" required placeholder="对方注册时的用户名"></label>
              <label class="field"><span>角色</span>
                <select name="role">
                  <option value="member">普通成员</option>
                  <option value="reviewer">审核成员</option>
                </select></label>
              <button class="btn btn-primary" type="submit">发出邀请</button>
            </form>`
          : ""
      }
      ${
        ledgerActive() && !isOwner()
          ? `<div class="archive-box">
              <div>
                <div class="archive-title">退出账本</div>
                <div class="archive-note">自己还有待审核记录时不能退出。</div>
              </div>
              <button class="btn btn-ghost btn-sm" type="button" data-action="leave-ledger">退出账本</button>
            </div>`
          : ""
      }
    </section>`;
}

function renderCategoriesCard(meta) {
  const canManage = isOwner() && ledgerActive();
  const chips = meta.categories
    .map((category) => {
      const isDefault = DEFAULT_CATEGORIES.has(`${category.name}|${category.kind}`);
      return `<span class="category-chip ${category.kind}">
        <span class="cat-kind">${category.kind === "expense" ? "支出" : "收入"}</span>
        ${esc(category.name)}
        ${isDefault ? `<span class="default-mark">默认</span>` : ""}
      </span>`;
    })
    .join("");
  return `
    <section class="card">
      <div class="card-head">
        <h2>收支分类</h2>
        <span class="head-note">创建后不能删除</span>
      </div>
      <div class="category-chips">${chips}</div>
      ${
        canManage
          ? `<form class="category-form" data-form="category">
              <label class="field"><span>类型</span>
                <select name="kind">
                  <option value="expense">支出</option>
                  <option value="income">收入</option>
                </select></label>
              <label class="field"><span>新分类名称</span>
                <input name="name" maxlength="20" required placeholder="例如：水电费"></label>
              <button class="btn btn-ghost" type="submit">新增分类</button>
            </form>`
          : ""
      }
    </section>`;
}

function renderArchiveCard(meta) {
  const active = ledgerActive();
  const canManage = isOwner() && active;
  return `
    <section class="card">
      <div class="card-head"><h2>${active ? "归档账本" : "账本状态"}</h2></div>
      <div class="archive-box" style="margin-top:0;padding-top:0;border-top:0">
        <div>
          <div class="archive-title">${active ? "归档后永久只读" : "账本已归档"}</div>
          <div class="archive-note">${
            active ? "归档不能撤销；归档后仍可查询历史。" : "不能再写入，也不能发起结算。"
          }</div>
        </div>
        ${
          canManage
            ? `<button class="btn btn-danger btn-sm" type="button" data-action="archive-ledger">归档《${esc(
                meta.ledger.name
              )}》</button>`
            : `<span class="muted small">${active ? "仅拥有者可归档" : "只读"}</span>`
        }
      </div>
    </section>`;
}

function renderLogsCard(meta) {
  const filters = state.logFilters;
  const logs = state.logs || [];
  const memberNames = new Map(meta.members.map((member) => [member.user_id, member.display_name]));
  const rows = logs.length
    ? logs
        .map((log) => {
          const object = log.object_type
            ? `${esc(log.object_type)}${log.object_id ? ` #${esc(log.object_id)}` : ""}`
            : "—";
          return `<tr class="${log.success ? "" : "log-fail"}">
            <td class="log-time">${esc(String(log.happened_at).slice(0, 16))}</td>
            <td>${esc(memberNames.get(log.operator_id) || log.operator_username)}</td>
            <td>${esc(log.action)}</td>
            <td>${object}</td>
            <td><span class="chip ${log.success ? "green" : "red"}">${log.success ? "成功" : "失败"}</span></td>
            <td class="muted">${log.reason ? esc(log.reason) : "—"}</td>
          </tr>`;
        })
        .join("")
    : `<tr><td colspan="6" class="empty-cell">没有符合条件的日志</td></tr>`;
  return `
    <section class="card logs-card">
      <div class="card-head logs-head">
        <h2>操作日志</h2>
        <form class="log-filters" data-form="log-filter">
          <input class="log-range" type="text" name="range" autocomplete="off" aria-label="时间范围"
            placeholder="${monthRangeText()}" value="${esc(joinRange(filters.from, filters.to))}">
          <select name="operator" aria-label="操作者">
            ${optionList(memberOptions(meta), filters.operator, (item) => item.label, "全部操作者")}
          </select>
          <select name="action" aria-label="动作">
            ${optionList(
              ACTIONS.map((action) => ({ value: action, label: action })),
              filters.action,
              (item) => item.label,
              "全部动作"
            )}
          </select>
          <button class="btn btn-primary btn-sm" type="submit">筛选</button>
        </form>
      </div>
      <div class="table-wrap">
        <table class="logs-table">
          <thead><tr><th>时间</th><th>操作者</th><th>动作</th><th>对象</th><th>结果</th><th>备注</th></tr></thead>
          <tbody>${rows}</tbody>
        </table>
      </div>
    </section>`;
}

function renderMembersTab(meta) {
  return `
    <div class="members-layout">
      <div class="members-col">${renderMembersCard(meta)}</div>
      <div class="side-col">
        ${renderCategoriesCard(meta)}
        ${renderArchiveCard(meta)}
      </div>
    </div>
    ${renderLogsCard(meta)}`;
}

/* ---------- 交互动作 ---------- */

function findEntry(id) {
  if (state.selectedEntry && state.selectedEntry.id === id) {
    return state.selectedEntry;
  }
  if (state.entries && state.entries.items) {
    return state.entries.items.find((item) => item.id === id) || null;
  }
  return null;
}

async function selectEntry(id, options = {}) {
  state.selectedEntryId = id;
  let entry = findEntry(id);
  if (!entry) {
    entry = await api(`/api/entries/${id}`);
  }
  state.selectedEntry = entry;
  renderWorkspace();
  if (options.focusReason) {
    setTimeout(() => {
      const box = document.getElementById("review-reason");
      if (box) {
        box.focus();
      }
    }, 0);
  }
}

async function beginEdit(id, mode) {
  let entry = findEntry(id);
  if (!entry) {
    entry = await api(`/api/entries/${id}`);
  }
  if (!ledgerActive()) {
    toast("账本已归档，不能修改记录", "error");
    return;
  }
  state.entryForm = {
    mode,
    entryId: entry.id,
    draft: {
      kind: entry.kind,
      category_id: entry.category_id,
      amount: entry.amount,
      occurred_at: String(entry.occurred_at).slice(0, 16).replace(" ", "T"),
      member_user_id: entry.member_user_id,
      note: entry.note || "",
      shared: entry.shared,
    },
  };
  state.selectedEntryId = entry.id;
  state.selectedEntry = entry;
  renderWorkspace();
  setTimeout(() => {
    const form = document.querySelector('form[data-form="entry-form"]');
    if (form) {
      form.scrollIntoView({ behavior: "smooth", block: "start" });
      const target = form.querySelector('input[name="amount"]');
      if (target) {
        target.focus();
      }
    }
  }, 0);
}

function readEntryForm(form) {
  const data = new FormData(form);
  const shared = form.elements.shared;
  return {
    kind: form.dataset.kind || String(data.get("kind") || "expense"),
    category_id: data.get("category_id") ? Number(data.get("category_id")) : "",
    amount: String(data.get("amount") || ""),
    occurred_at: String(data.get("occurred_at") || ""),
    member_user_id: data.get("member_user_id") ? Number(data.get("member_user_id")) : "",
    note: String(data.get("note") || ""),
    shared: shared ? shared.checked : false,
  };
}

function updateFormKind(button) {
  const form = button.closest('form[data-form="entry-form"]');
  if (!form) {
    return;
  }
  const kind = button.dataset.kind;
  form.dataset.kind = kind;
  form.querySelector('input[name="kind"]').value = kind;
  form.querySelectorAll(".segmented button").forEach((item) => {
    item.classList.toggle("active", item.dataset.kind === kind);
  });
  const categorySelect = form.elements.category_id;
  const categories = categoryOptions(state.meta, kind);
  categorySelect.innerHTML = categories
    .map((item) => `<option value="${item.value}">${esc(item.label)}</option>`)
    .join("");
  const shared = form.elements.shared;
  if (shared) {
    shared.disabled = kind === "income" || !ledgerActive();
    shared.checked = kind === "expense" ? true : false;
  }
  state.entryForm.draft = readEntryForm(form);
}

async function submitEntry(form) {
  const draft = readEntryForm(form);
  const mode = state.entryForm.mode;
  const payload = {
    kind: draft.kind,
    category_id: draft.category_id,
    amount: draft.amount,
    occurred_at: draft.occurred_at.replace("T", " "),
    member_user_id: draft.member_user_id,
    note: draft.note,
    shared: draft.kind === "expense" ? draft.shared : false,
    request_id: requestId(),
  };
  let result = null;
  if (mode === "add") {
    result = await call(() =>
      api(`/api/ledgers/${state.meta.ledger.id}/entries`, { method: "POST", body: payload })
    );
  } else if (mode === "modify") {
    result = await call(() =>
      api(`/api/entries/${state.entryForm.entryId}/modify`, { method: "POST", body: payload })
    );
  } else {
    result = await call(() =>
      api(`/api/entries/${state.entryForm.entryId}/correct`, { method: "POST", body: payload })
    );
  }
  if (!result) {
    return;
  }
  toast(result.message, "success");
  const newId = mode === "modify" ? state.entryForm.entryId : Number(result.object_id);
  state.entryForm = { mode: "add", entryId: null, draft: null };
  state.selectedEntryId = newId || null;
  state.selectedEntry = null;
  await refreshWorkspace();
}

async function submitFilter(form) {
  const data = new FormData(form);
  const [from, to] = parseDateRange(data.get("date_range"));
  const [min, max] = parseAmountRange(data.get("amount_range"));
  state.filters = {
    kind: String(data.get("kind") || ""),
    category: String(data.get("category") || ""),
    member: String(data.get("member") || ""),
    status: String(data.get("status") || ""),
    from,
    to,
    min,
    max,
    page: 1,
  };
  await fetchEntries(state.meta.ledger.id);
  renderWorkspace();
}

function reviewReasonValue() {
  const box = document.getElementById("review-reason");
  const value = box ? box.value.trim() : "";
  if (!value) {
    toast("请先填写原因（10–200 字）", "error");
    return null;
  }
  if (value.length < 10 || value.length > 200) {
    toast("原因需要 10–200 字", "error");
    return null;
  }
  return value;
}

async function reviewAction(action) {
  const entry = state.selectedEntry;
  if (!entry) {
    return;
  }
  let result = null;
  if (action === "approve") {
    result = await call(() =>
      api(`/api/entries/${entry.id}/approve`, { method: "POST", body: { request_id: requestId() } })
    );
  } else if (action === "reject") {
    const reason = reviewReasonValue();
    if (!reason) {
      return;
    }
    result = await call(() =>
      api(`/api/entries/${entry.id}/reject`, { method: "POST", body: { reason, request_id: requestId() } })
    );
  } else if (action === "withdraw") {
    const ok = await confirmAction({
      title: "撤回记录",
      body: `确定撤回记录 #${entry.id} 吗？撤回后是终态，不能再修改。`,
      confirmText: "撤回",
    });
    if (!ok) {
      return;
    }
    result = await call(() =>
      api(`/api/entries/${entry.id}/withdraw`, { method: "POST", body: { request_id: requestId() } })
    );
  } else if (action === "resubmit") {
    result = await call(() =>
      api(`/api/entries/${entry.id}/resubmit`, { method: "POST", body: { request_id: requestId() } })
    );
  } else if (action === "void") {
    const reason = reviewReasonValue();
    if (!reason) {
      return;
    }
    const ok = await confirmAction({
      title: "作废记录",
      body: `作废后记录不再计入统计与结算，且不能撤销。确定作废 #${entry.id} 吗？`,
      confirmText: "作废",
      danger: true,
    });
    if (!ok) {
      return;
    }
    result = await call(() =>
      api(`/api/entries/${entry.id}/void`, { method: "POST", body: { reason, request_id: requestId() } })
    );
  }
  if (result) {
    toast(result.message, "success");
    await refreshWorkspace();
  }
}

async function submitBudget(form) {
  const month = form.elements.month.value || state.budget.month;
  const categoryValue = form.elements.category_id.value;
  const payload = {
    month,
    amount: form.elements.amount.value,
    category_id: categoryValue ? Number(categoryValue) : null,
    request_id: requestId(),
  };
  const result = await call(() =>
    api(`/api/ledgers/${state.meta.ledger.id}/budgets`, { method: "POST", body: payload })
  );
  if (!result) {
    return;
  }
  toast(result.message, "success");
  state.budget.month = month;
  await fetchBudget(state.meta.ledger.id);
  renderWorkspace();
}

async function changeBudgetMonth(input) {
  const month = input.value;
  if (!month) {
    return;
  }
  state.budget.month = month;
  await fetchBudget(state.meta.ledger.id);
  renderWorkspace();
}

async function submitSettlement(form) {
  const payload = {
    start: form.elements.start.value,
    end: form.elements.end.value,
    request_id: requestId(),
  };
  const result = await call(() =>
    api(`/api/ledgers/${state.meta.ledger.id}/settlements`, { method: "POST", body: payload })
  );
  if (!result) {
    return;
  }
  toast(result.message, "success");
  state.selectedSettlementId = Number(result.object_id);
  await fetchBudget(state.meta.ledger.id);
  renderWorkspace();
}

async function selectSettlement(input) {
  const id = input.value ? Number(input.value) : null;
  state.selectedSettlementId = id;
  state.budget.detail = id ? await api(`/api/settlements/${id}`) : null;
  renderWorkspace();
}

async function submitCreateLedger(form) {
  const name = form.elements.name.value.trim();
  const result = await call(() =>
    api("/api/ledgers", { method: "POST", body: { name, request_id: requestId() } })
  );
  if (!result) {
    return;
  }
  toast(result.message, "success");
  form.reset();
  await refreshHall();
}

async function answerInvite(id, accepted) {
  const result = await call(() =>
    api(`/api/invitations/${id}/${accepted ? "accept" : "decline"}`, {
      method: "POST",
      body: { request_id: requestId() },
    })
  );
  if (!result) {
    return;
  }
  toast(result.message, "success");
  await refreshHall();
}

async function submitInvite(form) {
  const payload = {
    username: form.elements.username.value.trim(),
    role: form.elements.role.value,
    request_id: requestId(),
  };
  const result = await call(() =>
    api(`/api/ledgers/${state.meta.ledger.id}/invitations`, { method: "POST", body: payload })
  );
  if (!result) {
    return;
  }
  toast(result.message, "success");
  form.reset();
  await refreshWorkspace();
}

async function submitCategory(form) {
  const payload = {
    kind: form.elements.kind.value,
    name: form.elements.name.value.trim(),
    request_id: requestId(),
  };
  const result = await call(() =>
    api(`/api/ledgers/${state.meta.ledger.id}/categories`, { method: "POST", body: payload })
  );
  if (!result) {
    return;
  }
  toast(result.message, "success");
  form.reset();
  await refreshWorkspace();
}

async function submitLogFilter(form) {
  const data = new FormData(form);
  const [from, to] = parseDateRange(data.get("range"));
  state.logFilters = {
    from,
    to,
    operator: String(data.get("operator") || ""),
    action: String(data.get("action") || ""),
  };
  await fetchLogs(state.meta.ledger.id);
  renderWorkspace();
}

function memberById(userId) {
  if (!state.meta) {
    return null;
  }
  return state.meta.members.find((member) => member.user_id === Number(userId)) || null;
}

async function changeMemberRole(button) {
  const user = memberById(button.dataset.user);
  if (!user) {
    return;
  }
  const role = button.dataset.role;
  const label = role === "reviewer" ? "审核成员" : "普通成员";
  const result = await call(() =>
    api(`/api/ledgers/${state.meta.ledger.id}/members/${user.user_id}/role`, {
      method: "POST",
      body: { role, request_id: requestId() },
    })
  );
  if (!result) {
    return;
  }
  toast(`已将 ${user.display_name} 设为${label}`, "success");
  await refreshWorkspace();
}

async function transferOwner(button) {
  const user = memberById(button.dataset.user);
  if (!user) {
    return;
  }
  const ok = await confirmAction({
    title: "移交拥有者",
    body: `确定把账本「${state.meta.ledger.name}」移交给 ${user.display_name} 吗？之后你将成为普通成员。`,
    confirmText: "移交",
    danger: true,
  });
  if (!ok) {
    return;
  }
  const result = await call(() =>
    api(`/api/ledgers/${state.meta.ledger.id}/members/${user.user_id}/transfer`, {
      method: "POST",
      body: { request_id: requestId() },
    })
  );
  if (!result) {
    return;
  }
  toast(result.message, "success");
  await refreshWorkspace();
}

async function removeMember(button) {
  const user = memberById(button.dataset.user);
  if (!user) {
    return;
  }
  const ok = await confirmAction({
    title: "移除成员",
    body: `确定把 ${user.display_name} 移出账本吗？对方待审核的记录会自动撤回。`,
    confirmText: "移除",
    danger: true,
  });
  if (!ok) {
    return;
  }
  const result = await call(() =>
    api(`/api/ledgers/${state.meta.ledger.id}/members/${user.user_id}/remove`, {
      method: "POST",
      body: { request_id: requestId() },
    })
  );
  if (!result) {
    return;
  }
  toast(result.message, "success");
  await refreshWorkspace();
}

async function archiveLedger() {
  const ok = await confirmAction({
    title: "归档账本",
    body: `归档「${state.meta.ledger.name}」后永久只读，不能再记账、审核或结算。确定继续吗？`,
    confirmText: "归档",
    danger: true,
  });
  if (!ok) {
    return;
  }
  const result = await call(() =>
    api(`/api/ledgers/${state.meta.ledger.id}/archive`, {
      method: "POST",
      body: { request_id: requestId() },
    })
  );
  if (!result) {
    return;
  }
  toast(result.message, "success");
  await refreshWorkspace();
}

async function leaveLedger() {
  const ok = await confirmAction({
    title: "退出账本",
    body: `确定退出「${state.meta.ledger.name}」吗？之后需要重新被邀请才能加入。`,
    confirmText: "退出",
    danger: true,
  });
  if (!ok) {
    return;
  }
  const result = await call(() =>
    api(`/api/ledgers/${state.meta.ledger.id}/leave`, {
      method: "POST",
      body: { request_id: requestId() },
    })
  );
  if (!result) {
    return;
  }
  toast(result.message, "success");
  state.meta = null;
  navigate("#/hall");
}

async function logout() {
  await call(() => api("/api/logout", { method: "POST", body: {} }));
  state.user = null;
  state.hall = null;
  state.meta = null;
  state.hallMonth = null;
  navigate("#/login");
}

async function handleAction(action, element) {
  switch (action) {
    case "toggle-password":
      togglePassword(element);
      break;
    case "dismiss-auth-alert":
      hideRegisterError();
      break;
    case "logout":
      await logout();
      break;
    case "open-ledger":
      navigate(`#/ledger/${element.dataset.id}/entries`);
      break;
    case "hall":
      navigate("#/hall");
      break;
    case "tab":
      if (state.meta) {
        navigate(`#/ledger/${state.meta.ledger.id}/${element.dataset.tab}`);
      }
      break;
    case "accept-invite":
      await answerInvite(element.dataset.id, true);
      break;
    case "decline-invite":
      await answerInvite(element.dataset.id, false);
      break;
    case "select-entry":
      await selectEntry(Number(element.dataset.id));
      break;
    case "correct-entry":
      await beginEdit(Number(element.dataset.id), "correct");
      break;
    case "modify-entry":
      await beginEdit(Number(element.dataset.id), "modify");
      break;
    case "void-entry": {
      const entry = findEntry(Number(element.dataset.id));
      if (!entry) {
        return;
      }
      const reason = await askReason({
        title: `作废记录 #${entry.id}`,
        body: "作废后记录不再计入统计与结算，原因 10–200 字。",
        confirmText: "作废",
      });
      if (!reason) {
        return;
      }
      const result = await call(() =>
        api(`/api/entries/${entry.id}/void`, { method: "POST", body: { reason, request_id: requestId() } })
      );
      if (result) {
        toast(result.message, "success");
        await refreshWorkspace();
      }
      break;
    }
    case "cancel-form":
      state.entryForm = { mode: "add", entryId: null, draft: null };
      renderWorkspace();
      break;
    case "form-kind":
      updateFormKind(element);
      break;
    case "reset-filters":
      state.filters = emptyFilters();
      await fetchEntries(state.meta.ledger.id);
      renderWorkspace();
      break;
    case "entry-page":
      state.filters.page = Number(element.dataset.page);
      await fetchEntries(state.meta.ledger.id);
      renderWorkspace();
      break;
    case "review-modify":
      await beginEdit(state.selectedEntryId, "modify");
      break;
    case "review-correct":
      await beginEdit(state.selectedEntryId, "correct");
      break;
    case "review-approve":
      await reviewAction("approve");
      break;
    case "review-reject":
      await reviewAction("reject");
      break;
    case "review-withdraw":
      await reviewAction("withdraw");
      break;
    case "review-resubmit":
      await reviewAction("resubmit");
      break;
    case "review-void":
      await reviewAction("void");
      break;
    case "member-role":
      await changeMemberRole(element);
      break;
    case "member-transfer":
      await transferOwner(element);
      break;
    case "member-remove":
      await removeMember(element);
      break;
    case "archive-ledger":
      await archiveLedger();
      break;
    case "leave-ledger":
      await leaveLedger();
      break;
    default:
      break;
  }
}

function rememberDraft(event) {
  const form = event.target.closest('form[data-form="entry-form"]');
  if (form) {
    state.entryForm.draft = readEntryForm(form);
  }
}

/* ---------- 事件绑定 ---------- */

document.addEventListener("click", (event) => {
  const actionElement = event.target.closest("[data-action]");
  if (actionElement) {
    event.preventDefault();
    handleAction(actionElement.dataset.action, actionElement).catch(showError);
    return;
  }
  const row = event.target.closest("tr[data-entry-id]");
  if (row) {
    selectEntry(Number(row.dataset.entryId)).catch(showError);
  }
});

const formHandlers = {
  login: handleLogin,
  register: handleRegister,
  "create-ledger": submitCreateLedger,
  "entry-filter": submitFilter,
  "entry-form": submitEntry,
  budget: submitBudget,
  settlement: submitSettlement,
  invite: submitInvite,
  category: submitCategory,
  "log-filter": submitLogFilter,
};

document.addEventListener("submit", (event) => {
  const form = event.target.closest("form[data-form]");
  if (!form) {
    return;
  }
  event.preventDefault();
  const handler = formHandlers[form.dataset.form];
  if (handler) {
    handler(form, event.submitter).catch(showError);
  }
});

const changeHandlers = {
  "budget-month": changeBudgetMonth,
  "settlement-select": selectSettlement,
};

document.addEventListener("change", (event) => {
  rememberDraft(event);
  const input = event.target.closest("[data-change]");
  if (!input) {
    return;
  }
  const handler = changeHandlers[input.dataset.change];
  if (handler) {
    handler(input).catch(showError);
  }
});

document.addEventListener("input", rememberDraft);

window.addEventListener("hashchange", () => {
  loadRoute().catch(showError);
});

boot().catch(showError);
