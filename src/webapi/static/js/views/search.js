// Search view: one tab per search, like the desktop's notebook. The rendering
// half only -- which searches are open, their results and their per-tab UI
// live in ../searches.js, because this view unmounts whenever the user
// navigates to another section and the tabs have to survive that.

import { api } from "../api.js";
import { data } from "../events.js";
import { html, useState, useEffect, useStore } from "../dom.js";
import { Badge, checkCell, listPlaceholder, Tabs, CommentsList, ratingLabel, toast } from "../components.js";
import { VirtualTable, sortRows, textMatcher, useTablePrefs, ColumnPicker } from "../table.js";
import { formatBytes, formatDuration, formatInt, fileTypeLabel, SIZE_UNITS } from "../format.js";
import { Icon } from "../icons.js";
import { searches, supportsCompleteSourceFilter } from "../searches.js";
import { categoryOptions } from "./categories.js";
import { t, tn, terr } from "../i18n.js";

// The file_type tokens the API rows report and accept as a filter; amuleapi
// maps them to the ed2k terms. "" = any type.
const FILE_TYPES = ["", "audio", "video", "picture", "text", "program", "archive", "disc_image"];
// Alternate names carry no file_type. Match only ED2KFT_PROGRAM extensions
// from src/OtherFunctions.cpp (not archives or disc images published as Pro).
const PROGRAM_SUFFIX = /\.(?:apk|app|appimage|appx|bat|cmd|com|cpl|deb|exe|flatpak|hta|jar|js|jse|lnk|msc|msi|msix|pif|ps1|psd1|psm1|rpm|scr|sh|snap|vbe|vbs|wsf|wsh|xpi)$/i;
// The POST /search fields that filter on media metadata. A daemon that does not
// support them answers 503 ec_unsupported to any request that sets one.
const MEDIA_KEYS = ["min_bitrate_kilobits_per_second", "min_duration_seconds", "codec", "title", "album", "artist"];
// Whether a saved search used any of the filters the "Extended parameters"
// group holds, so that loading it into the form opens the group.
const usesExtended = (p) =>
  ["ext", "codec", "title", "album", "artist"].some((k) => String(p[k] || "").trim()) ||
  ["minAvail", "minSize", "maxSize", "minBitrate", "minDuration"].some((k) => Number(p[k]) > 0);
// A tab is as wide as its label, so a long query gets cut; the full string
// stays in the tab's title attribute.
const TAB_LABEL_MAX = 24;

// Rating 1 is the explicit invalid/corrupt/fake vote; 2 (Poor) is not.
const isInvalidRating = (rating) => rating === 1;

export default function Search({ isGuest }) {
  const [query, setQuery] = useState("");
  const [type, setType] = useState("global");
  const [fileType, setFileType] = useState("");
  const [ext, setExt] = useState("");
  const [minAvail, setMinAvail] = useState("");
  const [minSize, setMinSize] = useState("");
  const [minUnit, setMinUnit] = useState("MiB");
  const [maxSize, setMaxSize] = useState("");
  const [maxUnit, setMaxUnit] = useState("MiB");
  const [minBitrate, setMinBitrate] = useState("");
  const [minDuration, setMinDuration] = useState("");
  const [codec, setCodec] = useState("");
  const [title, setTitle] = useState("");
  const [album, setAlbum] = useState("");
  const [artist, setArtist] = useState("");
  const [categories, setCategories] = useState([]);
  // The filters beyond query, type and file type sit in a group that starts
  // closed, as in the desktop search panel, and are sent only while it is open.
  const [extended, setExtended] = useState(false);
  const status = useStore("status");
  const supportsAll = status?.search_all_supported === true;
  // Not `!== true`: until the status has loaded, the fields stay usable.
  const noMedia = status?.search_metadata_supported === false;

  // The registry publishes the light tab list; the heavy results array rides
  // its own key, consumed by the pane below.
  const reg = useStore("searches") || { tabs: [], activeId: 0 };
  const active = reg.tabs.find((x) => x.id === reg.activeId) || null;

  // Copy a tab's saved search into the form for a re-run.
  const restoreForm = (key) => {
    const tab = reg.tabs.find((x) => String(x.id) === String(key));
    const p = tab && tab.params;
    if (!p || tab.kind === "browse") return;
    setQuery(p.query || "");
    setType(p.type || "global");
    setFileType(p.fileType || "");
    setExt(p.ext || "");
    setMinAvail(p.minAvail != null ? String(p.minAvail) : "");
    setMinSize(p.minSize != null ? String(p.minSize) : "");
    setMinUnit(p.minUnit || "MiB");
    setMaxSize(p.maxSize != null ? String(p.maxSize) : "");
    setMaxUnit(p.maxUnit || "MiB");
    setMinBitrate(p.minBitrate != null ? String(p.minBitrate) : "");
    setMinDuration(p.minDuration != null ? String(p.minDuration) : "");
    setCodec(p.codec || "");
    setTitle(p.title || "");
    setAlbum(p.album || "");
    setArtist(p.artist || "");
    // Show what the search used. Never close the group: the user opened it.
    if (usesExtended(p)) setExtended(true);
  };

  useEffect(() => {
    // Idempotent: attaches the stream routing and adopts whatever the daemon
    // already holds (this browser's searches, another client's, or ones
    // restored across a restart).
    searches.ensure();
    data.ensureStatus();
    // An unopened tab has no amuleapi slot, so no SSE refreshes its badge --
    // re-list on every mount instead. Debounced, so the first one is free.
    searches.nudgeAdopt();
    api.list("categories").then((r) => setCategories(r.categories || [])).catch(() => {});
  }, []);

  const sizeBytes = (v, unit) => { const n = Number(v); return (!n || n < 0) ? 0 : Math.round(n * SIZE_UNITS[unit]); };

  const startSearch = async (e) => {
    e.preventDefault();
    const q = query.trim();
    if (!q) { toast(t("search_toast_enter_search_terms"), "warn"); return; }
    const body = { query: q, type };
    if (fileType) body.file_type = fileType;
    // A closed group sends nothing, so a hidden filter never narrows a search.
    if (extended) {
      if (ext.trim()) body.extension = ext.trim();
      if (Number(minAvail) > 0) body.min_source_count = Number(minAvail);
      const mn = sizeBytes(minSize, minUnit), mx = sizeBytes(maxSize, maxUnit);
      if (mn) body.min_size_bytes = mn;
      if (mx) body.max_size_bytes = mx;
      // Media filters go out only when set, like the others, and not at all
      // for a daemon that cannot apply them.
      if (!noMedia) {
        if (Number(minBitrate) > 0) body.min_bitrate_kilobits_per_second = Math.round(Number(minBitrate));
        if (Number(minDuration) > 0) body.min_duration_seconds = Math.round(Number(minDuration));
        for (const [key, value] of Object.entries({ codec, title, album, artist })) {
          if (value.trim()) body[key] = value.trim();
        }
      }
    }
    const media = Object.keys(body).some((k) => MEDIA_KEYS.includes(k));
    try {
      // Every start opens its own tab; the query stays in the box so refining
      // and re-running is one edit. The raw form state rides along for the
      // tab's arrow icon.
      await searches.start(body, null, {
        query: q, type, fileType, ext, minAvail, minSize, minUnit, maxSize, maxUnit,
        minBitrate, minDuration, codec, title, album, artist,
      });
      toast(t("search_toast_search_started"), "success");
    } catch (err) {
      const refused = media && err && err.code === "ec_unsupported";
      toast(refused ? t("search_media_unsupported") : terr(err) || t("search_error"), "error");
    }
  };

  const unitSelect = (value, onChange) => html`
    <select class="input input-sm" name="size_unit" value=${value} onChange=${onChange}>
      ${Object.keys(SIZE_UNITS).map((u) => html`<option value=${u}>${u}</option>`)}
    </select>`;

  const tabItems = reg.tabs.map((x) => {
    const full = x.label || x.query || ("#" + x.id);
    const item = {
      key: String(x.id),
      label: full.length > TAB_LABEL_MAX ? full.slice(0, TAB_LABEL_MAX - 1) + "…" : full,
      title: full + " · " + t("search_type_" + x.kind),
      badge: x.count,
      cls: x.state === "running" ? "running" : "",
      closeLabel: t("search_tab_close"),
    };
    // Up-arrow loads this tab's search into the form; browses have none, and neither
    // does a related search -- its query is the magic "related::" keyword, not user
    // input the form can re-express.
    if (x.params && x.kind !== "browse" && !x.query.startsWith("related::"))
      item.restoreLabel = t("search_tab_restore");
    return item;
  });

  return html`
    <div class="fill-view">
    <form class="card search-form" onSubmit=${startSearch}>
      <div class="search-grid">
        ${field(t("search_query"), html`<input class="input" name="query" type="text" placeholder=${t("search_terms_ph")} required value=${query} onInput=${(e) => setQuery(e.target.value)} />`, "field-wide")}
        ${field(t("search_type"), html`<select class="input" name="search_type" value=${type} onChange=${(e) => setType(e.target.value)}>
          <option value="global">${t("search_type_global")}</option><option value="local">${t("search_type_local")}</option><option value="kad">${t("search_type_kad")}</option>
          ${supportsAll && html`<option value="all">${t("search_type_all")}</option>`}
        </select>`)}
        ${field(t("search_file_type"), html`<select class="input" name="search_file_type" value=${fileType} onChange=${(e) => setFileType(e.target.value)}>
          ${FILE_TYPES.map((v) => html`<option value=${v}>${v ? fileTypeLabel(v) : t("search_ftype_any")}</option>`)}
        </select>`)}
        <div class="field field-check">
          <label><input type="checkbox" name="search_extended" checked=${extended} onChange=${(e) => setExtended(e.target.checked)} /> ${t("search_extended")}</label>
        </div>
      </div>
      ${extended ? html`
      <div class="search-grid">
        ${field(t("search_extension"), html`<input class="input" name="search_extension" type="text" placeholder=${t("search_ext_ph")} value=${ext} onInput=${(e) => setExt(e.target.value)} />`)}
        ${field(t("search_min_availability"), html`<input class="input" name="search_min_availability" type="number" min="0" placeholder="0" value=${minAvail} onInput=${(e) => setMinAvail(e.target.value)} />`)}
        ${field(t("search_min_size"), html`<div class="field-inline">
          <input class="input" name="search_min_size" type="number" min="0" value=${minSize} onInput=${(e) => setMinSize(e.target.value)} />
          ${unitSelect(minUnit, (e) => setMinUnit(e.target.value))}
        </div>`)}
        ${field(t("search_max_size"), html`<div class="field-inline">
          <input class="input" name="search_max_size" type="number" min="0" value=${maxSize} onInput=${(e) => setMaxSize(e.target.value)} />
          ${unitSelect(maxUnit, (e) => setMaxUnit(e.target.value))}
        </div>`)}
        ${field(t("search_min_bitrate"), html`<input class="input" name="search_min_bitrate" type="number" min="0" max="1000000" step="1" placeholder="0" disabled=${noMedia} value=${minBitrate} onInput=${(e) => setMinBitrate(e.target.value)} />`)}
        ${field(t("search_min_duration"), html`<input class="input" name="search_min_duration" type="number" min="0" max="86400" step="1" placeholder="0" disabled=${noMedia} value=${minDuration} onInput=${(e) => setMinDuration(e.target.value)} />`)}
        ${field(t("downloads_detail_media_codec"), html`<input class="input" name="search_codec" type="text" disabled=${noMedia} value=${codec} onInput=${(e) => setCodec(e.target.value)} />`)}
        ${field(t("search_media_title"), html`<input class="input" name="search_media_title" type="text" disabled=${noMedia} value=${title} onInput=${(e) => setTitle(e.target.value)} />`)}
        ${field(t("downloads_detail_media_album"), html`<input class="input" name="search_album" type="text" disabled=${noMedia} value=${album} onInput=${(e) => setAlbum(e.target.value)} />`)}
        ${field(t("downloads_detail_media_artist"), html`<input class="input" name="search_artist" type="text" disabled=${noMedia} value=${artist} onInput=${(e) => setArtist(e.target.value)} />`)}
      </div>
      <p class="hint">${noMedia ? t("search_media_daemon_unsupported") : t("search_media_hint")}</p>` : null}
      <div class="toolbar">
        <button class="btn btn-primary admin-only" type="submit">${t("search_search")}</button>
      </div>
      ${isGuest ? html`<p class="hint">${t("search_guest_readonly")}</p>` : null}
    </form>

    ${active ? html`
    <section class="net-pane pane-fill">
      <${Tabs} tabs=${tabItems} active=${String(reg.activeId)}
               onSelect=${(k) => searches.setActive(Number(k))}
               onClose=${(k) => searches.close(Number(k))}
               onRestore=${restoreForm}
               extra=${reg.tabs.length > 1 ? html`
                 <button class="btn btn-sm admin-only" type="button"
                         onClick=${() => searches.closeAll()}>${t("search_close_all")}</button>` : null} />
      <div class="net-pane-body">
        <${ResultsPane} key=${active.id} tab=${active} categories=${categories} />
      </div>
    </section>` : null}
    </div>`;
}

// One search's results. Keyed on the tab, so switching tabs starts clean (no
// dialog left open on a hit from the search you just left) -- everything worth
// keeping already lives in the registry. Column prefs are stored per KIND: a
// browse listing leads with the remote folder, a query listing with sources.
function ResultsPane({ tab, categories }) {
  const rows = useStore("search:" + tab.id) || [];
  const [commentsFor, setCommentsFor] = useState(null);
  const browse = tab.kind === "browse";
  const canFilterComplete = supportsCompleteSourceFilter(tab.kind);
  const { sortKey, sortDir, hidden, widths, toggleSort, toggleCol, setWidth, resetPrefs } =
    useTablePrefs(browse ? "search-browse" : "search", browse
      ? { sortKey: "directory", sortDir: 1, hidden: ["sources", "rating", "status", "length", "bitrate_kilobits_per_second", "codec", "artist", "album", "media_title"] }
      : { sortKey: "sources", sortDir: -1, hidden: ["directory", "length", "bitrate_kilobits_per_second", "codec", "artist", "album", "media_title"] });

  // Selection, filters and per-row choices belong to the TAB, not to this
  // component: switching tabs and coming back must restore them.
  const ui = searches.ui(tab.id) || { selection: new Set(), filter: "", filterHave: "all", completeOnly: false, hideReported: false, hidePrograms: false, hideCanceled: false, cat: 0, rowCat: {}, rowEcid: {} };
  const setUi = (patch) => searches.setUi(tab.id, patch);
  // Per-row category, falling back to the tab's toolbar default.
  const catFor = (h) => (ui.rowCat[h] != null ? ui.rowCat[h] : Number(ui.cat) || 0);

  const visible = (all, { filter, filterHave, completeOnly, hideReported, hidePrograms, hideCanceled }) => {
    const m = textMatcher(filter);
    let out = filter
      ? all.filter((r) => m(r.name) || m(r.media?.artist) || m(r.media?.album) || m(r.media?.title))
      : all;
    if (filterHave !== "all") out = out.filter((r) => (filterHave === "have") === !!r.already_downloaded);
    // A canceled result is not "already downloaded", but the core reports
    // its local cancellation history separately. Do not hide queued retries.
    if (hideCanceled) out = out.filter((r) => r.status !== "canceled");
    // Search metadata is advertised by peers or servers, not verified against
    // file contents. A filter that is not offered for this kind must not apply.
    if (canFilterComplete && completeOnly) out = out.filter((r) => Number(r.sources?.complete) > 0);
    if (!browse && hideReported) out = out.filter((r) => !isInvalidRating(r.rating) &&
      !(r.comments || []).some((c) => isInvalidRating(c.rating)));
    if (hidePrograms) out = out.filter((r) => r.file_type !== "program" &&
      !(r.alternate_names || []).some((c) => c.name !== r.name && PROGRAM_SUFFIX.test((c.name || "").trim())));
    return out;
  };
  const filtered = visible(rows, ui);
  const activeFilters = Number(canFilterComplete && !!ui.completeOnly) +
    Number(!browse && !!ui.hideReported) + Number(!!ui.hidePrograms) + Number(!!ui.hideCanceled);

  // A hidden row must not stay selected: "Download selected" would queue a
  // file the user cannot see. Prune as the filter changes rather than after.
  const prune = (sel, all) => {
    const vis = new Set(all.map((r) => r.hash));
    const next = new Set();
    sel.forEach((h) => vis.has(h) && next.add(h));
    return next;
  };
  const changeFilter = (patch) =>
    setUi({ ...patch, selection: prune(ui.selection, visible(rows, { ...ui, ...patch })) });
  const setFilter = (v) => changeFilter({ filter: v });
  const setFilterHave = (v) => changeFilter({ filterHave: v });

  const toggleRow = (hash, checked) => {
    const next = new Set(ui.selection);
    if (checked) next.add(hash); else next.delete(hash);
    setUi({ selection: next });
  };
  const toggleAll = (checked) => setUi({ selection: checked ? new Set(filtered.map((r) => r.hash)) : new Set() });

  const allSelected = filtered.length > 0 && filtered.every((r) => ui.selection.has(r.hash));
  const selectedCount = filtered.filter((r) => ui.selection.has(r.hash)).length;

  const downloadBody = (hash) => {
    const body = { category_index: catFor(hash) };
    // A grouped child is picked by its own ecid, which is what queues the file
    // under that advertised name instead of the aggregated one.
    const ecid = ui.rowEcid[hash];
    if (ecid) body.ecid = Number(ecid);
    return body;
  };
  const afterDownload = () => searches.refresh(tab.id); // status/already_downloaded only move on a read

  const downloadSelected = async () => {
    const hashes = Array.from(prune(ui.selection, filtered));
    if (!hashes.length) { toast(t("search_toast_no_results_selected"), "warn"); return; }
    try {
      await Promise.all(hashes.map((h) => api.post("search/results/" + h + "/download", downloadBody(h))));
      toast(tn("search_toast_added_downloads", hashes.length), "success");
      setUi({ selection: new Set() });
      afterDownload();
    } catch (e) { toast(terr(e) || t("search_error"), "error"); }
  };

  const downloadOne = async (h) => {
    try {
      await api.post("search/results/" + h + "/download", downloadBody(h));
      toast(tn("search_toast_added_downloads", 1), "success");
      afterDownload();
    } catch (e) { toast(terr(e) || t("search_error"), "error"); }
  };

  const relatedSearch = async () => {
    const hashes = Array.from(prune(ui.selection, filtered));
    if (!hashes.length) { toast(t("search_toast_no_results_selected"), "warn"); return; }
    // One search over every selected hit, as the desktop does. Naming the tab
    // after one of several files would be a lie, so past one it counts them.
    const first = rows.find((r) => r.hash === hashes[0]);
    const label = hashes.length === 1 && first ? first.name
      : t("search_related_tab_fmt", { count: hashes.length });
    try { await searches.related(hashes, label); }
    catch (e) { toast(terr(e) || t("search_error"), "error"); }
  };

  const columns = [
    { always: true, cls: "check", width: "40px",
      label: checkCell(allSelected, toggleAll, t("search_select_all")),
      cell: (r) => checkCell(ui.selection.has(r.hash), (v) => toggleRow(r.hash, v)) },
    { key: "name", always: true, label: t("search_name"), cls: "name", wrap: true, sortable: true,
      sortVal: (r) => (r.name || "").toLowerCase(),
      // already_downloaded is signalled by the row background (.row-have), not a badge.
      // A hit advertised under several filenames picks one here, and that is
      // what the download uses -- single row and bulk alike, via the ecid.
      cell: (r) => {
        // The core names a group after its most-sourced child
        // (CSearchFile::UpdateParent), so one child always repeats the parent's
        // name; the default option below already IS that name.
        const kids = (r.alternate_names || []).filter((c) => c.name !== r.name);
        if (!kids.length) return html`<span title=${r.name}>${r.name}</span>`;
        // A native <select> only ever shows one line, so on phones (app.css)
        // the picked name is drawn as a two-line label and the select sits
        // over it, transparent, still opening the native picker on tap.
        const ecid = String(ui.rowEcid[r.hash] || "");
        const picked = (ecid && kids.find((c) => String(c.ecid) === ecid)) || null;
        return html`
          <div class="name-pick">
            <span class="name-pick-label" aria-hidden="true">${picked ? picked.name : r.name}</span>
            <select class="input input-sm name-select" name="alt_name" title=${t("search_alt_names_title")}
                    value=${ecid}
                    onChange=${(e) => setUi({ rowEcid: { ...ui.rowEcid, [r.hash]: e.target.value } })}>
              <option value="">${r.name}</option>
              ${kids.map((c) => html`<option value=${c.ecid}>${c.name}</option>`)}
            </select>
          </div>`;
      } },
    { key: "size", label: t("search_size"), num: true, width: "110px", sortable: true,
      sortVal: (r) => r.size_bytes || 0, cell: (r) => formatBytes(r.size_bytes) },
    { key: "sources", label: t("search_sources"), num: true, width: "120px", sortable: true,
      sortVal: (r) => (r.sources && r.sources.total) || 0,
      // Total, plus the complete count in parentheses only when there IS one,
      // like the desktop (SearchListModel.cpp:242-246). A Kad hit never carries
      // one -- only ed2k servers send FT_COMPLETE_SOURCES -- so a fixed "0 / N"
      // would print a zero meaning "unknown", not "none".
      cell: (r) => {
        const src = r.sources || {};
        const total = src.total || 0, complete = src.complete || 0;
        const tip = complete ? t("search_title_sources_fmt", { total, complete }) : t("search_title_sources_total");
        const text = complete ? total + " (" + complete + ")" : String(total);
        return html`<span title=${tip}>${text}</span>`;
      } },
    { key: "rating", label: t("search_rating"), num: true, width: "90px", sortable: true,
      sortVal: (r) => r.rating || 0,
      // 0 means "nobody rated this", not "rated zero", so it renders as "—"
      // (the desktop blanks the cell, SearchListModel.cpp:268-277). A Kad hit is
      // always 0: TAG_FILERATING rides a Kad *note*, not a keyword result, so a
      // rating only ever surfaces per-comment in the ratings dialog.
      cell: (r) => (r.rating ? html`<span title=${ratingLabel(r.rating)}>${r.rating}</span>` : "—") },
    { key: "type", label: t("search_type"), width: "100px", sortable: true,
      sortVal: (r) => r.file_type || "", cell: (r) => fileTypeLabel(r.file_type) },
    { key: "status", label: t("downloads_status_label"), width: "120px", sortable: true,
      sortVal: (r) => r.status || "", cell: (r) => searchStatusBadge(r.status) },
    // Browse-only: the folder inside the peer's share, empty on every
    // server/Kad hit. Sorts folder-then-name, like the desktop.
    { key: "directory", label: t("search_directory"), width: "180px", sortable: true,
      sortVal: (r) => ((r.directory || "") + "/" + (r.name || "")).toLowerCase(),
      cell: (r) => html`<span title=${r.directory}>${r.directory || "—"}</span>` },
    { key: "length", label: t("downloads_detail_media_length"), num: true, width: "100px", sortable: true,
      sortVal: (r) => (r.media && r.media.duration_seconds) || 0,
      cell: (r) => (r.media && r.media.duration_seconds) ? formatDuration(r.media.duration_seconds) : "" },
    { key: "bitrate_kilobits_per_second", label: t("downloads_detail_media_bitrate"), num: true, width: "90px", sortable: true,
      sortVal: (r) => (r.media && r.media.bitrate_kilobits_per_second) || 0,
      cell: (r) => (r.media && r.media.bitrate_kilobits_per_second) ? formatInt(r.media.bitrate_kilobits_per_second) : "" },
    { key: "codec", label: t("downloads_detail_media_codec"), width: "90px", sortable: true,
      sortVal: (r) => (r.media && r.media.codec) || "", cell: (r) => (r.media && r.media.codec) || "" },
    { key: "artist", label: t("downloads_detail_media_artist"), width: "130px", sortable: true,
      sortVal: (r) => (r.media && r.media.artist) || "", cell: (r) => (r.media && r.media.artist) || "" },
    { key: "album", label: t("downloads_detail_media_album"), width: "130px", sortable: true,
      sortVal: (r) => (r.media && r.media.album) || "", cell: (r) => (r.media && r.media.album) || "" },
    { key: "media_title", label: t("downloads_detail_media_title"), width: "150px", sortable: true,
      sortVal: (r) => (r.media && r.media.title) || "", cell: (r) => (r.media && r.media.title) || "" },
    { key: "actions", label: t("search_actions"), cls: "row-actions", width: "220px",
      cell: (r) => html`
        <span class="admin-only">
          <select class="input input-sm" name="category" value=${catFor(r.hash)}
                  onChange=${(e) => setUi({ rowCat: { ...ui.rowCat, [r.hash]: Number(e.target.value) } })}>
            ${categoryOptions(categories)}
          </select>
          <button class="btn btn-icon btn-sm" type="button" title=${t("search_download")} onClick=${() => downloadOne(r.hash)}>
            <${Icon} name="downloads" />
          </button>
        </span>
        <button class="btn btn-icon btn-sm" type="button" title=${t("search_comments")} onClick=${() => setCommentsFor(r)}>
          <${Icon} name="star" />
        </button>` },
  ];

  const list = sortRows(filtered, columns, sortKey, sortDir);
  // sortRows keeps the full column set (it looks columns up by key); only the
  // VirtualTable is fed the visible subset.
  const shown = columns.filter((c) => !c.key || !hidden.has(c.key));
  const rowClass = (r) => {
    const c = [];
    if (ui.selection.has(r.hash)) c.push("row-selected");
    if (r.already_downloaded) c.push("row-have");
    return c.join(" ");
  };

  const running = tab.state === "running";
  // Toolbar split like the Shared Files one: selection actions left of the
  // rule, search actions right of it. The rule is admin-only so it goes away
  // with the group it separates instead of leading a guest's toolbar.
  // Extend greys out rather than hiding, like Stop, and its title names which
  // of the three conditions is in the way -- the last being the daemon having
  // told us this search can no longer be widened (409 kad_more_exhausted).
  const canExtend = tab.kadActive && running && !tab.moreExhausted;
  const extendTitle = !tab.kadActive ? t("search_extend_kad_only")
    : !running ? t("search_extend_finished")
    : tab.moreExhausted ? t("search_extend_exhausted")
    : t("search_extend_title");
  return html`
    <div class="toolbar pane-toolbar">
      <select class="input input-sm admin-only" name="category" value=${Number(ui.cat) || 0}
              onChange=${(e) => setUi({ cat: Number(e.target.value) })}>
        ${categoryOptions(categories)}
      </select>
      <button class="btn btn-sm admin-only" type="button" onClick=${downloadSelected}>${t("search_download")}</button>
      <button class="btn btn-sm admin-only" type="button" onClick=${relatedSearch}
              title=${t("search_related_title")}>${t("search_related")}</button>
      <span class="selected-count admin-only">${t("search_selected")} ${selectedCount}</span>
      <span class="vsep admin-only" aria-hidden="true"></span>
      <button class="btn btn-sm admin-only" type="button" disabled=${!running}
              onClick=${() => searches.stop(tab.id)}>${t("search_stop")}</button>
      <button class="btn btn-sm admin-only" type="button" disabled=${!canExtend}
              title=${extendTitle} onClick=${() => searches.more(tab.id)}>${t("search_extend")}</button>
      <button class="btn btn-sm" type="button" onClick=${() => searches.refresh(tab.id)}>${t("search_update_results")}</button>
      <span class="search-progress">${running ? t("search_searching_fmt", { percent: tab.percent || 0 }) : ""}</span>
      <div class="spacer"></div>
      <select class="input input-sm" name="have_filter" value=${ui.filterHave} onChange=${(e) => setFilterHave(e.target.value)}>
        <option value="all">${t("downloads_status_all")}</option>
        <option value="not_have">${t("search_have_no")}</option>
        <option value="have">${t("search_have_yes")}</option>
      </select>
      <input class="input input-sm" name="filter" type="text" placeholder=${t("search_filter")} value=${ui.filter} onInput=${(e) => setFilter(e.target.value)} />
      <div class="toolbar-pickers">
        <details class="col-picker search-result-filters">
          <summary class="btn btn-sm">${activeFilters > 0
            ? t("search_result_filters_active", { n: formatInt(activeFilters) }) : t("search_result_filters")}</summary>
          <div class="col-picker-menu">
            ${canFilterComplete ? html`
              <label class="col-picker-item" title=${t("search_complete_only_hint")}>
                <input type="checkbox" name="complete_only" checked=${!!ui.completeOnly}
                       onChange=${(e) => changeFilter({ completeOnly: e.target.checked })} />
                <span>${t("search_complete_only")}</span>
              </label>` : null}
            ${!browse ? html`
              <label class="col-picker-item" title=${t("search_hide_reported_hint")}>
                <input type="checkbox" name="hide_reported" checked=${!!ui.hideReported}
                       onChange=${(e) => changeFilter({ hideReported: e.target.checked })} />
                <span>${t("search_hide_reported")}</span>
              </label>` : null}
            <label class="col-picker-item" title=${t("search_hide_programs_hint")}>
              <input type="checkbox" name="hide_programs" checked=${!!ui.hidePrograms}
                     onChange=${(e) => changeFilter({ hidePrograms: e.target.checked })} />
              <span>${t("search_hide_programs")}</span>
            </label>
            <label class="col-picker-item" title=${t("search_hide_canceled_hint")}>
              <input type="checkbox" name="hide_canceled" checked=${!!ui.hideCanceled}
                     onChange=${(e) => changeFilter({ hideCanceled: e.target.checked })} />
              <span>${t("search_hide_canceled")}</span>
            </label>
          </div>
        </details>
        <${ColumnPicker} columns=${columns} hidden=${hidden} onToggle=${toggleCol} onReset=${resetPrefs} />
      </div>
    </div>

    <${VirtualTable} columns=${shown} rows=${list} rowKey=${(r) => r.hash} rowClass=${rowClass}
                     sortKey=${sortKey} sortDir=${sortDir} onSort=${toggleSort}
                     widths=${widths} onResize=${setWidth}
                     maxHeight="none"
                     empty=${listPlaceholder(running, t("search_empty"))} />
    ${commentsFor ? html`<${ResultComments} result=${commentsFor} onClose=${() => setCommentsFor(null)} />` : null}`;
}

// Kad ratings/comments for one search hit. POLLING is the only way to see the
// notes land: comments_updated fires for downloads only, never for a search
// hit. amuleapi refreshes the owning search on read, so this also works on a
// finished search -- which is when a user actually reads a result list.
function ResultComments({ result, onClose }) {
  const [d, setD] = useState(null);
  const [nonce, setNonce] = useState(0);

  useEffect(() => {
    let alive = true, timer = 0, tries = 0;
    const load = () => api.get("search/results/" + result.hash + "/comments")
      .then((x) => {
        if (!alive) return;
        setD(x);
        // Capped: the Kad lookup lives ~45 s, so a stuck flag must not poll
        // for ever.
        if (x.kad_comment_lookup_running && tries++ < 30) timer = setTimeout(load, 2000);
      })
      .catch(() => { if (alive) setD({ count: 0, comments: [] }); });
    load();
    return () => { alive = false; clearTimeout(timer); };
  }, [result.hash, nonce]);

  const running = !!(d && d.kad_comment_lookup_running);
  const list = (d && d.comments) || [];
  const getKad = () => api.post("search/results/" + result.hash + "/comments")
    .then(() => { toast(t("comments_kad_started"), "info"); setNonce((n) => n + 1); })
    .catch((e) => toast(e.code === "amuled_rejected" ? t("comments_kad_error") : terr(e), "error"));

  return html`
    <div class="modal-overlay" onClick=${(e) => { if (e.target === e.currentTarget) onClose(); }}>
      <div class="modal modal-wide">
        <div class="modal-header">
          <h3 title=${result.name}>${result.name}</h3>
        </div>
        <div class="comments-head">
          <span class="comments-count">${tn("comments_count", list.length)}</span>
          <button class="btn btn-sm admin-only" type="button" onClick=${getKad} disabled=${running}>
            <${Icon} name=${running ? "polling" : "kad"} />
            ${running ? t("comments_kad_searching") : t("comments_get_kad")}
          </button>
        </div>
        <${CommentsList} comments=${list} />
        <div class="modal-actions">
          <button class="btn" type="button" onClick=${onClose}>${t("common_close")}</button>
        </div>
      </div>
    </div>`;
}

function field(label, control, cls = "") {
  return html`<div class=${"field " + cls}><label>${label}</label>${control}</div>`;
}

// Search-result download status -> badge, mirroring downloads.js statusBadge.
// "new" (fresh remote hit) shows nothing to keep the common case clean.
function searchStatusBadge(s) {
  if (!s || s === "new") return null;
  const cls = s === "downloaded" ? "downloading" : s === "queued" ? "waiting"
    : (s === "canceled" || s === "queued_canceled") ? "stopped" : "";
  return html`<${Badge} kind=${cls}>${t("search_status_" + s)}<//>`;
}
