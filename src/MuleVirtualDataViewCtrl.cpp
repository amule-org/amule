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
// Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307, USA
//

#include "MuleVirtualDataViewCtrl.h" // Interface declarations

#include <algorithm> // Needed for std::sort, std::lower_bound, std::remove

#include <wx/utils.h> // Needed for wxGetMouseState()

#include "Preferences.h" // Needed for thePrefs::LiveListSort()

namespace
{
//! Retry cadence while the user is interacting, in ms.
const int kResortRetryMs = 250;
const int kResortTimerId = wxID_HIGHEST + 1201;
} // namespace

wxBEGIN_EVENT_TABLE(CMuleVirtualDataViewCtrl, CMuleDataViewCtrl)
	EVT_TIMER(kResortTimerId, CMuleVirtualDataViewCtrl::OnResortTimer)
	EVT_KEY_DOWN(CMuleVirtualDataViewCtrl::OnArrowKey)
wxEND_EVENT_TABLE()

/**
 * The row-addressed view onto the control's item vector.
 *
 * Deliberately minimal: it holds no data of its own and answers every question by indexing into
 * the owner's m_items. Nothing here is virtual for subclasses to touch -- they see the
 * wxUIntPtr-based hooks instead.
 */
// wxDataViewVirtualListModel, not wxDataViewIndexListModel: despite the name, only the former is
// virtual in the generic backend (MSW). An index-list model gets a real wxDataViewTreeNode per row
// hanging off a root branch, and each branch caches the sort order it was last sorted under.
// Marking our columns sortable to get the header caret sets the window's sort order without wx
// ever sorting anything -- the list owns its own order -- so the branch cache and the window
// disagree, and the next RowChanged() trips the sortOrder assert in PutChildInSortOrder()
// (datavgen.cpp, 3.2 and 3.3 alike). A virtual list model has no tree nodes, so that code is never
// reached. A no-op on macOS, where wx typedefs wxDataViewVirtualListModel to
// wxDataViewIndexListModel -- which is why the assert is Windows-only.
class CMuleVirtualDataViewCtrl::VirtualModel : public wxDataViewVirtualListModel
{
public:
	explicit VirtualModel(CMuleVirtualDataViewCtrl *owner)
	: m_owner(owner)
	{
	}

	unsigned int GetColumnCount() const override { return m_owner->GetColumnCount(); }

	//! Taken from the column's own renderer, so a list can mix plain text and
	//! icon+text columns without telling the model about it separately.
	wxString GetColumnType(unsigned int col) const override
	{
		if (col >= m_owner->GetColumnCount()) {
			return "string";
		}
		return m_owner->GetColumn(col)->GetRenderer()->GetVariantType();
	}

	void GetValueByRow(wxVariant &variant, unsigned row, unsigned col) const override
	{
		const wxString type = GetColumnType(col);
		const bool iconText = (type == "wxDataViewIconText");
		const bool barFill = (type == "CBarFillSpec");
		if (row >= m_owner->m_items.size() || col >= m_owner->RealColumnCount()) {
			// Out of range, or the trailing spacer column, which is always
			// empty by construction.
			if (iconText) {
				variant << wxDataViewIconText();
			} else if (barFill) {
				variant << CBarFillSpec();
			} else {
				variant = wxString();
			}
			return;
		}

		const wxUIntPtr data = m_owner->m_items[row];
		if (barFill) {
			CBarFillSpec spec;
			m_owner->GetItemBarFill(data, col, spec);
			variant << spec;
			return;
		}

		const wxString text = m_owner->GetItemColumnText(data, col);
		if (!iconText) {
			variant = text;
			return;
		}
		wxBitmapBundle icon;
		m_owner->GetItemIcon(data, col, icon);
		variant << wxDataViewIconText(text, icon);
	}

	bool SetValueByRow(const wxVariant &, unsigned, unsigned) override { return false; }

	/**
	 * Keeps wx's own sorting in step with ours instead of letting it invent an order.
	 *
	 * The columns are sortable so the header caret is drawn, which also means wx sorts on a
	 * header click -- and wxDataViewModel::Compare() defaults to comparing the rendered
	 * strings, so "10" would land before "9" and the list's own comparator would never be
	 * consulted. Answering in terms of the row order the control already holds makes wx's sort
	 * reproduce m_items exactly, which the type-ahead and page keys rely on.
	 *
	 * The ascending flag is ignored on purpose. SortList() has already put m_items in the
	 * requested direction, so honouring it here would invert a second time and the list would
	 * snap back to where it started -- the order only appearing to change on the very first
	 * click.
	 */
	int Compare(const wxDataViewItem &item1,
		const wxDataViewItem &item2,
		unsigned int WXUNUSED(column),
		bool WXUNUSED(ascending)) const override
	{
		return static_cast<int>(GetRow(item1)) - static_cast<int>(GetRow(item2));
	}

	bool HasDefaultCompare() const override { return true; }

	bool GetAttrByRow(unsigned row, unsigned col, wxDataViewItemAttr &attr) const override
	{
		if (row >= m_owner->m_items.size()) {
			return false;
		}
		return m_owner->GetItemAttr(m_owner->m_items[row], col, attr);
	}

private:
	CMuleVirtualDataViewCtrl *m_owner;
};

CMuleVirtualDataViewCtrl::CMuleVirtualDataViewCtrl(wxWindow *parent,
	wxWindowID winid,
	const wxPoint &pos,
	const wxSize &size,
	long style,
	const wxString &name)
: CMuleDataViewCtrl(parent, winid, pos, size, style, name)
, m_virtualModel(new VirtualModel(this))
{
	m_resortTimer.SetOwner(this, kResortTimerId);
}

CMuleVirtualDataViewCtrl::~CMuleVirtualDataViewCtrl()
{
	m_virtualModel->DecRef();
}

void CMuleVirtualDataViewCtrl::AssociateVirtualModel()
{
	AssociateModel(m_virtualModel);
#if defined(__WXGTK__) && wxCHECK_VERSION(3, 4, 0)
	// wxGTK 3.4.0 skips virtual row insertions until its native root is
	// initialized. Reset the empty model once to create that root. Subsequent
	// row updates remain incremental, including for large download lists.
	m_virtualModel->Reset(0);
#endif
}

long CMuleVirtualDataViewCtrl::RowOfData(wxUIntPtr data) const
{
	const auto it = m_rowOf.find(data);
	return (it == m_rowOf.end()) ? -1 : it->second;
}

bool CMuleVirtualDataViewCtrl::GetVisibleRowRange(long &firstRow, long &lastRow) const
{
	// The generic backend reports row zero even for an empty virtual model. Deferred
	// rows in m_items have not been displayed yet and cannot be a scroll anchor.
	if (m_virtualModel->GetCount() == 0) {
		return false;
	}

	const wxDataViewItem top = GetTopItem();
	const int perPage = GetCountPerPage();
	if (!top.IsOk() || perPage <= 0) {
		return false;
	}

	firstRow = static_cast<long>(m_virtualModel->GetRow(top));
	lastRow = firstRow + perPage - 1;
	return true;
}

bool CMuleVirtualDataViewCtrl::IsItemDataSelected(wxUIntPtr data) const
{
	const long row = RowOfData(data);
	if (row < 0) {
		return false;
	}
	return IsSelected(m_virtualModel->GetItem(static_cast<unsigned>(row)));
}

wxUIntPtr CMuleVirtualDataViewCtrl::ItemAt(long row) const
{
	if (row < 0 || static_cast<size_t>(row) >= m_items.size()) {
		return 0;
	}
	return m_items[static_cast<size_t>(row)];
}

void CMuleVirtualDataViewCtrl::RebuildRowIndex()
{
	m_rowOf.clear();
	m_rowOf.reserve(m_items.size());
	for (size_t i = 0; i < m_items.size(); ++i) {
		m_rowOf[m_items[i]] = static_cast<long>(i);
	}
}

// Only rows at or after an insert or erase change index. Rebuilding the whole map
// instead reallocates a node per row, which on a 300k-row list is seconds per item
// added or removed (issue #1522).
void CMuleVirtualDataViewCtrl::ReindexFrom(size_t first)
{
	for (size_t i = first; i < m_items.size(); ++i) {
		m_rowOf[m_items[i]] = static_cast<long>(i);
	}
}

int CMuleVirtualDataViewCtrl::CompareItemsFull(wxUIntPtr data1, wxUIntPtr data2) const
{
	// Walks the sort chain the base maintains: primary column first, then
	// the tie-breakers left by earlier header clicks.
	for (const CColPair &entry : m_sort_orders) {
		const int modifier = (entry.second & SORT_DES) ? -1 : 1;
		const bool alt = (entry.second & SORT_ALT) != 0;
		const int result = CompareItemData(data1, data2, entry.first, alt, modifier);
		if (result != 0) {
			return result;
		}
	}
	return 0;
}

long CMuleVirtualDataViewCtrl::InsertPos(wxUIntPtr data) const
{
	// With no sort chain every comparison is equal and lower_bound answers begin(), putting
	// every arrival at the front so the list fills in reverse. CMuleListCtrl::GetInsertPos()
	// appends when it has no sorter; match it.
	if (m_sort_orders.empty()) {
		return static_cast<long>(m_items.size());
	}

	const auto at =
		std::lower_bound(m_items.begin(), m_items.end(), data, [this](wxUIntPtr lhs, wxUIntPtr rhs) {
			return CompareItemsFull(lhs, rhs) < 0;
		});
	return static_cast<long>(std::distance(m_items.begin(), at));
}

std::vector<wxUIntPtr> CMuleVirtualDataViewCtrl::GetSelectedItemData() const
{
	wxDataViewItemArray selection;
	const_cast<CMuleVirtualDataViewCtrl *>(this)->GetSelections(selection);

	std::vector<wxUIntPtr> data;
	data.reserve(selection.GetCount());
	for (size_t i = 0; i < selection.GetCount(); ++i) {
		const unsigned row = m_virtualModel->GetRow(selection[i]);
		if (row < m_items.size()) {
			data.push_back(m_items[row]);
		}
	}
	return data;
}

void CMuleVirtualDataViewCtrl::SetSelectedItemData(const std::vector<wxUIntPtr> &data)
{
	wxDataViewItemArray selection;
	for (wxUIntPtr item : data) {
		const long row = RowOfData(item);
		if (row >= 0) {
			selection.Add(m_virtualModel->GetItem(static_cast<unsigned>(row)));
		}
	}
	SetSelections(selection);
}

void CMuleVirtualDataViewCtrl::AddItemData(wxUIntPtr data)
{
	if (!data || HasItemData(data)) {
		return;
	}
	const long pos = InsertPos(data);

	// Selection is re-resolved rather than kept: a wxDataViewItem from a row-addressed model
	// would silently point at a different row once everything below the insertion shifts down.
	// Rows above it do not move, and an empty selection has nothing to preserve, so both skip
	// the round-trip -- it is O(selection) and this path runs per arriving item.
	const bool shifts = (static_cast<size_t>(pos) < m_items.size());
	const std::vector<wxUIntPtr> selected =
		(shifts && HasSelection()) ? GetSelectedItemData() : std::vector<wxUIntPtr>();

	m_items.insert(m_items.begin() + pos, data);
	ReindexFrom(static_cast<size_t>(pos));
	m_virtualModel->RowInserted(static_cast<unsigned>(pos));

	if (!selected.empty()) {
		SetSelectedItemData(selected);
	}
}

void CMuleVirtualDataViewCtrl::BeginBatchUpdate(bool freezePainting)
{
	m_batchUpdate = true;
	m_batchRowsAppended = false;
	m_batchFrozen = freezePainting;
	if (m_batchFrozen) {
		Freeze();
	}
	// Leave the sort caret alone until an insertion actually needs suspension.
	// Unsetting/restoring it on an unchanged poll can itself redraw the native view.
}

void CMuleVirtualDataViewCtrl::EndBatchUpdate(bool doSort)
{
	m_batchUpdate = false;
	// A status/filter transition can reveal an existing file even when the remote
	// caller reports no new files. Such appends still need their final sort.
	const bool flushed = FlushBatchRows();
	if (doSort && !flushed) {
		SortList();
	}
	if (doSort || flushed) {
		m_resortPending = false;
	}
	RestoreHeaderSort();
	ThawForDisplay();
	if (m_resortPending) {
		ScheduleResort();
	}
}

bool CMuleVirtualDataViewCtrl::FlushBatchRows()
{
	// Startup appends silently; a sort alone cannot tell the native view about
	// these rows. Decide from the published count, not a caller's drain-mode flag:
	// a SortList() in between clears the flag but publishes nothing.
	const bool unpublished = m_virtualModel->GetCount() != m_items.size();
	if (!m_batchRowsAppended && !unpublished) {
		return false;
	}
	if (unpublished) {
		FinishBulkLoad();
	} else {
		SortList();
	}
	return true;
}

void CMuleVirtualDataViewCtrl::ThawForDisplay()
{
	if (m_batchFrozen) {
		m_batchFrozen = false;
		Thaw();
	}
}

void CMuleVirtualDataViewCtrl::AppendItemData(wxUIntPtr data)
{
	if (!data || HasItemData(data)) {
		return;
	}
	if (m_batchUpdate) {
		// macOS otherwise re-compares the entire list on each inserted row.
		SuspendHeaderSort();
		m_batchRowsAppended = true;
	}
	m_items.push_back(data);
	m_rowOf[data] = static_cast<long>(m_items.size()) - 1;
}

void CMuleVirtualDataViewCtrl::AppendItemDataNow(wxUIntPtr data)
{
	if (!data || HasItemData(data)) {
		return;
	}
	if (m_batchUpdate) {
		// macOS otherwise re-compares the entire list on each inserted row.
		SuspendHeaderSort();
		m_batchRowsAppended = true;
	}
	m_items.push_back(data);
	m_rowOf[data] = static_cast<long>(m_items.size()) - 1;
	// Appending at the end leaves every other row where it was, so no
	// selection round-trip is needed here.
	m_virtualModel->RowInserted(static_cast<unsigned>(m_items.size()) - 1);
}

void CMuleVirtualDataViewCtrl::RemoveItemDataBatch(const std::vector<wxUIntPtr> &data)
{
	wxArrayInt rows;
	for (wxUIntPtr item : data) {
		const long row = RowOfData(item);
		if (row >= 0) {
			rows.Add(static_cast<int>(row));
		}
	}
	if (rows.IsEmpty()) {
		return;
	}

	std::vector<wxUIntPtr> selected = GetSelectedItemData();
	for (wxUIntPtr item : data) {
		selected.erase(std::remove(selected.begin(), selected.end(), item), selected.end());
	}

	// Erase from the highest row down so the earlier indices stay valid.
	wxArrayInt ordered(rows);
	ordered.Sort([](int *a, int *b) { return *b - *a; });
	for (size_t i = 0; i < ordered.GetCount(); ++i) {
		m_items.erase(m_items.begin() + ordered[i]);
	}
	RebuildRowIndex();
	// One notification for the whole set, and sent before the caller frees
	// anything these point at.
	m_virtualModel->RowsDeleted(rows);

	SetSelectedItemData(selected);
}

void CMuleVirtualDataViewCtrl::FinishBulkLoad()
{
	const std::vector<wxUIntPtr> selected = GetSelectedItemData();
	// The row the user is looking at, remembered by its data. Reset() below says the model was
	// replaced, and every backend answers that by dropping the view to the top -- so a list
	// that rebuilds whenever a row joins it scrolled itself home under anyone reading further
	// down.
	long firstRow = 0;
	long lastRow = 0;
	wxUIntPtr anchor = GetVisibleRowRange(firstRow, lastRow) ? ItemAt(firstRow) : 0;
	if (!anchor) {
		// The rebuild cleared the list first, so the live query has nothing to answer with
		// and ClearItemData()'s note is the only record of where the user was.
		anchor = m_bulkAnchor;
	}
	m_bulkAnchor = 0;

	SortItems();
	m_batchRowsAppended = false;

	// Reset() here, unlike SortList(): AppendItemData() adds rows without telling the control,
	// which is what makes a bulk load cheap, so this is the only notification that the rows
	// exist. A repaint would draw a list the control still believes is its former length.
	m_virtualModel->Reset(static_cast<unsigned>(m_items.size()));

	SetSelectedItemData(selected);
	ScrollDataToTop(anchor);
}

void CMuleVirtualDataViewCtrl::ScrollDataToTop(wxUIntPtr data)
{
	if (!data) {
		return;
	}
	const long row = RowOfData(data);
	if (row < 0) {
		return;
	}
	// Reset() left the view at the top, so a row that sorted there is already where
	// it belongs -- the common case on a list nobody has scrolled.
	if (row == 0) {
		return;
	}

	// Two calls, because EnsureVisible() scrolls the shortest distance that makes its target
	// visible. The view is at the top after Reset(), so asking for the anchor alone would stop
	// as soon as it appeared at the BOTTOM edge. Bringing the last row of the anchor's page
	// into view scrolls past it, and the second call comes back up, leaving the anchor on the
	// top line.
	const int perPage = GetCountPerPage();
	if (perPage > 1 && !m_items.empty()) {
		const long last = static_cast<long>(m_items.size()) - 1;
		const long bottom = std::min(row + perPage - 1, last);
		if (bottom > row) {
			EnsureVisible(m_virtualModel->GetItem(static_cast<unsigned>(bottom)));
		}
	}
	EnsureVisible(m_virtualModel->GetItem(static_cast<unsigned>(row)));
}

void CMuleVirtualDataViewCtrl::RemoveItemData(wxUIntPtr data)
{
	const long pos = RowOfData(data);
	if (pos < 0) {
		return;
	}
	std::vector<wxUIntPtr> selected = HasSelection() ? GetSelectedItemData() : std::vector<wxUIntPtr>();
	selected.erase(std::remove(selected.begin(), selected.end(), data), selected.end());

	m_items.erase(m_items.begin() + pos);
	m_rowOf.erase(data);
	ReindexFrom(static_cast<size_t>(pos));
	// Told before the caller frees whatever `data` points at: the control
	// must not be left holding a row for an object that no longer exists.
	m_virtualModel->RowDeleted(static_cast<unsigned>(pos));

	if (!selected.empty()) {
		SetSelectedItemData(selected);
	}
}

void CMuleVirtualDataViewCtrl::RefreshItemData(wxUIntPtr data)
{
	const long row = RowOfData(data);
	if (row < 0) {
		return;
	}
	// Silent bulk appends are not rows in the native model yet. FinishBulkLoad()
	// publishes their latest values and sorts them, so neither a row notification nor
	// a deferred live sort is valid until then (including a tail on a populated list).
	if (static_cast<unsigned long>(row) >= m_virtualModel->GetCount()) {
		return;
	}

	// Only rows the user can see are worth telling the control about: values are pulled per
	// cell as they are drawn, so a row that is off screen -- or in a list on a panel that is
	// not showing -- renders current data the moment it is scrolled into view. wxDataViewCtrl
	// reaches the same conclusion, but only at the very end of
	// wxDataViewMainWindow::DoItemChanged(): before intersecting the row against the client
	// rect it invalidates every column's cached best width and dispatches a
	// wxEVT_DATAVIEW_ITEM_VALUE_CHANGED nothing listens for. Measured on an 11,000-row download
	// list, that prologue cost ~20us per row and ~300 ms of every one-second poll, charged for
	// the lists on all four panels (issue #867). The vendored generic wxListCtrl tested the
	// visible range first and returned; this restores that ordering.
	//
	// Skipping the notification for a row that really is visible would leave a stale cell on
	// screen, so both unknowns resolve towards refreshing: a backend that cannot report its
	// viewport, and the partially visible last row.
	long firstRow = 0;
	long lastRow = 0;
	const bool offScreen = !IsShownOnScreen() || (GetVisibleRowRange(firstRow, lastRow) &&
							     (row < firstRow || row > lastRow + 1));
	if (!offScreen) {
		m_virtualModel->RowChanged(static_cast<unsigned>(row));
	}

	// The value that changed may be the one the list is sorted by, in which case the row has to
	// move. Scheduled rather than done here: an update burst refreshes many rows, and re-
	// sorting on each would be quadratic.
	if (thePrefs::LiveListSort() && IsLiveSortColumn()) {
		m_resortPending = true;
		ScheduleResort();
	}
}

void CMuleVirtualDataViewCtrl::RefreshDeferred()
{
	for (auto it = m_deferred.begin(); it != m_deferred.end();) {
		if (RefreshDeferredItem(*it)) {
			++it;
		} else {
			it = m_deferred.erase(it);
		}
	}
}

void CMuleVirtualDataViewCtrl::ClearItemData()
{
	// Remembered before the rows go, for the clear-then-refill rebuild the clients list does on
	// every arrival and departure: by the time FinishBulkLoad() runs, the control has been told
	// it holds nothing and cannot say what was on top. Harmless for a clear that is really a
	// clear, since restoring skips anything it cannot find.
	long firstRow = 0;
	long lastRow = 0;
	if (GetVisibleRowRange(firstRow, lastRow)) {
		m_bulkAnchor = ItemAt(firstRow);
	}

	m_items.clear();
	m_rowOf.clear();
	m_virtualModel->Reset(0);
}

void CMuleVirtualDataViewCtrl::SortItems()
{
	std::sort(m_items.begin(), m_items.end(), [this](wxUIntPtr lhs, wxUIntPtr rhs) {
		return CompareItemsFull(lhs, rhs) < 0;
	});
	RebuildRowIndex();
}

void CMuleVirtualDataViewCtrl::SortList()
{
	const std::vector<wxUIntPtr> selected = GetSelectedItemData();

	// The cursor is addressed by row, like the selection, and unlike the selection nothing else
	// puts it back. A repaint leaves it pointing at whatever item has since moved into that
	// row, so the next arrow key steps from the wrong place, a shifted page key extends from
	// the wrong anchor, and the focus ring can rest on an unselected row.
	const wxDataViewItem currentItem = GetCurrentItem();
	const wxUIntPtr currentData =
		currentItem.IsOk() ? ItemAt(static_cast<long>(m_virtualModel->GetRow(currentItem))) : 0;

	// Keep item identities, not references into the vector that SortItems mutates.
	const std::vector<wxUIntPtr> previousOrder = m_items;
	SortItems();
	m_batchRowsAppended = false;
	if (m_items == previousOrder) {
		return;
	}

	// Sorting does not replace the model. Notify only row positions whose contents
	// changed, preserving the viewport and avoiding a whole-list repaint on every
	// live-sort tick. Off-screen values are pulled when they become visible, just
	// as in RefreshItemData(); an unknown viewport must still refresh changed rows.
	long firstRow = 0;
	long lastRow = 0;
	const bool visibleRange = GetVisibleRowRange(firstRow, lastRow);
	// Silent bulk appends are not rows in the native model until FinishBulkLoad().
	const size_t published = std::min<size_t>(m_items.size(), m_virtualModel->GetCount());
	if (IsShownOnScreen()) {
		for (size_t row = 0; row < published; ++row) {
			if (m_items[row] != previousOrder[row] &&
				(!visibleRange || (static_cast<long>(row) >= firstRow &&
							  static_cast<long>(row) <= lastRow + 1))) {
				m_virtualModel->RowChanged(static_cast<unsigned>(row));
			}
		}
	}

	// The control's selection is a set of rows, and the rows now mean
	// different items, so it is re-applied from the item data after a reorder.
	SetSelectedItemData(selected);

	// Only while the row it lands on is already on screen. Measured on GTK with wx 3.3.3:
	// SetCurrentItem() to a visible row leaves the viewport alone, but to one off screen it
	// clamps the view onto the cursor -- and with no row ever clicked the cursor sits at row 0,
	// so restoring it after a sort dragged the list back to the top, the very thing this
	// function exists to stop.
	if (currentData != 0) {
		const long row = RowOfData(currentData);
		long firstRow = 0;
		long lastRow = 0;
		if (row >= 0 && GetVisibleRowRange(firstRow, lastRow) && row >= firstRow && row <= lastRow) {
			SetCurrentItem(m_virtualModel->GetItem(static_cast<unsigned>(row)));
		}
	}
}

void CMuleVirtualDataViewCtrl::GetDisplayOrder(wxDataViewItemArray &ordered) const
{
	// m_items is already the display order, so this is a straight copy.
	ordered.Clear();
	ordered.Alloc(m_items.size());
	for (size_t i = 0; i < m_items.size(); ++i) {
		ordered.Add(m_virtualModel->GetItem(static_cast<unsigned>(i)));
	}
}

void CMuleVirtualDataViewCtrl::GetColumnFitRows(wxDataViewItemArray &rows, size_t limit) const
{
	rows.Clear();
	const size_t count = std::min(limit, m_items.size());
	rows.Alloc(count);
	for (size_t i = 0; i < count; ++i) {
		const size_t index = count > 1 ? i * (m_items.size() - 1) / (count - 1) : 0;
		rows.Add(m_virtualModel->GetItem(static_cast<unsigned>(index)));
	}
}

wxString CMuleVirtualDataViewCtrl::GetRowLabel(const wxDataViewItem &item) const
{
	const unsigned row = m_virtualModel->GetRow(item);
	if (row >= m_items.size()) {
		return wxEmptyString;
	}
	return GetItemColumnText(m_items[row], 0);
}

int CMuleVirtualDataViewCtrl::CompareByColumn(const wxDataViewItem &item1,
	const wxDataViewItem &item2,
	unsigned column,
	bool alt,
	int modifier) const
{
	const unsigned row1 = m_virtualModel->GetRow(item1);
	const unsigned row2 = m_virtualModel->GetRow(item2);
	if (row1 >= m_items.size() || row2 >= m_items.size()) {
		return 0;
	}
	return CompareItemData(m_items[row1], m_items[row2], column, alt, modifier);
}

void CMuleVirtualDataViewCtrl::OnSortingChanged()
{
	SortList();
}

void CMuleVirtualDataViewCtrl::SetFilterText(const wxString &text)
{
	const wxString lower = text.Lower();
	if (lower == m_filterText) {
		return;
	}
	m_filterText = lower;
	RebuildFilteredView();
}

bool CMuleVirtualDataViewCtrl::MatchesFilter(const wxString &name) const
{
	if (m_filterText.IsEmpty()) {
		return true;
	}
	// m_filterText is already lower-cased by SetFilterText().
	return name.Lower().Contains(m_filterText);
}

void CMuleVirtualDataViewCtrl::ScheduleResort()
{
	if (m_resortScheduled) {
		return; // one CallAfter coalesces the whole update burst
	}
	m_resortScheduled = true;
	CallAfter(&CMuleVirtualDataViewCtrl::MaybeResortNow);
}

void CMuleVirtualDataViewCtrl::MaybeResortNow()
{
	m_resortScheduled = false;
	if (!m_resortPending) {
		return;
	}
	// Startup may have appended rows which are not yet published to the model.
	// Its bulk flush owns sorting until the batch ends.
	if (m_batchUpdate) {
		return;
	}
	// The preference or selected column may have changed while this was deferred.
	if (!thePrefs::LiveListSort() || !IsLiveSortColumn()) {
		m_resortPending = false;
		return;
	}
	// Nobody is looking at this list, so sorting it now buys nothing. The remote GUI keeps
	// every list fed from the same poll whether or not its panel is on screen, so without this
	// a single reply re-sorts the downloads, shared-files, sources and peers lists in full,
	// once or twice a second, of which at most one is visible. Measured on a 1228-row shared
	// list: 156 sorts in a 150-poll session, 143 of them while hidden.
	//
	// Deferred rather than dropped: m_resortPending stays set, so the next update after the
	// panel comes back sorts it, and the poll that marks rows dirty runs continuously while
	// connected.
	if (!IsShownOnScreen()) {
		return;
	}

	// Hold off while interacting; the retry timer polls (only during
	// interaction) until idle.
	if (IsInteracting()) {
		if (!m_resortTimer.IsRunning()) {
			m_resortTimer.Start(kResortRetryMs, wxTIMER_ONE_SHOT);
		}
		return;
	}
	m_resortPending = false;
	SortList();
}

void CMuleVirtualDataViewCtrl::OnResortTimer(wxTimerEvent &WXUNUSED(evt))
{
	MaybeResortNow();
}

bool CMuleVirtualDataViewCtrl::IsInteracting() const
{
	// A context menu is open, or the user is holding the mouse (click /
	// drag-select): defer the reorder so rows don't slide under the pointer.
	if (IsMenuOpen()) {
		return true;
	}
	return IsPointerHeld();
}

bool CMuleVirtualDataViewCtrl::IsPointerHeld() const
{
	return wxGetMouseState().LeftIsDown();
}

void CMuleVirtualDataViewCtrl::OnArrowKey(wxKeyEvent &evt)
{
	const int key = evt.GetKeyCode();
	if (key != WXK_LEFT && key != WXK_RIGHT) {
		// Skip() so the base class still gets PageUp/PageDown/Home/End.
		evt.Skip();
		return;
	}

	// Swallowed. Left and right belong to the tree control: they expand and collapse, and a
	// flat list has nothing to expand. Handed to the native control they do something worse
	// than nothing here -- on macOS the name column repaints without each row's value being re-
	// supplied, so every row draws the last row's text until something forces a full repaint.
	//
	// Scrolling sideways would be the useful alternative and is not available: the only
	// portable lever is EnsureVisible(item, column), which needs to know which columns are off
	// screen, and GetItemRect() reports a column's position in the full layout rather than in
	// the viewport -- the same coordinates before and after a scroll. Doing it properly means
	// reading the native scroll position per platform.
	//
	// Deliberately not on CMuleDataViewCtrl: the search list is a real tree where these keys
	// expand and collapse result variants.
}
