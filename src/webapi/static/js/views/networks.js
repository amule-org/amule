// Networks view: mirrors the aMule desktop "Networks" page (NetDialog) — a top
// notebook with the ED2K server list and Kad, and a bottom notebook with the
// aMule log, server info and the two per-network info grids.
//
// One file on purpose: every panel below is used only by this page, so keeping
// them together means the lazy route import (see app.js RouteView) is a single
// request instead of a five-file waterfall.

import { api } from "../api.js";
import { data } from "../events.js";
import { store, loadGraphInterval } from "../store.js";
import { html, useTabState, useState, useEffect, useRef, useStore } from "../dom.js";
import { Tabs, listPlaceholder, toast, confirmDialog, CountryCell, Section, statRow } from "../components.js";
import { VirtualTable, sortRows, useTablePrefs, ColumnPicker, ipNum } from "../table.js";
import { Chart, graphPollMs } from "../charts.js";
import { formatInt, formatTimestamp } from "../format.js";
import { Icon } from "../icons.js";
import { t, terr } from "../i18n.js";
import { useSplitHeight } from "./split-detail.js";

const SRV_POLL_MS = 5000;
const KAD_POLL_MS = 5000;
const AMULE_TAIL = 500; // initial history; live lines then arrive via log_appended
const GRAPH_WIDTH = 300; // samples per fetch (~chart pixel width; full window is ~1800)
// series[0] is labelled "Current" for the legend, not the card title it reused
// when the node count was the only line.
const KAD_GRAPH = { name: "kad_nodes", title: t("networks_kad_nodes"), fmt: formatInt,
  series: [{ color: "#8a5cd6", label: t("common_legend_current") },
           { color: "#3b86e0", label: t("common_legend_session_avg") }] };
// The three values ServerPriorityCode() accepts, in rank order (also the sort order).
const SERVER_PRIORITIES = ["low", "normal", "high"].map((v) => [v, t("networks_server_prio_" + v)]);
// The letters the desktop's TCP/UDP Flags columns render (ServerListCtrl.cpp),
// keyed by the booleans /servers decodes the bitmasks into. Same order as there,
// which is wire-bit order. Not translated: they are protocol tokens, and the
// tooltip spells the key names out for anyone who does not know the letters.
const TCP_FLAG_LETTERS = [["compression", "c"], ["new_tags", "n"], ["unicode", "u"],
                          ["related_search", "r"], ["type_tag_integer", "t"],
                          ["large_files", "l"], ["tcp_obfuscation", "o"]];
const UDP_FLAG_LETTERS = [["get_sources", "g"], ["get_files", "f"], ["new_tags", "n"],
                          ["unicode", "u"], ["get_sources_v2", "G"], ["large_files", "l"],
                          ["udp_obfuscation", "o"], ["tcp_obfuscation", "O"]];
// One flags cell: the letters for the bits that are set, tooltipped with the key
// names behind them plus the raw bitmask — which is also how a bit this build
// has no letter for stays visible instead of vanishing.
const flagCell = (flags, letters) => {
  if (!flags) return "—";
  const on = letters.filter(([k]) => flags[k]);
  const text = on.map(([, l]) => l).join("");
  const title = (on.length ? on.map(([k]) => k).join(", ") + " " : "")
    + "(0x" + (flags.bitmask || 0).toString(16) + ")";
  return html`<span title=${title}>${text || "—"}</span>`;
};

export default function Networks({ isGuest }) {
  const [top, setTop] = useTabState("networks.top", "ed2k");
  const [bottom, setBottom] = useTabState("networks.bottom", "amulelog");
  // Draggable divider like the desktop NetDialog's wxSplitterWindow. On phones
  // the CSS hides it and both panes flow (see .net-split in app.css).
  const { height, containerRef, splitterProps } = useSplitHeight("net:split");

  const topTabs = [
    { key: "ed2k", label: t("networks_tab_ed2k") },
    { key: "kad", label: t("networks_tab_kad") },
  ];
  const bottomTabs = [
    { key: "amulelog", label: t("networks_tab_amule_log") },
    { key: "serverinfo", label: t("networks_tab_server_info") },
    { key: "ed2kinfo", label: t("networks_tab_ed2k_info") },
    { key: "kadinfo", label: t("networks_tab_kad_info") },
  ];

  return html`
    <div class="net-split fill-view" ref=${containerRef}>
      <section class="net-pane pane-fill">
        <${Tabs} tabs=${topTabs} active=${top} onSelect=${setTop} />
        <div class="net-pane-body">
          ${top === "ed2k"
            ? html`<${ServersPanel} isGuest=${isGuest} />`
            : html`<${KadPanel} />`}
        </div>
      </section>

      <div class="splitter" ...${splitterProps}></div>

      <section class="net-pane" style=${{ height: height + "px" }}>
        <${Tabs} tabs=${bottomTabs} active=${bottom} onSelect=${setBottom} />
        <div class="net-pane-body">
          ${bottom === "amulelog"
            ? html`<${AmuleLogPanel} />`
            : bottom === "serverinfo"
            ? html`<${ServerInfoPanel} />`
            : bottom === "ed2kinfo"
            ? html`<${Ed2kInfoPanel} />`
            : html`<${KadInfoPanel} />`}
        </div>
      </section>
    </div>`;
}

// --- connect toggle, shared by both top tabs -----------------------------
// aMule-style coloured plug (red/amber/green) for one network. Colour and label
// follow the real state from the SSE status_changed event; the click does the
// opposite. ed2k idles as "disconnected", Kad as "disabled" — both read red.
// Kad reports "connecting" while running-but-not-routing, which still has to be
// stoppable, so "connecting" counts as up (matches CKadDlg).
function NetworkConnectButton({ network }) {
  const status = useStore("status");
  const state = (status && status[network] && status[network].state) || "disconnected";
  const cls = state === "connected" ? "connected"
            : state === "connecting" ? "connecting" : "disconnected";
  const up = cls !== "disconnected";
  const label = t("networks_tab_" + network) + ": " + t("app_" + cls);

  const toggle = async () => {
    try {
      await api.post("networks/" + (up ? "disconnect" : "connect"), { network });
      toast(t(up ? "app_toast_disconnecting" : "app_toast_connecting"), "success");
    } catch (e) { toast(terr(e) || t("app_error"), "error"); }
  };

  return html`
    <button type="button" class=${"btn btn-sm conn-btn admin-only " + cls}
            title=${label} onClick=${toggle}>
      <${Icon} name="connect" /> ${label}
    </button>`;
}

// --- ED2K tab: server list, live via the SSE "servers" channel ------------
function ServersPanel({ isGuest }) {
  // undefined until the first snapshot lands, [] once the list is known
  // empty; listPlaceholder tells the two apart.
  const rawServers = useStore("servers");
  const servers = rawServers || [];
  const loading = rawServers === undefined;
  const status = useStore("status");
  const ed2k = status && status.ed2k;
  const { sortKey, sortDir, hidden, widths, toggleSort, toggleCol, setWidth, resetPrefs } =
    useTablePrefs("servers", { sortKey: "users", sortDir: -1,
                               hidden: ["address", "version", "ping", "failed",
                                        "soft_files", "hard_files", "tcp_flags", "udp_flags"] });
  const [addr, setAddr] = useState("");
  const [name, setName] = useState("");
  const [connectingEcid, setConnectingEcid] = useState(null);

  useEffect(() => {
    data.register({ key: "servers", eventPrefix: "server", id: "ecid",
      list: () => api.list("servers").then((r) => r.servers || []) });
    data.ensure("servers");
  }, []);

  // Drop the optimistic "connecting" row once ed2k leaves that state, however
  // it left it (connected here, connected elsewhere, or failed).
  useEffect(() => {
    if (ed2k && ed2k.state !== "connecting") setConnectingEcid(null);
  }, [ed2k && ed2k.state]);

  const connect = async (ecid) => {
    setConnectingEcid(ecid);
    try { await api.post("servers/" + ecid + "/connect"); toast(t("networks_server_toast_connecting"), "success"); }
    catch (e) { setConnectingEcid(null); toast(terr(e) || t("networks_server_error"), "error"); }
  };
  const remove = async (s) => {
    if (!(await confirmDialog(t("networks_server_confirm_remove", { name: s.name })))) return;
    try { await api.del("servers/" + s.ecid); data.refresh("servers"); }
    catch (e) { toast(terr(e) || t("networks_server_error"), "error"); }
  };
  const addServer = async (e) => {
    e.preventDefault();
    const address = addr.trim();
    if (!address) { toast(t("networks_server_toast_enter_host_port"), "warn"); return; }
    const body = { address };
    if (name.trim()) body.name = name.trim();
    try { await api.post("servers", body); setAddr(""); setName(""); toast(t("networks_server_toast_added"), "success"); data.refresh("servers"); }
    catch (err) { toast(terr(err) || t("networks_server_error"), "error"); }
  };
  const patchServer = async (ecid, body) => {
    try { await api.patch("servers/" + ecid, body); data.refresh("servers"); }
    catch (e) { toast(terr(e) || t("networks_server_error"), "error"); }
  };

  // The two sides format the address differently — the list ships "ip:port"
  // while status.ed2k.server_ip is a bare dotted quad — so compare the quad
  // pulled out of each, plus the port. The regex also tolerates a bracketed
  // "[ip:port]" address, so a non-dotted-quad value still matches.
  const ipv4 = (v) => { const m = String(v || "").match(/\d+\.\d+\.\d+\.\d+/); return m ? m[0] : ""; };
  const isConnected = (s) =>
    ed2k && ed2k.state === "connected"
    && ipv4(ed2k.server_ip) !== "" && ipv4(ed2k.server_ip) === ipv4(s.address)
    && ed2k.server_port === s.port;

  const columns = [
    // Server host country (#440): same cell and header as the peer table's.
    { key: "country", label: t("networks_server_country"), width: "70px", sortable: true,
      sortVal: (s) => s.country_code || "", cell: (s) => html`<${CountryCell} code=${s.country_code} />` },
    { key: "address", label: t("networks_server_address"), num: true, width: "180px", sortable: true,
      sortVal: (s) => ipNum(s.address),
      cell: (s) => s.address && s.address.includes(":") ? s.address : (s.address + ":" + s.port) },
    { key: "name", label: t("networks_server_name"), cls: "name", sortable: true,
      sortVal: (s) => (s.name || "").toLowerCase(),
      // flex cell so a long name ellipsizes
      cell: (s) => html`<div class="name-cell" title=${s.name}><span class="name-text">${s.name}</span></div>` },
    // No width, like `name`: descriptions are long, so the two split the leftover.
    { key: "description", label: t("networks_server_description"), sortable: true,
      sortVal: (s) => (s.description || "").toLowerCase(), cell: (s) => s.description || "" },
    { key: "users", label: t("networks_server_users"), num: true, width: "130px", sortable: true,
      sortVal: (s) => s.user_count || 0,
      cell: (s) => formatInt(s.user_count) + (s.max_user_count ? " / " + formatInt(s.max_user_count) : "") },
    { key: "files", label: t("networks_server_files"), num: true, width: "110px", sortable: true,
      sortVal: (s) => s.file_count || 0, cell: (s) => formatInt(s.file_count) },
    // Per-user publishing limits the server advertises, not subsets of `file_count`.
    // 0 means "the server has not told us yet" — blank, not "0", exactly as the
    // desktop's Soft/Hard Files columns and the API docs say.
    { key: "soft_files", label: t("networks_server_soft_limit"), num: true, width: "110px", sortable: true,
      sortVal: (s) => s.soft_file_limit || 0,
      cell: (s) => s.soft_file_limit ? formatInt(s.soft_file_limit) : "—" },
    { key: "hard_files", label: t("networks_server_hard_limit"), num: true, width: "110px", sortable: true,
      sortVal: (s) => s.hard_file_limit || 0,
      cell: (s) => s.hard_file_limit ? formatInt(s.hard_file_limit) : "—" },
    { key: "version", label: t("networks_server_version"), width: "90px", sortable: true,
      sortVal: (s) => s.software_version || "", cell: (s) => s.software_version || "—" },
    // Consecutive failed connection attempts — a counter, not a flag.
    { key: "failed", label: t("networks_server_failed"), num: true, width: "80px", sortable: true,
      sortVal: (s) => s.failed_count || 0, cell: (s) => formatInt(s.failed_count || 0) },
    // The announced eD2k wire capabilities, as the desktop's letters. Sorting on
    // the bitmask groups servers by capability set, which is the only ordering
    // that means anything here.
    { key: "tcp_flags", label: t("networks_server_tcp_flags"), width: "100px", sortable: true,
      sortVal: (s) => (s.tcp_flags && s.tcp_flags.bitmask) || 0,
      cell: (s) => flagCell(s.tcp_flags, TCP_FLAG_LETTERS) },
    { key: "udp_flags", label: t("networks_server_udp_flags"), width: "100px", sortable: true,
      sortVal: (s) => (s.udp_flags && s.udp_flags.bitmask) || 0,
      cell: (s) => flagCell(s.udp_flags, UDP_FLAG_LETTERS) },
    { key: "ping", label: t("networks_server_ping"), num: true, width: "90px", sortable: true,
      sortVal: (s) => s.ping_ms || 0, cell: (s) => s.ping_ms ? s.ping_ms + " ms" : "—" },
    // Static and priority are both PATCH /servers/{ecid} fields, so both cells are
    // selects for an admin and plain labels for a guest (as in downloads/shared).
    { key: "static", label: t("networks_server_static"), width: "90px", sortable: true,
      sortVal: (s) => (s.permanent ? 1 : 0),
      cell: (s) => isGuest
        ? (s.permanent ? t("networks_server_static_yes") : t("networks_server_static_no"))
        : html`
            <select class="input input-sm admin-only" name="server_permanent" value=${s.permanent ? "yes" : "no"}
                    onChange=${(e) => patchServer(s.ecid, { permanent: e.target.value === "yes" })}>
              <option value="yes">${t("networks_server_static_yes")}</option>
              <option value="no">${t("networks_server_static_no")}</option>
            </select>` },
    { key: "priority", label: t("networks_server_priority"), width: "110px", sortable: true,
      sortVal: (s) => SERVER_PRIORITIES.findIndex(([v]) => v === s.priority),
      cell: (s) => {
        const found = SERVER_PRIORITIES.find(([v]) => v === s.priority);
        return isGuest
          ? (found ? found[1] : s.priority || "")
          : html`
              <select class="input input-sm admin-only" name="server_priority" value=${found ? s.priority : "normal"}
                      onChange=${(e) => patchServer(s.ecid, { priority: e.target.value })}>
                ${SERVER_PRIORITIES.map(([v, l]) => html`<option value=${v}>${l}</option>`)}
              </select>`;
      } },
    ...(isGuest ? [] : [{ key: "actions", label: t("networks_server_actions"), cls: "row-actions admin-only", width: "90px",
      cell: (s) => html`
        <button class="btn btn-icon btn-sm" title=${t("networks_server_connect")} onClick=${() => connect(s.ecid)}>
          <${Icon} name="connect" />
        </button>
        <button class="btn btn-icon btn-sm btn-danger" title=${t("networks_server_remove")} onClick=${() => remove(s)}>
          <${Icon} name="remove" />
        </button>` }]),
  ];

  const list = sortRows(servers, columns, sortKey, sortDir);
  const shown = columns.filter((c) => !c.key || !hidden.has(c.key));
  const rowClass = (s) => isConnected(s) ? "connected" : connectingEcid === s.ecid ? "connecting" : "";

  return html`
    <div class="server-toolbars admin-only">
      <form class="toolbar admin-only" onSubmit=${addServer}>
        <input class="input input-sm" name="server_host" placeholder=${t("networks_server_host_port_ph")} value=${addr} onInput=${(e) => setAddr(e.target.value)} />
        <input class="input input-sm" name="server_name" placeholder=${t("networks_server_name_ph")} value=${name} onInput=${(e) => setName(e.target.value)} />
        <button class="btn btn-sm" type="submit">${t("networks_server_add")}</button>
        <div class="spacer"></div>
        <${NetworkConnectButton} network="ed2k" />
        <${ColumnPicker} columns=${columns} hidden=${hidden} onToggle=${toggleCol} onReset=${resetPrefs} />
      </form>
    </div>
    <${VirtualTable} columns=${shown} rows=${list} rowKey=${(s) => s.ecid} rowClass=${rowClass}
                     sortKey=${sortKey} sortDir=${sortDir} onSort=${toggleSort}
                     widths=${widths} onResize=${setWidth}
                     empty=${listPlaceholder(loading, t("networks_server_empty"))} />`;
}

// --- Kad tab: connect toggle, bootstrap, live nodes graph -----------------
function KadPanel() {
  const [graphData, setGraphData] = useState(null); // [xs, ys, avg?]
  const [node, setNode] = useState("");
  // Read once per mount; the router remounts this view when the user changes the
  // range in Preferences and returns (see stats.js for the same pattern).
  const interval = loadGraphInterval();

  useEffect(() => {
    let alive = true;
    const tick = async () => {
      try {
        const r = await api.get("stats/graphs/" + KAD_GRAPH.name + "?width=" + GRAPH_WIDTH + "&interval_seconds=" + interval);
        const pts = r.points || [];
        const xs = pts.map((p) => p.at);
        const ys = pts.map((p) => p.value);
        // Session average, skipped when the daemon reports no uptime (see stats.js).
        const s = r.session || {};
        const rest = s.duration_seconds ? [new Array(ys.length).fill(s.kad_node_seconds / s.duration_seconds)] : [];
        if (alive) setGraphData([xs, ys, ...rest]);
      } catch (_) { /* leave previous data */ }
    };
    tick();
    const timer = setInterval(tick, graphPollMs(interval));
    return () => { alive = false; clearInterval(timer); };
  }, []);

  const bootstrap = async (e) => {
    e.preventDefault();
    const idx = node.lastIndexOf(":");
    const ipv = idx > 0 ? node.slice(0, idx).trim() : "";
    const portv = idx > 0 ? Number(node.slice(idx + 1)) : 0;
    if (!ipv || !portv) { toast(t("networks_kad_toast_enter_ip_port"), "warn"); return; }
    try { await api.post("kad/bootstrap", { ip: ipv, port: portv }); toast(t("networks_kad_toast_bootstrapping"), "success"); setNode(""); }
    catch (err) { toast(terr(err) || t("networks_kad_error"), "error"); }
  };

  return html`
    <form class="toolbar admin-only" onSubmit=${bootstrap}>
      <input class="input input-sm" name="kad_node" placeholder=${t("networks_kad_ip_port_ph")} value=${node} onInput=${(e) => setNode(e.target.value)} />
      <button class="btn btn-sm" type="submit">${t("networks_kad_bootstrap_from_node")}</button>
      <div class="spacer"></div>
      <${NetworkConnectButton} network="kad" />
    </form>

    <${Chart} g=${KAD_GRAPH} data=${graphData} bare=${true} />`;
}

// --- bottom tabs: logs ---------------------------------------------------
// The <pre> boxes are written imperatively via refs so incoming lines can be
// appended while keeping the scroll stuck to the bottom; preact never owns them.

const atBottom = (box) => box.scrollHeight - box.scrollTop - box.clientHeight < 30;
const append = (box, text) => {
  const stick = atBottom(box);
  box.appendChild(document.createTextNode(text));
  if (stick) box.scrollTop = box.scrollHeight;
};
const setText = (box, text, isErr) => {
  box.textContent = text;
  box.classList.toggle("logbox-err", !!isErr);
};

const saveText = (name, text) => {
  const url = URL.createObjectURL(new Blob([text], { type: "text/plain" }));
  const a = Object.assign(document.createElement("a"), { href: url, download: name });
  a.click();
  // Deferred: revoking in the same task can cancel the download.
  setTimeout(() => URL.revokeObjectURL(url), 0);
};

function logBox(clear, save, boxRef, extraCls) {
  return html`
    <div class="logbox-wrap">
      <div class="logbox-actions">
        <button class="btn btn-icon btn-sm" title=${t("networks_log_download")} onClick=${save}>
          <${Icon} name="downloads" />
        </button>
        <button class="btn btn-icon btn-sm admin-only" title=${t("networks_log_clear")} onClick=${clear}>
          <${Icon} name="trash" />
        </button>
      </div>
      <pre class=${"logbox" + (extraCls ? " " + extraCls : "")} ref=${boxRef}></pre>
    </div>`;
}

// Live-appended from the SSE log_appended event.
function AmuleLogPanel() {
  const boxRef = useRef(null);

  const load = async () => {
    try {
      const r = await api.get("logs/amule?tail=" + AMULE_TAIL);
      if (!boxRef.current) return;
      setText(boxRef.current, (r.lines || []).join(""));
      boxRef.current.scrollTop = boxRef.current.scrollHeight;
    } catch (e) { if (boxRef.current) setText(boxRef.current, terr(e) || t("networks_log_error"), true); }
  };
  const clear = async () => {
    if (!(await confirmDialog(t("networks_log_confirm_clear_amule")))) return;
    try { await api.del("logs/amule"); if (boxRef.current) setText(boxRef.current, ""); toast(t("networks_log_toast_cleared"), "success"); }
    catch (e) { toast(terr(e) || t("networks_log_error"), "error"); }
  };
  // No `tail`: the whole history, not just the lines on screen.
  const save = async () => {
    try { const r = await api.get("logs/amule"); saveText("amule-log.txt", (r.lines || []).join("")); }
    catch (e) { toast(terr(e) || t("networks_log_error"), "error"); }
  };

  useEffect(() => {
    let lastSeen = store.get("log:appended");
    const unsub = store.subscribe("log:appended", (v) => {
      if (v === lastSeen) return;
      lastSeen = v;
      if (!boxRef.current) return;
      for (const line of (v.lines || [])) append(boxRef.current, line);
    });
    // resync means the tail cursor is worthless -- DELETE /logs/amule emptied
    // the buffer, from this client or another one -- so re-read rather than
    // keep appending to what is on screen.
    let lastResync = store.get("resync");
    const unsubResync = store.subscribe("resync", (v) => {
      if (v === lastResync) return;
      lastResync = v;
      if (boxRef.current) setText(boxRef.current, "");
      load();
    });
    load();
    return () => { unsub(); unsubResync(); };
  }, []);

  return logBox(clear, save, boxRef);
}

// No SSE channel for this one — polled.
function ServerInfoPanel() {
  const boxRef = useRef(null);

  const load = async () => {
    try {
      const r = await api.get("logs/server_info");
      if (!boxRef.current) return;
      setText(boxRef.current, r.text || "");
      boxRef.current.scrollTop = boxRef.current.scrollHeight;
    } catch (e) { if (boxRef.current) setText(boxRef.current, terr(e) || t("networks_log_error"), true); }
  };
  const clear = async () => {
    if (!(await confirmDialog(t("networks_log_confirm_clear_serverinfo")))) return;
    try { await api.del("logs/server_info"); if (boxRef.current) setText(boxRef.current, ""); toast(t("networks_log_toast_cleared"), "success"); }
    catch (e) { toast(terr(e) || t("networks_log_error"), "error"); }
  };
  const save = async () => {
    try { const r = await api.get("logs/server_info"); saveText("server-info.txt", r.text || ""); }
    catch (e) { toast(terr(e) || t("networks_log_error"), "error"); }
  };

  useEffect(() => {
    load();
    const timer = setInterval(load, SRV_POLL_MS);
    return () => clearInterval(timer);
  }, []);

  return logBox(clear, save, boxRef, "logbox-sm");
}

// --- bottom tabs: per-network info grids ---------------------------------

// null while a connected daemon still loads its saved index; formatInt would show 0.
function indexCount(connected, n) { return connected && n != null ? formatInt(n) : "\u2014"; }

function yesno(b) { return html`<span class=${"status-chip " + (b ? "warn" : "ok")}>${b ? t("networks_kad_yes") : t("networks_kad_no")}</span>`; }

// Mirrors amuleGUI's "Served buddies:" row: only an open node serves buddies.
function servedBuddiesText(connected, buddy, firewalled_tcp, firewalled_udp) {
  if (!connected || firewalled_tcp || firewalled_udp || buddy.served_limit == null) return "—";
  return t("networks_kad_served_buddies_value", { count: buddy.served_count, limit: buddy.served_limit });
}

// Mirrors amuleGUI's "Firewalled state:" row (CServerWnd::UpdateKadInfo): with a
// buddy, its address; without one, why none is needed. The daemon only reports
// buddy state while Kad is connected -- /kad then falls back to `no_buddy`, the
// same reading the desktop takes, but the firewalled flags it would be composed
// with are stale, so the row goes blank instead (the desktop hides it outright).
function buddyText(kad_state, buddy, firewalled_tcp, firewalled_udp) {
  if (kad_state !== "connected") return "—";
  // An open node's buddy is one it serves; the served row shows that.
  if (!firewalled_tcp && !firewalled_udp) return t("networks_kad_buddy_not_needed_tcp");
  switch (buddy.state) {
    case "connected": return t("networks_kad_buddy_at", { addr: buddy.ip + ":" + buddy.port });
    case "connecting": return t("networks_kad_buddy_connecting");
    case "no_buddy":
      if (!firewalled_tcp) return t("networks_kad_buddy_not_needed_tcp");
      if (!firewalled_udp) return t("networks_kad_buddy_not_needed_udp");
      return t("networks_kad_buddy_none");
    default: return "—";
  }
}

// Mirrors amuleGUI's ServerWnd UpdateED2KInfo (src/ServerWnd.cpp:249-289). The
// desktop drops every row but the status one while disconnected; this grid keeps
// them and shows "—", like KadInfoPanel below. Every value but the port lives in
// status.ed2k, so the panel stays live off the status event with no fetch of its
// own; the local TCP port is a preference, hence the one-off read below.
function Ed2kInfoPanel() {
  const status = useStore("status");
  const ed2k = (status && status.ed2k) || {};
  const net = ed2k.network || {};
  const connected = ed2k.state === "connected";
  const [port, setPort] = useState(0);

  useEffect(() => {
    (async () => {
      try {
        const p = await api.get("preferences");
        setPort((p && p.connection && p.connection.tcp_port) || 0);
      } catch (_) {
        setPort(0); // The port only decorates one row; never costs the panel.
      }
    })();
  }, []);

  // A LowID encodes no address, so public_ip is empty there.
  const ipPort = connected && ed2k.public_ip ? ed2k.public_ip + (port ? ":" + port : "") : "—";
  // Same fallback as the status bar (app.js): the name, or the address the
  // server list had no name for.
  const server = !connected ? "—"
    : ed2k.server_name || (ed2k.server_ip ? ed2k.server_ip + ":" + ed2k.server_port : "—");

  return html`
    <div class="detail-sections">
      ${Section([
        statRow("networks_ed2k_status", html`
          <span class=${"status-chip " + (connected ? "ok" : "bad")}>
            ${connected ? t("networks_ed2k_connected") : t("networks_ed2k_disconnected")}
          </span>`),
        statRow("networks_ed2k_server", server),
        statRow("networks_ed2k_connection_type",
          connected
            ? html`<span class=${"status-chip " + (ed2k.high_id ? "ok" : "warn")}>${ed2k.high_id ? t("networks_ed2k_high_id") : t("networks_ed2k_low_id")}</span>`
            : "—"),
        statRow("networks_ed2k_connected_since", formatTimestamp(ed2k.connected_since_at)),
      ], "networks_ed2k_group_connection")}
      ${Section([
        // An identifier, not a quantity -- no thousands separators.
        statRow("networks_ed2k_id", connected ? String(ed2k.user_id || 0) : "—"),
        statRow("networks_ed2k_ip_port", ipPort),
      ], "networks_ed2k_group_identity")}
      ${ipv6Section(status && status.ipv6)}
      ${Section([
        statRow("networks_ed2k_users", connected ? formatInt(net.user_count) : "—"),
        statRow("networks_ed2k_files", connected ? formatInt(net.file_count) : "—"),
      ], "networks_ed2k_group_network")}
    </div>`;
}

const IPV6_CHIP = {
  verified_by_server: "ok",
  verified_by_inbound_connection: "ok",
  always: "ok",
  waiting_for_probe: "warn",
  unverified: "warn",
  always_probe_failed: "warn",
  probe_failed: "bad",
  contradicted: "bad",
};

// Shown while disconnected too, like the desktop: Kad and peers still get the address.
function ipv6Section(ipv6) {
  if (!ipv6) return null;
  const state = t(ipv6.state ? "networks_ipv6_state_" + ipv6.state : "networks_ipv6_state_unknown");
  return Section([
    statRow("networks_ipv6_public_ip", ipv6.public_ip || "—"),
    statRow("networks_ipv6_status", html`
      <span class=${"status-chip " + (IPV6_CHIP[ipv6.state] || "off")}>${state}</span>`),
  ], "networks_ed2k_group_ipv6");
}

// Live counters ride the SSE status event; the detail-only fields (node id,
// connected-since, your public IP, firewalled UDP, buddy, index counters) are
// fetched from /kad on mount, whenever the Kad state changes (a connect or
// disconnect from the top tab arrives that way), and every few seconds while
// connected, because the index counters change then.
function KadInfoPanel() {
  const status = useStore("status");
  const kadState = status && status.kad && status.kad.state;
  const [detail, setDetail] = useState(null);
  const [error, setError] = useState("");

  useEffect(() => {
    // Only the newest reply may land: an older one finishing late would restore
    // the state it was fetched in.
    let latest = 0;
    let cancelled = false;
    const load = async () => {
      const mine = ++latest;
      const current = () => !cancelled && mine === latest;
      try { const kad = await api.get("kad"); if (current()) { setDetail(kad); setError(""); } }
      catch (e) { if (current()) setError(terr(e) || t("networks_kad_error")); }
    };
    load();
    const timer = kadState === "connected" ? setInterval(load, KAD_POLL_MS) : 0;
    return () => { cancelled = true; clearInterval(timer); };
  }, [kadState]);

  const kad = (status && status.kad) || {};
  const net = kad.network || {};
  const d = detail || {};
  const buddy = d.buddy || {};
  const idx = d.indexed || {};
  const connected = kad.state === "connected";

  if (error) return html`<p>${error}</p>`;

  return html`
    <div class="detail-sections">
      ${Section([
        statRow("networks_kad_state", kad.state
          ? html`<span class=${"status-chip " + (connected ? "ok" : kad.state === "connecting" ? "warn" : "bad")}>${t("networks_kad_conn_" + kad.state)}</span>`
          : "—"),
        statRow("networks_kad_firewalled_tcp", connected ? yesno(kad.firewalled_tcp) : "—"),
        statRow("networks_kad_firewalled_udp", connected ? yesno(d.firewalled_udp) : "—"),
        statRow("networks_kad_in_lan_mode", connected ? yesno(d.lan_mode) : "—"),
        statRow("networks_kad_connected_since", connected ? formatTimestamp(d.connected_since_at) : "—"),
      ], "networks_kad_group_connection")}
      ${Section([
        statRow("networks_kad_node_id", d.node_id || "—"),
        statRow("networks_kad_your_ip", d.public_ip || "—"),
        statRow("networks_kad_buddy", buddyText(kad.state, buddy, kad.firewalled_tcp, d.firewalled_udp)),
        statRow("networks_kad_served_buddies", servedBuddiesText(connected, buddy, kad.firewalled_tcp, d.firewalled_udp)),
      ], "networks_kad_group_identity")}
      ${Section([
        statRow("networks_kad_users", connected ? formatInt(net.user_count) : "—"),
        statRow("networks_kad_files", connected ? formatInt(net.file_count) : "—"),
        statRow("networks_kad_contacts_nodes", connected ? formatInt(net.node_count) : "—"),
      ], "networks_kad_group_network")}
      ${Section([
        statRow("networks_kad_indexed_sources", indexCount(connected, idx.sources)),
        statRow("networks_kad_indexed_keywords", indexCount(connected, idx.keywords)),
        statRow("networks_kad_indexed_notes", indexCount(connected, idx.notes)),
        statRow("networks_kad_indexed_load", indexCount(connected, idx.load_percent)),
      ], "networks_kad_group_index")}
    </div>`;
}
