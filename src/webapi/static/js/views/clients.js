// Clients view: the global peer surface, mirroring amulegui's Clients tab.
// "Active" peers (both directions) come from the live `clients` store, split by
// a Todos / Descargas / Subidas selector; "Known" peers come from GET
// /known_clients (the credit store) and are matched to the live store by user
// hash to show who is online now. Clicking a row opens the full client detail in
// the bottom panel (SplitDetail). Columns/formatting live in client-table.js.

import { html, useTabState, useState } from "../dom.js";
import { Tabs } from "../components.js";
import { ClientFilters, ClientTable, HIDDEN_EVERYWHERE, KNOWN_COLS, KNOWN_HIDDEN,
         fileNameOf, isDown, isQueued, isUp, useClients, useKnownClients } from "./client-table.js";
import { ClientDetail } from "./client-detail.js";
import { SplitDetail } from "./split-detail.js";
import { textMatcher } from "../table.js";
import { t } from "../i18n.js";

// Origin stays visible (a desktop Active column); the per-file "shares"/"avail"
// columns start hidden here -- they answer "for which file?", which the global
// list has no single answer for.
const ACTIVE_HIDDEN = [...HIDDEN_EVERYWHERE, "shares", "avail"];
const QUEUE_COLS = ["queue_pos", "score", "wait_time", "last_reask", "turn_failures"];
const TAB_HIDDEN = {
  active: [...ACTIVE_HIDDEN, "dl_session", "remote_rank", "ul_session", ...QUEUE_COLS],
  downloading: [...ACTIVE_HIDDEN, "ul_state", "ul_speed", "uploaded", "ul_session", ...QUEUE_COLS],
  uploading: [...ACTIVE_HIDDEN, "dl_state", "dl_speed", "downloaded", "dl_session", "remote_rank", ...QUEUE_COLS],
  queue: [...ACTIVE_HIDDEN, "dl_state", "dl_speed", "downloaded", "dl_session", "remote_rank", "ul_speed", "ul_session"],
  known: KNOWN_HIDDEN,
};
const TAB_SORT = { active: "downloaded", downloading: "downloaded", uploading: "uploaded", queue: "score", known: "downloaded" };

export default function ClientsPanel() {
  const raw = useClients(); // undefined until the first snapshot lands
  const clients = raw || [];
  const [filter, setFilter] = useTabState("clients", "active"); // active / downloading / uploading / known
  const [ident, setIdent] = useState("all");
  const [q, setQ] = useState("");
  const [sel, setSel] = useState(null); // { key, ecid?, known? } row shown in detail

  const isKnown = filter === "known";
  const knownRaw = useKnownClients(isKnown);
  const liveByHash = new Map(clients.map((c) => [c.user_hash, c]));

  const nDown = clients.filter(isDown).length;
  const nUp = clients.filter(isUp).length;
  const nQueued = clients.filter(isQueued).length;

  let list;
  if (isKnown) {
    // Fold live peers into the credit-store rows by user hash: online state and
    // the live client (for the detail) without polling /known_clients.
    list = (knownRaw || []).map((k) => {
      const live = liveByHash.get(k.user_hash);
      // Borrow the live transfer speeds for a peer that is online now (the
      // credit store has none); offline -> undefined -> "—" in the cell.
      // Reachability, not presence: the daemon holds a client object from the
      // first contact ATTEMPT, so `!!live` gave an unroutable peer the
      // "Online now" badge. `connected` is null on a core that does not
      // report it; render that as offline.
      // The live address too: the credit store keeps IPv4 only, so an IPv6 peer has none there.
      const address = live && (live.ip || live.ipv6) ? { ip: live.ip, ipv6: live.ipv6, port: live.port } : {};
      return { ...k, ...address, _live: live, online: live ? live.connected === true : false,
               download_speed_bytes_per_second: live && live.download_speed_bytes_per_second,
               upload_speed_bytes_per_second: live && live.upload_speed_bytes_per_second };
    });
  } else {
    list = clients.slice();
    if (filter === "downloading") list = list.filter(isDown);
    else if (filter === "uploading") list = list.filter(isUp);
    else if (filter === "queue") list = list.filter(isQueued);
    if (ident !== "all") list = list.filter((c) => c.ident_state === ident);
  }
  if (q) { const match = textMatcher(q); list = list.filter((c) => match((c.name || "") + " " + fileNameOf(c))); }

  const tabs = [
    { key: "active", label: t("clients_tab_active"), badge: clients.length },
    { key: "downloading", label: t("clients_tab_downloading"), badge: nDown },
    { key: "uploading", label: t("clients_tab_uploading"), badge: nUp },
    { key: "queue", label: t("clients_tab_queue"), badge: nQueued },
    { key: "known", label: t("clients_tab_known"), badge: knownRaw ? knownRaw.length : null },
  ];

  // `key` comes from the table, which owns row identity (ecid, or user_hash on
  // the Known tab where there is none). We only carry it back as selectedKey.
  const onRowClick = (c, e, key) => {
    // A click on the row-actions buttons (View files / Send message) must not
    // also toggle the detail panel.
    if (e && e.target && e.target.closest(".row-actions")) return;
    // A known row that is online resolves to its live ecid for the full detail;
    // offline, only the stored credit-store fields are available.
    const next = isKnown
      ? (c._live ? { key, ecid: c._live.ecid } : { key, known: c })
      : { key, ecid: c.ecid };
    setSel((s) => (s && s.key === key) ? null : next);
  };

  // Direction/Known selector; drop the detail so a stale highlight/row doesn't
  // carry across tabs (an ecid still resolves, but the highlight would be lost).
  const onTab = (k) => { setFilter(k); setSel(null); };

  // Known has no ident/direction, so its toolbar is just the text filter.
  const toolbar = isKnown
    ? html`<input class="input input-sm" name="filter" type="text" placeholder=${t("downloads_peer_filter")}
                  value=${q} onInput=${(e) => setQ(e.target.value)} />`
    : ClientFilters({ ident, setIdent, q, setQ });

  return html`
    <div class="fill-view clients-fill">
      <${SplitDetail} storageKey="clients_detail_height" open=${!!sel} onClose=${() => setSel(null)}
        top=${html`
        <section class="net-pane pane-fill">
          <${Tabs} tabs=${tabs} active=${filter} onSelect=${onTab} />
          <div class="net-pane-body">
            <${ClientTable} key=${filter} rows=${list} cols=${isKnown ? KNOWN_COLS : undefined}
                            prefsKey=${"clients_" + filter}
                            defaultHidden=${TAB_HIDDEN[filter]} defaultSort=${TAB_SORT[filter]}
                            loading=${isKnown ? knownRaw === undefined : raw === undefined}
                            onRowClick=${onRowClick} selectedKey=${sel ? sel.key : null}
                            toolbarCls="toolbar pane-toolbar" toolbar=${toolbar} />
          </div>
        </section>`}>
        <${ClientDetail} ecid=${sel ? sel.ecid : null} known=${sel ? sel.known : null} />
      <//>
    </div>`;
}
