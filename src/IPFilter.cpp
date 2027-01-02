//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
// Copyright (c) 2002-2011 Merkur ( devs@emule-project.net / http://www.emule-project.net )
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

#include <wx/stdpaths.h> // Needed for GetDataDir
#include <wx/ffile.h>

#include "DownloadUrl.h" // Needed for DownloadUrlForLog

#include "IPFilter.h"               // Interface declarations.
#include "IPFilterScanner.h"        // Interface for flexer
#include "Preferences.h"            // Needed for thePrefs
#include "amule.h"                  // Needed for theApp
#include "Statistics.h"             // Needed for theStats
#include "HTTPDownload.h"           // Needed for CHTTPDownloadThread
#include "Logger.h"                 // Needed for AddDebugLogLine{C,N}
#include <common/Format.h>          // Needed for CFormat
#include <common/StringFunctions.h> // Needed for CSimpleTokenizer
#include <common/FileFunctions.h>   // Needed for UnpackArchive
#include <common/TextFile.h>        // Needed for CTextFile
#include "ThreadScheduler.h"        // Needed for CThreadScheduler and CThreadTask
#include "ClientList.h"             // Needed for CClientList
#include "ServerList.h"             // Needed for CServerList
#include <common/Macros.h>          // Needed for DEBUG_ONLY()
#include "RangeMap.h"               // Needed for CRangeMap
#include "ServerConnect.h"          // Needed for ConnectToAnyServer()
#include "DownloadQueue.h"          // Needed for theApp->downloadqueue

////////////////////////////////////////////////////////////
// CIPFilterEvent

class CIPFilterEvent;
wxDECLARE_EVENT(MULE_EVT_IPFILTER_LOADED, CIPFilterEvent);

class CIPFilterEvent : public wxEvent
{
public:
	CIPFilterEvent(CIPFilter::RangeIPs rangeIPs,
		CIPFilter::RangeLengths rangeLengths,
		CIPFilter::RangeNames rangeNames,
		CIPFilterIPv6Ranges ipv6Ranges,
		unsigned ipv6AccessLevel)
	: wxEvent(wxID_ANY, MULE_EVT_IPFILTER_LOADED)
	{
		// Physically copy the vectors, this will hopefully resize them back to their needed capacity.
		m_rangeIPs = rangeIPs;
		m_rangeLengths = rangeLengths;
		// This one is usually empty, and should always be swapped, not copied.
		std::swap(m_rangeNames, rangeNames);
		std::swap(m_ipv6Ranges, ipv6Ranges);
		m_ipv6AccessLevel = ipv6AccessLevel;
	}

	/** @see wxEvent::Clone */
	virtual wxEvent *Clone() const { return new CIPFilterEvent(*this); }

	CIPFilter::RangeIPs m_rangeIPs;
	CIPFilter::RangeLengths m_rangeLengths;
	CIPFilter::RangeNames m_rangeNames;
	CIPFilterIPv6Ranges m_ipv6Ranges;
	unsigned m_ipv6AccessLevel;
};

wxDEFINE_EVENT(MULE_EVT_IPFILTER_LOADED, CIPFilterEvent);

typedef void (wxEvtHandler::*MuleIPFilterEventFunction)(CIPFilterEvent &);

#define MuleIPFilterEventHandler(func) wxEVENT_HANDLER_CAST(MuleIPFilterEventFunction, func)

//! Event-handler for completed loading of the ipfilter files.
#define EVT_MULE_IPFILTER_LOADED(func) \
	wx__DECLARE_EVT0(MULE_EVT_IPFILTER_LOADED, MuleIPFilterEventHandler(func))

////////////////////////////////////////////////////////////
// Thread task for loading the ipfilter.dat files.

/**
 * Loads the two ipfilter.dat files, which can take a while on a slow system with a large dat file.
 */
class CIPFilterTask : public CThreadTask
{
public:
	CIPFilterTask(wxEvtHandler *owner)
	: CThreadTask("Load IPFilter", "", ETP_Critical)
	, m_storeDescriptions(false)
	, m_owner(owner)
	{
	}

private:
	void Entry()
	{
		AddLogLineN(_("Loading IP filters 'ipfilter.dat' and 'ipfilter_static.dat'."));
		if (!LoadFromFile(thePrefs::GetConfigDir() + "ipfilter.dat") &&
			thePrefs::UseIPFilterSystem()) {
			// Load from system wide IP filter file
			wxStandardPathsBase &spb(wxStandardPaths::Get());
#ifdef __WINDOWS__
			wxString dataDir(spb.GetPluginsDir());
#elif defined(__WXMAC__)
			wxString dataDir(spb.GetDataDir());
#else
			wxString dataDir(spb.GetDataDir().BeforeLast('/') + "/amule");
#endif
			wxString systemwideFile(JoinPaths(dataDir, "ipfilter.dat"));
			LoadFromFile(systemwideFile);
		}

		LoadFromFile(thePrefs::GetConfigDir() + "ipfilter_static.dat");
		m_ipv6Ranges.Resolve();

		uint8 accessLevel = thePrefs::GetIPFilterLevel();
		uint32 size = m_result.size();
		// Reserve a little more so the vector does not have to resize later: a map
		// range can need storing in several parts. The extra is freed at the end.
		m_rangeIPs.reserve(size + 1000);
		m_rangeLengths.reserve(size + 1000);
		if (m_storeDescriptions) {
			m_rangeNames.reserve(size + 1000);
		}
		for (IPMap::iterator it = m_result.begin(); it != m_result.end(); ++it) {
			if (it->AccessLevel < accessLevel) {
				// Range "length" is included-end minus start, so length - 1.
				// Encoded as 0 - 0x7fff for itself, and 0x8000 - 0xffff for 0xfff -
				// 0x07ffffff: remove the msb, shift left 12 bits, add 0xfff, which
				// covers 8 consecutive class A nets. Larger ranges, and theoretical
				// ones with uneven ends, have to be split.
				uint32 startIP = it.keyStart();
				uint32 realLength = it.keyEnd() - it.keyStart() + 1;
#ifdef __DEBUG__
				std::string *descp = 0;
#endif
				while (realLength) {
					m_rangeIPs.push_back(startIP);
					uint32 curLength = realLength;
					uint16 pushLength;
					if (realLength <= 0x8000) {
						pushLength = realLength - 1;
					} else {
						if (curLength >= 0x08000000) {
							// range to big, limit
							curLength = 0x08000000;
						} else {
							// cut off LSBs
							curLength &= 0x07FFF000;
						}
						pushLength = ((curLength - 1) >> 12) | 0x8000;
					}
					m_rangeLengths.push_back(pushLength);
#ifdef __DEBUG__
					if (m_storeDescriptions) {
						// std::string has no ref counting, so swap it. It
						// is used because it needs half the space of a
						// wxString with wide chars.
						if (descp) {
							// we split the range so we have to duplicate it
							m_rangeNames.push_back(*descp);
						} else {
							// push back empty string and swap
							m_rangeNames.push_back(std::string());
							descp = &*m_rangeNames.rbegin();
							std::swap(*descp, it->Description);
						}
					}
#endif
					realLength -= curLength;
					startIP += curLength;
				}
			}
		}
		// The numbers usually differ: ranges not blocked because of their level are
		// not added to the table, and some map ranges have to be split for it.
		AddDebugLogLineN(logIPFilter,
			CFormat("Ranges in map: %d  blocked ranges in table: %d") % size % m_rangeIPs.size());

		CIPFilterEvent evt(
			m_rangeIPs, m_rangeLengths, m_rangeNames, std::move(m_ipv6Ranges), accessLevel);
		wxQueueEvent(m_owner, (evt).Clone());
	}

	/**
	 * Holds the range data in the rangemap.
	 */
	struct rangeObject
	{
		bool operator==(const rangeObject &other) const { return AccessLevel == other.AccessLevel; }

// Since descriptions are only used for debugging messages, there
// is no need to keep them in memory when running a non-debug build.
#ifdef __DEBUG__
		//! Contains the user-description of the range.
		std::string Description;
#endif

		//! The AccessLevel for this filter.
		uint8 AccessLevel;
	};

	//! The is the type of map used to store the IPs.
	typedef CRangeMap<rangeObject, uint32> IPMap;

	bool m_storeDescriptions;

	// the generated filter
	CIPFilter::RangeIPs m_rangeIPs;
	CIPFilter::RangeLengths m_rangeLengths;
	CIPFilter::RangeNames m_rangeNames;
	CIPFilterIPv6Ranges m_ipv6Ranges;

	wxEvtHandler *m_owner;
	// temporary map for filter generation
	IPMap m_result;

	/**
	 * Inserts the range [@a IPStart, @a IPEnd] into the IPMap with @a AccessLevel and @a
	 * Description, returning whether it was added. An invalid range -- an AccessLevel outside
	 * 0..255, or IPEnd < IPStart -- is discarded.
	 */
	bool AddIPRange(uint32 IPStart, uint32 IPEnd, uint16 AccessLevel, const char *DEBUG_ONLY(Description))
	{
		if (AccessLevel < 256) {
			if (IPStart <= IPEnd) {
				rangeObject item;
				item.AccessLevel = AccessLevel;
#ifdef __DEBUG__
				if (m_storeDescriptions) {
					item.Description = Description;
				}
#endif

				m_result.insert(IPStart, IPEnd, item);

				return true;
			}
		}

		return false;
	}

	/**
	 * Loads an IP list from @a file, text or zip. Returns whether the file was loaded.
	 */
	int LoadFromFile(const wxString &file)
	{
		const CPath path = CPath(file);

		if (!path.FileExists() || TestDestroy()) {
			return 0;
		}

		// An empty file is a valid "no ranges" list -- a user who cleared it, or an auto-
		// update that has not populated it yet -- so treat it as 0 ranges rather than
		// letting the format detector report "unknown format" (issue #580).
		if (path.GetFileSize() == 0) {
			return 0;
		}

#ifdef __DEBUG__
		m_storeDescriptions = theLogger.IsEnabled(logIPFilter);
#endif

		const char *ipfilter_files[] = { "ipfilter.dat", "guardian.p2p", "guarding.p2p", NULL };

		if (UnpackArchive(path, ipfilter_files).second != EFT_Text) {
			AddLogErrorC(CFormat(_("Failed to load ipfilter.dat file '%s', unknown format "
					       "encountered.")) %
				     file);
			return 0;
		}

		int filtercount = 0;
		yyip_Bad = 0;
		wxFFile readFile;
		if (readFile.Open(path.GetRaw())) {
			yyip_Line = 1;
			yyiprestart(readFile.fp());
			uint32 IPStart = 0;
			uint32 IPEnd = 0;
			uint32 IPAccessLevel = 0;
			char *IPDescription;
#ifdef __DEBUG__
			uint64 time1 = GetTickCount64();
#endif
			CNetworkAddress ipv6Network;
			uint32 ipv6Prefix = 0;
			CNetworkAddress ipv6Last;
			int token;
			while ((token = yyiplex(IPStart,
					IPEnd,
					IPAccessLevel,
					IPDescription,
					ipv6Network,
					ipv6Prefix,
					ipv6Last))) {
				if (token == 2) {
					if (m_ipv6Ranges.Append(ipv6Network, ipv6Prefix, IPAccessLevel)) {
						filtercount++;
					}
				} else if (token == 3) {
					if (m_ipv6Ranges.AppendRange(ipv6Network, ipv6Last, IPAccessLevel)) {
						filtercount++;
					}
				} else {
					AddIPRange(IPStart, IPEnd, IPAccessLevel, IPDescription);
					filtercount++;
				}
			}
#ifdef __DEBUG__
			uint64 time2 = GetTickCount64();
			AddDebugLogLineN(
				logIPFilter, CFormat("time for lexer: %.3f") % ((time2 - time1) / 1000.0));
#endif
		} else {
			AddLogErrorC(
				CFormat(_("Failed to load ipfilter.dat file '%s', could not open file.")) %
				file);
			return 0;
		}

		wxString msg = CFormat(wxPLURAL("Loaded %u IP-range from '%s'.",
				       "Loaded %u IP-ranges from '%s'.",
				       filtercount)) %
			       filtercount % file;
		if (yyip_Bad) {
			msg << " "
			    << (CFormat(wxPLURAL("%u malformed line was discarded.",
					"%u malformed lines were discarded.",
					yyip_Bad)) %
				       yyip_Bad);
		}
		AddLogLineN(msg);

		return filtercount;
	}
};

////////////////////////////////////////////////////////////
// CIPFilter

wxBEGIN_EVENT_TABLE(CIPFilter, wxEvtHandler)
	EVT_MULE_IPFILTER_LOADED(CIPFilter::OnIPFilterEvent)
wxEND_EVENT_TABLE()

/**
 * Creates a text file containing the specified text, but only if the file does not already exist.
 */
static bool CreateDummyFile(const wxString &filename, const wxString &text)
{
	if (!wxFileExists(filename)) {
		CTextFile file;

		if (file.Open(filename, CTextFile::write)) {
			file.WriteLine(text);
			return true;
		}
	}
	return false;
}

CIPFilter::CIPFilter()
: m_ready(false)
, m_startKADWhenReady(false)
, m_connectToAnyServerWhenReady(false)
{
	// Setup dummy files for the curious user.
	const wxString normalDat = thePrefs::GetConfigDir() + "ipfilter.dat";
	const wxString normalMsg = wxString()
				   << "# This file is used by aMule to store ipfilter lists downloaded\n"
				   << "# through the auto-update functionality. Do not save ipfilter-\n"
				   << "# ranges here that should not be overwritten by aMule.\n";

	if (CreateDummyFile(normalDat, normalMsg)) {
		// redownload if user deleted file
		thePrefs::SetLastHTTPDownloadURL(HTTP_IPFilter, "");
	}

	const wxString staticDat = thePrefs::GetConfigDir() + "ipfilter_static.dat";
	const wxString staticMsg = wxString()
				   << "# This file is used to store ipfilter-ranges that should\n"
				   << "# not be overwritten by aMule. If you wish to keep a custom\n"
				   << "# set of ipfilter-ranges that take precedence over ipfilter-\n"
				   << "# ranges acquired through the auto-update functionality, then\n"
				   << "# place them in this file. aMule will not change this file.";

	CreateDummyFile(staticDat, staticMsg);

	// First load currently available filter, so network connect is possible right after
	// (in case filter download takes some time).
	Reload();
	// Check if update should be done only after that.
	m_updateAfterLoading = thePrefs::IPFilterAutoLoad() && !thePrefs::IPFilterURL().IsEmpty();
}

void CIPFilter::Reload()
{
	// We keep the current filter till the new one has been loaded.
	CThreadScheduler::AddTask(new CIPFilterTask(this));
}

uint32 CIPFilter::BanCount() const
{
	wxMutexLocker lock(m_mutex);

	return m_rangeIPs.size() + m_ipv6Ranges.BanCount(m_ipv6AccessLevel);
}

bool CIPFilter::IsFiltered(uint32 IPTest, bool isServer)
{
	if ((!thePrefs::IsFilteringClients() && !isServer) || (!thePrefs::IsFilteringServers() && isServer)) {
		return false;
	}
	if (!m_ready) {
		// Somebody connected before we even started the networks.
		// Filter is not up yet, so block him.
		AddDebugLogLineN(logIPFilter,
			CFormat("Filtered IP %s because filter isn't ready yet.") % Uint32toStringIP(IPTest));
		if (isServer) {
			theStats::AddFilteredServer();
		} else {
			theStats::AddFilteredClient();
		}
		return true;
	}
	wxMutexLocker lock(m_mutex);
	// The IP needs to be in host order
	uint32 ip = wxUINT32_SWAP_ALWAYS(IPTest);
	int imin = 0;
	int imax = m_rangeIPs.size() - 1;
	int i;
	bool found = false;
	while (imin <= imax) {
		i = (imin + imax) / 2;
		uint32 curIP = m_rangeIPs[i];
		if (curIP <= ip) {
			uint32 curLength = m_rangeLengths[i];
			if (curLength >= 0x8000) {
				curLength = ((curLength & 0x7fff) << 12) + 0xfff;
			}
			if (curIP + curLength >= ip) {
				found = true;
				break;
			}
		}
		if (curIP > ip) {
			imax = i - 1;
		} else {
			imin = i + 1;
		}
	}
	if (found) {
		AddDebugLogLineN(logIPFilter,
			CFormat("Filtered IP %s%s") % Uint32toStringIP(IPTest) %
				(i < (int)m_rangeNames.size()
						? (" (" + wxString(char2unicode(m_rangeNames[i].c_str())) +
							  ")")
						: wxString("")));
		if (isServer) {
			theStats::AddFilteredServer();
		} else {
			theStats::AddFilteredClient();
		}
		return true;
	}
	return false;
}

bool CIPFilter::IsFiltered(const CNetworkAddress &address, bool isServer)
{
	uint32 ipv4;
	if (address.ToIPv4NetworkOrder(ipv4)) {
		return IsFiltered(ipv4, isServer);
	}
	if ((!thePrefs::IsFilteringClients() && !isServer) || (!thePrefs::IsFilteringServers() && isServer)) {
		return false;
	}
	// Before the lock: the IPv4 check takes it too.
	uint32 tunnelled = 0;
	if (address.TunnelledIPv4NetworkOrder(tunnelled) && IsFiltered(tunnelled, isServer)) {
		return true;
	}
	wxMutexLocker lock(m_mutex);
	// An address we cannot read counts as filtered: a security check that cannot run must refuse.
	if (address.IsAbsent() || !m_ready || m_ipv6Ranges.IsFiltered(address, m_ipv6AccessLevel)) {
		AddDebugLogLineN(logIPFilter, CFormat("Filtered IP %s") % address.ToWxString());
		if (isServer) {
			theStats::AddFilteredServer();
		} else {
			theStats::AddFilteredClient();
		}
		return true;
	}
	return false;
}

void CIPFilter::Update(const wxString &strURL, bool showDialog)
{
	if (!strURL.IsEmpty()) {
		m_URL = strURL;
		// "Update from this URL" and "remember this URL" are one action, as they already
		// are for the ed2k server list and the Kad node list. It belongs here rather than
		// in the EC handler because this function is the single funnel for every caller --
		// the EC op, the Preferences "Update now" button and the startup auto-update.
		// Without it a URL used for a manual update is forgotten and the next auto-update
		// falls back to the old one.
		//
		// Assign from m_URL, not strURL: the auto-update path hands us
		// thePrefs::IPFilterURL() itself, so that would be a self-assignment.
		thePrefs::SetIPFilterURL(m_URL);

		wxString filename = thePrefs::GetConfigDir() + "ipfilter.download";
		wxString oldfilename = thePrefs::GetConfigDir() + "ipfilter.dat";
		CHTTPDownloadThread *downloader = new CHTTPDownloadThread(
			m_URL, filename, oldfilename, HTTP_IPFilter, showDialog, true);

		downloader->Create();
		downloader->Run();
	}
}

void CIPFilter::DownloadFinished(uint32 result)
{
	wxString datName = "ipfilter.dat";
	if (result == HTTP_Success) {
		wxString newDat = thePrefs::GetConfigDir() + "ipfilter.download";
		wxString oldDat = thePrefs::GetConfigDir() + datName;

		wxString detail;
		if (!CPath::ReplaceEntry(CPath(newDat), CPath(oldDat), &detail)) {
			AddLogErrorC(CFormat(_("Failed to replace %s file, aborting update: %s")) % datName %
				     detail);
			result = HTTP_Error;
		} else {
			AddLogLineN(CFormat(_("Successfully updated %s")) % datName);
		}
		// cppcheck-suppress duplicateBranch
	} else if (result == HTTP_Skipped) {
		AddLogLineN(
			CFormat(_("Skipped download of %s, because requested file is not newer.")) % datName);
	} else {
		AddLogWarningC(
			CFormat(_("Failed to download %s from %s")) % datName % DownloadUrlForLog(m_URL));
	}

	if (result == HTTP_Success) {
		Reload();
	}
}

void CIPFilter::OnIPFilterEvent(CIPFilterEvent &evt)
{
	{
		wxMutexLocker lock(m_mutex);
		std::swap(m_rangeIPs, evt.m_rangeIPs);
		std::swap(m_rangeLengths, evt.m_rangeLengths);
		std::swap(m_rangeNames, evt.m_rangeNames);
		std::swap(m_ipv6Ranges, evt.m_ipv6Ranges);
		m_ipv6AccessLevel = evt.m_ipv6AccessLevel;
		m_ready = true;
	}
	if (theApp->IsOnShutDown()) {
		return;
	}
	AddLogLineN(_("IP filter is ready"));

	if (thePrefs::IsFilteringClients()) {
		theApp->clientlist->FilterQueues();
	}
	if (thePrefs::IsFilteringServers()) {
		theApp->serverlist->FilterServers();
	}
	StartPendingNetworks();
	theApp->ShowConnectionState(true); // refresh connection status
	if (thePrefs::GetSrcSeedsOn()) {
		theApp->downloadqueue->LoadSourceSeeds();
	}
	if (m_updateAfterLoading) {
		m_updateAfterLoading = false;
		Update(thePrefs::IPFilterURL());
	}
}

void CIPFilter::StartPendingNetworks()
{
	if (!m_ready) {
		// OnIPFilterEvent runs this again once loading finishes.
		return;
	}
	if (m_connectToAnyServerWhenReady && theApp->serverconnect->IsConnected() &&
		!theApp->serverconnect->IsLowID()) {
		// The user connected meanwhile. Only a LowID gains from another login.
		m_connectToAnyServerWhenReady = false;
	}
	if (!m_connectToAnyServerWhenReady && !m_startKADWhenReady) {
		return;
	}
	// A server checks the port at login, and only some can check it again, so map first. The core
	// timer runs this again.
	if (theApp->UPnPDiscoveryPending()) {
		return;
	}
	if (m_connectToAnyServerWhenReady && theApp->serverconnect->RecheckPortInsteadOfLogin()) {
		m_connectToAnyServerWhenReady = false;
		if (!m_startKADWhenReady) {
			return;
		}
	}
	AddLogLineC(_("Connecting"));
	if (m_connectToAnyServerWhenReady) {
		m_connectToAnyServerWhenReady = false;
		theApp->serverconnect->ConnectToAnyServer();
	}
	if (m_startKADWhenReady) {
		m_startKADWhenReady = false;
		theApp->StartKad();
	}
	// Called from startup as well as from the handler, where the
	// unconditional refresh below covers only the filtering above it.
	theApp->ShowConnectionState(true);
}

// File_checked_for_headers
