//
// This file is part of the aMule Project.
//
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

#include "ClientsListCtrl.h" // Interface declarations

#include <algorithm>
#include <ctime>
#include <limits>
#include <unordered_map>

#include <common/Format.h> // Needed for CFormat

#include "amule.h"              // Needed for theApp
#include "ClientDetailDialog.h" // Needed for CClientDetailDialog
#include "ClientList.h"         // Needed for CClientList::FindClientByECID
#include "ClientRef.h"          // Needed for CClientRef
#include "DataToText.h"         // Needed for GetSoftName, OriginToText
#include "NetworkFunctions.h"   // Needed for AddressWithPort
#include "OtherFunctions.h"     // Needed for CastItoXBytes, CastItoSpeed
#include "muuli_wdr.h"          // Needed for ID_CLIENTSLIST

namespace
{
wxString FormatElapsedHMS(uint64 startUnix)
{
	if (startUnix == 0) {
		return wxEmptyString;
	}
	const std::time_t now = std::time(nullptr);
	const uint32 elapsed = now > static_cast<std::time_t>(startUnix)
				       ? static_cast<uint32>(now - static_cast<std::time_t>(startUnix))
				       : 0;
	return CastSecondsToHM(elapsed);
}
} // namespace

CClientsListCtrl::CClientsListCtrl(wxWindow *parent,
	int id,
	const wxPoint &pos,
	wxSize size,
	int flags,
	const wxString &tableName,
	bool isQueueList)
: CClientRowListCtrl(parent, id, pos, size, flags)
, m_isQueueList(isQueueList)
{
	const int colFlags = wxDATAVIEW_COL_RESIZABLE | wxDATAVIEW_COL_SORTABLE;
	// Sorts and compares on the plain name text.
	AddNameColumn(_("Name"), COLUMN_CLIENTS_NAME, "N", isQueueList ? 180 : 250, colFlags);
	AddTextColumn(
		_("Software"), COLUMN_CLIENTS_SOFTWARE, "S", isQueueList ? 95 : 110, wxALIGN_LEFT, colFlags);
	AddTextColumn(
		_("Version"), COLUMN_CLIENTS_VERSION, "V", isQueueList ? 75 : 90, wxALIGN_LEFT, colFlags);
	AddTextColumn(_("IP Address"),
		COLUMN_CLIENTS_ADDRESS,
		"I",
		isQueueList ? 125 : 140,
		wxALIGN_LEFT,
		colFlags);
	AddTextColumn(_("Origin"), COLUMN_CLIENTS_ORIGIN, "O", 110, wxALIGN_LEFT, colFlags);
	AddTextColumn(_("Files"), COLUMN_CLIENTS_FILES, "F", isQueueList ? 180 : 220, wxALIGN_LEFT, colFlags);
	AddTextColumn(_("Upload Speed"), COLUMN_CLIENTS_UP_SPEED, "U", 100, wxALIGN_LEFT, colFlags);
	AddTextColumn(_("Download Speed"), COLUMN_CLIENTS_DOWN_SPEED, "D", 100, wxALIGN_LEFT, colFlags);
	AddTextColumn(_("Uploaded"), COLUMN_CLIENTS_SESSION_UP, "u", 100, wxALIGN_LEFT, colFlags);
	AddTextColumn(_("Downloaded"), COLUMN_CLIENTS_SESSION_DOWN, "d", 100, wxALIGN_LEFT, colFlags);
	AddTextColumn(_("Total Uploaded"),
		COLUMN_CLIENTS_TOTAL_UP,
		"T",
		isQueueList ? 95 : 110,
		wxALIGN_LEFT,
		colFlags);
	AddTextColumn(_("Total Downloaded"), COLUMN_CLIENTS_TOTAL_DOWN, "t", 110, wxALIGN_LEFT, colFlags);
	// Named for what the value is, not what it looks like: it is the credit modifier the
	// detail dialog already labels this way, with a 2x on the downloaded side, so "Ratio"
	// invited reading it as uploaded-vs-downloaded.
	AddTextColumn(_("DL/UP modifier"),
		COLUMN_CLIENTS_RATIO,
		"R",
		isQueueList ? 90 : 120,
		wxALIGN_LEFT,
		colFlags);
	AddTextColumn(_("Connection"),
		COLUMN_CLIENTS_CONNECTION_ROUTE,
		"C",
		isQueueList ? 140 : 170,
		wxALIGN_LEFT,
		colFlags);
	AddTextColumn(_("Queue Position"), COLUMN_CLIENTS_QUEUE_RANK, "Q", 75, wxALIGN_LEFT, colFlags);
	AddTextColumn(_("Score"), COLUMN_CLIENTS_SCORE, "s", 70, wxALIGN_LEFT, colFlags);
	AddTextColumn(_("Wait Time"), COLUMN_CLIENTS_WAIT_TIME, "W", 85, wxALIGN_LEFT, colFlags);
	AddTextColumn(_("Last Re-ask"), COLUMN_CLIENTS_LAST_REASK, "L", 90, wxALIGN_LEFT, colFlags);
	AddTextColumn(_("Turn Failures"), COLUMN_CLIENTS_TURN_FAILURES, "A", 90, wxALIGN_LEFT, colFlags);

	AppendSpacerColumn(COLUMN_CLIENTS_SPACER);

	AssociateVirtualModel();

	ApplySorting(isQueueList ? COLUMN_CLIENTS_QUEUE_RANK : COLUMN_CLIENTS_NAME, 0);

	// Set default hidden columns before LoadColumnSettings() so anything the user saved wins.
	if (isQueueList) {
		SetColumnHidden(COLUMN_CLIENTS_ORIGIN, true, 0);
		SetColumnHidden(COLUMN_CLIENTS_UP_SPEED, true, 0);
		SetColumnHidden(COLUMN_CLIENTS_DOWN_SPEED, true, 0);
		SetColumnHidden(COLUMN_CLIENTS_SESSION_UP, true, 0);
		SetColumnHidden(COLUMN_CLIENTS_SESSION_DOWN, true, 0);
		SetColumnHidden(COLUMN_CLIENTS_TOTAL_DOWN, true, 0);
	} else {
		SetColumnHidden(COLUMN_CLIENTS_QUEUE_RANK, true, 0);
		SetColumnHidden(COLUMN_CLIENTS_SCORE, true, 0);
		SetColumnHidden(COLUMN_CLIENTS_WAIT_TIME, true, 0);
		SetColumnHidden(COLUMN_CLIENTS_LAST_REASK, true, 0);
		SetColumnHidden(COLUMN_CLIENTS_TURN_FAILURES, true, 0);
	}

	m_columnStore.SetTableName(tableName);
	LoadColumnSettings();
	InitColumnState();
}

CClientsListCtrl::~CClientsListCtrl() = default;

const CClientsListCtrl::Row *CClientsListCtrl::RowFor(wxUIntPtr item) const
{
	// The item data is the peer's ECID. CECID hands out ++counter starting at
	// 1, so it never collides with 0, which the base returns for "no item".
	const auto it = m_rowOfEcid.find(static_cast<uint32>(item));
	return it != m_rowOfEcid.end() ? &m_rows[it->second] : nullptr;
}

void CClientsListCtrl::RefreshLiveTimers()
{
	if (!m_isQueueList) {
		return;
	}
	for (const Row &row : m_rows) {
		if (row.waitStartedAt != 0 || row.lastUpRequestAt != 0) {
			RefreshItemData(static_cast<wxUIntPtr>(row.ecid));
		}
	}
}

void CClientsListCtrl::ReindexRows()
{
	m_rowOfEcid.clear();
	m_rowOfEcid.reserve(m_rows.size());
	for (size_t i = 0; i < m_rows.size(); ++i) {
		m_rowOfEcid[m_rows[i].ecid] = i;
	}
}

void CClientsListCtrl::SetClients(std::vector<Row> &&rows)
{
	// A peer with no ECID cannot be addressed as an item, and every live peer
	// has one, so this only ever drops a row the sweep could not identify.
	rows.erase(std::remove_if(rows.begin(), rows.end(), [](const Row &row) { return row.ecid == 0; }),
		rows.end());

	// The common case by far: the same peers as last second, with new numbers. Overwrite the
	// rows where they sit and refresh them. Rebuilding the model instead -- which is all this
	// used to do -- discards the scroll position every time the poll lands, so a list a person
	// is reading jumps back to the top once a second.
	if (rows.size() == m_rows.size()) {
		std::unordered_map<uint32, const Row *> incoming;
		incoming.reserve(rows.size());
		for (const Row &row : rows) {
			incoming[row.ecid] = &row;
		}
		bool sameSet = incoming.size() == m_rows.size();
		for (const Row &row : m_rows) {
			if (incoming.count(row.ecid) == 0) {
				sameSet = false;
				break;
			}
		}
		if (sameSet) {
			// Only the rows that actually moved. Refreshing all of them cost a repaint
			// per visible row on every tick even when nothing had changed, which on a
			// page that never sits still is most of the work it was doing (issue #920).
			//
			// Per row rather than a blanket Refresh() so the control's own viewport
			// gate applies -- off-screen rows cost nothing -- and so a live sort column
			// still gets the chance to reorder.
			for (Row &row : m_rows) {
				const Row &fresh = *incoming[row.ecid];
				if (row == fresh) {
					continue;
				}
				row = fresh;
				RefreshItemData(static_cast<wxUIntPtr>(row.ecid));
			}
			return;
		}
	}

	// A peer arrived or left, so the row set changed and the model has to be rebuilt. The
	// selection is carried across by ECID and therefore still names the same peers afterwards,
	// whatever order the sweep produced.
	const std::vector<wxUIntPtr> selected = GetSelectedItemData();
	ClearItemData();
	m_rows = std::move(rows);
	ReindexRows();
	for (const Row &row : m_rows) {
		AppendItemData(static_cast<wxUIntPtr>(row.ecid));
	}
	FinishBulkLoad();
	SetSelectedItemData(selected);
}

std::optional<ClientNameCell> CClientsListCtrl::NameCellOf(wxUIntPtr item) const
{
	const Row *row = RowFor(item);
	if (row == nullptr) {
		return std::nullopt;
	}
	return row->nameCell;
}

bool CClientsListCtrl::PeerForItem(wxUIntPtr data, PeerIdentity &out) const
{
	// Start clean: this is an out parameter and the fields below are only assigned when they
	// are known, so anything left from a previous call would be read as belonging to this row.
	out = PeerIdentity();
	// By ECID: within one daemon process that names exactly this peer. A row is only ever as
	// current as the last sweep, so a miss means the peer has gone.
	//
	// Every row here is a peer we are connected to, so identity is taken from the live client
	// rather than from the row -- there is no case where one is known and the other is not.
	const Row *row = RowFor(data);
	if (row == nullptr || row->ecid == 0) {
		return false;
	}
	CClientRef found;
#ifdef CLIENT_GUI
	// The container already holds a reference; copying it links another.
	CClientRef *ref = theApp->clientlist->GetByID(row->ecid);
	if (ref != nullptr && ref->GetClient() != nullptr) {
		found = *ref;
	}
#else
	CUpDownClient *client = theApp->clientlist->FindClientByECID(row->ecid);
	if (client != nullptr) {
		found = CCLIENTREF(client, wxT("CClientsListCtrl::PeerForItem"));
	}
#endif
	if (!found.IsLinked()) {
		return false;
	}
	out = PeerIdentity::FromClient(found);
	return true;
}

wxString CClientsListCtrl::GetItemColumnText(wxUIntPtr item, unsigned column) const
{
	const Row *row = RowFor(item);
	if (row == nullptr) {
		return wxEmptyString;
	}

	switch (column) {
	case COLUMN_CLIENTS_NAME:
		if (!row->name.IsEmpty()) {
			return row->name;
		}
		return row->address;

	case COLUMN_CLIENTS_SOFTWARE:
		return row->software;

	case COLUMN_CLIENTS_VERSION:
		return row->version;

	case COLUMN_CLIENTS_ADDRESS:
		return AddressWithPort(row->address, row->port);

	case COLUMN_CLIENTS_ORIGIN:
		// OriginToText() hands back the wxTRANSLATE() marker, which is only an extraction
		// hint -- the lookup has to happen here, the way the download list's source column
		// already does it.
		return wxGetTranslation(OriginToText(row->sourceFrom));

	case COLUMN_CLIENTS_CONNECTION_ROUTE:
		return ConnectionRouteToText(row->connectionRoute);

	case COLUMN_CLIENTS_FILES:
		return row->files;

	case COLUMN_CLIENTS_UP_SPEED:
		return row->upSpeed ? CastItoSpeed(row->upSpeed) : wxString();

	case COLUMN_CLIENTS_DOWN_SPEED:
		return row->downSpeed > 0.001 ? CastItoSpeed(static_cast<uint32>(row->downSpeed * 1024))
					      : wxString();

	case COLUMN_CLIENTS_SESSION_UP:
		return CastItoXBytes(row->sessionUp);

	case COLUMN_CLIENTS_SESSION_DOWN:
		return CastItoXBytes(row->sessionDown);

	case COLUMN_CLIENTS_TOTAL_UP:
		return CastItoXBytes(row->totalUp);

	case COLUMN_CLIENTS_TOTAL_DOWN:
		return CastItoXBytes(row->totalDown);

	case COLUMN_CLIENTS_RATIO:
		// The core's credit modifier (CClientCredits::GetCreditRatio), not a ratio worked
		// out here: the Known tab and the API render the same number from the same source.
		// A peer with no credit record yet reads 0, which is not a modifier the core can
		// apply, so the cell stays blank.
		if (row->creditRatio <= 0.0) {
			return wxEmptyString;
		}
		return CFormat(wxT("%.2f")) % row->creditRatio;

	case COLUMN_CLIENTS_QUEUE_RANK:
		return row->queueRank ? wxString(CFormat(wxT("%u")) % row->queueRank) : wxString();

	case COLUMN_CLIENTS_SCORE:
		return row->score ? wxString(CFormat(wxT("%u")) % row->score) : wxString();

	case COLUMN_CLIENTS_WAIT_TIME:
		return FormatElapsedHMS(row->waitStartedAt);

	case COLUMN_CLIENTS_LAST_REASK:
		return FormatElapsedHMS(row->lastUpRequestAt);

	case COLUMN_CLIENTS_TURN_FAILURES:
		return row->turnFailures ? wxString(CFormat(wxT("%u")) % row->turnFailures) : wxString();

	default:
		return wxEmptyString;
	}
}

bool CClientsListCtrl::IsLiveSortColumn() const
{
	if (m_sort_orders.empty()) {
		return false;
	}
	switch (m_sort_orders.front().first) {
	case COLUMN_CLIENTS_UP_SPEED:
	case COLUMN_CLIENTS_DOWN_SPEED:
	case COLUMN_CLIENTS_SESSION_UP:
	case COLUMN_CLIENTS_SESSION_DOWN:
	case COLUMN_CLIENTS_TOTAL_UP:
	case COLUMN_CLIENTS_TOTAL_DOWN:
	case COLUMN_CLIENTS_RATIO:
	case COLUMN_CLIENTS_QUEUE_RANK:
	case COLUMN_CLIENTS_SCORE:
	case COLUMN_CLIENTS_WAIT_TIME:
	case COLUMN_CLIENTS_LAST_REASK:
	case COLUMN_CLIENTS_TURN_FAILURES:
		return true;
	default:
		return false;
	}
}

int CClientsListCtrl::CompareItemData(
	wxUIntPtr data1, wxUIntPtr data2, unsigned column, bool WXUNUSED(alt), int modifier) const
{
	const Row *r1 = RowFor(data1);
	const Row *r2 = RowFor(data2);
	if (r1 == nullptr || r2 == nullptr) {
		return 0;
	}

	switch (column) {
	case COLUMN_CLIENTS_UP_SPEED:
		return modifier * CmpAny(r1->upSpeed, r2->upSpeed);
	case COLUMN_CLIENTS_DOWN_SPEED:
		return modifier * CmpAny(r1->downSpeed, r2->downSpeed);
	case COLUMN_CLIENTS_SESSION_UP:
		return modifier * CmpAny(r1->sessionUp, r2->sessionUp);
	case COLUMN_CLIENTS_SESSION_DOWN:
		return modifier * CmpAny(r1->sessionDown, r2->sessionDown);
	case COLUMN_CLIENTS_TOTAL_UP:
		return modifier * CmpAny(r1->totalUp, r2->totalUp);
	case COLUMN_CLIENTS_TOTAL_DOWN:
		return modifier * CmpAny(r1->totalDown, r2->totalDown);
	// Numerically: the default arm compares the rendered text, where "10.00" sorts below
	// "9.50". Same fix as the Known tab's Ratio column.
	case COLUMN_CLIENTS_RATIO:
		return modifier * CmpAny(r1->creditRatio, r2->creditRatio);
	case COLUMN_CLIENTS_QUEUE_RANK: {
		const uint32 k1 = r1->queueRank ? r1->queueRank : std::numeric_limits<uint32>::max();
		const uint32 k2 = r2->queueRank ? r2->queueRank : std::numeric_limits<uint32>::max();
		return modifier * CmpAny(k1, k2);
	}
	case COLUMN_CLIENTS_SCORE:
		return modifier * CmpAny(r1->score, r2->score);
	case COLUMN_CLIENTS_WAIT_TIME: {
		if ((r1->waitStartedAt == 0) != (r2->waitStartedAt == 0)) {
			return r1->waitStartedAt == 0 ? 1 : -1;
		}
		return modifier * CmpAny(r2->waitStartedAt, r1->waitStartedAt);
	}
	case COLUMN_CLIENTS_LAST_REASK: {
		if ((r1->lastUpRequestAt == 0) != (r2->lastUpRequestAt == 0)) {
			return r1->lastUpRequestAt == 0 ? 1 : -1;
		}
		return modifier * CmpAny(r2->lastUpRequestAt, r1->lastUpRequestAt);
	}
	case COLUMN_CLIENTS_TURN_FAILURES:
		return modifier * CmpAny(r1->turnFailures, r2->turnFailures);
	default:
		return modifier *
		       GetItemColumnText(data1, column).CmpNoCase(GetItemColumnText(data2, column));
	}
}
