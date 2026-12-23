// About view: application info from GET /api/v1/version (versions + daemon
// update-availability), plus static project links and license. Shows the
// mismatch/update message here; app.js only flags it with a nav dot.

import { api } from "../api.js";
import { html, useState, useEffect } from "../dom.js";
import { Placeholder, toast } from "../components.js";
import { t, terr } from "../i18n.js";
import { Icon } from "../icons.js";

const LINKS = [
  { key: "about_website", href: "https://amule-org.github.io", text: "amule-org.github.io" },
  { key: "about_source", href: "https://github.com/amule-org/amule", text: "github.com/amule-org/amule" },
  { key: "about_license", href: "https://www.gnu.org/licenses/old-licenses/gpl-2.0.html", text: "GPL-2.0-or-later" },
  { key: "about_license_texts", href: "licenses.txt", text: "licenses.txt" },
  // CC BY 4.0 requires the credit wherever the flags it drives are shown.
  { key: "about_country_data", href: "https://db-ip.com", text: "DB-IP.com (CC BY 4.0)" },
];

export default function About() {
  const [info, setInfo] = useState(null);
  const [err, setErr] = useState("");
  const [checking, setChecking] = useState(false);

  const load = () => api.get("version")
    .then((v) => setInfo(v))
    .catch((e) => setErr(terr(e) || t("about_load_error")));

  useEffect(() => {
    let alive = true;
    api.get("version")
      .then((v) => { if (alive) setInfo(v); })
      .catch((e) => { if (alive) setErr(terr(e) || t("about_load_error")); });
    return () => { alive = false; };
  }, []);

  // The daemon runs the check asynchronously; re-fetch /version shortly after
  // it accepts (202) so the panel reflects the fresh result.
  const checkNow = async () => {
    setChecking(true);
    try {
      await api.post("version/check");
      toast(t("about_update_check_started"), "success");
      setTimeout(() => load().finally(() => setChecking(false)), 2000);
    } catch (e) {
      toast(terr(e) || t("about_load_error"), "error");
      setChecking(false);
    }
  };

  if (err) return html`<${Placeholder} kind="error">${err}<//>`;
  if (!info) return html`<${Placeholder} kind="loading">${t("app_loading")}<//>`;

  const daemon = info.daemon_version || t("about_daemon_disconnected");
  const u = info.update || {};
  const mismatch = info.daemon_version && info.amuleapi_version !== info.daemon_version;
  const updateAvailable = u.check_enabled && u.available === true;

  return html`
    ${updateAvailable ? html`
    <div class="card about-alert update" role="alert">
      <${Icon} name="downloads" size=${18} />
      <span>${t("app_update_banner", { version: u.latest_version })}</span>
    </div>` : null}
    ${mismatch ? html`
    <div class="card about-alert" role="alert">
      <${Icon} name="warning" size=${18} />
      <span>${t("about_version_mismatch", { ui: info.amuleapi_version, daemon: info.daemon_version })}</span>
    </div>` : null}
    <div class="card">
      <h3>aMule Web</h3>
      <div class="form-grid form-grid-2">
        <div class="field"><label>${t("about_amuleapi_version")}</label><span>${info.amuleapi_version}</span></div>
        <div class="field"><label>${t("about_daemon_version")}</label><span>${daemon}</span></div>
        <div class="field"><label>${t("about_api_version")}</label><span>${info.api_version}</span></div>
      </div>
    </div>
    ${u.check_enabled ? html`
    <div class="card">
      <h3>${t("about_update_section")}</h3>
      <div class="form-grid form-grid-2">
        <div class="field">
          <label>${t("about_update_status")}</label>
          <span class=${"update-status" + (u.available ? " available" : "")}>
            ${!u.checked ? t("about_update_not_checked")
              : u.available ? t("about_update_available") : t("about_update_uptodate")}
          </span>
        </div>
        ${u.checked && u.latest_version ? html`
        <div class="field"><label>${t("about_update_latest")}</label><span>${u.latest_version}</span></div>` : null}
        ${u.last_checked_at ? html`
        <div class="field">
          <label>${t("about_update_last_checked")}</label>
          <span>${new Date(u.last_checked_at * 1000).toLocaleString()}</span>
        </div>` : null}
      </div>
      <div class="toolbar update-actions">
        <button class="btn admin-only" disabled=${checking} onClick=${checkNow}>
          <${Icon} name="polling" size=${16} />
          ${checking ? t("about_update_checking") : t("about_update_check_now")}
        </button>
      </div>
    </div>` : null}
    <div class="card">
      <div class="form-grid form-grid-2">
        ${LINKS.map((l) => html`
          <div class="field">
            <label>${t(l.key)}</label>
            <a href=${l.href} target="_blank" rel="noopener">${l.text}</a>
          </div>`)}
      </div>
    </div>`;
}
