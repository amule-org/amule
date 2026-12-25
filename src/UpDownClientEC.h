//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
// Copyright (c) 2003-2011 Stu Redman ( sturedman@amule.org / http://www.amule.org )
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

#ifndef UPDOWNCLIENTEC_H
#define UPDOWNCLIENTEC_H

#include <ec/cpp/ECID.h>       // Needed for CECID
#include "BitVector.h"         // Needed for BitVector
#include "ClientRef.h"         // Needed for debug defines
#include "PeerCapabilities.h"  // Needed for CPeerCapabilities
#include "SourceRoutePolicy.h" // Needed for the EC_TAG_CLIENT_CONTACT_ROUTE helpers

class CKnownFile;
class CPartFile;
class CFriend;

class CUpDownClient : public CECID
{
	friend class CUpDownClientListRem;
	friend class CClientRef;

private:
	/**
	 * Only the ClientList is allowed to delete the clients.
	 */
	~CUpDownClient();

	/**
	 * Reference count, increased whenever the client is linked to a clientref. Clients are
	 * stored only by ClientRefs; CUpDownClient * is for temporary use only. Linking is done
	 * only by the friend class CClientRef, so the methods are private.
	 */
	uint16 m_linked;
#ifdef DEBUG_ZOMBIE_CLIENTS
	bool m_linkedDebug;
	std::multiset<wxString> m_linkedFrom;
	void Link(const wxString &from)
	{
		m_linked++;
		m_linkedFrom.insert(from);
	}
	void Unlink(const wxString &from);
	wxString GetLinkedFrom()
	{
		wxString ret;
		for (std::multiset<wxString>::iterator it = m_linkedFrom.begin(); it != m_linkedFrom.end();
			it++) {
			ret += *it + ", ";
		}
		return ret;
	}
#else
	void Link() { m_linked++; }
	void Unlink();
#endif

public:
	CUpDownClient(const class CEC_UpDownClient_Tag *);

	void RequestSharedFileList();

	// Wrapped by CClientRef
	bool ExtProtocolAvailable() const { return m_bEmuleProtocol; }
	uint16 GetAvailablePartCount() const { return m_AvailPartCount; }
	const wxString &GetClientFilename() const { return m_clientFilename; }
	const wxString &GetClientModString() const { return m_strModVersion; }
	const wxString &GetClientOSInfo() const { return m_sClientOSInfo; }
	uint8 GetClientSoft() const { return m_clientSoft; }
	const wxString &GetClientVerString() const { return m_fullClientVerString; }
	uint64 GetDownloadedTotal() const;
	uint8 GetDownloadState() const { return m_nDownloadState; }
	CFriend *GetFriend() const { return m_Friend; }
	bool GetFriendSlot() const { return m_bFriendSlot; }
	//! As in the core: a peer with no IPv4 address shows its IPv6 one.
	wxString GetFullIP() const
	{
		return m_dwUserIP != 0 || m_userIPv6.IsEmpty() ? Uint32toStringIP(m_dwUserIP) : m_userIPv6;
	}
	// Numeric counterpart, matching the core client. amulegui never resolves locally -- it
	// takes the from-core branch in GetDisplayCountryCode -- but that helper is shared with
	// monolithic aMule and takes the numeric form.
	uint32 GetFullIPNumeric() const { return m_dwUserIP; }
	uint16 GetKadPort() const { return m_nKadPort; }
	float GetKBpsDown() const { return m_kBpsDown; }
	float GetDisplayKBpsDown() const { return m_kBpsDown; }
	uint32 GetIP() const { return m_dwUserIP; }
	uint16 GetLastDownloadingPart() const { return m_lastDownloadingPart; }
	uint16 GetNextRequestedPart() const { return m_nextRequestedPart; }
	uint8 GetObfuscationStatus() const { return m_obfuscationStatus; }
	const CPeerCapabilities &GetModCapabilities() const { return m_modCapabilities; }
	uint16 GetOldRemoteQueueRank() const { return m_nOldRemoteQueueRank; }
	const BitVector &GetPartStatus() const { return m_downPartStatus; }
	uint16 GetRemoteQueueRank() const { return m_nRemoteQueueRank; }
	CPartFile *GetRequestFile() const { return m_reqfile; }
	uint32 GetScore() const { return m_score; }
	double GetScoreRatio() const;

	//! The credit modifier to show the user: no identity gate, unlike GetScoreRatio.
	double GetCreditRatio() const;
	uint32 GetServerIP() const { return m_dwServerIP; }
	const wxString GetServerName() const { return m_ServerName; }
	uint16 GetServerPort() const { return m_nServerPort; }
	const wxString &GetSoftStr() const { return m_clientSoftString; }
	const wxString &GetSoftVerStr() const { return m_clientVerString; }
	ESourceFrom GetSourceFrom() const { return m_nSourceFrom; }
	unsigned GetSourceOriginMask() const { return m_sourceFromMask; }
	uint64 GetNextAskTime() const { return m_nextAskTime; }
	int GetContactRoute() const { return m_contactRoute; }
	//! Unpacks EC_TAG_CLIENT_CONTACT_ROUTE, as the core packed it.
	void SetContactRoute(std::uint8_t packed)
	{
		m_contactRoute = static_cast<int>(UnpackContactRoute(packed));
		m_routeUnproven = ContactRouteIsUnproven(packed);
		m_identityFromFallback = ContactRouteFromFallback(packed);
		m_contactOverIPv6 = ContactRouteOverIPv6(packed);
		m_contactAttemptEnded = ContactRouteEnded(packed);
	}
	bool IsIdentityFromFallback() const { return m_identityFromFallback; }
	bool IsRouteUnproven() const { return m_routeUnproven; }
	bool IsContactOverIPv6() const { return m_contactOverIPv6; }
	bool IsContactAttemptEnded() const { return m_contactAttemptEnded; }
	//! EC_TAG_CLIENT_CONNECTION_ROUTE as the core packed it.
	int GetConnectionRoute() const { return m_connectionRoute; }
	uint64 GetTransferredDown() const { return m_nTransferredDown; }
	uint64 GetTransferredUp() const { return m_nTransferredUp; }
	uint32 GetUploadDatarate() const { return m_nUpDatarate; }
	uint32 GetDisplayUploadDatarate() const { return m_nUpDatarate; }
	uint64 GetUploadedTotal() const;
	const CKnownFile *GetUploadFile() const { return m_uploadingfile; }
	uint16 GetUploadQueueWaitingPosition() const { return m_waitingPosition; }
	uint64 GetUploadWaitStartedAt() const { return m_uploadWaitStartedAt; }
	uint64 GetLastUploadRequestAt() const { return m_lastUploadRequestAt; }
	uint16 GetUploadTurnFailures() const { return m_uploadTurnFailures; }
	uint8 GetUploadState() const { return m_nUploadState; }
	size_t GetUpPartCount() const { return m_upPartStatus.size(); }
	const CMD4Hash &GetUserHash() const { return m_UserHash; }
	uint32 GetUserIDHybrid() const { return m_nUserIDHybrid; }
	const wxString &GetUserName() const { return m_Username; }
	// Peer country ISO code delivered by the core over EC (#439). Unconditional, and
	// libmaxminddb-free, so the shared client-list drawing code compiles against the remote
	// GUI's EC client whether or not this build has the resolver. m_countryFromCore marks that
	// the tag was present, so an empty code ("unknown") is distinguished from the no-tag case.
	const wxString &GetCountryCode() const { return m_countryCode; }
	bool IsCountryFromCore() const { return m_countryFromCore; }
	void SetCountryCode(const wxString &code)
	{
		m_countryCode = code;
		m_countryFromCore = true;
	}
	uint16 GetUserPort() const { return m_nUserPort; }
	uint32 GetVersion() const { return m_nClientVersion; }
	bool HasDisabledSharedFiles() const { return m_fNoViewSharedFiles; }
	bool HasLowID() const { return IsLowID(m_nUserIDHybrid); }
	bool IsBadGuy() const { return m_identState == IS_IDBADGUY; }
	bool IsFriend() const { return m_Friend != NULL; }
	bool IsIdentified() const { return m_identState == IS_IDENTIFIED; }
	bool IsRemoteQueueFull() const { return m_bRemoteQueueFull; }
	bool IsUpPartAvailable(uint16 iPart) const
	{
		return (iPart < m_upPartStatus.size()) ? m_upPartStatus.get(iPart) : 0;
	}
	void RequestSharedFileList() const;
	void SetFriend(CFriend *newfriend) { m_Friend = newfriend; }
	void SetFriendSlot(bool bNV) { m_bFriendSlot = bNV; }
	bool SUIFailed() const { return m_identState == IS_IDFAILED; }
	bool SUINeeded() const { return m_identState == IS_IDNEEDED; }
	bool SUINotSupported() const { return m_identState == IS_NOTAVAILABLE; }
	bool SwapToAnotherFile(bool bIgnoreNoNeeded,
		bool ignoreSuspensions,
		bool bRemoveCompletely,
		CPartFile *toFile = NULL);

private:
	bool m_bEmuleProtocol;
	uint16 m_AvailPartCount;
	wxString m_clientFilename;
	wxString m_strModVersion;
	wxString m_sClientOSInfo;
	uint8 m_clientSoft;
	wxString m_fullClientVerString;
	uint8 m_nDownloadState;
	CFriend *m_Friend;
	bool m_bFriendSlot;
	uint16 m_nKadPort;
	float m_kBpsDown;
	uint32 m_dwUserIP;
	wxString m_userIPv6;
	uint16 m_lastDownloadingPart;
	uint16 m_nextRequestedPart;
	uint8 m_obfuscationStatus;
	CPeerCapabilities m_modCapabilities;
	uint16 m_nOldRemoteQueueRank;
	BitVector m_downPartStatus;
	uint16 m_nRemoteQueueRank;
	CPartFile *m_reqfile;
	uint32 m_score;
	uint32 m_dwServerIP;
	wxString m_ServerName;
	uint16 m_nServerPort;
	wxString m_clientSoftString;
	wxString m_clientVerString;
	ESourceFrom m_nSourceFrom;
	// Zero on a core that does not send the mask.
	unsigned m_sourceFromMask = 0;
	// The core's unix time of the next ask; zero when none, or on a core that does not send it.
	uint64 m_nextAskTime = 0;
	// Unpacked from EC_TAG_CLIENT_CONTACT_ROUTE; zero on a core that does not send it.
	int m_contactRoute = 0;
	bool m_identityFromFallback = false;
	bool m_routeUnproven = false;
	bool m_contactOverIPv6 = false;
	bool m_contactAttemptEnded = false;
	// Zero on a core that does not send it.
	int m_connectionRoute = 0;
	uint64 m_nTransferredDown;
	uint64 m_nTransferredUp;
	uint32 m_nUpDatarate;
	CKnownFile *m_uploadingfile;
	uint16 m_waitingPosition;
	uint64 m_uploadWaitStartedAt = 0;
	uint64 m_lastUploadRequestAt = 0;
	uint16 m_uploadTurnFailures = 0;
	uint8 m_nUploadState;
	BitVector m_upPartStatus;
	CMD4Hash m_UserHash;
	uint32 m_nUserIDHybrid;
	wxString m_Username;
	uint16 m_nUserPort;
	uint32 m_nClientVersion;
	bool m_fNoViewSharedFiles;
	EIdentState m_identState;
	bool m_bRemoteQueueFull;
	wxString m_countryCode; // EC-provided peer country (#439); see accessors
	bool m_countryFromCore = false;

	// other stuff
	CClientCredits *credits;
};

#endif
