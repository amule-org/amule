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

#include <wx/wx.h>
#include "Preferences.h"
#include "AdvertisedIPv6.h"
#include "ECClientPassword.h"
#include "libs/ec/cpp/ECSRPConfig.h"
#include "ServerListSources.h"
#include "KadCallbackPolicy.h" // Needed for KAD_SOURCE_PUBLISH_SLOTS
#include <wx/file.h>

#include <protocol/ed2k/Constants.h>
#include <common/Constants.h>
#include <common/DataFileVersion.h>
#include <common/Path.h> // Needed for StripSeparators (path-mapping prefixes)
#include <common/StringFunctions.h>

#include <wx/config.h>
#include <wx/dir.h>
#include <wx/stdpaths.h>
#include <wx/stopwatch.h>

#include "amule.h"
#include "FileArea.h" // Needed to push MMapEnabled into CFileArea
#include "config.h"   // Needed for PACKAGE_STRING

#include "CFile.h"
#include <common/FileFunctions.h> // CDirIterator for recursive-root walk
#include <common/MD5Sum.h>
#include <set>
#include "Logger.h"
#include <common/Format.h>   // Needed for CFormat
#include <common/TextFile.h> // Needed for CTextFile
#include <wx/filename.h>     // Needed for wxFileName::IsAbsolute in LoadAllowedRemoteDirRoots
#include <common/ClientVersion.h>

#include "UserEvents.h"

#ifndef AMULE_DAEMON
#include <wx/translation.h> // Needed for wxTranslations
#include <wx/valgen.h>
#include "LanguageList.h"
#include "muuli_wdr.h"
#include "StatisticsDlg.h"
#include "MuleColour.h"
#include <vector> // Needed for the language picker's entry list
#ifdef ENABLE_IPV6
#include "AddressFamilyPolicy.h" // Needed for FamiliesFromSetting (Cfg_AddressFamilies)
#endif
#endif

#ifndef CLIENT_GUI
#include "RandomFunctions.h"
#include "UserHash.h"
#include "PlatformSpecific.h" // Needed for PlatformSpecific::GetMaxConnections()
#include "SharedFileList.h"   // Needed for theApp->sharedfiles->Reload()
#include "MediaProbe.h"       // Needed for MediaProbe::DetectedPath
#endif

// Needed for IP filtering prefs
#include "ClientList.h"
#include "ServerList.h"
#include "GuiEvents.h"

#define DEFAULT_TCP_PORT 4662
#define DEFAULT_UDP_PORT 4672

// Static variables
unsigned long CPreferences::s_colors[cntStatColors];
unsigned long CPreferences::s_colors_ref[cntStatColors];

CPreferences::CFGMap CPreferences::s_CfgList;
CPreferences::CFGList CPreferences::s_MiscList;

wxString CPreferences::s_configDir;
bool CPreferences::s_firstRun = false;
bool CPreferences::s_firstRunWizardDone = false;

/* Proxy */
CProxyData CPreferences::s_ProxyData;

/* The rest, organize it! */
wxString CPreferences::s_nick;
uint32 CPreferences::s_maxupload;
uint32 CPreferences::s_maxdownload;
uint32 CPreferences::s_slotallocation;
bool CPreferences::s_extraUploadSlots;
wxString CPreferences::s_Addr;
wxString CPreferences::s_NetworkInterface;
#ifdef ENABLE_IPV6
long CPreferences::s_addressFamiliesSetting;
int CPreferences::s_advertiseIPv6Mode = static_cast<int>(EIPv6AdvertisingMode::Verified);
#ifdef CLIENT_GUI
bool CPreferences::s_addressFamiliesTagSupported = false;
#endif
#endif
uint16 CPreferences::s_port;
uint16 CPreferences::s_udpport;
bool CPreferences::s_UDPEnable;
uint16 CPreferences::s_maxconnections;
bool CPreferences::s_reconnect;
bool CPreferences::s_autoconnect;
bool CPreferences::s_autoconnectstaticonly;
bool CPreferences::s_UPnPEnabled;
bool CPreferences::s_UPnPECEnabled;
uint16 CPreferences::s_UPnPTCPPort;
bool CPreferences::s_UPnPAvailable = false;
bool CPreferences::s_PCPAvailable = false;
bool CPreferences::s_natTUtpAvailable = false;
bool CPreferences::s_natTQuicAvailable = false;
bool CPreferences::s_autoserverlist;
bool CPreferences::s_deadserver;
CPath CPreferences::s_incomingdir;
CPath CPreferences::s_tempdir;
bool CPreferences::s_ICH;
uint32 CPreferences::s_sharedFileReverifyDays;
uint8 CPreferences::s_depth3D;
bool CPreferences::s_scorsystem;
bool CPreferences::s_hideonclose;
bool CPreferences::s_appimageIntegrationDeclined;
bool CPreferences::s_mintotray;
bool CPreferences::s_notify;
bool CPreferences::s_rememberSearchHistory;
bool CPreferences::s_trayiconenabled;
bool CPreferences::s_addnewfilespaused;
bool CPreferences::s_addserversfromserver;
bool CPreferences::s_addserversfromclient;
uint16 CPreferences::s_maxsourceperfile;
uint16 CPreferences::s_trafficOMeterInterval;
uint16 CPreferences::s_statsInterval;
uint32 CPreferences::s_maxGraphDownloadRate;
uint32 CPreferences::s_maxGraphUploadRate;
bool CPreferences::s_confirmExit;
bool CPreferences::s_filterLanIP;
bool CPreferences::s_paranoidfilter;
bool CPreferences::s_kadNodeProtection = true;
bool CPreferences::s_IPFilterSys;
bool CPreferences::s_onlineSig;
uint16 CPreferences::s_OSUpdate;
wxString CPreferences::s_languageID;
uint8 CPreferences::s_iSeeShares;
uint8 CPreferences::s_iToolDelayTime;
uint16 CPreferences::s_deadserverretries;
uint64 CPreferences::s_dwServerKeepAliveTimeoutMins;
uint8 CPreferences::s_statsMax;
uint8 CPreferences::s_statsAverageMinutes;
bool CPreferences::s_bpreviewprio;
bool CPreferences::s_smartidcheck;
uint8 CPreferences::s_smartidstate;
bool CPreferences::s_safeServerConnect;
bool CPreferences::s_Endgame;
bool CPreferences::s_startMinimized;
uint16 CPreferences::s_MaxConperFive;
uint16 CPreferences::s_kadMaxSourceSearches;
uint32 CPreferences::s_kadMaxServedBuddies;
bool CPreferences::s_kadMaxServedBuddiesSupported = true;
uint64 CPreferences::s_kadSourceReaskMins;
uint64 CPreferences::s_sourceReaskMins;
bool CPreferences::s_checkDiskspace;
uint32 CPreferences::s_uMinFreeDiskSpace;
wxString CPreferences::s_yourHostname;
LogLevel CPreferences::s_logLevel = LogLevel::Info;
bool CPreferences::s_bVerboseLogfile;
bool CPreferences::s_bmanualhighprio;
bool CPreferences::s_bstartnextfile;
bool CPreferences::s_bstartnextfilesame;
bool CPreferences::s_bstartnextfilealpha;
bool CPreferences::s_bshowoverhead;
bool CPreferences::s_bDAP;
bool CPreferences::s_bUAP;
#ifndef __GIT__
bool CPreferences::s_showVersionOnTitle;
#endif
uint8_t CPreferences::s_showRatesOnTitle;
wxString CPreferences::s_VideoPlayer;
bool CPreferences::s_msgonlyfriends;
bool CPreferences::s_msgsecure;
uint8 CPreferences::s_filterlevel;
uint8 CPreferences::s_iFileBufferSize;
uint32 CPreferences::s_writeBufferLimitMiB = WriteBufferLimits::defaultMiB;
bool CPreferences::s_writeBufferLimitSupported = true;
uint8 CPreferences::s_iQueueSize;
bool CPreferences::s_bAmuleApiEnabled;
uint16 CPreferences::s_nAmuleApiPort;
wxString CPreferences::s_sAmuleApiBindAddress;
wxString CPreferences::s_sAmuleApiPassword;
wxString CPreferences::s_sAmuleApiGuestPassword;
bool CPreferences::s_bAmuleApiGuestEnabled;
bool CPreferences::s_bAmuleApiAdminIsSet;
wxString CPreferences::s_sAmuleApiPath;
bool CPreferences::s_showCatTabInfos;
AllCategoryFilter CPreferences::s_allcatFilter;
bool CPreferences::s_AcceptExternalConnections;
wxString CPreferences::s_ECAddr;
wxString CPreferences::s_ECNetworkInterface;
uint32 CPreferences::s_ECPort;
uint32 CPreferences::s_ECAuthFailureWindowSeconds;
uint32 CPreferences::s_ECAuthFailureThreshold;
uint32 CPreferences::s_ECAuthLockoutSeconds;
wxString CPreferences::s_ECPasswordVerifier;
wxString CPreferences::s_ECPasswordLoadError;
wxString CPreferences::s_ECPasswordInput;
bool CPreferences::s_TransmitOnlyUploadingClients;
bool CPreferences::s_IPFilterClients;
bool CPreferences::s_IPFilterServers;
bool CPreferences::s_UseSrcSeeds;
bool CPreferences::s_ProgBar;
bool CPreferences::s_Percent;
bool CPreferences::s_SecIdent;
bool CPreferences::s_allocFullFile;
bool CPreferences::s_mmapEnabled;
bool CPreferences::s_mmapSupported;
bool CPreferences::s_createFilesSparse;
wxString CPreferences::s_CustomBrowser;
bool CPreferences::s_BrowserTab;
CPath CPreferences::s_OSDirectory;
wxString CPreferences::s_Skin;
bool CPreferences::s_FastED2KLinksHandler;
bool CPreferences::s_suggestClipboardLinks = false;
bool CPreferences::s_ToolbarOrientation;
bool CPreferences::s_liveListSort;
bool CPreferences::s_AICHTrustEveryHash;
wxString CPreferences::s_CommentFilterString;
bool CPreferences::s_IPFilterAutoLoad;
wxString CPreferences::s_IPFilterURL;
CMD4Hash CPreferences::s_userhash;
bool CPreferences::s_MustFilterMessages;
wxString CPreferences::s_MessageFilterString;
bool CPreferences::s_FilterAllMessages;
bool CPreferences::s_FilterComments;
bool CPreferences::s_FilterSomeMessages;
bool CPreferences::s_ShowMessagesInLog;
bool CPreferences::s_IsAdvancedSpamfilterEnabled;
bool CPreferences::s_IsChatCaptchaEnabled;
#ifdef CLIENT_GUI
bool CPreferences::s_chatSpamFilterSupported = false;
std::vector<CPreferences::CoreDebugCategory> CPreferences::s_coreDebugCategories;
LogLevel CPreferences::s_coreLogLevel = LogLevel::Info;
bool CPreferences::s_coreLogLevelSupported = false;
bool CPreferences::s_coreVerboseLogfile = false;
#endif
bool CPreferences::s_ShareHiddenFiles;
bool CPreferences::s_AutoRescanSharedDirs;
bool CPreferences::s_FollowSymlinksInShares;
wxString CPreferences::s_ExcludeSharePatterns;
bool CPreferences::s_ExcludeSharePatternsUseRegex;
CShareExcludeFilter CPreferences::s_ShareExcludeFilter;
bool CPreferences::s_NewVersionCheck;
// Default true so the monolithic app (which never receives the capability tag over EC
// and does not consult this flag) is unaffected; the remote GUI overwrites it from each
// prefs-apply.
bool CPreferences::s_versionCheckAvailable = true;
bool CPreferences::s_MediaMetadataEnabled;
bool CPreferences::s_MediaMetadataAvailable = true;

bool CPreferences::IsMediaMetadataAvailable()
{
#ifdef CLIENT_GUI
	return s_MediaMetadataAvailable;
#else
	return !MediaProbe::DetectedPath().empty();
#endif
}
bool CPreferences::s_ConnectToKad;
bool CPreferences::s_ConnectToED2K;
bool CPreferences::s_ED2KAcceleratedPublication;
bool CPreferences::s_KadProtocol10;
bool CPreferences::s_KadStrictAichPublishers;
bool CPreferences::s_KadProtocol10Supported = true;
unsigned CPreferences::s_maxClientVersions;
bool CPreferences::s_DropSlowSources;
bool CPreferences::s_IsClientCryptLayerSupported;
bool CPreferences::s_bCryptLayerRequested;
bool CPreferences::s_IsClientCryptLayerRequired;
uint32 CPreferences::s_dwKadUDPKey;
uint8 CPreferences::s_byCryptTCPPaddingLength;
uint8 CPreferences::s_natTPreferredTransport = 0;
bool CPreferences::s_KadBuddyPointerEnabled;
uint32 CPreferences::s_kadMaxSourcePublishes;
uint32 CPreferences::s_kadMaxKeywordPublishes;

wxArrayString CPreferences::s_serverListURLs;
wxString CPreferences::s_KadURL;
bool CPreferences::s_GeoIPEnabled;
bool CPreferences::s_GeoIPSupported = true;
bool CPreferences::s_GeoIPStatusLoaded = false;
bool CPreferences::s_GeoIPStatusDownloading = false;
wxString CPreferences::s_GeoIPStatusLastResult;
wxString CPreferences::s_GeoIPStatusLoadedSource;
bool CPreferences::s_GeoIPUpdateRequested = false;
wxString CPreferences::s_GeoIPSource;
wxString CPreferences::s_GeoIPLoadedSource;
wxString CPreferences::s_GeoIPMaxMindLicense;
wxString CPreferences::s_GeoIPCustomUrl;
bool CPreferences::s_GeoIPAutoUpdate;
wxString CPreferences::s_GeoIPUpdateUrl;
int CPreferences::s_sleepMode;
wxString CPreferences::s_StatsServerName;
wxString CPreferences::s_StatsServerURL;

/**
 * Template Cfg class for connecting with widgets.
 *
 * wxGenericValidator supports only a few types (int, wxString, bool, wxArrayInt), so
 * this template cannot always be used directly: Cfg_Str and Cfg_Bool use it as is,
 * while Cfg_Int works around it to handle integers other than int.
 */
template <typename TYPE> class Cfg_Tmpl : public Cfg_Base
{
public:
	Cfg_Tmpl(const wxString &keyname, TYPE &value, const TYPE &defaultVal)
	: Cfg_Base(keyname)
	, m_value(value)
	, m_default(defaultVal)
	, m_widget(NULL)
	{
	}

#ifndef AMULE_DAEMON
	/**
	 * Connects the Cfg to a widget, by setting the class's wxValidator.
	 *
	 * @param id The ID of the widget to be connected.
	 * @param parent The parent of the widget. Use this to speed up searches.
	 *
	 * Going through the validator restricts which variable types this template takes,
	 * as noted above, and which widget types; see the wx documentation for those.
	 */
	virtual bool ConnectToWidget(int id, wxWindow *parent = NULL)
	{
		if (id) {
			m_widget = wxWindow::FindWindowById(id, parent);

			if (m_widget) {
				wxGenericValidator validator(&m_value);

				m_widget->SetValidator(validator);

				return true;
			}
		} else {
			m_widget = NULL;
		}

		return false;
	}

	/** Updates the associated variable, returning true on success. */
	virtual bool TransferFromWindow()
	{
		if (m_widget) {
			wxValidator *validator = m_widget->GetValidator();

			if (validator) {
				TYPE temp = m_value;

				if (validator->TransferFromWindow()) {
					SetChanged(temp != m_value);

					return true;
				}
			}
		}

		return false;
	}

	/** Updates the associated widget, returning true on success. */
	virtual bool TransferToWindow()
	{
		if (m_widget) {
			wxValidator *validator = m_widget->GetValidator();

			if (validator)
				return validator->TransferToWindow();
		}

		return false;
	}

	/** @see Cfg_Base::ResetToDefault. Shows the default in the widget without
	    touching the stored variable, so Cancel is a no-op and OK commits it. */
	virtual bool ResetToDefault()
	{
		if (!m_widget) {
			return false;
		}

		TYPE saved = m_value;
		m_value = m_default;
		bool ok = TransferToWindow();
		m_value = saved;

		return ok;
	}

#endif

	/** Sets the default value. */
	void SetDefault(const TYPE &defaultVal) { m_default = defaultVal; }

protected:
	//! Reference to the associated variable
	TYPE &m_value;

	//! Default variable value
	TYPE m_default;

	//! Pointer to the widget assigned to the Cfg instance
	wxWindow *m_widget;
};

/** Cfg class for wxStrings. */
class Cfg_Str : public Cfg_Tmpl<wxString>
{
public:
	/** Constructor. */
	Cfg_Str(const wxString &keyname, wxString &value, const wxString &defaultVal = EmptyString)
	: Cfg_Tmpl<wxString>(keyname, value, defaultVal)
	{
	}

	/** Loads the string, using the specified default value. */
	virtual void LoadFromFile(wxConfigBase *cfg) { cfg->Read(GetKey(), &m_value, m_default); }

	/** Saves the string to the specified wxConfig object. */
	virtual void SaveToFile(wxConfigBase *cfg) { cfg->Write(GetKey(), m_value); }
};

/** Cfg class for encrypting strings, for example passwords. */
class Cfg_Str_Encrypted : public Cfg_Str
{
public:
	Cfg_Str_Encrypted(const wxString &keyname, wxString &value, const wxString &defaultVal = EmptyString)
	: Cfg_Str(keyname, value, defaultVal)
	{
	}

#ifndef AMULE_DAEMON
	virtual bool TransferFromWindow()
	{
		// Shakraw: when storing value, store it encrypted here (only if changed in prefs)
		if (Cfg_Str::TransferFromWindow()) {

			// Only recalucate the hash for new, non-empty passwords
			if (HasChanged() && !m_value.IsEmpty()) {
				m_value = MD5Sum(m_value).GetHash();
			}

			return true;
		}

		return false;
	}
#endif
};

// The UI holds a placeholder, never a copy of the daemon verifier or old digest.
class Cfg_ECPassword : public Cfg_Str
{
public:
	Cfg_ECPassword(wxString &input)
	: Cfg_Str("/ExternalConnect/ECPasswordVerifier", input)
	{
	}
	void LoadFromFile(wxConfigBase *cfg) override
	{
#ifndef CLIENT_GUI
		wxString verifier, error;
		const bool loaded = ECSRP::LoadCredential(*cfg, verifier, error);
		CPreferences::SetECPasswordLoadError(loaded ? wxString() : error);
		if (!loaded)
			verifier = "invalid";
		CPreferences::LoadECVerifier(verifier);
		if (!error.IsEmpty())
			AddLogErrorCS(error);
		m_value = CPreferences::ECPasswordVerifier().IsEmpty() ? "" : "********";
#endif
	}
	void SaveToFile(wxConfigBase *) override {}
#ifndef AMULE_DAEMON
	bool TransferToWindow() override
	{
		if (auto *field = wxDynamicCast(m_widget, wxTextCtrl)) {
			field->ChangeValue(ECClientPassword::Display(m_value));
			field->DiscardEdits();
			return true;
		}
		return false;
	}
	bool TransferFromWindow() override
	{
		if (const auto *field = wxDynamicCast(m_widget, wxTextCtrl)) {
			SetChanged(
				ECClientPassword::ReadInput(m_value, field->GetValue(), field->IsModified()));
			return true;
		}
		return false;
	}
#endif
};

#ifndef CLIENT_GUI
bool CPreferences::SetECPass(const wxString &digest)
{
	wxString error;
	const bool ok = ECSRP::StoreCredential(*wxConfigBase::Get(), digest, s_ECPasswordVerifier, error);
	if (ok)
		s_ECPasswordLoadError.clear();
	if (!error.IsEmpty())
		AddLogErrorC(error);
	return ok;
}

bool CPreferences::SetECPasswordVerifier(const wxString &record)
{
	wxString error;
	const bool ok =
		ECSRP::StorePreparedCredential(*wxConfigBase::Get(), record, s_ECPasswordVerifier, error);
	if (!error.IsEmpty())
		AddLogErrorC(error);
	if (ok)
		s_ECPasswordLoadError.clear();
	return ok;
}

#endif

/** Cfg class for CPath. */
class Cfg_Path : public Cfg_Str
{
public:
	/** Constructor. */
	Cfg_Path(const wxString &keyname,
		CPath &value,
		const wxString &defaultVal = EmptyString,
		bool defaultIfEmpty = false)
	: Cfg_Str(keyname, m_temp_path, defaultVal)
	, m_real_path(value)
	, m_defaultIfEmpty(defaultIfEmpty)
	{
	}

	/** @see Cfg_Str::LoadFromFile. */
	virtual void LoadFromFile(wxConfigBase *cfg)
	{
		// Only saved values use ToUniv() encoding; defaults are display strings.
		if (!cfg->Read(GetKey(), &m_temp_path) || (m_defaultIfEmpty && m_temp_path.IsEmpty())) {
			m_real_path = CPath(m_default);
		} else {
			m_real_path = CPath::FromUniv(m_temp_path);
		}
	}

	/** @see Cfg_Str::SaveToFile. */
	virtual void SaveToFile(wxConfigBase *cfg)
	{
		m_temp_path = CPath::ToUniv(m_real_path);

		Cfg_Str::SaveToFile(cfg);
	}

	/** @see Cfg_Tmpl::TransferToWindow. */
	virtual bool TransferToWindow()
	{
		m_temp_path = m_real_path.GetRaw();

		return Cfg_Str::TransferToWindow();
	}

	/** @see Cfg_Tmpl::TransferFromWindow. */
	virtual bool TransferFromWindow()
	{
		if (Cfg_Str::TransferFromWindow()) {
			m_real_path = CPath(m_temp_path);
			return true;
		}

		return false;
	}

private:
	wxString m_temp_path;
	CPath &m_real_path;
	const bool m_defaultIfEmpty;
};

/**
 * Cfg class for integer types, needed because wxValidator supports only plain ints
 * and wxConfig only longs. Two workarounds follow from that:
 *
 *  1) wxValidator only supports int*, so an intermediate variable acts as storage --
 *     hence the Cfg_Tmpl<int> base, whose integer passes the value back and forth
 *     between the widgets.
 *  2) wxConfig saves and reads longs, so loading and saving needs its own
 *     intermediate stage.
 */
template <typename TYPE> class Cfg_Int : public Cfg_Tmpl<int>
{
public:
	Cfg_Int(const wxString &keyname, TYPE &value, int defaultVal = 0)
	: Cfg_Tmpl<int>(keyname, m_temp_value, defaultVal)
	, m_real_value(value)
	, m_temp_value(value)
	{
	}

	virtual void LoadFromFile(wxConfigBase *cfg)
	{
		long tmp = 0;
		cfg->Read(GetKey(), &tmp, m_default);

		// Set the temp value
		m_temp_value = (int)tmp;
		// Set the actual value
		m_real_value = (TYPE)tmp;
	}

	virtual void SaveToFile(wxConfigBase *cfg) { cfg->Write(GetKey(), (long)m_real_value); }

#ifndef AMULE_DAEMON
	virtual bool TransferFromWindow()
	{
		if (Cfg_Tmpl<int>::TransferFromWindow()) {
			m_real_value = (TYPE)m_temp_value;

			return true;
		}

		return false;
	}

	virtual bool TransferToWindow()
	{
		m_temp_value = (int)m_real_value;

		if (Cfg_Tmpl<int>::TransferToWindow()) {

			// In order to let us update labels on slider-changes, we trigger a event
			wxSlider *slider = dynamic_cast<wxSlider *>(m_widget);
			if (slider) {
				int id = m_widget->GetId();
				int pos = slider->GetValue();
				wxScrollEvent evt(wxEVT_SCROLL_THUMBRELEASE, id, pos);
				m_widget->GetEventHandler()->ProcessEvent(evt);
			}

			return true;
		}

		return false;
	}

	// @see Cfg_Base::ResetToDefault. Cfg_Int's TransferToWindow rebuilds the widget from
	// m_real_value, so the default is shown by briefly staging it there and restoring it,
	// leaving the committed value for OK/Cancel.
	virtual bool ResetToDefault()
	{
		if (!m_widget) {
			return false;
		}

		TYPE saved = m_real_value;
		m_real_value = (TYPE)m_default;
		bool ok = TransferToWindow();
		m_real_value = saved;

		return ok;
	}
#endif

protected:
	TYPE &m_real_value;
	int m_temp_value;
};

/**
 * Returns a Cfg_Int of the appropriate type for the variable given, so callers need
 * not spell the integer type out at every new Cfg_Int.
 *
 * @param keyname The cfg-key under which the item should be saved.
 * @param value The variable to synchronize; its type defines the Cfg_Int type.
 * @param defaultVal The default value if the key is not found when loading.
 * @return A new Cfg_Int; the caller is responsible for deleting it.
 */
template <class TYPE> Cfg_Base *MkCfg_Int(const wxString &keyname, TYPE &value, int defaultVal)
{
	return new Cfg_Int<TYPE>(keyname, value, defaultVal);
}

/** Sleep policy with migration from the original checkbox and downgrade compatibility. */
class Cfg_SleepMode : public Cfg_Int<int>
{
public:
	explicit Cfg_SleepMode(int &value)
	: Cfg_Int<int>("/PowerManagement/PreventSleep", value, 0)
	{
	}

	void LoadFromFile(wxConfigBase *cfg) override
	{
		m_real_value = static_cast<int>(PowerManagement::LoadMode(*cfg));
		m_temp_value = m_real_value;
	}

	void SaveToFile(wxConfigBase *cfg) override
	{
		PowerManagement::SaveMode(*cfg, PowerManagement::NormalizeMode(m_real_value));
	}
};

/** Cfg class for bools. */
class Cfg_Bool : public Cfg_Tmpl<bool>
{
public:
	Cfg_Bool(const wxString &keyname, bool &value, bool defaultVal)
	: Cfg_Tmpl<bool>(keyname, value, defaultVal)
	{
	}

	virtual void LoadFromFile(wxConfigBase *cfg) { cfg->Read(GetKey(), &m_value, m_default); }

	virtual void SaveToFile(wxConfigBase *cfg) { cfg->Write(GetKey(), m_value); }
};

/** The log level, stored by name. An unknown name loads as INFO. */
class Cfg_LogLevel : public Cfg_Base
{
public:
	Cfg_LogLevel(const wxString &keyname, LogLevel &value)
	: Cfg_Base(keyname)
	, m_value(value)
	{
	}

	virtual void LoadFromFile(wxConfigBase *cfg)
	{
		m_value = LogLevelFromSetting(cfg->Read(GetKey(), LogLevelSettingName(LogLevel::Info)));
	}

	virtual void SaveToFile(wxConfigBase *cfg) { cfg->Write(GetKey(), LogLevelSettingName(m_value)); }

#ifndef AMULE_DAEMON
	// The choice lists the levels in enum order.
	virtual bool ConnectToWidget(int id, wxWindow *parent = nullptr)
	{
		m_widget = id ? dynamic_cast<wxChoice *>(wxWindow::FindWindowById(id, parent)) : nullptr;

		return id == 0 || m_widget != nullptr;
	}

	virtual bool TransferToWindow()
	{
		if (!m_widget) {
			return false;
		}
		m_widget->SetSelection(static_cast<int>(m_value));

		return true;
	}

	virtual bool TransferFromWindow()
	{
		if (!m_widget) {
			return false;
		}
		const LogLevel level = LogLevelFromWire(static_cast<uint64_t>(m_widget->GetSelection()));
		SetChanged(level != m_value);
		m_value = level;

		return true;
	}

	virtual bool ResetToDefault()
	{
		if (!m_widget) {
			return false;
		}
		m_widget->SetSelection(static_cast<int>(LogLevel::Info));

		return true;
	}

private:
	wxChoice *m_widget = nullptr;
#endif
	LogLevel &m_value;
};

#ifdef ENABLE_IPV6
/**
 * The AddressFamilies choice. SaveAllItems() writes every Cfg, so an out-of-range value from
 * amule.conf is kept unless the user picks another option; a plain Cfg_Int would overwrite it
 * with the fallback the widget shows.
 */
class Cfg_AddressFamilies : public Cfg_Base
{
public:
	Cfg_AddressFamilies(const wxString &keyname, long &value, long defaultVal)
	: Cfg_Base(keyname)
	, m_value(value)
	, m_default(defaultVal)
#ifndef AMULE_DAEMON
	, m_widget(nullptr)
	, m_shownIndex(0)
	, m_valueWasInvalid(false)
#endif
	{
	}

	virtual void LoadFromFile(wxConfigBase *cfg) { cfg->Read(GetKey(), &m_value, m_default); }

	virtual void SaveToFile(wxConfigBase *cfg) { cfg->Write(GetKey(), m_value); }

#ifndef AMULE_DAEMON
	virtual bool ConnectToWidget(int id, wxWindow *parent = nullptr)
	{
		m_widget = id ? dynamic_cast<wxChoice *>(wxWindow::FindWindowById(id, parent)) : nullptr;

		return id == 0 || m_widget != nullptr;
	}

	virtual bool TransferToWindow()
	{
		if (!m_widget) {
			return false;
		}

		m_valueWasInvalid = !AddressFamilyPolicy::FamiliesFromSetting(m_value).has_value();
		m_shownIndex = AddressFamilyPolicy::AddressFamiliesChoiceIndexFromSetting(m_value);
		m_widget->SetSelection(m_shownIndex);

		return true;
	}

	virtual bool TransferFromWindow()
	{
		if (!m_widget) {
			return false;
		}

		const int selection = m_widget->GetSelection();
		if (m_valueWasInvalid && selection == m_shownIndex) {
			SetChanged(false);
			return true;
		}

		const long newValue = AddressFamilyPolicy::AddressFamiliesSettingFromChoiceIndex(selection);
		SetChanged(newValue != m_value);
		m_value = newValue;

		return true;
	}

	virtual bool ResetToDefault()
	{
		if (!m_widget) {
			return false;
		}

		m_widget->SetSelection(AddressFamilyPolicy::AddressFamiliesChoiceIndexFromSetting(m_default));

		return true;
	}
#endif

private:
	long &m_value;
	long m_default;
#ifndef AMULE_DAEMON
	wxChoice *m_widget;
	int m_shownIndex;
	bool m_valueWasInvalid;
#endif
};
#endif

/**
 * Wraps any Cfg class so its value lives only in memory for this run. The wrapped
 * preference still binds to a dialog control, still reports HasChanged(), and still
 * travels over EC like any other -- only the amule.conf round trip is dropped.
 *
 * This is what the amuleapi credential fields need. Those credentials have exactly one
 * store, amuleapi-passwords, which amuleapi, amuled and monolithic aMule all read and
 * write; a second copy in amule.conf would mean two stores that disagree the moment
 * either side changes, with no way to tell which is newer. The dialog field is
 * therefore a write-only request ("set the password to this"), not a mirror of what is
 * stored. The key name is kept for readability; nothing reads or writes it.
 */
template <typename BASE> class Cfg_Transient : public BASE
{
public:
	using BASE::BASE;

	virtual void LoadFromFile(wxConfigBase *) {}
	virtual void SaveToFile(wxConfigBase *) {}
};

#ifndef AMULE_DAEMON

class Cfg_Colour : public Cfg_Base
{
public:
	Cfg_Colour(const wxString &key, wxColour &colour)
	: Cfg_Base(key)
	, m_colour(colour)
	, m_default(CMuleColour(colour).GetULong())
	{
	}

	virtual void LoadFromFile(wxConfigBase *cfg)
	{
		long int rgb;
		cfg->Read(GetKey(), &rgb, m_default);
		m_colour.Set(rgb);
	}

	virtual void SaveToFile(wxConfigBase *cfg)
	{
		cfg->Write(GetKey(), static_cast<long int>(CMuleColour(m_colour).GetULong()));
	}

private:
	wxColour &m_colour;
	long int m_default;
};

typedef Cfg_Int<int> Cfg_PureInt;

class Cfg_Lang : public Cfg_PureInt
{
public:
	// cppcheck-suppress uninitMemberVar m_selection, m_langSelector
	Cfg_Lang()
	: Cfg_PureInt("", m_selection, 0)
	{
	}

	virtual void LoadFromFile(wxConfigBase *WXUNUSED(cfg)) {}
	virtual void SaveToFile(wxConfigBase *WXUNUSED(cfg)) {}

	virtual bool TransferFromWindow()
	{
		if (!Cfg_PureInt::TransferFromWindow()) {
			return false;
		}

		if (m_selection >= 0 && m_selection < static_cast<int>(m_shown.size())) {
			thePrefs::SetLanguageID(wxLang2Str(m_shown[m_selection]->wxId));
		}

		return true;
	}

	virtual bool TransferToWindow()
	{
		m_langSelector = dynamic_cast<wxChoice *>(m_widget); // doesn't work in ctor!
		FillChoice();

		return Cfg_PureInt::TransferToWindow();
	}

protected:
	int m_selection;

private:
	/**
	 * Rebuilds the picker from the catalogs that are actually installed.
	 *
	 * wxTranslations walks the catalog directories in wx's own search path instead of
	 * constructing a path per language, so asking it what is installed costs one
	 * directory listing. The picker used to construct a wxLocale for every language
	 * instead, which is why it hid behind a "Change Language" entry and only did the
	 * work once the user asked for it.
	 */
	void FillChoice()
	{
		wxArrayString installed;
		if (wxTranslations *translations = wxTranslations::Get()) {
			installed = translations->GetAvailableTranslations(PACKAGE);
		}

		const int current = FindLanguageEntry(thePrefs::GetLanguageID());

		std::size_t count = 0;
		const SLanguageEntry *languages = GetLanguageList(count);

		m_shown.clear();
		m_langSelector->Clear();
		m_selection = 0;
		for (std::size_t i = 0; i < count; ++i) {
			if (!IsLanguageAvailable(languages[i], installed)) {
				continue;
			}

			wxString label = wxGetTranslation(languages[i].name);
			if (*languages[i].catalog) {
				label += " [" + wxString(languages[i].name) + "]";
			}
			m_langSelector->Append(label);

			if (current == static_cast<int>(i)) {
				m_selection = static_cast<int>(m_shown.size());
			}
			m_shown.push_back(&languages[i]);
		}
	}

	//! The entries currently in the widget, in widget order.
	std::vector<const SLanguageEntry *> m_shown;
	wxChoice *m_langSelector;
};

#endif /* ! AMULE_DAEMON */

class Cfg_Skin : public Cfg_Str
{
public:
	Cfg_Skin(const wxString &keyname, wxString &value, const wxString &defaultVal = EmptyString)
	: Cfg_Str(keyname, value, defaultVal)
	{
	}

#ifndef AMULE_DAEMON
	virtual bool TransferFromWindow()
	{
		if (Cfg_Str::TransferFromWindow()) {
			wxChoice *skinSelector = dynamic_cast<wxChoice *>(m_widget);
			// "- default -" is always the first
			if (skinSelector->GetSelection() == 0) {
				m_value.Clear();
			}
			return true;
		}

		return false;
	}

	virtual bool TransferToWindow()
	{

		wxChoice *skinSelector = dynamic_cast<wxChoice *>(m_widget);
		skinSelector->Clear();

		const wxString folder = "skins";
		const int flags = wxDIR_FILES;
		const wxString filespec = "*.zip";
		const wxString defaultSelection = _("- default -");
		skinSelector->Append(defaultSelection);
		wxString dirName(JoinPaths(thePrefs::GetConfigDir(), folder));
		wxString Filename;
		wxDir d;

		if (wxDir::Exists(dirName) && d.Open(dirName) && d.GetFirst(&Filename, filespec, flags)) {
			do {
				skinSelector->Append("User:" + Filename);
			} while (d.GetNext(&Filename));
		}

		wxString dataDir = wxStandardPaths::Get().GetDataDir();
#if defined(__WINDOWS__)
		// Windows portable layout puts amule.exe in bin\ and installable data (skins, ...) in
		// ..\share\amule\. wxStandardPaths::GetDataDir() returns the exe directory on Windows, so
		// relocate up one level and into the FHS-style share/amule/ tree the installer actually
		// populates.
		dataDir = JoinPaths(JoinPaths(dataDir, ".."), "share");
		dataDir = JoinPaths(dataDir, "amule");
#elif !defined(__WXMAC__)
		dataDir = dataDir.BeforeLast('/') + "/amule";
#endif
		wxString systemDir(JoinPaths(dataDir, folder));

		if (wxDir::Exists(systemDir) && d.Open(systemDir) && d.GetFirst(&Filename, filespec, flags)) {
			do {
				skinSelector->Append("System:" + Filename);
			} while (d.GetNext(&Filename));
		}

		int id = skinSelector->FindString(m_value);
		if (id == wxNOT_FOUND) {
			// Skin files must be local to load; fall back to the default visually.
			id = 0;
			m_value = defaultSelection;
		}
		skinSelector->SetSelection(id);

		return Cfg_Str::TransferToWindow();
	}
#endif /* ! AMULE_DAEMON */
};

int CPreferences::PreviewExcludeCount(const wxString &patterns, bool useRegex, const wxArrayString &fileNames)
{
	CShareExcludeFilter filter;
	filter.Compile(patterns, useRegex);
	if (!filter.IsValid()) {
		return wxNOT_FOUND;
	}
	int count = 0;
	for (size_t i = 0; i < fileNames.GetCount(); ++i) {
		if (filter.Matches(fileNames[i])) {
			++count;
		}
	}
	return count;
}

#ifndef CLIENT_GUI
static void WriteUserHashFile(const wxString &fullpath, const CMD4Hash &userhash)
{
	CFile preffile;
	if (!wxFileExists(fullpath)) {
		preffile.Create(fullpath);
	}
	if (preffile.Open(fullpath, CFile::read_write)) {
		try {
			preffile.WriteUInt8(PREFFILE_VERSION);
			preffile.WriteHash(userhash);
			preffile.Close();
		} catch (const CIOFailureException &e) {
			AddDebugLogErrorC(logGeneral, "IO failure while saving user-hash: " + e.what());
		}
	}
}
#endif

/// new implementation
CPreferences::CPreferences()
{
	srand(wxGetLocalTimeMillis().GetLo()); // we need random numbers sometimes

#ifndef CLIENT_GUI
	// load preferences.dat or set standard values
	wxString fullpath(s_configDir + "preferences.dat");

	// Capture the first-run state before we (possibly) create preferences.dat below: the
	// absence of that file marks a fresh install, which the GUI uses to decide whether to
	// show the first-run setup wizard. Done in the monolithic/daemon core only; the remote
	// GUI compiles CLIENT_GUI and keeps the default false.
	s_firstRun = !wxFileExists(fullpath);

	// Migration for installs that predate the explicit first-run flag: they have a
	// populated config but no /eMule/FirstRunWizardDone entry. Mark the wizard as already
	// done for them so it never retroactively pops up. A genuine fresh install is left
	// alone, so the wizard runs once and then persists its own flag. LoadAllItems() has
	// already run, so the entry is authoritative.
	if (!s_firstRun) {
		wxConfigBase *cfg = wxConfigBase::Get();
		if (cfg && !cfg->HasEntry("/eMule/FirstRunWizardDone")) {
			s_firstRunWizardDone = true;
		}
	}

	CFile preffile;
	if (wxFileExists(fullpath)) {
		if (preffile.Open(fullpath, CFile::read)) {
			try {
				preffile.ReadUInt8(); // Version. Value is not used.
				s_userhash = preffile.ReadHash();
			} catch (const CSafeIOException &e) {
				AddDebugLogErrorC(logGeneral, "Error while reading userhash: " + e.what());
			}
		}
	}

	if (IsBadUserHash(s_userhash)) {
		CreateUserHash(s_userhash);
		// Persist only preferences.dat and amule.conf here. A full Save() would also call
		// SaveSharedFolders() against still-empty in-memory lists, truncating any
		// shareddir-*.dat files a pre-launch script may have populated.
		WriteUserHashFile(fullpath, s_userhash);
		SavePreferences();
	}
#else
	// The remote GUI takes the core's hash over EC. preferences.dat belongs to a local core
	// that may share this config dir, so never touch it. The first save creates remote.conf,
	// owner-only.
	if (!wxFileExists(GetConfigDir() + theApp->m_configFile)) {
		SavePreferences();
	}
#endif

	// Mark hash as an eMule-type hash
	// See also CUpDownClient::GetHashType
	s_userhash[5] = 14;
	s_userhash[14] = 111;

#ifndef CLIENT_GUI
	LoadPreferences();
	// Not ReloadSharedFolders(): expanding recursive roots walks their whole trees before
	// anything is on screen, and the startup scan does it again anyway.
	LoadSavedSharedFolders();
	// Local-only roots that confine remote folder changes; empty unless the operator configured it.
	LoadAllowedRemoteDirRoots();
#else
	// GUI-local only (see LoadPathMappings' declaration): loaded here, alongside the core's
	// equivalent local-config reads above, rather than through LoadRemote()'s EC round-trip
	// -- there is no EC round-trip for this, by design.
	LoadPathMappings();
#endif
}

// Gets called at init time
void CPreferences::BuildItemList(const wxString &appdir)
{
#ifndef AMULE_DAEMON
#define NewCfgItem(ID, COMMAND) s_CfgList[ID] = COMMAND
#else
	int current_id = 0;
#define NewCfgItem(ID, COMMAND) s_CfgList[++current_id] = COMMAND
#endif /* AMULE_DAEMON */

	/** User settings */
	NewCfgItem(IDC_NICK, (new Cfg_Str("/eMule/Nick", s_nick, "https://amule-org.github.io")));
#ifndef AMULE_DAEMON
	NewCfgItem(IDC_LANGUAGE, (new Cfg_Lang()));
#endif

/** Browser options */
#ifdef __WXMAC__
	wxString customBrowser = "/usr/bin/open";
#else
	wxString customBrowser; // left empty
#endif

	NewCfgItem(IDC_BROWSERTABS, (new Cfg_Bool("/Browser/OpenPageInTab", s_BrowserTab, true)));
	NewCfgItem(IDC_BROWSERSELF,
		(new Cfg_Str("/Browser/CustomBrowserString", s_CustomBrowser, customBrowser)));

	/** Misc */
	NewCfgItem(IDC_QUEUESIZE, (MkCfg_Int("/eMule/QueueSizePref", s_iQueueSize, 50)));

	/** Debugging */
	NewCfgItem(ID_LOGLEVEL, (new Cfg_LogLevel("/eMule/LogLevel", s_logLevel)));
	NewCfgItem(ID_VERBOSEDEBUGLOGFILE,
		(new Cfg_Bool("/eMule/VerboseDebugLogfile", s_bVerboseLogfile, false)));

	/** Connection settings */
	NewCfgItem(IDC_MAXUP, (MkCfg_Int("/eMule/MaxUpload", s_maxupload, 0)));
	NewCfgItem(IDC_MAXDOWN, (MkCfg_Int("/eMule/MaxDownload", s_maxdownload, 0)));
	NewCfgItem(IDC_SLOTALLOC, (MkCfg_Int("/eMule/SlotAllocation", s_slotallocation, 10)));
	NewCfgItem(
		IDC_EXTRA_UPLOAD_SLOTS, (new Cfg_Bool("/eMule/ExtraUploadSlots", s_extraUploadSlots, false)));
	NewCfgItem(IDC_PORT, (MkCfg_Int("/eMule/Port", s_port, DEFAULT_TCP_PORT)));
	NewCfgItem(IDC_UDPPORT, (MkCfg_Int("/eMule/UDPPort", s_udpport, DEFAULT_UDP_PORT)));
	NewCfgItem(IDC_UDPENABLE, (new Cfg_Bool("/eMule/UDPEnable", s_UDPEnable, true)));
	NewCfgItem(IDC_ADDRESS, (new Cfg_Str("/eMule/Address", s_Addr, "")));
	NewCfgItem(IDC_INTERFACE, (new Cfg_Str("/eMule/NetworkInterface", s_NetworkInterface, "")));
	NewCfgItem(IDC_AUTOCONNECT, (new Cfg_Bool("/eMule/Autoconnect", s_autoconnect, true)));
	NewCfgItem(IDC_MAXSOURCEPERFILE, (MkCfg_Int("/eMule/MaxSourcesPerFile", s_maxsourceperfile, 300)));
	NewCfgItem(IDC_MAXCON,
		(MkCfg_Int("/eMule/MaxConnections", s_maxconnections, GetRecommendedMaxConnections())));
	NewCfgItem(IDC_MAXCON5SEC, (MkCfg_Int("/eMule/MaxConnectionsPerFiveSeconds", s_MaxConperFive, 50)));
	NewCfgItem(IDC_KADMAXSEARCHES,
		(MkCfg_Int(
			"/eMule/KadMaxSourceSearches", s_kadMaxSourceSearches, KAD_MAX_SOURCE_SEARCHES.def)));
	NewCfgItem(IDC_KADMAXSERVEDBUDDIES,
		(MkCfg_Int("/eMule/KadMaxServedBuddies",
			s_kadMaxServedBuddies,
			Kademlia::KAD_SERVED_BUDDIES.def)));
	NewCfgItem(IDC_KADREASKTIME,
		(MkCfg_Int(
			"/eMule/KadSourceReaskMinutes", s_kadSourceReaskMins, KAD_SOURCE_REASK_MINUTES.def)));
	NewCfgItem(IDC_SOURCEREASKTIME,
		(MkCfg_Int("/eMule/SourceReaskMinutes", s_sourceReaskMins, SOURCE_REASK_MINUTES.def)));

	/** Proxy */
	NewCfgItem(ID_PROXY_ENABLE_PROXY,
		(new Cfg_Bool("/Proxy/ProxyEnableProxy", s_ProxyData.m_proxyEnable, false)));
	NewCfgItem(ID_PROXY_TYPE, (MkCfg_Int("/Proxy/ProxyType", s_ProxyData.m_proxyType, 0)));
	NewCfgItem(ID_PROXY_NAME, (new Cfg_Str("/Proxy/ProxyName", s_ProxyData.m_proxyHostName, "")));
	NewCfgItem(ID_PROXY_PORT, (MkCfg_Int("/Proxy/ProxyPort", s_ProxyData.m_proxyPort, 1080)));
	NewCfgItem(ID_PROXY_ENABLE_PASSWORD,
		(new Cfg_Bool("/Proxy/ProxyEnablePassword", s_ProxyData.m_enablePassword, false)));
	NewCfgItem(ID_PROXY_USER, (new Cfg_Str("/Proxy/ProxyUser", s_ProxyData.m_userName, "")));
	NewCfgItem(ID_PROXY_PASSWORD, (new Cfg_Str("/Proxy/ProxyPassword", s_ProxyData.m_password, "")));

	/** Servers */
	NewCfgItem(IDC_REMOVEDEAD, (new Cfg_Bool("/eMule/RemoveDeadServer", s_deadserver, 1)));
	NewCfgItem(IDC_SERVERRETRIES, (MkCfg_Int("/eMule/DeadServerRetry", s_deadserverretries, 3)));
	NewCfgItem(IDC_SERVERKEEPALIVE,
		(MkCfg_Int("/eMule/ServerKeepAliveTimeout", s_dwServerKeepAliveTimeoutMins, 0)));
	NewCfgItem(IDC_RECONN, (new Cfg_Bool("/eMule/Reconnect", s_reconnect, true)));
	NewCfgItem(IDC_SCORE, (new Cfg_Bool("/eMule/Scoresystem", s_scorsystem, true)));
	NewCfgItem(IDC_AUTOSERVER, (new Cfg_Bool("/eMule/Serverlist", s_autoserverlist, false)));
	NewCfgItem(IDC_UPDATESERVERCONNECT,
		(new Cfg_Bool("/eMule/AddServerListFromServer", s_addserversfromserver, false)));
	NewCfgItem(IDC_UPDATESERVERCLIENT,
		(new Cfg_Bool("/eMule/AddServerListFromClient", s_addserversfromclient, false)));
	NewCfgItem(IDC_SAFESERVERCONNECT,
		(new Cfg_Bool("/eMule/SafeServerConnect", s_safeServerConnect, false)));
	NewCfgItem(IDC_AUTOCONNECTSTATICONLY,
		(new Cfg_Bool("/eMule/AutoConnectStaticOnly", s_autoconnectstaticonly, false)));
	NewCfgItem(IDC_UPNP_ENABLED, (new Cfg_Bool("/eMule/UPnPEnabled", s_UPnPEnabled, false)));
	NewCfgItem(IDC_UPNPTCPPORT, (MkCfg_Int("/eMule/UPnPTCPPort", s_UPnPTCPPort, 50000)));
	NewCfgItem(IDC_SMARTIDCHECK, (new Cfg_Bool("/eMule/SmartIdCheck", s_smartidcheck, true)));
	// Enabled networks
	NewCfgItem(IDC_NETWORKKAD, (new Cfg_Bool("/eMule/ConnectToKad", s_ConnectToKad, true)));
	NewCfgItem(IDC_NETWORKED2K, (new Cfg_Bool("/eMule/ConnectToED2K", s_ConnectToED2K, true)));
	NewCfgItem(IDC_KADPROTOCOL10, (new Cfg_Bool("/eMule/KadProtocol10", s_KadProtocol10, true)));
	NewCfgItem(IDC_KADSTRICTAICHPUBLISHERS,
		(new Cfg_Bool("/eMule/KadStrictAichPublishers", s_KadStrictAichPublishers, false)));

	/** Files */
	NewCfgItem(IDC_TEMPFILES, (new Cfg_Path("/eMule/TempDir", s_tempdir, appdir + "Temp", true)));
	NewCfgItem(IDC_ENDGAME, (new Cfg_Bool("/eMule/Endgame", s_Endgame, true)));

#if defined(__WXMAC__) || defined(__WINDOWS__)
	wxString incpath = wxStandardPaths::Get().GetDocumentsDir();
	if (incpath.IsEmpty()) {
		// There is a built-in possibility for this call to fail, though I can't imagine a reason for
		// that.
		incpath = appdir + "Incoming";
	} else {
		incpath = JoinPaths(incpath, "aMule Downloads");
	}
#else
	wxString incpath = appdir + "Incoming";
#endif
	NewCfgItem(IDC_INCFILES, (new Cfg_Path("/eMule/IncomingDir", s_incomingdir, incpath, true)));

	NewCfgItem(IDC_ICH, (new Cfg_Bool("/eMule/ICH", s_ICH, true)));
	NewCfgItem(IDC_SHAREDFILEREVERIFYDAYS,
		MkCfg_Int("/eMule/SharedFileReverifyDays", s_sharedFileReverifyDays, 0));
	NewCfgItem(IDC_AICHTRUST, (new Cfg_Bool("/eMule/AICHTrust", s_AICHTrustEveryHash, false)));
	NewCfgItem(IDC_CHECKDISKSPACE, (new Cfg_Bool("/eMule/CheckDiskspace", s_checkDiskspace, true)));
	NewCfgItem(IDC_MINDISKSPACE, (MkCfg_Int("/eMule/MinFreeDiskSpace", s_uMinFreeDiskSpace, 500)));
	NewCfgItem(IDC_ADDNEWFILESPAUSED,
		(new Cfg_Bool("/eMule/AddNewFilesPaused", s_addnewfilespaused, false)));
	NewCfgItem(IDC_PREVIEWPRIO, (new Cfg_Bool("/eMule/PreviewPrio", s_bpreviewprio, false)));
	NewCfgItem(
		IDC_MANUALSERVERHIGHPRIO, (new Cfg_Bool("/eMule/ManualHighPrio", s_bmanualhighprio, false)));
	NewCfgItem(IDC_STARTNEXTFILE, (new Cfg_Bool("/eMule/StartNextFile", s_bstartnextfile, false)));
	NewCfgItem(IDC_STARTNEXTFILE_SAME,
		(new Cfg_Bool("/eMule/StartNextFileSameCat", s_bstartnextfilesame, false)));
	NewCfgItem(IDC_STARTNEXTFILE_ALPHA,
		(new Cfg_Bool("/eMule/StartNextFileAlpha", s_bstartnextfilealpha, false)));
	NewCfgItem(IDC_SRCSEEDS, (new Cfg_Bool("/ExternalConnect/UseSrcSeeds", s_UseSrcSeeds, false)));
	NewCfgItem(IDC_FILEBUFFERSIZE, (MkCfg_Int("/eMule/FileBufferSizePref", s_iFileBufferSize, 16)));
	NewCfgItem(IDC_WRITEBUFFERLIMIT,
		MkCfg_Int(
			"/eMule/WriteBufferLimitMiB", s_writeBufferLimitMiB, WriteBufferLimits::defaultMiB));
	NewCfgItem(IDC_DAP, (new Cfg_Bool("/eMule/DAPPref", s_bDAP, true)));
	NewCfgItem(IDC_UAP, (new Cfg_Bool("/eMule/UAPPref", s_bUAP, true)));
	NewCfgItem(IDC_ALLOCFULLFILE, (new Cfg_Bool("/eMule/AllocateFullFile", s_allocFullFile, false)));
	NewCfgItem(
		IDC_CREATEFILESSPARSE, (new Cfg_Bool("/eMule/CreateSparseFiles", s_createFilesSparse, true)));
	NewCfgItem(IDC_MMAP_ENABLE, (new Cfg_Bool("/eMule/MMapEnabled", s_mmapEnabled, false)));

	/** Online signature */
	NewCfgItem(IDC_OSDIR, (new Cfg_Path("/eMule/OSDirectory", s_OSDirectory, appdir)));
	NewCfgItem(IDC_ONLINESIG, (new Cfg_Bool("/eMule/OnlineSignature", s_onlineSig, false)));
	NewCfgItem(IDC_OSUPDATE, (MkCfg_Int("/eMule/OnlineSignatureUpdate", s_OSUpdate, 5)));

	/** amuleapi */
	NewCfgItem(IDC_ENABLE_AMULEAPI, (new Cfg_Bool("/AmuleApi/Enabled", s_bAmuleApiEnabled, false)));
	NewCfgItem(IDC_AMULEAPI_PORT, (MkCfg_Int("/AmuleApi/HttpPort", s_nAmuleApiPort, 4713)));
	NewCfgItem(IDC_AMULEAPI_BIND,
		(new Cfg_Str("/AmuleApi/BindAddress", s_sAmuleApiBindAddress, "127.0.0.1")));
	// Transient: see Cfg_Transient. These are pending password changes on
	// their way to amuleapi-passwords, never a copy of what is stored.
	NewCfgItem(IDC_AMULEAPI_PASSWD,
		(new Cfg_Transient<Cfg_Str_Encrypted>("/AmuleApi/Password", s_sAmuleApiPassword)));
	NewCfgItem(IDC_AMULEAPI_GUEST_ENABLED,
		(new Cfg_Transient<Cfg_Bool>("/AmuleApi/GuestEnabled", s_bAmuleApiGuestEnabled, false)));
	NewCfgItem(IDC_AMULEAPI_GUEST_PASSWD,
		(new Cfg_Transient<Cfg_Str_Encrypted>("/AmuleApi/GuestPassword", s_sAmuleApiGuestPassword)));

	/** External Connections */
	NewCfgItem(IDC_EXT_CONN_ACCEPT,
		(new Cfg_Bool(
			"/ExternalConnect/AcceptExternalConnections", s_AcceptExternalConnections, false)));
	// Loopback by default, so a fresh install does not expose the external connection --
	// which grants full control of the daemon -- to the whole network before the user has
	// thought about it. Existing configs are untouched: aMule writes every key on save, so
	// any config it has ever written already carries an ECAddress line, and wxConfig only
	// applies a default when the key is *absent*. An empty value still means "any".
	NewCfgItem(IDC_EXT_CONN_IP, (new Cfg_Str("/ExternalConnect/ECAddress", s_ECAddr, "127.0.0.1")));
	NewCfgItem(IDC_EC_INTERFACE,
		(new Cfg_Str("/ExternalConnect/ECNetworkInterface", s_ECNetworkInterface, "")));
	NewCfgItem(IDC_EXT_CONN_TCP_PORT, (MkCfg_Int("/ExternalConnect/ECPort", s_ECPort, 4712)));
	NewCfgItem(IDC_EXT_CONN_PASSWD, (new Cfg_ECPassword(s_ECPasswordInput)));
	NewCfgItem(IDC_UPNP_EC_ENABLED,
		(new Cfg_Bool("/ExternalConnect/UPnPECEnabled", s_UPnPECEnabled, false)));
	// Brute-force throttle for the EC password exchange. Config-only, with no dialog field:
	// the defaults suit everyone who is not tuning for an unusual deployment, and a busy
	// Remote Controls page is a poor place to explain a sliding window. amuleapi exposes
	// the same three knobs for its own login.
	s_MiscList.push_back(
		MkCfg_Int("/ExternalConnect/AuthFailureWindowSeconds", s_ECAuthFailureWindowSeconds, 60));
	s_MiscList.push_back(
		MkCfg_Int("/ExternalConnect/AuthFailureThreshold", s_ECAuthFailureThreshold, 10));
	s_MiscList.push_back(MkCfg_Int("/ExternalConnect/AuthLockoutSeconds", s_ECAuthLockoutSeconds, 300));

	/** GUI behavior */
	NewCfgItem(IDC_MACHIDEONCLOSE, (new Cfg_Bool("/GUI/HideOnClose", s_hideonclose, false)));
	NewCfgItem(IDC_ENABLETRAYICON, (new Cfg_Bool("/eMule/EnableTrayIcon", s_trayiconenabled, false)));
	NewCfgItem(IDC_MINTRAY, (new Cfg_Bool("/eMule/MinToTray", s_mintotray, false)));
	NewCfgItem(IDC_NOTIF, (new Cfg_Bool("/eMule/Notifications", s_notify, false)));
	NewCfgItem(IDC_EXIT, (new Cfg_Bool("/eMule/ConfirmExit", s_confirmExit, true)));
	NewCfgItem(IDC_STARTMIN, (new Cfg_Bool("/eMule/StartupMinimized", s_startMinimized, false)));
	NewCfgItem(IDC_SEARCHHISTORYENABLED,
		(new Cfg_Bool("/eMule/SearchHistoryEnabled", s_rememberSearchHistory, true)));

	/** GUI appearance */
	NewCfgItem(IDC_3DDEPTH, (MkCfg_Int("/eMule/3DDepth", s_depth3D, 3)));
	NewCfgItem(IDC_TOOLTIPDELAY, (MkCfg_Int("/eMule/ToolTipDelay", s_iToolDelayTime, 1)));
	NewCfgItem(IDC_SHOWOVERHEAD, (new Cfg_Bool("/eMule/ShowOverhead", s_bshowoverhead, false)));
	NewCfgItem(IDC_EXTCATINFO, (new Cfg_Bool("/eMule/ShowInfoOnCatTabs", s_showCatTabInfos, true)));
	NewCfgItem(IDC_FED2KLH,
		(new Cfg_Bool("/Razor_Preferences/FastED2KLinksHandler", s_FastED2KLinksHandler, true)));
#ifndef AMULE_DAEMON
	// This is a local GUI option, never exchanged over EC or loaded by amuled.
	NewCfgItem(IDC_CLIPBOARD_LINKS,
		(new Cfg_Bool("/GUI/SuggestClipboardLinks", s_suggestClipboardLinks, false)));
#endif
	NewCfgItem(IDC_PROGBAR, (new Cfg_Bool("/ExternalConnect/ShowProgressBar", s_ProgBar, true)));
	NewCfgItem(IDC_PERCENT, (new Cfg_Bool("/ExternalConnect/ShowPercent", s_Percent, true)));
	NewCfgItem(IDC_SKIN, (new Cfg_Skin("/SkinGUIOptions/Skin", s_Skin, "")));
	NewCfgItem(IDC_VERTTOOLBAR, (new Cfg_Bool("/eMule/VerticalToolbar", s_ToolbarOrientation, false)));
	NewCfgItem(IDC_LIVELISTSORT, (new Cfg_Bool("/eMule/LiveListSort", s_liveListSort, true)));
#ifdef GEOIP_GUI
	// The IP2Country tab and its widgets only exist where the GeoIP GUI is built
	// (PreferencesIP2CountryTab in muuli_wdr.cpp is the only place IDC_SHOW_COUNTRY_FLAGS /
	// IDC_GEOIP_* are created) -- i.e. a resolver-owning build or amulegui. The Cfg_*
	// bindings must live under the same gate: binding them when the widgets do not exist
	// would surface "Failed to connect Cfg to widget" log spam in TransferToWindow plus
	// null-pointer crashes on any later FindWindow access.
	NewCfgItem(IDC_SHOW_COUNTRY_FLAGS, (new Cfg_Bool("/eMule/GeoIPEnabled", s_GeoIPEnabled, true)));
	NewCfgItem(IDC_GEOIP_MAXMIND_LIC,
		(new Cfg_Str("/eMule/GeoIPMaxMindLicense", s_GeoIPMaxMindLicense, "")));
	NewCfgItem(IDC_GEOIP_CUSTOM_URL, (new Cfg_Str("/eMule/GeoIPCustomUrl", s_GeoIPCustomUrl, "")));
	NewCfgItem(IDC_GEOIP_AUTOUPDATE, (new Cfg_Bool("/eMule/GeoIPAutoUpdate", s_GeoIPAutoUpdate, true)));
#endif
#ifndef __GIT__
	NewCfgItem(IDC_SHOWVERSIONONTITLE,
		(new Cfg_Bool("/eMule/ShowVersionOnTitle", s_showVersionOnTitle, false)));
#endif

	/** External Apps */
	NewCfgItem(IDC_VIDEOPLAYER, (new Cfg_Str("/eMule/VideoPlayer", s_VideoPlayer, "")));

	/** Statistics */
	NewCfgItem(IDC_SLIDER, (MkCfg_Int("/eMule/StatGraphsInterval", s_trafficOMeterInterval, 3)));
	NewCfgItem(IDC_SLIDER2, (MkCfg_Int("/eMule/statsInterval", s_statsInterval, 30)));
	// Line capacity, in kB/s. Not a limit -- it is what the connection can do, and both the
	// traffic graph's scale and the tray's limit presets are derived from it. The old
	// 300/100 described a fast line when they were chosen and now describe almost nobody,
	// which left the tray offering a top preset of 300 kB/s on a gigabit connection.
	//
	// 100/20 Mbit, converted at 1024. Asymmetric because consumer lines mostly are, and
	// because upload is the side people actually throttle. A user whose line differs sets
	// this on the Connection page, or answers the first-run wizard, which computes it from
	// the speeds they enter.
	//
	// Only new configurations see this. aMule writes every key on save, so an existing
	// amule.conf already carries the old value and wxConfig applies a default only when the
	// key is absent.
	NewCfgItem(IDC_DOWNLOAD_CAP, (MkCfg_Int("/eMule/DownloadCapacity", s_maxGraphDownloadRate, 12500)));
	NewCfgItem(IDC_UPLOAD_CAP, (MkCfg_Int("/eMule/UploadCapacity", s_maxGraphUploadRate, 2500)));
	NewCfgItem(IDC_SLIDER3, (MkCfg_Int("/eMule/StatsAverageMinutes", s_statsAverageMinutes, 5)));
	NewCfgItem(IDC_SLIDER4, (MkCfg_Int("/eMule/VariousStatisticsMaxValue", s_statsMax, 100)));
	NewCfgItem(IDC_CLIENTVERSIONS, (MkCfg_Int("/Statistics/MaxClientVersions", s_maxClientVersions, 0)));

	/** Security */
	NewCfgItem(IDC_SEESHARES, (MkCfg_Int("/eMule/SeeShare", s_iSeeShares, 2)));
	NewCfgItem(IDC_SECIDENT, (new Cfg_Bool("/ExternalConnect/UseSecIdent", s_SecIdent, true)));
	NewCfgItem(
		IDC_IPFCLIENTS, (new Cfg_Bool("/ExternalConnect/IpFilterClients", s_IPFilterClients, true)));
	NewCfgItem(
		IDC_IPFSERVERS, (new Cfg_Bool("/ExternalConnect/IpFilterServers", s_IPFilterServers, true)));
	NewCfgItem(IDC_FILTERLAN, (new Cfg_Bool("/eMule/FilterLanIPs", s_filterLanIP, true)));
	NewCfgItem(IDC_PARANOID, (new Cfg_Bool("/eMule/ParanoidFiltering", s_paranoidfilter, true)));
	NewCfgItem(
		IDC_KADNODEPROTECTION, (new Cfg_Bool("/eMule/KadNodeProtection", s_kadNodeProtection, true)));
	NewCfgItem(IDC_AUTOIPFILTER, (new Cfg_Bool("/eMule/IPFilterAutoLoad", s_IPFilterAutoLoad, false)));
	NewCfgItem(IDC_IPFILTERURL,
		(new Cfg_Str(
			"/eMule/IPFilterURL", s_IPFilterURL, "https://upd.emule-security.org/ipfilter.zip")));
	NewCfgItem(ID_IPFILTERLEVEL, (MkCfg_Int("/eMule/FilterLevel", s_filterlevel, 127)));
	NewCfgItem(IDC_IPFILTERSYS, (new Cfg_Bool("/eMule/IPFilterSystem", s_IPFilterSys, false)));

	/** Message Filter */
	NewCfgItem(IDC_MSGFILTER, (new Cfg_Bool("/eMule/FilterMessages", s_MustFilterMessages, true)));
	NewCfgItem(IDC_MSGFILTER_ALL, (new Cfg_Bool("/eMule/FilterAllMessages", s_FilterAllMessages, false)));
	NewCfgItem(IDC_MSGFILTER_NONFRIENDS,
		(new Cfg_Bool("/eMule/MessagesFromFriendsOnly", s_msgonlyfriends, false)));
	NewCfgItem(IDC_MSGFILTER_NONSECURE,
		(new Cfg_Bool("/eMule/MessageFromValidSourcesOnly", s_msgsecure, true)));
	NewCfgItem(
		IDC_MSGFILTER_WORD, (new Cfg_Bool("/eMule/FilterWordMessages", s_FilterSomeMessages, false)));
	NewCfgItem(IDC_MSGWORD, (new Cfg_Str("/eMule/MessageFilter", s_MessageFilterString, "")));
	NewCfgItem(IDC_MSGLOG, (new Cfg_Bool("/eMule/ShowMessagesInLog", s_ShowMessagesInLog, true)));
	NewCfgItem(IDC_MSGADVSPAM,
		(new Cfg_Bool("/eMule/AdvancedSpamFilter", s_IsAdvancedSpamfilterEnabled, true)));
	NewCfgItem(IDC_MSGCAPTCHA, (new Cfg_Bool("/eMule/MessageUseCaptchas", s_IsChatCaptchaEnabled, true)));
	s_MiscList.push_back(
		new Cfg_Bool("/GUI/AppImageIntegrationDeclined", s_appimageIntegrationDeclined, false));
	s_MiscList.push_back(new Cfg_Bool("/eMule/FirstRunWizardDone", s_firstRunWizardDone, false));

	NewCfgItem(IDC_FILTERCOMMENTS, (new Cfg_Bool("/eMule/FilterComments", s_FilterComments, false)));
	NewCfgItem(IDC_COMMENTWORD, (new Cfg_Str("/eMule/CommentFilter", s_CommentFilterString, "")));

	/** Hidden files sharing */
	NewCfgItem(
		IDC_SHAREHIDDENFILES, (new Cfg_Bool("/eMule/ShareHiddenFiles", s_ShareHiddenFiles, false)));

	/**
	 * Auto-rescan of shared directories via wxFileSystemWatcher. Default on so the
	 * feature is visible without opt-in; the prefs panel lets users disable it (e.g.
	 * Linux hosts hitting max_user_watches).
	 */
	NewCfgItem(IDC_AUTO_RESCAN_SHARED,
		(new Cfg_Bool("/eMule/AutoRescanSharedDirs", s_AutoRescanSharedDirs, true)));

	/**
	 * Whether shares include what symbolic links (and Windows junctions) point to.
	 * Default true preserves historical behaviour; off skips linked files and folders.
	 */
	NewCfgItem(IDC_FOLLOW_SYMLINKS_SHARED,
		(new Cfg_Bool("/eMule/FollowSymlinksInShares", s_FollowSymlinksInShares, true)));

	/**
	 * Shared-file exclusion by name. A '|'-separated list of wildcard patterns, or a
	 * single regex when ExcludeSharePatternsUseRegex is on.
	 *
	 * Missing keys use the OS-metadata and office-document defaults in ShareExclude.h.
	 * A saved list is kept, so profiles with a saved value do not gain the office globs.
	 */
	NewCfgItem(IDC_EXCLUDE_SHARE_PATTERNS,
		(new Cfg_Str("/eMule/ExcludeSharePatterns",
			s_ExcludeSharePatterns,
			ShareExclude::kDefaultPatterns)));
	NewCfgItem(IDC_EXCLUDE_SHARE_REGEX,
		(new Cfg_Bool("/eMule/ExcludeSharePatternsUseRegex", s_ExcludeSharePatternsUseRegex, false)));

#if defined(ENABLE_VERSION_CHECK) || defined(CLIENT_GUI)
	/**
	 * Version check. Registered when the feature is compiled in (-DENABLE_VERSION_CHECK,
	 * ON by default; OFF for OS-package builds where the distro's package manager owns
	 * updates), OR in the remote GUI (CLIENT_GUI) regardless of its own build -- there
	 * the checkbox edits the *connected daemon's* preference, so it must stay wired even
	 * when amulegui itself was built without the feature. PrefsUnifiedDlg hides the
	 * checkbox when the daemon cannot check. Defaults to on; the user can turn it off.
	 */
	NewCfgItem(IDC_NEWVERSION, (new Cfg_Bool("/eMule/NewVersionCheck", s_NewVersionCheck, true)));
#endif // ENABLE_VERSION_CHECK || CLIENT_GUI

	/**
	 * Media metadata extraction (issue #140). On by default (issue #1080).
	 *
	 * It was off so an upgrade would not kick off a background probe of every shared
	 * file until the user opted in. The measured cost turned out to be disproportionate
	 * to that caution -- around 13 ms per file, once, on a dedicated worker, since a
	 * probe reads the container header rather than the file -- and off-by-default had a
	 * side effect the reasoning did not account for: the extracted tags are what fill
	 * the Length / Bitrate / Codec columns for whoever is SEARCHING the network, so a
	 * share with the feature off is a hole in that data for everyone else while costing
	 * its owner only a detail dialog reading N/A. A default-off feature that mostly
	 * benefits other people is one almost nobody enables. It is also undiscoverable on a
	 * headless amuled + amuleapi deployment, where there is no dialog to stumble across.
	 *
	 * Enabling it does not require the helper to exist: detection is memoised for the life
	 * of the process, and with nothing found the scheduler skips probe jobs after a
	 * single log line.
	 *
	 * No migration accompanies this. Cfg_Bool applies a default only when the key is
	 * ABSENT, and the key does not exist in 3.0.0 or 3.0.1 -- so every config written by
	 * a released aMule picks the new default up on its own. The only configs carrying it
	 * already are from master builds, where "never touched it" and "deliberately turned
	 * it off" are indistinguishable.
	 */
	NewCfgItem(IDC_MEDIAMETA_ENABLED,
		(new Cfg_Bool("/MediaMetadata/Enabled", s_MediaMetadataEnabled, true)));

	/** Obfuscation */
	NewCfgItem(IDC_SUPPORT_PO,
		(new Cfg_Bool(
			"/Obfuscation/IsClientCryptLayerSupported", s_IsClientCryptLayerSupported, true)));
	NewCfgItem(IDC_ENABLE_PO_OUTGOING,
		(new Cfg_Bool("/Obfuscation/IsCryptLayerRequested", s_bCryptLayerRequested, true)));
	NewCfgItem(IDC_ENFORCE_PO_INCOMING,
		(new Cfg_Bool(
			"/Obfuscation/IsClientCryptLayerRequired", s_IsClientCryptLayerRequired, false)));
#ifndef CLIENT_GUI
	// There is no need for GUI items for this two.
	s_MiscList.push_back(MkCfg_Int("/Obfuscation/CryptoPaddingLenght", s_byCryptTCPPaddingLength, 254));
	s_MiscList.push_back(MkCfg_Int("/Obfuscation/CryptoKadUDPKey", s_dwKadUDPKey, GetRandomUint32()));
#endif

#ifdef ENABLE_NAT_TRAVERSAL
	// 0: QUIC first, 1: uTP first. Either way the other one is tried when the first fails.
	s_MiscList.push_back(MkCfg_Int("/eMule/NatTPreferredTransport", s_natTPreferredTransport, 0));
#endif
	// Temporary off switch for our Kad buddy pointer (#2513), no widget; see
	// IsKadBuddyPointerEnabled().
	s_MiscList.push_back(new Cfg_Bool("/eMule/KadBuddyPointer", s_KadBuddyPointerEnabled, true));
	s_MiscList.push_back(MkCfg_Int("/eMule/KadMaxSourcePublishes",
		s_kadMaxSourcePublishes,
		Kademlia::KAD_SOURCE_PUBLISH_SLOTS.def));
	s_MiscList.push_back(MkCfg_Int("/eMule/KadMaxKeywordPublishes",
		s_kadMaxKeywordPublishes,
		Kademlia::KAD_KEYWORD_PUBLISH_SLOTS.def));

	NewCfgItem(IDC_ED2K_ACCELERATED_PUBLICATION,
		(new Cfg_Bool("/eMule/ED2KAcceleratedPublication", s_ED2KAcceleratedPublication, true)));

	/** Power management */
	NewCfgItem(IDC_PREVENT_SLEEP, new Cfg_SleepMode(s_sleepMode));

	/** The following does not have an associated widget or section */
	s_MiscList.push_back(new Cfg_Str("/eMule/Language", s_languageID));
	s_MiscList.push_back(new Cfg_Str("/eMule/YourHostname", s_yourHostname, ""));

	s_MiscList.push_back(MkCfg_Int("/eMule/AllcatType", s_allcatFilter, 0));

	s_MiscList.push_back(MkCfg_Int("/eMule/SmartIdState", s_smartidstate, 0));

#ifdef ENABLE_IPV6
	// AddressFamilies is read only in CamuleApp::OnInit, hence the restart note on its control.
	// Dual stack by default; a host without IPv6 falls back to the IPv4 listener.
	NewCfgItem(IDC_ADDRESSFAMILIES,
		(new Cfg_AddressFamilies("/eMule/AddressFamilies", s_addressFamiliesSetting, 1)));
	NewCfgItem(IDC_ADVERTISEIPV6MODE, MkCfg_Int("/eMule/AdvertiseIPv6Mode", s_advertiseIPv6Mode, 0));
#endif

	s_MiscList.push_back(new Cfg_Bool("/eMule/DropSlowSources", s_DropSlowSources, false));

	s_MiscList.push_back(
		new Cfg_Str("/eMule/KadNodesUrl", s_KadURL, "https://upd.emule-security.org/nodes.dat"));

	s_MiscList.push_back(MkCfg_Int("/eMule/ShowRatesOnTitle", s_showRatesOnTitle, 0));

	// IP2Country / GeoIP database -- three sources, all delivering the same MMDB binary
	// format that geoip/MaxMindDBDatabase reads via libmaxminddb. DB-IP is the no-account
	// default; MaxMind needs only the License Key (license-key URL form, no Account ID
	// required); Custom is a user-supplied URL (escape hatch).
	s_MiscList.push_back(new Cfg_Str("/eMule/GeoIPSource", s_GeoIPSource, "dbip"));
	s_MiscList.push_back(new Cfg_Str("/eMule/GeoIPLoadedSource", s_GeoIPLoadedSource, ""));
	s_MiscList.push_back(new Cfg_Str("/eMule/GeoIPMaxMindLicense", s_GeoIPMaxMindLicense, ""));
	s_MiscList.push_back(new Cfg_Str("/eMule/GeoIPCustomUrl", s_GeoIPCustomUrl, ""));
	s_MiscList.push_back(new Cfg_Bool("/eMule/GeoIPAutoUpdate", s_GeoIPAutoUpdate, true));

	// Drop the v3.0.x-WIP /eMule/GeoIPMaxMindAccount key if a previous
	// fork build wrote one -- never released, kept only to avoid clutter.
	wxConfigBase::Get()->DeleteEntry("/eMule/GeoIPMaxMindAccount");

	// Stored for years but never read.
	wxConfigBase::Get()->DeleteEntry("/eMule/DateTimeFormat");
	wxConfigBase::Get()->DeleteEntry("/eMule/ShowAllNotCats");
	wxConfigBase::Get()->DeleteEntry("/eMule/SplitterbarPosition");

	// Legacy single-URL setting -- preserved on disk for the one-shot migration that runs
	// from LoadPreferences(); after that the value is surfaced as Custom URL in the new UI
	// (with source forced to "custom" so the user's URL is not silently dropped).
	s_MiscList.push_back(new Cfg_Str("/eMule/GeoLiteCountryUpdateUrl", s_GeoIPUpdateUrl, ""));
	wxConfigBase::Get()->DeleteEntry("/eMule/GeoIPUpdateUrl"); // get rid of the old one for a while

	s_MiscList.push_back(new Cfg_Str("/AmuleApi/Path", s_sAmuleApiPath, "amuleapi"));

	s_MiscList.push_back(new Cfg_Str("/eMule/StatsServerName", s_StatsServerName, "Shorty's ED2K stats"));
	s_MiscList.push_back(new Cfg_Str(
		"/eMule/StatsServerURL", s_StatsServerURL, "https://ed2k.shortypower.org/?hash="));

	s_MiscList.push_back(new Cfg_Bool(
		"/ExternalConnect/TransmitOnlyUploadingClients", s_TransmitOnlyUploadingClients, false));

#ifndef AMULE_DAEMON
	// Colors have been moved from global prefs to CStatisticsDlg
	for (int i = 0; i < cntStatColors; i++) {
		wxString str = CFormat("/eMule/StatColor%i") % i;
		s_MiscList.push_back(new Cfg_Colour(str, CStatisticsDlg::acrStat[i]));
	}
#endif

	// User events
	for (unsigned int i = 0; i < CUserEvents::GetCount(); ++i) {
		// NewCfgItem cannot be used here, because these items have to be findable later,
		// which it would make impossible in amuled. The IDs assigned here are high enough
		// not to collide even on the daemon.
		s_CfgList[USEREVENTS_FIRST_ID + i * USEREVENTS_IDS_PER_EVENT + 1] =
			new Cfg_Bool("/UserEvents/" + CUserEvents::GetKey(i) + "/CoreEnabled",
				CUserEvents::GetCoreEnableVar(i),
				false);
		s_CfgList[USEREVENTS_FIRST_ID + i * USEREVENTS_IDS_PER_EVENT + 2] =
			new Cfg_Str("/UserEvents/" + CUserEvents::GetKey(i) + "/CoreCommand",
				CUserEvents::GetCoreCommandVar(i),
				"");
		s_CfgList[USEREVENTS_FIRST_ID + i * USEREVENTS_IDS_PER_EVENT + 3] =
			new Cfg_Bool("/UserEvents/" + CUserEvents::GetKey(i) + "/GUIEnabled",
				CUserEvents::GetGUIEnableVar(i),
				false);
		s_CfgList[USEREVENTS_FIRST_ID + i * USEREVENTS_IDS_PER_EVENT + 4] =
			new Cfg_Str("/UserEvents/" + CUserEvents::GetKey(i) + "/GUICommand",
				CUserEvents::GetGUICommandVar(i),
				"");
	}
}

void CPreferences::EraseItemList()
{
	while (s_CfgList.begin() != s_CfgList.end()) {
		delete s_CfgList.begin()->second;
		s_CfgList.erase(s_CfgList.begin());
	}

	CFGList::iterator it = s_MiscList.begin();
	for (; it != s_MiscList.end();) {
		delete *it;
		it = s_MiscList.erase(it);
	}
}

void CPreferences::LoadAllItems(wxConfigBase *cfg)
{
	if (cfg->HasEntry("/eMule/VerboseDebug")) {
		bool verbose = false;
		cfg->Read("/eMule/VerboseDebug", &verbose, false);
		if (verbose && !cfg->HasEntry("/eMule/LogLevel")) {
			cfg->Write("/eMule/LogLevel", LogLevelSettingName(LogLevel::Debug));
		}
		cfg->DeleteEntry("/eMule/VerboseDebug");
	}
#ifdef ENABLE_IPV6
	if (cfg->HasEntry("/eMule/AdvertiseIPv6") && !cfg->HasEntry("/eMule/AdvertiseIPv6Mode")) {
		bool storedAdvertiseIPv6 = false;
		cfg->Read("/eMule/AdvertiseIPv6", &storedAdvertiseIPv6, false);
		// The load loop below reads the new key, so writing it and dropping the old one is
		// enough; no in-memory assignment is needed here.
		cfg->Write("/eMule/AdvertiseIPv6Mode",
			static_cast<long>(LegacyAdvertiseIPv6Mode(storedAdvertiseIPv6)));
		cfg->DeleteEntry("/eMule/AdvertiseIPv6");
	}
#endif
	if (cfg->HasEntry("/MediaMetadata/FFProbePath")) {
		const wxString oldPath = cfg->Read("/MediaMetadata/FFProbePath", wxEmptyString);
		if (!oldPath.empty()) {
			AddLogLineN(_("Media metadata: FFProbePath is obsolete; aMule now uses its bundled "
				      "media parser. Removing the old setting."));
		}
		cfg->DeleteEntry("/MediaMetadata/FFProbePath");
		cfg->Flush();
	}
#ifndef CLIENT_GUI
	// Preserve values from old config. The global config object may not be set yet
	// when BuildItemList() is called, so we need to provide defaults later - here.
	if (cfg->HasEntry("/eMule/ExecOnCompletion")) {
		bool ExecOnCompletion;
		cfg->Read("/eMule/ExecOnCompletion", &ExecOnCompletion, false);
		// Assign to core command, that's the most likely it was.
		static_cast<Cfg_Bool *>(
			s_CfgList[USEREVENTS_FIRST_ID +
				  CUserEvents::DownloadCompleted * USEREVENTS_IDS_PER_EVENT + 1])
			->SetDefault(ExecOnCompletion);
		cfg->DeleteEntry("/eMule/ExecOnCompletion");
	}
	if (cfg->HasEntry("/eMule/ExecOnCompletionCommand")) {
		wxString ExecOnCompletionCommand;
		cfg->Read("/eMule/ExecOnCompletionCommand", &ExecOnCompletionCommand, "");
		static_cast<Cfg_Str *>(
			s_CfgList[USEREVENTS_FIRST_ID +
				  CUserEvents::DownloadCompleted * USEREVENTS_IDS_PER_EVENT + 2])
			->SetDefault(ExecOnCompletionCommand);
		cfg->DeleteEntry("/eMule/ExecOnCompletionCommand");
	}
#endif
	CFGMap::iterator it_a = s_CfgList.begin();
	for (; it_a != s_CfgList.end(); ++it_a) {
		it_a->second->LoadFromFile(cfg);
	}

	CFGList::iterator it_b = s_MiscList.begin();
	for (; it_b != s_MiscList.end(); ++it_b) {
		(*it_b)->LoadFromFile(cfg);
	}

#ifdef ENABLE_IPV6
	// A hand-edited or foreign value must reach neither the policy nor the choice control.
	s_advertiseIPv6Mode = static_cast<int>(NormalizeIPv6AdvertisingMode(s_advertiseIPv6Mode));
#endif

	// Validate the signed configuration value before narrowing to unsigned MiB.
	long writeBufferMiB = WriteBufferLimits::defaultMiB;
	cfg->Read("/eMule/WriteBufferLimitMiB", &writeBufferMiB, WriteBufferLimits::defaultMiB);
	SetWriteBufferLimitMiB(writeBufferMiB < 0 ? WriteBufferLimits::minMiB : writeBufferMiB);

	// Validate before unsigned narrowing: a negative or oversized hand-edited interval
	// must not wrap into a valid enabled value. Invalid configuration defaults to off.
	long reverifyDays = 0;
	cfg->Read("/eMule/SharedFileReverifyDays", &reverifyDays, 0);
	s_sharedFileReverifyDays =
		reverifyDays >= 0 && reverifyDays <= 3650 ? static_cast<uint32>(reverifyDays) : 0;

	// Drop the amuleapi credential digests an early 3.1.0 development build wrote here.
	// They are no longer read -- amuleapi-passwords is the only store -- and an unsalted MD5
	// left behind in amule.conf is worth removing rather than leaving to rot. Nothing to
	// migrate: the digests cannot be converted into the stretched form without the password,
	// so the operator sets the password once more.
	if (cfg->HasEntry("/AmuleApi/Password")) {
		cfg->DeleteEntry("/AmuleApi/Password");
	}
	if (cfg->HasEntry("/AmuleApi/GuestPassword")) {
		cfg->DeleteEntry("/AmuleApi/GuestPassword");
	}

	// Preserve old value of UDPDisable
	if (cfg->HasEntry("/eMule/UDPDisable")) {
		bool UDPDisable;
		cfg->Read("/eMule/UDPDisable", &UDPDisable, false);
		SetUDPDisable(UDPDisable);
		cfg->DeleteEntry("/eMule/UDPDisable");
	}

	// Preserve old value of UseSkinFiles
	if (cfg->HasEntry("/SkinGUIOptions/UseSkinFiles")) {
		bool UseSkinFiles;
		cfg->Read("/SkinGUIOptions/UseSkinFiles", &UseSkinFiles, false);
		if (!UseSkinFiles) {
			s_Skin.Clear();
		}
		cfg->DeleteEntry("/SkinGUIOptions/UseSkinFiles");
	}

	// Load debug-categories
	int count = theLogger.GetDebugCategoryCount();

	for (int i = 0; i < count; i++) {
		const CDebugCategory &cat = theLogger.GetDebugCategory(i);

		bool enabled = false;
		cfg->Read("/Debug/Cat_" + cat.GetName(), &enabled);

		theLogger.SetEnabled(cat.GetType(), enabled);
	}

	SetLogLevel(s_logLevel);
	SetVerboseLogfile(s_bVerboseLogfile);

	// Now do some post-processing / sanity checking on the values we just loaded
#ifndef CLIENT_GUI
	CheckUlDlRatio();
	SetPort(s_port);
	if (s_byCryptTCPPaddingLength > 254) {
		s_byCryptTCPPaddingLength = GetRandomUint8() % 254;
	}
	SetSlotAllocation(s_slotallocation);

	// One-time bump of the raised MaxConnectionsPerFiveSeconds default (20 -> 50). An
	// existing config holds the old default and would never pick up the new one. The marker
	// makes this run exactly once, and the == 20 guard means a value the user set (including
	// a deliberate 20 after this upgrade) is left alone.
	//
	// The value is written straight into cfg alongside the marker, not just into the
	// s_MaxConperFive static: amuled never calls Save()/SaveAllItems, so a static-only bump
	// is lost on exit while the explicitly-written marker persists -- which on the next boot
	// suppresses the re-run and reverts the value to the un-bumped 20.
	if (!cfg->HasEntry("/eMule/MaxConPerFiveDefaultBumped")) {
		if (s_MaxConperFive == 20) {
			s_MaxConperFive = 50;
			cfg->Write("/eMule/MaxConnectionsPerFiveSeconds", (long)s_MaxConperFive);
		}
		cfg->Write("/eMule/MaxConPerFiveDefaultBumped", true);
	}

	// amule.conf may have been edited by hand.
	s_kadMaxSourceSearches = static_cast<uint16>(KAD_MAX_SOURCE_SEARCHES.Clamp(s_kadMaxSourceSearches));
	s_kadSourceReaskMins = KAD_SOURCE_REASK_MINUTES.Clamp(s_kadSourceReaskMins);
	s_kadMaxServedBuddies =
		static_cast<uint32>(Kademlia::KAD_SERVED_BUDDIES.Clamp(s_kadMaxServedBuddies));
	s_sourceReaskMins = SOURCE_REASK_MINUTES.Clamp(s_sourceReaskMins);
#ifdef AMULE_SOURCE_REASK_TEST_HOOK
	// Compiled only for the daemon in integration-test builds; opt-in per process. Below the range,
	// so a reask comes within a test.
	wxString reaskMinutes;
	unsigned long minutes = 0;
	if (wxGetEnv("AMULE_TEST_SOURCE_REASK_MIN", &reaskMinutes) && reaskMinutes.ToULong(&minutes)) {
		s_sourceReaskMins = minutes;
	}
#endif
	s_kadMaxSourcePublishes =
		static_cast<uint32>(Kademlia::KAD_SOURCE_PUBLISH_SLOTS.Clamp(s_kadMaxSourcePublishes));
	s_kadMaxKeywordPublishes =
		static_cast<uint32>(Kademlia::KAD_KEYWORD_PUBLISH_SLOTS.Clamp(s_kadMaxKeywordPublishes));
#endif

	// Compile the shared-file exclusion filter from the values just loaded.
	RecompileShareExcludeFilter();
}

void CPreferences::SaveAllItems(wxConfigBase *cfg)
{
	// Save the Cfg values
	CFGMap::iterator it_a = s_CfgList.begin();
	for (; it_a != s_CfgList.end(); ++it_a)
		it_a->second->SaveToFile(cfg);

	CFGList::iterator it_b = s_MiscList.begin();
	for (; it_b != s_MiscList.end(); ++it_b)
		(*it_b)->SaveToFile(cfg);

	// Save debug-categories
	int count = theLogger.GetDebugCategoryCount();

	for (int i = 0; i < count; i++) {
		const CDebugCategory &cat = theLogger.GetDebugCategory(i);

		cfg->Write("/Debug/Cat_" + cat.GetName(), cat.IsEnabled());
	}
}

void CPreferences::SetLogLevel(LogLevel level)
{
	s_logLevel = level;
	theLogger.SetLogLevel(level);
}

void CPreferences::SetVerboseLogfile(bool val)
{
	s_bVerboseLogfile = val;
	theLogger.SetVerboseLogfile(val);
}

void CPreferences::SetMaxUpload(uint32 in)
{
	if (s_maxupload != in) {
		s_maxupload = in;

		// Ensure that the ratio is upheld
		CheckUlDlRatio();
	}
}

void CPreferences::SetMaxDownload(uint32 in)
{
	if (s_maxdownload != in) {
		s_maxdownload = in;

		// Ensure that the ratio is upheld
		CheckUlDlRatio();
	}
}

void CPreferences::UnsetAutoServerStart()
{
	s_autoserverlist = false;
}

// Here we slightly limit the users' ability to be a bad citizen: for very low upload
// rates we force a low download rate, so as to discourage this type of leeching. We are
// Open Source, and whoever wants it can do his own mod to get around this, but the
// packaged product will try to enforce good behavior.
//
// Kry note: of course, any leecher mod will be banned asap.
void CPreferences::CheckUlDlRatio()
{
	// Backwards compatibility
	if (s_maxupload == 0xFFFF)
		s_maxupload = UNLIMITED;

	// Backwards compatibility
	if (s_maxdownload == 0xFFFF)
		s_maxdownload = UNLIMITED;

	if (s_maxupload == UNLIMITED)
		return;

	// Enforce the limits
	if (s_maxupload < 4) {
		if ((s_maxupload * 3 < s_maxdownload) || (s_maxdownload == 0))
			s_maxdownload = s_maxupload * 3;
	} else if (s_maxupload < 10) {
		if ((s_maxupload * 4 < s_maxdownload) || (s_maxdownload == 0))
			s_maxdownload = s_maxupload * 4;
	}
}

void CPreferences::Save()
{
#ifndef CLIENT_GUI
	WriteUserHashFile(s_configDir + "preferences.dat", s_userhash);
#endif

	SavePreferences();

	SaveSharedFolders();

	// GUI-local only, see SavePathMappings' declaration -- a no-op body on a non-CLIENT_GUI
	// build, called here for the same reason SaveSharedFolders is: PrefsUnifiedDlg::OnOk()
	// harvests the dialog's edits into glob_prefs before calling Save(), so a successful
	// commit lands here alongside the rest.
	SavePathMappings();

	// Apply a possibly-changed MMapEnabled immediately (local prefs dialog or a remote EC
	// set that routes through Save()); safe to flip with active transfers -- see
	// CFileArea::SetMMapEnabled. Core/daemon only; the remote GUI does not link CFileArea.
#ifndef CLIENT_GUI
	CFileArea::SetMMapEnabled(s_mmapEnabled);
#endif
}

static bool SavePathList(const wxString &filename, const CPreferences::PathList &list)
{
	wxArrayString lines;
	for (const CPath &dir : list) {
		lines.Add(dir.GetRaw());
	}
	return SaveTextLines(filename, lines);
}

bool CPreferences::SaveSharedFolders()
{
#ifndef CLIENT_GUI
	const bool explicitSaved =
		SavePathList(s_configDir + "shareddir-explicit.dat", shareddir_explicit_list);
	const bool recursiveSaved =
		SavePathList(s_configDir + "shareddir-recursive.dat", shareddir_recursive_list);
	return explicitSaved && recursiveSaved;
#else
	return true;
#endif
}

CPreferences::~CPreferences()
{
	DeleteContents(m_CatList);
}

int32 CPreferences::GetRecommendedMaxConnections()
{
#ifndef CLIENT_GUI
	int iRealMax = PlatformSpecific::GetMaxConnections();
	if (iRealMax == -1 || iRealMax > 520) {
		return 500;
	}
	if (iRealMax < 20) {
		return iRealMax;
	}
	if (iRealMax <= 256) {
		return iRealMax - 10;
	}
	return iRealMax - 20;
#else
	return 500;
#endif
}

wxArrayString CPreferences::GetServerListURLs()
{
#ifdef CLIENT_GUI
	return s_serverListURLs;
#else
	return ServerListSources::Read(GetConfigDir() + "addresses.dat");
#endif
}

bool CPreferences::SetServerListURLs(const wxArrayString &urls)
{
	wxArrayString unique;
	for (const auto &url : urls) {
		if (!ServerListSources::IsValid(url) || url.Find('\n') != wxNOT_FOUND ||
			url.Find('\r') != wxNOT_FOUND)
			return false;
		if (unique.Index(url) == wxNOT_FOUND)
			unique.Add(url);
	}
#ifndef CLIENT_GUI
	wxTempFile file(GetConfigDir() + "addresses.dat");
	if (!file.IsOpened())
		return false;
	for (const auto &url : unique) {
		if (!file.Write(url + "\n", wxConvUTF8))
			return false;
	}
	if (!file.Commit())
		return false;
#endif
	s_serverListURLs = unique;
	return true;
}

wxString CPreferences::GetEd2kServersUrl()
{
	const auto urls = GetServerListURLs();
	return urls.empty() ? wxString() : urls[0];
}

bool CPreferences::SetEd2kServersUrl(const wxString &url)
{
	auto urls = GetServerListURLs();
	if (!urls.empty())
		urls.RemoveAt(0);
	if (!url.empty())
		urls.Insert(url, 0);
	return SetServerListURLs(urls);
}

void CPreferences::SavePreferences()
{
	wxConfigBase *cfg = wxConfigBase::Get();

	cfg->Write("/eMule/AppVersion", VERSION);

	// Save the options
	SaveAllItems(cfg);

	// Ensure that the changes are saved to disk.
	cfg->Flush();

	// On a fresh install the file did not exist when the startup pass ran, so wxFileConfig
	// has only just created it -- with whatever the umask allows, which on Debian and Ubuntu
	// is group-writable. Tighten it here, once it exists. Cheap to repeat: RestrictToOwner
	// stats first and does nothing when the mode is already owner-only, which it stays,
	// because wxFileConfig carries the mode across the replace it does on every later save.
	// theApp->m_configFile, not a literal: this file is compiled into amulegui too, where
	// the config is remote.conf. Hardcoding "amule.conf" here left a fresh amulegui
	// install's remote.conf at the umask default until its next start.
	const wxString &configFile = theApp->m_configFile;
	RestrictToOwner(CPath(GetConfigDir() + configFile));
	RestrictToOwner(CPath(GetConfigDir() + configFile + ".bak"));
}

void CPreferences::SaveCats()
{
	if (GetCatCount()) {
		wxConfigBase *cfg = wxConfigBase::Get();

		// Save the main cat.
		cfg->Write("/eMule/AllcatType", (int)s_allcatFilter);

		// The first category is the default one and should not be counted

		cfg->Write("/General/Count", (long)(m_CatList.size() - 1));

		uint32 maxcat = m_CatList.size();
		for (uint32 i = 1; i < maxcat; i++) {
			WriteCat(i);
		}
		// remove deleted cats from config
		while (cfg->DeleteGroup(CFormat("/Cat#%i") % maxcat++)) {
		}

		cfg->Flush();
		m_savedCatCount = static_cast<long>(m_CatList.size()) - 1;
	}
}

void CPreferences::WriteCat(uint32 index)
{
	wxConfigBase *cfg = wxConfigBase::Get();
	cfg->SetPath(CFormat("/Cat#%i") % index);

	cfg->Write("Title", m_CatList[index]->title);
	cfg->Write("Incoming", CPath::ToUniv(m_CatList[index]->path));
	cfg->Write("Comment", m_CatList[index]->comment);
	cfg->Write("Color", wxString(CFormat("%u") % m_CatList[index]->color));
	cfg->Write("Priority", (int)m_CatList[index]->prio);
}

void CPreferences::SavePathMappings()
{
#ifdef CLIENT_GUI
	wxConfigBase *cfg = wxConfigBase::Get();

	cfg->Write("/PathMappings/Count", (long)m_pathMappings.size());

	for (size_t i = 0; i < m_pathMappings.size(); ++i) {
		cfg->SetPath(CFormat("/PathMapping#%zu") % (i + 1));
		cfg->Write("Remote", m_pathMappings[i].remotePrefix);
		cfg->Write("Local", CPath::ToUniv(m_pathMappings[i].localPrefix));
	}
	// Remove any rows left over from a longer list on a previous save.
	size_t stale = m_pathMappings.size() + 1;
	while (cfg->DeleteGroup(CFormat("/PathMapping#%zu") % stale++)) {
	}

	cfg->Flush();
#endif
}

void CPreferences::LoadPathMappings()
{
#ifdef CLIENT_GUI
	wxConfigBase *cfg = wxConfigBase::Get();

	m_pathMappings.clear();
	const long count = cfg->Read("/PathMappings/Count", 0l);
	for (long i = 1; i <= count; ++i) {
		cfg->SetPath(CFormat("/PathMapping#%li") % i);

		PathMapping mapping;
		// Stripped here too, not just at entry (OnPathMappingAdd): an existing config saved
		// before this fix, or one hand-edited, can still carry a trailing separator, and
		// CPath's constructor does not strip one -- see ApplyPathMapping()'s substitution.
		mapping.remotePrefix = TrimRemotePrefix(cfg->Read("Remote", ""));
		mapping.localPrefix = CPath(StripSeparators(
			CPath::FromUniv(cfg->Read("Local", "")).GetRaw(), wxString::trailing));

		if (mapping.remotePrefix.IsEmpty() || !mapping.localPrefix.IsOk()) {
			AddLogLineN(_("Invalid path mapping found, skipping"));
			continue;
		}
		m_pathMappings.push_back(mapping);
	}
#endif
}

wxString CPreferences::TrimRemotePrefix(const wxString &prefix)
{
	wxString trimmed = prefix;
	while (!trimmed.IsEmpty()) {
		const wxChar last = trimmed.Last();
		if (last != wxT('/') && last != wxT('\\')) {
			break;
		}
		trimmed.RemoveLast();
	}
	return trimmed;
}

wxString CPreferences::ApplyPathMapping(const wxString &remotePath) const
{
#ifdef CLIENT_GUI
	for (const PathMapping &mapping : m_pathMappings) {
		if (mapping.remotePrefix.IsEmpty() || !remotePath.StartsWith(mapping.remotePrefix)) {
			continue;
		}
		const size_t prefixLen = mapping.remotePrefix.length();
		if (remotePath.length() > prefixLen) {
			// A bare StartsWith() also matches "/mnt/data-old/f" against a "/mnt/data"
			// mapping. The daemon's OS is not known here, so accept either separator
			// convention rather than assuming one.
			const wxChar next = remotePath[prefixLen];
			if (next != wxT('/') && next != wxT('\\')) {
				continue;
			}
		}
		wxString mapped = mapping.localPrefix.GetRaw() + remotePath.Mid(prefixLen);
#ifdef __WINDOWS__
		// The remainder is the daemon's, in the daemon's convention, so a POSIX daemon
		// contributes '/' to a path that is about to be handed to Win32. Most of Win32
		// accepts that, but not all of it -- the "explorer /select," this feature exists to
		// make work is the awkward one -- so normalise. Safe in this direction only: '/'
		// cannot appear in a Windows filename, whereas '\\' is a perfectly ordinary character
		// in a POSIX one, so the mirror rewrite would corrupt names rather than fix
		// separators.
		mapped.Replace("/", "\\");
#endif
		return mapped;
	}
#endif
	return remotePath;
}

// 2.3.x's default GeoLiteCountryUpdateUrl was .../GeoLiteCountry/GeoIP.dat.gz:
// a legacy libGeoIP database the MaxMindDB reader can never parse.
static bool IsLegacyGeoIPDatUrl(const wxString &url)
{
	wxString path = url.BeforeFirst('?').BeforeFirst('#').Lower();
	while (path.EndsWith(".gz") || path.EndsWith(".bz2") || path.EndsWith(".zip") ||
		path.EndsWith(".tar")) {
		path = path.BeforeLast('.');
	}
	return path.EndsWith(".dat");
}

void CPreferences::LoadPreferences()
{
	LoadCats();
#ifndef CLIENT_GUI
	// Migrate once, and remove the old key only after the list is safely on disk.
	// Retain every valid legacy source, including the old default.
	wxConfigBase *cfg = wxConfigBase::Get();
	wxString legacy;
	const bool hadLegacy = cfg->Read("/eMule/Ed2kServersUrl", &legacy);
	const wxString path = GetConfigDir() + "addresses.dat";
	const bool exists = wxFileExists(path);
	wxArrayString urls;
	// A failed read is not an empty list: replacing it would lose existing sources.
	if ((hadLegacy || !exists) && (ServerListSources::Read(path, urls) || !exists)) {
		bool changed = !exists;
		if (ServerListSources::IsValid(legacy)) {
			const int index = urls.Index(legacy);
			if (index == wxNOT_FOUND) {
				urls.Insert(legacy, 0);
				changed = true;
			} else if (index != 0 && legacy != "https://upd.emule-security.org/server.met") {
				urls.RemoveAt(static_cast<size_t>(index));
				urls.Insert(legacy, 0);
				changed = true;
			}
		} else if (!exists && (!hadLegacy || !legacy.empty())) {
			urls.Add("https://upd.emule-security.org/server.met");
		}
		if ((!changed || SetServerListURLs(urls)) && hadLegacy) {
			cfg->DeleteEntry("/eMule/Ed2kServersUrl");
			cfg->Flush();
		}
	}
#endif

	// One-shot migration of the v2.x GeoLiteCountryUpdateUrl into the new three-source
	// model. Triggers only when the user had a non-empty URL configured *and* has not yet
	// touched the new GeoIPSource selector (which defaults to "dbip"). The URL becomes the
	// Custom URL and the source flips to "custom" so the user's setting carries forward.
	// Subsequent loads see GeoIPSource == "custom" and skip the migration.
	if (!s_GeoIPUpdateUrl.IsEmpty() && s_GeoIPSource == "dbip" && s_GeoIPCustomUrl.IsEmpty()) {
		s_GeoIPCustomUrl = s_GeoIPUpdateUrl;
		s_GeoIPSource = "custom";
		s_GeoIPUpdateUrl.clear();
	}

	// 3.0.1 shipped that migration without this guard, so 2.3.x configs landed on an
	// unreadable Custom source with no way back -- GeoIPSource == "custom" skips the
	// migration forever. Repair those too, not just the one migrating right now.
	if (s_GeoIPSource == "custom" && IsLegacyGeoIPDatUrl(s_GeoIPCustomUrl)) {
		s_GeoIPCustomUrl.clear();
		s_GeoIPSource = "dbip";
		// The recorded provenance points at a file we are about to discard;
		// empty just means "no attribution", which the status line handles.
		s_GeoIPLoadedSource.clear();
	}

	// Push the loaded MMapEnabled value into CFileArea (no-op where mmap is not compiled
	// in). Also happens after every Save(), so preference changes -- local dialog or
	// remote-set over EC -- take effect on the next block. Only the core/daemon owns file
	// I/O; the remote GUI (CLIENT_GUI) ships the preference to the daemon over EC and never
	// links CFileArea. The core also knows its own mmap capability at compile time; the
	// remote GUI learns it from the daemon's EC preferences response (see CEC_Prefs_Packet).
#ifndef CLIENT_GUI
#ifdef MMAP_SUPPORTED
	s_mmapSupported = true;
#else
	s_mmapSupported = false;
#endif
	CFileArea::SetMMapEnabled(s_mmapEnabled);
#endif
}

CPreferences::GeoIPSource CPreferences::GetGeoIPSource()
{
	if (s_GeoIPSource == "maxmind")
		return GeoIPSourceMaxMind;
	if (s_GeoIPSource == "custom")
		return GeoIPSourceCustom;
	return GeoIPSourceDBIP;
}

void CPreferences::SetGeoIPSource(GeoIPSource v)
{
	switch (v) {
	case GeoIPSourceMaxMind:
		s_GeoIPSource = "maxmind";
		break;
	case GeoIPSourceCustom:
		s_GeoIPSource = "custom";
		break;
	case GeoIPSourceDBIP:
	default:
		s_GeoIPSource = "dbip";
		break;
	}
}

void CPreferences::SetGeoIPLoadedSource(GeoIPSource v)
{
	switch (v) {
	case GeoIPSourceMaxMind:
		s_GeoIPLoadedSource = "maxmind";
		break;
	case GeoIPSourceCustom:
		s_GeoIPLoadedSource = "custom";
		break;
	case GeoIPSourceDBIP:
	default:
		s_GeoIPLoadedSource = "dbip";
		break;
	}
}

wxString CPreferences::GetGeoIPResolvedDownloadUrl(int monthOffset)
{
	switch (GetGeoIPSource()) {
	case GeoIPSourceDBIP: {
		// DB-IP publishes a fresh dataset per calendar month at a predictable URL. Substitute
		// YYYY-MM at request time; monthOffset lets the caller retry the previous month when
		// the new month's file has not published yet (commonly the first few days after a
		// month boundary). DB-IP retains the previous month's file at the same URL scheme so
		// the fallback resolves cleanly.
		wxDateTime when = wxDateTime::Now();
		if (monthOffset != 0) {
			when = wxDateTime::Now() + wxDateSpan::Months(monthOffset);
		}
		return wxString::Format("https://download.db-ip.com/free/dbip-country-lite-%04d-%02d.mmdb.gz",
			when.GetYear(),
			when.GetMonth() + 1);
	}
	case GeoIPSourceMaxMind: {
		// License-key-only URL form. MaxMind also publishes a basic-auth URL that pairs the
		// License Key with an Account ID, but the License Key alone is sufficient for the
		// public GeoLite2 endpoint, so the UX stays a single field. Users who specifically
		// need the basic-auth form can fall back to Custom URL.
		if (s_GeoIPMaxMindLicense.IsEmpty()) {
			return wxEmptyString;
		}
		return wxString::Format("https://download.maxmind.com/app/geoip_download"
					"?edition_id=GeoLite2-Country&license_key=%s&suffix=tar.gz",
			s_GeoIPMaxMindLicense);
	}
	case GeoIPSourceCustom:
		return s_GeoIPCustomUrl;
	}
	return wxEmptyString;
}

void CPreferences::LoadCats()
{
	// default cat ... Meow! =(^.^)=
	Category_Struct *defaultcat = new Category_Struct;
	defaultcat->prio = 0;
	defaultcat->color = 0;

	AddCat(defaultcat);

	wxConfigBase *cfg = wxConfigBase::Get();

	long max = cfg->Read("/General/Count", 0l);

	for (int i = 1; i <= max; i++) {
		cfg->SetPath(CFormat("/Cat#%i") % i);

		Category_Struct *newcat = new Category_Struct;

		newcat->title = cfg->Read("Title", "");
		newcat->path = CPath::FromUniv(cfg->Read("Incoming", ""));

		// Some sanity checking
		if (newcat->title.IsEmpty() || !newcat->path.IsOk()) {
			AddLogLineN(_("Invalid category found, skipping"));

			delete newcat;
			continue;
		}

		newcat->comment = cfg->Read("Comment", "");
		newcat->prio = cfg->Read("Priority", 0l);
		newcat->color = StrToULong(cfg->Read("Color", "0"));

		AddCat(newcat);

		if (!newcat->path.DirExists()) {
			CPath::MakeDir(newcat->path);
		}
	}
}

uint16 CPreferences::GetDefaultMaxConperFive()
{
	return MAXCONPER5SEC;
}

uint32 CPreferences::AddCat(Category_Struct *cat)
{
	m_CatList.push_back(cat);

	return m_CatList.size() - 1;
}

void CPreferences::RemoveCat(size_t index)
{
	if (index < m_CatList.size()) {
		CatList::iterator it = m_CatList.begin() + index;

		const CPath removedPath = (*it)->path;

		delete *it;

		m_CatList.erase(it);
		// The categories after it moved down one number, which the config does not know yet.
		m_savedCatCount = -1;

		// Remove the category directory from shares, unless something else shares it. Scheduled,
		// not inline: this is reached from the EC_OP_DELETE_CATEGORY handler as well as the GUI,
		// and an inline walk there blocks the whole EC lane.
		theApp->sharedfiles->RequestFolderUpdate(CPath(), removedPath);
	}
}

uint32 CPreferences::GetCatCount()
{
	return m_CatList.size();
}

Category_Struct *CPreferences::GetCategory(size_t index)
{
	wxASSERT(index < m_CatList.size());

	return m_CatList[index];
}

// The index can come from a link or an EC client before AddDownload() validates it, which files
// an unknown category under the default one: answer for that.
const CPath &CPreferences::GetCatPath(uint32 index)
{
	if (index >= m_CatList.size()) {
		return thePrefs::GetIncomingDir();
	}
	return m_CatList[index]->path;
}

uint32 CPreferences::GetCatColor(size_t index)
{
	if (index >= m_CatList.size()) {
		return 0;
	}
	return m_CatList[index]->color;
}

bool CPreferences::CreateCategory(Category_Struct *&category,
	const wxString &name,
	const CPath &path,
	const wxString &comment,
	uint32 color,
	uint8 prio)
{
	category = new Category_Struct();
	category->path = thePrefs::GetIncomingDir(); // set a default in case path is invalid
	uint32 cat = AddCat(category);
	return UpdateCategory(cat, name, path, comment, color, prio);
}

bool CPreferences::UpdateCategory(uint32 cat,
	const wxString &name,
	const CPath &path,
	const wxString &comment,
	uint32 color,
	uint8 prio)
{
	// Backstop for the index. CreateCategory and the category dialog both pass one that is
	// valid by construction; the EC handler does not, and its value comes straight off the
	// wire. Returning false rather than indexing keeps an out-of-range id from reaching
	// m_CatList, which is a std::vector -- operator[] past the end is undefined, and what it
	// actually did was hand back a garbage pointer that the path comparison below
	// dereferenced (amule-org/amule#1227). Callers already treat false as "not applied".
	if (cat >= m_CatList.size()) {
		return false;
	}
	Category_Struct *category = m_CatList[cat];

	// return true if path is ok, false if not
	bool ret = true;
	if (!path.IsOk() || (!path.DirExists() && !CPath::MakeDir(path))) {
		ret = false;
		// keep path as it was
	} else if (category->path != path) {
		// Path changed: add files in the new path and remove those from the old, unless
		// something else shares it. Scheduled for the same reason as the removal above --
		// EC_OP_UPDATE_CATEGORY reaches here through CEC_Category_Tag::Apply.
		const CPath oldPath = category->path;
		category->path = path;
		if (cat == 0) {
			// The default category is not one of the folders the full walk reads (that is the
			// incoming folder), so it is left to a full reload, as before.
			AddDebugLogLineN(logKnownFiles,
				"Full reload of the shared files: the default category's folder changed");
			theApp->sharedfiles->RequestReload();
		} else {
			theApp->sharedfiles->RequestFolderUpdate(path, oldPath);
		}
	}
	category->title = name;
	category->comment = comment;
	category->color = color;
	category->prio = prio;

	// Only this category's group when the config holds the others already, as it does after a
	// first SaveCats(): writing every group made each change cost as much as the whole list,
	// and a burst of new categories cost the square of it. A new category is the one past them.
	const long count = static_cast<long>(m_CatList.size()) - 1;
	const bool isNewest = static_cast<long>(cat) == count;
	if (m_savedCatCount >= 0 &&
		(count == m_savedCatCount || (count == m_savedCatCount + 1 && isNewest))) {
		wxConfigBase *cfg = wxConfigBase::Get();
		cfg->Write("/eMule/AllcatType", (int)s_allcatFilter);
		cfg->Write("/General/Count", count);
		if (cat != 0) {
			WriteCat(cat);
		}
		cfg->Flush();
		m_savedCatCount = count;
	} else {
		SaveCats();
	}
	return ret;
}

wxString CPreferences::GetBrowser()
{
	wxString cmd(s_CustomBrowser);
#ifndef __WINDOWS__
	if (s_BrowserTab) {
		// This is certainly not the best way to do it, but I'm lazy
		if (("mozilla" == cmd.Right(7)) || ("firefox" == cmd.Right(7)) ||
			("MozillaFirebird" == cmd.Right(15))) {
			cmd += " -remote 'openURL(%s, new-tab)'";
		}
		if (("galeon" == cmd.Right(6)) || ("epiphany" == cmd.Right(8))) {
			cmd += " -n '%s'";
		}
		if ("opera" == cmd.Right(5)) {
			cmd += " --newpage '%s'";
		}
		if ("netscape" == cmd.Right(8)) {
			cmd += " -remote 'openURLs(%s,new-tab)'";
		}
	}
#endif /* !__WINDOWS__ */
	return cmd;
}

void CPreferences::SetFilteringClients(bool val)
{
	if (val != s_IPFilterClients) {
		s_IPFilterClients = val;
		if (val) {
			theApp->clientlist->FilterQueues();
		}
	}
}

void CPreferences::SetFilteringServers(bool val)
{
	if (val != s_IPFilterServers) {
		s_IPFilterServers = val;
		if (val) {
			theApp->serverlist->FilterServers();
		}
	}
}

void CPreferences::SetIPFilterLevel(uint8 level)
{
	if (level != s_filterlevel) {
		// Set the new access-level
		s_filterlevel = level;
#ifndef CLIENT_GUI
		// and reload the filter
		NotifyAlways_IPFilter_Reload();
#endif
	}
}

void CPreferences::SetPort(uint16 val)
{
	// Warning: Check for +3, because server UDP is TCP+3

	if (val + 3 > 65535) {
		AddLogWarningC(_("TCP port can't be higher than 65532 due to server UDP socket being TCP+3"));
		AddLogLineN(CFormat(_("Default port will be used (%d)")) % DEFAULT_TCP_PORT);
		s_port = DEFAULT_TCP_PORT;
	} else {
		s_port = val;
	}
}

namespace
{

// Load one path per line. Returns true if the file was opened (even if
// empty); false if it did not exist or could not be opened.
//
// Every line is kept regardless of whether the path currently exists on disk. The loader
// used to call DirExists() and drop non-existing entries here, but
// ReloadSharedFolders' trailing SaveSharedFolders() then persisted the post-filter list
// back to disk -- so one transiently inaccessible directory at load
// time (USB unmounted, NFS hiccup, permission glitch) silently destroyed the user's
// saved shared-dir configuration (#703).
//
// All downstream consumers of shareddir_list already handle non-existing entries
// gracefully: AddFilesFromDirectory in SharedFileList.cpp logs "Shared directory not
// found, skipping" and returns; ExpandRecursiveRoot early-returns; the SharedDirWatcher
// skips inaccessible roots. So keeping them in the in-memory list and on disk is
// harmless and lets the user recover automatically once the path is accessible again.
//
// aMule writes UTF-8. eMule writes its shareddir.dat as UTF-16LE behind a byte-order mark.
bool LoadDirListFile(const wxString &path, CPreferences::PathList &out)
{
	out.clear();
	wxArrayString lines;
	wxFile raw;
	char bom[2] = {};
	if (wxFileExists(path) && raw.Open(path) && raw.Read(bom, 2) == 2 && bom[0] == '\xFF' &&
		bom[1] == '\xFE') {
		std::vector<char> bytes(static_cast<size_t>(raw.Length() - 2));
		if (!bytes.empty() &&
			raw.Read(bytes.data(), bytes.size()) != static_cast<ssize_t>(bytes.size())) {
			return false;
		}
		const wxString text(bytes.data(), wxMBConvUTF16LE(), bytes.size());
		// A failed conversion yields an empty string: an unreadable file, not an empty one.
		if (!bytes.empty() && text.IsEmpty()) {
			return false;
		}
		for (wxString line : wxSplit(text, '\n', '\0')) {
			line.Trim(true).Trim(false);
			if (!line.IsEmpty() && !line.StartsWith("#")) {
				lines.Add(line);
			}
		}
	} else {
		raw.Close();
		CTextFile file;
		if (!file.Open(path, CTextFile::read)) {
			return false;
		}
		lines = file.ReadLines(txtReadDefault, wxConvUTF8);
		if (!lines.IsEmpty() && lines[0].StartsWith(wxString(wxUniChar(0xFEFF)))) {
			lines[0].Remove(0, 1);
		}
	}
	for (const wxString &line : lines) {
		out.emplace_back(line);
	}
	return true;
}

// eMule ends every folder with a separator. Strip it, but keep a root such as "/" or "C:\".
CPath WithoutTrailingSeparator(const CPath &dir)
{
	wxString raw = dir.GetRaw();
	while (raw.length() > 1 && wxFileName::IsPathSeparator(raw.Last()) &&
		!(raw.length() == 3 && raw[1] == ':')) {
		raw.RemoveLast();
	}
	return CPath(raw);
}

bool LoadLegacySharedDirFile(const wxString &path, CPreferences::PathList &out)
{
	if (!LoadDirListFile(path, out)) {
		return false;
	}
	for (CPath &dir : out) {
		dir = WithoutTrailingSeparator(dir);
	}
	return true;
}

// The explicit and recursive lists as saved. Until either file exists, the shareddir.dat an
// older aMule or eMule wrote stands in for the explicit list: none of it is made recursive, so
// the watcher (#591/#606) does not start sharing new subfolders on its own. Returns true when
// the lists came from shareddir.dat.
bool LoadSharedFolderIntents(const wxString &configDir,
	CPreferences::PathList &explicitList,
	CPreferences::PathList &recursiveList)
{
	const bool haveExplicit = LoadDirListFile(configDir + "shareddir-explicit.dat", explicitList);
	const bool haveRecursive = LoadDirListFile(configDir + "shareddir-recursive.dat", recursiveList);
	return !haveExplicit && !haveRecursive &&
	       LoadLegacySharedDirFile(configDir + "shareddir.dat", explicitList);
}

// shareddir.dat was the union older versions read and wrote. It is read once, to migrate. One
// that turns up later, from an older aMule or a script, is ignored: say so, name the folders it
// would have shared, and remove it so it cannot look like configuration. One that cannot be read
// is left in place.
void RetireLegacySharedDirFile(const wxString &configDir,
	bool migrated,
	bool saved,
	const CShareExcludeFilter &filter,
	const CPreferences::PathList &explicitList,
	const CPreferences::PathList &recursiveList)
{
	const wxString legacy = configDir + "shareddir.dat";
	if (!wxFileExists(legacy)) {
		return;
	}
	if (migrated) {
		// Without the new files on disk, removing the old one would lose the shares.
		if (!saved) {
			return;
		}
		AddLogLineN(
			CFormat(_("Moved the shared folders from %s to shareddir-explicit.dat")) % legacy);
	} else {
		CPreferences::PathList listed;
		if (!LoadLegacySharedDirFile(legacy, listed)) {
			AddLogWarningC(
				CFormat(_("Could not read %s. It is left in place and ignored.")) % legacy);
			return;
		}
		std::set<wxString> known;
		for (const CPath &dir : explicitList) {
			known.insert(dir.GetRaw());
		}
		wxString ignored;
		unsigned count = 0;
		for (const CPath &dir : ShareExclude::UncoveredDirs(filter, recursiveList, listed)) {
			if (known.count(dir.GetRaw())) {
				continue;
			}
			if (++count <= 10) {
				ignored += "\n  " + dir.GetPrintable();
			}
		}
		// aMule 3.0 to 3.2 wrote the union of the two files: nothing is lost then.
		if (!count) {
			AddLogLineN(
				CFormat(_("Removing %s: its folders are already in shareddir-explicit.dat "
					  "and shareddir-recursive.dat")) %
				legacy);
		} else {
			AddLogWarningC(
				CFormat(_("Ignoring %s: shared folders are kept in shareddir-explicit.dat "
					  "and shareddir-recursive.dat. The file will be removed.")) %
				legacy);
			AddLogWarningC(CFormat(wxPLURAL("%u folder listed only there is not shared:%s",
					       "%u folders listed only there are not shared:%s",
					       count)) %
				       count % ignored);
		}
	}
	if (!wxRemoveFile(legacy)) {
		AddLogWarningC(CFormat(_("Could not remove %s")) % legacy);
	}
}

} // namespace

void CPreferences::LoadAllowedRemoteDirRoots()
{
	// One path per line, like shareddir-explicit.dat -- a path can contain any delimiter, so no CSV.
	// Absent file -> empty list -> every remote folder change refused.
	LoadDirListFile(GetAllowedRemoteDirsFile(), allowed_remote_dir_roots);

	// A root must be an absolute path: a relative one resolves against the daemon's working
	// directory, so it would name different places over time and could be escaped. Drop and log
	// any relative line rather than silently honouring it.
	PathList absolute;
	for (const CPath &root : allowed_remote_dir_roots) {
		if (root.IsOk() && wxFileName(root.GetRaw()).IsAbsolute()) {
			absolute.push_back(root);
		} else {
			AddLogWarningC(CFormat(_("Ignoring a relative path in allowed-remote-dirs.dat "
						 "(only absolute paths are accepted): %s")) %
				       root.GetPrintable());
		}
	}
	allowed_remote_dir_roots.swap(absolute);
}

void CPreferences::SaveAllowedRemoteDirRoots()
{
	SavePathList(GetAllowedRemoteDirsFile(), allowed_remote_dir_roots);
}

bool CPreferences::IsRemoteDirChangeAllowed(const CPath &dir) const
{
	for (const CPath &root : allowed_remote_dir_roots) {
		if (dir.IsContainedIn(root)) {
			return true;
		}
	}
	return false;
}

void CPreferences::ReloadSharedFolders(const std::function<void()> &onDirectory)
{
#ifndef CLIENT_GUI
	shareddir_list.clear();
	const bool migrated =
		LoadSharedFolderIntents(s_configDir, shareddir_explicit_list, shareddir_recursive_list);

	// Recursive expansion: for each marked root walk its subtree and collect every existing
	// directory. This is the *runtime* expansion -- newly-created subdirs of recursive roots
	// are caught here on the next ReloadSharedFolders.
	PathList expansion;
	m_expandedFolderNames.Clear();
	m_expandedFolderNamesTruncated = false;
	// A yield in the walk can run an EC request that replaces shareddir_recursive_list.
	const PathList roots = shareddir_recursive_list;
	for (const CPath &root : roots) {
		ShareExclude::ExpandRecursiveRoot(
			s_ShareExcludeFilter,
			root,
			s_FollowSymlinksInShares,
			expansion,
			m_expandedFolderNames,
			kMaxExpandedFolderNamesTracked,
			m_expandedFolderNamesTruncated,
			[](const CPath &dir) {
				AddDebugLogLineN(
					logKnownFiles, CFormat("Excluded from shares by filter: %s") % dir);
			},
			onDirectory);
	}

	// Final in-memory list: union of explicit and the recursive expansion, deduped on the raw
	// string. shareddir_list is what the rest of the app (share scan, watcher, etc.) reads as
	// authoritative.
	std::set<wxString> seen;
	for (size_t i = 0; i < shareddir_explicit_list.size(); ++i) {
		const wxString key = shareddir_explicit_list[i].GetRaw();
		if (seen.insert(key).second) {
			shareddir_list.push_back(shareddir_explicit_list[i]);
		}
	}
	for (size_t i = 0; i < expansion.size(); ++i) {
		const wxString key = expansion[i].GetRaw();
		if (seen.insert(key).second) {
			shareddir_list.push_back(expansion[i]);
		}
	}

	// Saved before the legacy file goes, so a migration is on disk first.
	const bool saved = SaveSharedFolders();
	RetireLegacySharedDirFile(s_configDir,
		migrated,
		saved,
		s_ShareExcludeFilter,
		shareddir_explicit_list,
		shareddir_recursive_list);
#endif
}

bool CPreferences::RescanRecursiveFolder(const CPath &dir,
	PathList &found,
	PathList &added,
	PathList &gone,
	const std::function<void()> &onDirectory)
{
#ifndef CLIENT_GUI
	if (!dir.IsOk() || !dir.DirExists()) {
		return false;
	}

	// The walk is the one of a full reload, so the exclude filter applies as there. The folder
	// names the exclusion preview shows stay those of the last full walk.
	wxArrayString names;
	bool truncated = false;
	ShareExclude::ExpandRecursiveRoot(
		s_ShareExcludeFilter,
		dir,
		s_FollowSymlinksInShares,
		found,
		names,
		0,
		truncated,
		[](const CPath &excluded) {
			AddDebugLogLineN(
				logKnownFiles, CFormat("Excluded from shares by filter: %s") % excluded);
		},
		onDirectory);
	if (found.empty()) {
		return false; // gone while it was read
	}

	// The lists are read after the walk: a request that ran in one of its yields may have
	// changed them.
	std::set<wxString> foundKeys;
	for (const CPath &folder : found) {
		foundKeys.insert(folder.GetDirKey());
	}
	const wxString dirKey = dir.GetDirKey();
	wxString belowKey = dirKey;
	if (!belowKey.EndsWith(wxFileName::GetPathSeparator())) {
		belowKey += wxFileName::GetPathSeparator();
	}
	// A recursive root below dir shares what the filter of dir's walk leaves out, as a full
	// reload sees it: one inside an excluded folder was not reached, so it is expanded here.
	const PathList nestedRoots = shareddir_recursive_list;
	for (const CPath &nested : nestedRoots) {
		if (!nested.GetDirKey().StartsWith(belowKey) || foundKeys.count(nested.GetDirKey()) != 0) {
			continue;
		}
		PathList expansion;
		ShareExclude::ExpandRecursiveRoot(
			s_ShareExcludeFilter,
			nested,
			s_FollowSymlinksInShares,
			expansion,
			names,
			0,
			truncated,
			[](const CPath &excluded) {
				AddDebugLogLineN(logKnownFiles,
					CFormat("Excluded from shares by filter: %s") % excluded);
			},
			onDirectory);
		for (const CPath &folder : expansion) {
			if (foundKeys.insert(folder.GetDirKey()).second) {
				found.push_back(folder);
			}
		}
	}
	std::set<wxString> explicitKeys;
	for (const CPath &folder : shareddir_explicit_list) {
		explicitKeys.insert(folder.GetDirKey());
	}
	PathList kept;
	std::set<wxString> keptKeys;
	for (const CPath &folder : shareddir_list) {
		const wxString key = folder.GetDirKey();
		const bool inside = key == dirKey || key.StartsWith(belowKey);
		if (inside && foundKeys.count(key) == 0 && explicitKeys.count(key) == 0) {
			gone.push_back(folder);
			continue;
		}
		keptKeys.insert(key);
		kept.push_back(folder);
	}
	for (const CPath &folder : found) {
		if (keptKeys.insert(folder.GetDirKey()).second) {
			added.push_back(folder);
			kept.push_back(folder);
		}
	}
	shareddir_list.swap(kept);
	return true;
#else
	return false;
#endif
}

void CPreferences::LoadSavedSharedFolders()
{
#ifndef CLIENT_GUI
	LoadSharedFolderIntents(s_configDir, shareddir_explicit_list, shareddir_recursive_list);
	// No walk here: the recursive roots stand in for their trees until the startup scan expands
	// them.
	shareddir_list.clear();
	std::set<wxString> seen;
	for (const PathList *list : { &shareddir_explicit_list, &shareddir_recursive_list }) {
		for (const CPath &dir : *list) {
			if (seen.insert(dir.GetRaw()).second) {
				shareddir_list.push_back(dir);
			}
		}
	}
#endif
}

void CPreferences::SetSharedFoldersFromUnion(const PathList &dirs)
{
	shareddir_explicit_list =
		ShareExclude::UncoveredDirs(s_ShareExcludeFilter, shareddir_recursive_list, dirs);
	// A folder a recursive root covers cannot be unshared on its own, so the union keeps those
	// it had, plus any the client listed.
	PathList shared = shareddir_explicit_list;
	std::set<wxString> seen;
	for (const CPath &dir : shared) {
		seen.insert(dir.GetRaw());
	}
	auto addCovered = [&](const PathList &list) {
		for (const CPath &dir : list) {
			if (IsRecursiveAncestor(dir) && seen.insert(dir.GetRaw()).second) {
				shared.push_back(dir);
			}
		}
	};
	addCovered(shareddir_list);
	addCovered(dirs);
	shareddir_list.swap(shared);
}

bool CPreferences::IsRecursiveAncestor(const CPath &path) const
{
	return ShareExclude::GetRecursiveCoverage(s_ShareExcludeFilter, shareddir_recursive_list, path) ==
	       ShareExclude::RecursiveCoverage::Covered;
}

bool CPreferences::IsInExcludedFolder(const CPath &path) const
{
	return IsInExcludedFolder(shareddir_recursive_list, path);
}

bool CPreferences::IsInExcludedFolder(const PathList &roots, const CPath &path)
{
	return ShareExclude::GetRecursiveCoverage(s_ShareExcludeFilter, roots, path) ==
	       ShareExclude::RecursiveCoverage::Excluded;
}

void CPreferences::GetExpandedFolderNames(wxArrayString &out, bool &truncated) const
{
	out = m_expandedFolderNames;
	truncated = m_expandedFolderNamesTruncated;
}

bool CPreferences::HasExcludedFolderBelow(const CPath &root, const CPath &path)
{
	return ShareExclude::HasExcludedFolderBelow(s_ShareExcludeFilter, root, path);
}

// Keep FilterSelectionSummary::Describe() in sync with changes to these filtering rules.
bool CPreferences::IsMessageFiltered(const wxString &message)
{
	if (s_FilterAllMessages) {
		return true;
	} else {
		if (s_FilterSomeMessages) {
			if (s_MessageFilterString.IsSameAs("*")) {
				// Filter anything
				return true;
			} else {
				return ContainsAnyKeyword(message, s_MessageFilterString);
			}
		} else {
			return false;
		}
	}
}

bool CPreferences::IsCommentFiltered(const wxString &comment)
{
	return s_FilterComments && ContainsAnyKeyword(comment, s_CommentFilterString);
}

wxString CPreferences::GetLastHTTPDownloadURL(uint8 t)
{
	wxConfigBase *cfg = wxConfigBase::Get();
	wxString key = CFormat("/HTTPDownload/URL_%d") % t;
	return cfg->Read(key, "");
}

void CPreferences::SetLastHTTPDownloadURL(uint8 t, const wxString &val)
{
	wxConfigBase *cfg = wxConfigBase::Get();
	wxString key = CFormat("/HTTPDownload/URL_%d") % t;
	cfg->Write(key, val);
}

// File_checked_for_headers
