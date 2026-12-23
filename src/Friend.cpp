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

#include "Friend.h"    // Interface declarations.
#include "SafeFile.h"  // Needed for CFileDataIO
#include "GuiEvents.h" // Needed for Notify_*

void CFriend::Init()
{
	m_dwLastSeen = 0;
	m_dwLastUsedIP = 0;
	m_nLastUsedPort = 0;
	m_dwLastChatted = 0;
	m_HasFriendSlot = false;
}

CFriend::CFriend(const CMD4Hash &userhash,
	uint32 tm_dwLastSeen,
	uint32 tm_dwLastUsedIP,
	uint32 tm_nLastUsedPort,
	uint32 tm_dwLastChatted,
	const wxString &tm_strName)
: m_UserHash(userhash)
{
	m_dwLastSeen = tm_dwLastSeen;
	m_dwLastUsedIP = tm_dwLastUsedIP;
	m_nLastUsedPort = tm_nLastUsedPort;
	m_dwLastChatted = tm_dwLastChatted;
	m_HasFriendSlot = false;

	if (tm_strName.IsEmpty()) {
		m_strName = "?";
	} else {
		m_strName = tm_strName;
	}
}

CFriend::CFriend(CClientRef client)
{
	// Init() first: it is the only thing that clears m_dwLastSeen and the last-used address,
	// and LinkClient() copies those across only when the client carries a real value. Without
	// this they start indeterminate and get written to emfriends.met on the next save.
	Init();
	LinkClient(client, true);
}

void CFriend::LinkClient(const CClientRef &client, bool takeDetails)
{
	wxASSERT(client.IsLinked());

	// Link the friend to that client
	if (m_LinkedClient != client) {          // do nothing if already linked to this client
		if (m_LinkedClient.IsLinked()) { // What, is already linked?
			UnLinkClient(false);
		}
		// The client may already belong to another record: reusing an existing client
		// rather than always building a fresh one makes that reachable. Tell that record to
		// let go, or it keeps a live reference and shows its friend as permanently
		// connected.
		CFriend *other = client.GetFriend();
		if (other != nullptr && other != this) {
			// Notified: that record is losing its client and its row has to stop
			// showing it as connected, which is the visible half of the problem this
			// fixes.
			other->UnLinkClient();
		}
		m_LinkedClient = client;
		m_LinkedClient.SetFriend(this);
		// Apply the persistent friend-slot flag to the live client. This is the path that
		// restores the slot when a friend reconnects after a disconnect, or after a daemon
		// restart.
		//
		// A client built from a stored address has not handshaked yet, so this can briefly
		// grant the slot to whoever holds that address if it has since been recycled.
		// Deferring until the hash is known is not the fix: this is the only pass that
		// runs, because the handshake re-links the same client object and takes the branch
		// above instead. ProcessHelloTypePacket revokes the slot when the hash does not
		// match the record, which closes that window.
		if (m_HasFriendSlot) {
			m_LinkedClient.SetFriendSlot(true);
		}
	}

	// Also when the client stays the same.
	if (takeDetails && !client.GetUserName().IsEmpty()) {
		m_strName = client.GetUserName();
	} else if (m_strName.IsEmpty()) {
		m_strName = "?";
	}
	// A client can be linked before it has connected: a browse/chat request builds one from the
	// stored IP+port, and its identity is only negotiated during the handshake. Such a client
	// reports an empty hash and a zero IP, so only copy fields carrying a real value --
	// otherwise the friend's persisted IP/hash are overwritten with placeholders and it can no
	// longer be reached or identified after a restart.
	if (!client.GetUserHash().IsEmpty()) {
		m_UserHash = client.GetUserHash();
	}
	if (takeDetails && client.GetIP() != 0) {
		m_dwLastUsedIP = client.GetIP();
		m_nLastUsedPort = client.GetUserPort();
	}
	m_dwLastSeen = time(NULL);
	// This will update the Link status also on GUI.
	Notify_ChatUpdateFriend(this);
}

void CFriend::UnLinkClient(bool notify)
{
	if (m_LinkedClient.IsLinked()) {
		// avoid that an unwanted client instance keeps a friend slot
		if (m_LinkedClient.GetFriendSlot()) {
			m_LinkedClient.SetFriendSlot(false);
			// Later: the sort can delete the client that we unlink here.
			NotifyAlways_Upload_Resort_Queue();
		}
		m_LinkedClient.SetFriend(NULL);
		m_LinkedClient.Unlink();
		if (notify) {
			Notify_ChatUpdateFriend(this);
		}
	}
}

void CFriend::LoadFromFile(CFileDataIO *file)
{
	wxASSERT(file);

	m_UserHash = file->ReadHash();
	m_dwLastUsedIP = file->ReadUInt32();
	m_nLastUsedPort = file->ReadUInt16();
	m_dwLastSeen = file->ReadUInt32();
	m_dwLastChatted = file->ReadUInt32();

	uint32 tagcount = file->ReadUInt32();
	for (uint32 j = 0; j != tagcount; j++) {
		CTag newtag(*file, true);
		switch (newtag.GetNameID()) {
		case FF_NAME:
			if (m_strName.IsEmpty()) {
				m_strName = newtag.GetStr();
			}
			break;
		case FF_FRIENDSLOT:
			m_HasFriendSlot = newtag.GetInt() != 0;
			break;
		}
	}
}

void CFriend::WriteToFile(CFileDataIO *file)
{
	wxASSERT(file);
	file->WriteHash(m_UserHash);
	file->WriteUInt32(m_dwLastUsedIP);
	file->WriteUInt16(m_nLastUsedPort);
	file->WriteUInt32(m_dwLastSeen);
	file->WriteUInt32(m_dwLastChatted);

	uint32 tagcount = (m_strName.IsEmpty() ? 0 : 2) + (m_HasFriendSlot ? 1 : 0);
	file->WriteUInt32(tagcount);
	if (!m_strName.IsEmpty()) {
		CTagString nametag(FF_NAME, m_strName);
		nametag.WriteTagToFile(file, utf8strOptBOM);
		nametag.WriteTagToFile(file);
	}
	if (m_HasFriendSlot) {
		CTagInt8 slottag(FF_FRIENDSLOT, 1);
		slottag.WriteTagToFile(file);
	}
}

bool CFriend::HasFriendSlot() const
{
	return m_HasFriendSlot;
}
// File_checked_for_headers
