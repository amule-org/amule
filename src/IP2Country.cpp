//
// This file is part of the aMule Project.
//
// Copyright (c) 2004-2011 Marcelo Roberto Jimenez ( phoenix@amule.org )
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
//
// Any parts of this program derived from the xMule, lMule or eMule project,
// or contributed by third-party developers are copyrighted by their
// respective authors.
//
// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation; either version 2 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program; if not, write to the Free Software
// Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301, USA
//

#include "config.h" // Needed for ENABLE_IP2COUNTRY

#ifdef ENABLE_IP2COUNTRY

#include "Preferences.h" // For thePrefs
#include "CFile.h"       // For CPath
#include "DownloadUrl.h" // Needed for DownloadUrlForLog
#include "HTTPDownload.h"
#include "Logger.h"               // For AddLogLineM()
#include <common/Format.h>        // For CFormat()
#include "common/FileFunctions.h" // For UnpackArchive

#include <wx/intl.h>

#include <ctime>

#include "IP2Country.h"

#include "NetworkFunctions.h" // Uint32toStringIP
#include "geoip/MaxMindDBDatabase.h"

static uint64_t ScheduleNow()
{
	return static_cast<uint64_t>(time(nullptr));
}

CIP2Country::CIP2Country(const wxString &configDir)
: m_db(new CMaxMindDBDatabase())
, m_updateSchedule(ScheduleNow())
, m_TriedPreviousMonth(false)
, m_ManualUpdate(false)
{
	m_DataBaseName = "geoip.mmdb";
	m_DataBasePath = configDir + m_DataBaseName;

	// One-shot migration: the v2.x file lived at GeoLite2-Country.mmdb. If that exists and the
	// canonical geoip.mmdb does not, move it across so an upgrading user does not silently lose
	// flag display; if both exist, leave each alone.
	const wxString legacyPath = configDir + "GeoLite2-Country.mmdb";
	if (CPath::FileExists(legacyPath) && !CPath::FileExists(m_DataBasePath)) {
		if (wxRenameFile(legacyPath, m_DataBasePath)) {
			AddLogLineN(
				CFormat(_("Migrated existing GeoLite2-Country.mmdb to %s")) % m_DataBasePath);
		}
	}
}

bool CIP2Country::IsEnabled()
{
	return m_db && m_db->IsOpen();
}

void CIP2Country::Enable(bool showProgress)
{
	// Disable() clears the cache, so no separate invalidation here.
	Disable();

	if (!CPath::FileExists(m_DataBasePath)) {
		Update(false, showProgress);
		return;
	}

	m_db->Open(m_DataBasePath);

	// The Update() above is only reached when the file is MISSING, so a geoip.mmdb that exists
	// but will not open (corrupt, or a legacy libGeoIP .dat) blocks its own replacement.
	// Discard it and the next start takes the missing-file path. No Update() from here:
	// DownloadFinished() calls Enable(), so retrying an unreadable file would loop forever.
	if (!m_db->IsOpen()) {
		AddLogWarningC(CFormat(_("%s is not a readable MaxMindDB file - discarding it. "
					 "A fresh copy will be downloaded on the next start, or now via "
					 "Preferences -> IP2Country -> 'Update now'.")) %
			       m_DataBaseName);
		wxRemoveFile(m_DataBasePath);
		return;
	}

	// One-shot backfill: files written by builds older than the source-aware prefs have no
	// LoadedSource recorded, leaving the prefs status line without attribution. Best-effort
	// guess: attribute the existing file to the configured source, which "Update now"
	// overwrites with the real one.
	if (thePrefs::GetGeoIPLoadedSource().IsEmpty()) {
		thePrefs::SetGeoIPLoadedSource(thePrefs::GetGeoIPSource());
	}
}

void CIP2Country::Update(bool manualUpdate, bool showProgress)
{
	if (m_downloading) {
		// Two downloads would write the same .download file. Let the running one
		// report a manual request's failure.
		m_ManualUpdate = m_ManualUpdate || manualUpdate;
		return;
	}
	m_updateSchedule.RecordAttempt(ScheduleNow());
	m_TriedPreviousMonth = false;
	m_ManualUpdate = manualUpdate;
	m_showProgress = showProgress;
	StartDownload(0);
}

void CIP2Country::Process()
{
	if (m_updateSchedule.IsDue(ScheduleNow(),
		    thePrefs::IsGeoIPEnabled(),
		    thePrefs::IsGeoIPAutoUpdate(),
		    m_downloading)) {
		Update(false, false);
	}
}

void CIP2Country::StartDownload(int monthOffset)
{
	const wxString url = thePrefs::GetGeoIPResolvedDownloadUrl(monthOffset);
	if (url.IsEmpty()) {
		wxString msg;
		switch (thePrefs::GetGeoIPSource()) {
		case CPreferences::GeoIPSourceMaxMind:
			msg = _("IP2Country: MaxMind selected as the GeoIP source but no License Key "
				"configured. Open Preferences -> IP2Country, paste your free MaxMind "
				"License Key and click 'Update now'.");
			break;
		case CPreferences::GeoIPSourceCustom:
			msg = _("IP2Country: Custom URL selected as the GeoIP source but no URL "
				"configured. Open Preferences -> IP2Country and supply a URL that "
				"points to an .mmdb (or .gz / .tar.gz containing one).");
			break;
		default:
			msg = _("IP2Country: failed to resolve a GeoIP download URL.");
			break;
		}
		AddLogWarningC(msg);
		if (m_ManualUpdate) {
			NotifyUpdateFailed(msg);
		}
		m_ManualUpdate = false;
		m_downloading = false;
		m_lastResult = msg;
		return;
	}
	AddLogLineN(CFormat(_("Download new %s from %s")) % m_DataBaseName % DownloadUrlForLog(url));
	m_downloading = true;
	// Scheduled updates honour If-Modified-Since. "Update now" always downloads, so it can
	// replace a bad file the server reports as unchanged.
	CHTTPDownloadThread *downloader = new CHTTPDownloadThread(url,
		m_DataBasePath + ".download",
		m_DataBasePath,
		HTTP_GeoIP,
		m_showProgress,
		!m_ManualUpdate);
	downloader->Create();
	downloader->Run();
}

void CIP2Country::Disable()
{
	InvalidateCountryCache();
	if (m_db) {
		m_db->Close();
	}
}

void CIP2Country::DownloadFinished(uint32 result)
{
	// Snapshot and clear the manual flag up front, so an early return below cannot
	// leave it set for the next StartDownload.
	const bool manual = m_ManualUpdate;
	m_ManualUpdate = false;
	// The download finished; the DB-IP early-month retry below re-arms this.
	m_downloading = false;

	if (result == HTTP_Success) {
		wxString newDat = m_DataBasePath + ".download";

		// MaxMind ships GeoLite2-Country_<date>/GeoLite2-Country.mmdb inside a .tar.gz.
		const char *geoip_files[] = { "*.mmdb", nullptr };

		if (UnpackArchive(CPath(newDat), geoip_files).second == EFT_Error) {
			const wxString msg =
				CFormat(_("Download of %s file failed, aborting update.")) % m_DataBaseName;
			AddLogWarningC(msg);
			m_lastResult = msg;
			wxRemoveFile(newDat);
			if (manual) {
				NotifyUpdateFailed(msg);
			}
			return;
		}

		if (!m_db->Replace(newDat, m_DataBasePath)) {
			const wxString msg = CFormat(_("Error updating %s")) % m_DataBaseName;
			AddLogErrorC(msg);
			m_lastResult = msg;
			wxRemoveFile(newDat);
			if (manual) {
				NotifyUpdateFailed(msg);
			}
			return;
		}

		InvalidateCountryCache();
		const wxString msg = CFormat(_("Successfully updated %s")) % m_DataBaseName;
		AddLogLineN(msg);
		m_lastResult = msg;
		// Record which source actually wrote the file, so the prefs status line
		// attributes it correctly even after the user flips the source dropdown to
		// a provider they have not downloaded from yet.
		thePrefs::SetGeoIPLoadedSource(thePrefs::GetGeoIPSource());
	} else if (result == HTTP_Skipped) {
		const wxString msg =
			CFormat(_("Skipped download of %s, because requested file is not newer.")) %
			m_DataBaseName;
		AddLogLineN(msg);
		m_lastResult = msg;
	} else {
		// DB-IP early-month fallback: the new month's file frequently 404s for the first
		// few days while DB-IP publishes it. Retry once with monthOffset=-1 so the
		// previous, definitely published month carries the user through the gap. MaxMind /
		// Custom URLs are not month-templated, so the fallback is gated on source. Re-arm
		// the manual flag so the retry's outcome still surfaces a popup; it was cleared
		// only as a one-shot guard.
		if (thePrefs::GetGeoIPSource() == CPreferences::GeoIPSourceDBIP && !m_TriedPreviousMonth) {
			m_TriedPreviousMonth = true;
			m_ManualUpdate = manual;
			AddLogLineN(_("DB-IP download failed for the current month - retrying with "
				      "the previous month's URL."));
			StartDownload(-1);
			return;
		}
		const wxString msg = CFormat(_("Failed to download %s from %s")) % m_DataBaseName %
				     DownloadUrlForLog(thePrefs::GetGeoIPResolvedDownloadUrl(
					     m_TriedPreviousMonth ? -1 : 0));
		AddLogWarningC(msg);
		m_lastResult = msg;
		if (manual) {
			NotifyUpdateFailed(msg);
		}
		// The preference stays on: IsEnabled() is already false with no database, and
		// the next start or 'Update now' tries again.
	}
}

CIP2Country::~CIP2Country()
{
	Disable();
	delete m_db;
}

wxString CIP2Country::GetCountryCode(const wxString &ip)
{
	if (!IsEnabled()) {
		return wxEmptyString;
	}
	return m_db->GetCountryCode(ip);
}

const wxString &CIP2Country::GetCountryCode(uint32 ip)
{
	static const wxString empty;
	if (!IsEnabled()) {
		// Not cached: a disabled resolver has no answer to memoise, and caching the empty
		// string here would need the enable path to invalidate anyway. Cheap enough --
		// IsEnabled() is two pointer reads.
		return empty;
	}
	const std::unordered_map<uint32, wxString>::const_iterator it = m_countryCache.find(ip);
	if (it != m_countryCache.end()) {
		return it->second;
	}
	if (m_countryCache.size() >= kMaxCountryCacheEntries) {
		m_countryCache.clear();
	}
	// Only now is the string form needed; Uint32toStringIP allocates.
	return m_countryCache.emplace(ip, m_db->GetCountryCode(Uint32toStringIP(ip))).first->second;
}

void CIP2Country::InvalidateCountryCache()
{
	m_countryCache.clear();
}

void CIP2Country::NotifyUpdateFailed(const wxString &msg)
{
	if (m_updateFailedNotifier) {
		m_updateFailedNotifier(msg);
	}
}

#else

#include "IP2Country.h"

CIP2Country::CIP2Country(const wxString &)
{
	m_db = NULL;
}

CIP2Country::~CIP2Country() {}
void CIP2Country::Enable(bool) {}
void CIP2Country::Disable() {}
void CIP2Country::InvalidateCountryCache() {}

const wxString &CIP2Country::GetCountryCode(uint32)
{
	static const wxString empty;
	return empty;
}
void CIP2Country::Update(bool, bool) {}
void CIP2Country::Process() {}
void CIP2Country::DownloadFinished(uint32) {}
void CIP2Country::StartDownload(int) {}
void CIP2Country::NotifyUpdateFailed(const wxString &) {}
bool CIP2Country::IsEnabled()
{
	return false;
}

wxString CIP2Country::GetCountryCode(const wxString &)
{
	return wxEmptyString;
}

#endif // ENABLE_IP2COUNTRY
