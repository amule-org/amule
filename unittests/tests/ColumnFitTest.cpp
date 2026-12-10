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

#include <wx/wx.h>
#include <wx/fileconf.h>
#include <wx/mstream.h>
#include <algorithm>
#include <memory>
#include <vector>
#include <wx/dcmemory.h>
#include "SearchColumnFit.h"
#include "ClientNameCell.h"
#include "Constants.h"
#include <stdexcept>
#include "MuleVirtualDataViewCtrl.h"
#include "GuiTestDiagnostics.h"
#include "NativeListTest.h"
#include <common/MenuIDs.h>

namespace
{
class TestList : public CMuleVirtualDataViewCtrl
{
public:
	explicit TestList(wxWindow *parent)
	: CMuleVirtualDataViewCtrl(parent)
	{
		AddTextColumn("Name", 0, "N", 100);
		AddBarColumn("Composite name", 1, "C", 80);
		AddBarColumn("Progress", 2, "P", 120);
		AppendSpacerColumn(3);
		AssociateVirtualModel();
		ApplySorting(0, 0);
		InitColumnState();
		EnableCellToolTips();
		SetSize(1000, 400);
	}
	using CMuleDataViewCtrl::FitColumnWidths;
	using CMuleDataViewCtrl::GetShownCellToolTip;
	using CMuleDataViewCtrl::RecheckCellToolTip;
	using CMuleDataViewCtrl::ShowCellToolTipNow;
	using CMuleVirtualDataViewCtrl::GetColumnFitRows;
	mutable unsigned measurements = 0;

	//! Moves the pointer to `point` in the control's client coordinates.
	void MoveTo(const wxPoint &point)
	{
		m_pointer = point;
		Send(wxEVT_MOTION);
	}

	void Send(wxEventType type)
	{
		wxWindow *body = GetMainWindow();
		wxMouseEvent event(type);
		event.SetEventObject(body);
		// A real GTK event is offset by the header, so the handler must not use this.
		event.SetPosition(m_pointer - wxPoint(0, 40));
		body->GetEventHandler()->ProcessEvent(event);
	}

	wxString ShownTip() const
	{
		const CellToolTip *tip = GetShownCellToolTip();
		return tip == nullptr ? wxString() : tip->ToText();
	}

protected:
	wxPoint GetPointerPosition() const override { return m_pointer; }
	void GetDisplayOrder(wxDataViewItemArray &) const override
	{
		throw std::runtime_error("Fitter materialized the full display order");
	}
	wxString GetItemColumnText(wxUIntPtr data, unsigned) const override
	{
		return data == 4096 ? wxString('W', 25) : wxString("short");
	}
	int GetCustomFitWidth(const wxDataViewItem &, unsigned column, wxDC &) const override
	{
		++measurements;
		return column == 1 ? 350 : -1;
	}
	int CompareItemData(wxUIntPtr a, wxUIntPtr b, unsigned, bool, int) const override
	{
		return (a > b) - (a < b);
	}
	CellToolTip GetCellToolTip(const wxDataViewItem &item, unsigned column) const override
	{
		return column == 1 ? CellToolTip::FromText(
					     wxString::Format("tip %u", unsigned(ItemAt(GetModelRow(item)))))
				   : CellToolTip();
	}

private:
	wxPoint m_pointer;
};
// The native model exposes only shown rows, just like CSearchListModel and
// CBrowseListModel. The production search/browse sampler must use that view
// instead of re-sampling unfiltered result storage.
struct SearchNode
{
	SearchNode *parent = nullptr;
	bool shown = true;
	std::vector<std::unique_ptr<SearchNode>> children;
};

class SearchModel : public wxDataViewModel
{
public:
	std::vector<std::unique_ptr<SearchNode>> roots;
	mutable size_t childQueries = 0;
	unsigned GetColumnCount() const override { return 1; }
	wxString GetColumnType(unsigned) const override { return "string"; }
	void GetValue(wxVariant &value, const wxDataViewItem &, unsigned) const override { value = "row"; }
	bool SetValue(const wxVariant &, const wxDataViewItem &, unsigned) override { return false; }
	wxDataViewItem GetParent(const wxDataViewItem &item) const override
	{
		return item.IsOk() ? wxDataViewItem(static_cast<SearchNode *>(item.GetID())->parent)
				   : wxDataViewItem();
	}
	bool IsContainer(const wxDataViewItem &item) const override
	{
		return !item.IsOk() || !static_cast<SearchNode *>(item.GetID())->children.empty();
	}
	unsigned GetChildren(const wxDataViewItem &item, wxDataViewItemArray &children) const override
	{
		++childQueries;
		const auto &nodes = item.IsOk() ? static_cast<SearchNode *>(item.GetID())->children : roots;
		for (const auto &node : nodes) {
			if (node->shown) {
				children.Add(wxDataViewItem(node.get()));
			}
		}
		return children.size();
	}
	SearchNode *Add(SearchNode *parent = nullptr)
	{
		auto node = std::make_unique<SearchNode>();
		node->parent = parent;
		SearchNode *result = node.get();
		(parent ? parent->children : roots).push_back(std::move(node));
		return result;
	}
};

void TestSearchSampling(wxWindow *parent)
{
	wxDataViewCtrl view(parent, wxID_ANY);
	view.AppendTextColumn("Search result", 0);
	auto *model = new SearchModel;
	view.AssociateModel(model);
	model->DecRef();
	wxDataViewItemArray rows;
	const auto has = [&](SearchNode *node) {
		return std::find(rows.begin(), rows.end(), wxDataViewItem(node)) != rows.end();
	};
	for (const size_t count : { 513u, 2000u, 4096u, 20000u }) {
		model->roots.clear();
		for (size_t i = 0; i < count; ++i) {
			model->Add();
		}
		model->Cleared();
		model->childQueries = 0;
		SampleSearchColumnFitRows(view, rows, 512);
		Check(rows.size() == 512 && has(model->roots.front().get()) && has(model->roots.back().get()),
			"Search sample omitted the first or last root");
		Check(model->childQueries == 1, "Flat search sample walked descendant lists");
	}
	// Four matches deliberately away from either end of the old raw-storage stride.
	for (auto &root : model->roots) {
		root->shown = false;
	}
	for (const size_t index : { 1001u, 7003u, 13007u, 19997u }) {
		model->roots[index]->shown = true;
	}
	model->Cleared();
	SampleSearchColumnFitRows(view, rows, 512);
	Check(rows.size() == 4 && has(model->roots[1001].get()) && has(model->roots[19997].get()),
		"Sparse filtering lost visible search results");

	model->roots.clear();
	SearchNode *folder = model->Add();
	SearchNode *lastFolder = model->Add();
	for (size_t i = 0; i < 2000; ++i) {
		model->Add(folder);
	}
	model->Cleared();
	SampleSearchColumnFitRows(view, rows, 512);
	Check(rows.size() == 2 && has(folder) && has(lastFolder),
		"Collapsed browse folders were not sampled");
	view.Expand(wxDataViewItem(folder));
	SampleSearchColumnFitRows(view, rows, 512);
	Check(rows.size() == 512 && has(folder) && has(lastFolder) && has(folder->children.front().get()) &&
			has(folder->children.back().get()),
		"Expanded browse sample missed roots or late children");
	// Matching variant after the first eight children; its container remains visible.
	for (auto &child : folder->children) {
		child->shown = false;
	}
	folder->children[1573]->shown = true;
	model->Cleared();
	view.Expand(wxDataViewItem(folder));
	SampleSearchColumnFitRows(view, rows, 512);
	Check(rows.size() == 3 && has(folder->children[1573].get()),
		"Matching grouped child was not sampled");
	view.SetCurrentItem(wxDataViewItem(folder->children[1573].get()));
	SampleSearchColumnFitRows(view, rows, 512);
	Check(rows.size() == 3, "Current row was sampled twice");
	view.Collapse(wxDataViewItem(folder));
	SampleSearchColumnFitRows(view, rows, 512);
	Check(!has(folder->children[1573].get()), "Collapsed current child was measured");
	for (size_t limit : { 0u, 1u, 2u }) {
		SampleSearchColumnFitRows(view, rows, limit);
		Check(rows.size() <= limit, "Small sample exceeded its budget");
	}

	// Many expanded groups used to exhaust the budget before reaching late roots.
	model->roots.clear();
	for (size_t i = 0; i < 2000; ++i) {
		SearchNode *group = model->Add();
		for (size_t j = 0; j < 10; ++j) {
			model->Add(group);
		}
	}
	model->Cleared();
	view.Expand(wxDataViewItem(model->roots.front().get()));
	view.Expand(wxDataViewItem(model->roots.back().get()));
	SampleSearchColumnFitRows(view, rows, 512);
	Check(rows.size() <= 512 && has(model->roots.front().get()) && has(model->roots.back().get()) &&
			has(model->roots.front()->children.back().get()) &&
			has(model->roots.back()->children.back().get()),
		"Expanded groups consumed the root sample budget");
}

// Draws one cell and compares its text-coloured pixels with the expected layout.
void CheckClientCell(const ClientNameCell &cell, const CClientImages &images, const wxBitmap &flag, int scale)
{
	wxBitmap actual;
	actual.CreateWithDIPSize(wxSize(500, 40), scale);
	wxMemoryDC dc(actual);
	dc.SetBackground(*wxWHITE_BRUSH);
	dc.Clear();
	dc.SetFont(*wxNORMAL_FONT);
	dc.SetTextForeground(*wxRED);
	const wxString text = cell.name.empty() ? wxString("?") : cell.name;
	const int slot = dc.FromDIP(16) + dc.FromDIP(2);
	const int badgeX = cell.showState ? 2 * slot : slot;
	const int textX = badgeX + 3 * slot + (flag.IsOk() ? flag.GetLogicalSize().x + dc.FromDIP(2) : 0);
	Check(MeasureClientNameCell(cell, dc, images, flag) == textX + dc.GetTextExtent(text).x,
		"Client measurement differs from resource sizes");
	DrawClientNameCell(cell, wxRect(0, 0, 500, 40), dc, images, flag);
	wxBitmap expected;
	expected.CreateWithDIPSize(wxSize(500, 40), scale);
	wxMemoryDC expectedDC(expected);
	expectedDC.SetBackground(*wxWHITE_BRUSH);
	expectedDC.Clear();
	expectedDC.SetFont(*wxNORMAL_FONT);
	expectedDC.SetTextForeground(*wxRED);
	expectedDC.DrawText(text, textX, (40 - expectedDC.GetCharHeight()) / 2 + 1);
	if (cell.obfuscation == OBST_ENABLED) {
		// The test icons are solid squares, so the lock is one too. Badges are packed: the
		// lock follows the secure ident badge only when there is one.
		const bool identBadge = cell.identified || cell.identFailed || cell.badGuy;
		expectedDC.SetPen(*wxTRANSPARENT_PEN);
		expectedDC.SetBrush(*wxRED_BRUSH);
		expectedDC.DrawRectangle(
			wxPoint(badgeX + (identBadge ? slot : 0), (40 - dc.FromDIP(16)) / 2 + 1),
			dc.FromDIP(wxSize(16, 16)));
	}
	dc.SelectObject(wxNullBitmap);
	expectedDC.SelectObject(wxNullBitmap);
	const wxImage drawn = actual.ConvertToImage();
	const wxImage reference = expected.ConvertToImage();
	// Compare only text-coloured pixels: the name, which icons, flags and empty badge
	// positions must not shift, and the lock, which takes the text colour.
	for (int y = 0; y < drawn.GetHeight(); ++y) {
		for (int x = 0; x < drawn.GetWidth(); ++x) {
			const auto red = [&](const wxImage &image) {
				return image.GetRed(x, y) > image.GetGreen(x, y) &&
				       image.GetGreen(x, y) == image.GetBlue(x, y);
			};
			Check(red(drawn) == red(reference),
				"Drawn client text disagrees with measured layout");
		}
	}
}

CClientImages TestImages()
{
	CClientImages images;
	wxBitmap icon(16, 16);
	{
		wxMemoryDC iconDC(icon);
		iconDC.SetBackground(*wxGREEN_BRUSH);
		iconDC.Clear();
	}
	for (unsigned i = 0; i < 64; ++i) {
		images.Add(wxBitmapBundle(icon));
	}
	return images;
}

void TestClientToolTip()
{
	const CClientImages images = TestImages();
	const wxBitmapBundle flag(wxBitmap(16, 12));
	const auto text = [&](const ClientNameCell &cell) {
		return ClientNameCellToolTip(cell, images, flag).ToText();
	};
	ClientNameCell cell;
	cell.showState = false;
	Check(text(cell) == "Software: Unknown", "Unknown software not named");
	cell.software = "aMule v2.3.3";
	cell.identFailed = true;
	cell.badGuy = true;
	Check(text(cell) == "Software: aMule v2.3.3\nSecure ident: Failed",
		"Failed secure ident not named as in Client Details");
	cell.identFailed = false;
	Check(text(cell) == "Software: aMule v2.3.3\nSecure ident: Bad Guy",
		"Bad guy not named as in Client Details");
	cell.badGuy = false;
	cell.name = "peer";
	cell.showState = true;
	cell.downloadState = DS_ONQUEUE;
	cell.isFriend = true;
	cell.identified = true;
	cell.obfuscation = OBST_ENABLED;
	cell.highCredits = true;
	cell.countryCode = "it";
	cell.extProtocol = false;
	Check(text(cell) == "peer\nStatus: On Queue\nSoftware: aMule v2.3.3\n"
			    "On your friend list\nSecure ident: Verified - OK\n"
			    "Obfuscation: Enabled\n"
			    "Credits: Moves up faster in our upload queue\nCountry: IT\n"
			    "Does not support the eMule extended protocol",
		"Tooltip does not name every icon left to right under the name");
	const CellToolTip tip = ClientNameCellToolTip(cell, images, flag);
	for (size_t i = 0; i + 1 < tip.lines.size(); ++i) {
		Check(tip.lines[i].icon.IsOk(), "Tooltip line without its icon");
		Check(tip.lines[i].tintIcon == (i == 4), "Only the lock follows the text colour");
	}
	Check(!tip.lines.back().icon.IsOk(), "Extended protocol has no icon to show");
	Check(tip.lines[0].label == "Status:" && tip.lines[0].text == "On Queue",
		"Label and value not apart");
	cell.remoteQueueFull = true;
	Check(text(cell).StartsWith("peer\nStatus: Queue Full\n"),
		"Full remote queue not named as in the Status column");
	cell.a4af = true;
	Check(text(cell).StartsWith("peer\nStatus: Asked for another file\n"),
		"A4AF source not named as in the Status column");
}

void TestClientDrawing()
{
	for (const int scale : { 1, 2 }) {
		const CClientImages images = TestImages();
		wxBitmap flag;
		flag.CreateWithDIPSize(wxSize(16, 12), scale);
		{
			wxMemoryDC flagDC(flag);
			flagDC.SetBackground(*wxCYAN_BRUSH);
			flagDC.Clear();
		}
		for (const bool state : { false, true }) {
			for (const bool withFlag : { false, true }) {
				// No badge, all three, and the lock alone, which moves to the first position.
				for (const int badges : { 0, 1, 2 }) {
					for (const wxString &name : { wxString(), wxString("Wide name") }) {
						ClientNameCell cell;
						cell.name = name;
						cell.showState = state;
						cell.highCredits = badges == 1;
						cell.identified = badges == 1;
						cell.obfuscation =
							badges != 0 ? OBST_ENABLED : OBST_UNDEFINED;
						CheckClientCell(
							cell, images, withFlag ? flag : wxBitmap(), scale);
					}
				}
			}
		}
	}
}

} // namespace

void RunTests()
{
	wxFrame frame(nullptr, wxID_ANY, "Column fitting test");
	TestSearchSampling(&frame);
	TestClientToolTip();
	TestClientDrawing();
	auto *list = new TestList(&frame);
	for (wxUIntPtr i = 1; i <= 4096; ++i) {
		list->AppendItemData(i);
	}
	list->FinishBulkLoad();
	auto *sizer = new wxBoxSizer(wxVERTICAL);
	sizer->Add(list, 1, wxEXPAND);
	frame.SetSizer(sizer);
	frame.SetSize(1000, 500);
	ShowAndWaitForPaint(frame);
	const wxDataViewItem first = static_cast<wxDataViewVirtualListModel *>(list->GetModel())->GetItem(0);
	// GTK sizes the columns just after the map.
	const auto laidOut = [&] { return list->GetItemRect(first, list->GetColumn(1)).width > 0; };
	for (int attempt = 0; attempt < 300 && !laidOut(); ++attempt) {
		wxMilliSleep(10);
		wxTheApp->Yield(true);
	}
	Check(laidOut(), "List was not laid out");
	wxWindow *focused = wxWindow::FindFocus();
	const wxPoint tipCell = list->GetItemRect(first, list->GetColumn(1)).GetPosition() + wxPoint(5, 2);
	list->MoveTo(tipCell);
	Check(list->ShownTip().empty(), "Cell tooltip opened before the pointer rested");
	list->ShowCellToolTipNow();
	Check(list->ShownTip() == "tip 1", "Cell tooltip not shown");
	Check(wxWindow::FindFocus() == focused, "Cell tooltip took the focus");
	// Rows change under a still pointer. A row moving elsewhere keeps the shown tooltip as it
	// is; a row moving away replaces it.
	list->RemoveItemData(2);
	list->RecheckCellToolTip();
	Check(list->ShownTip() == "tip 1", "Cell tooltip replaced while its row stayed");
	list->RemoveItemData(1);
	list->RecheckCellToolTip();
	Check(list->ShownTip() == "tip 3", "Cell tooltip kept a row that moved away");
	list->AddItemData(1);
	list->AddItemData(2);
	list->MoveTo(list->GetItemRect(first, list->GetColumn(0)).GetPosition() + wxPoint(5, 2));
	Check(list->ShownTip().empty(), "Cell tooltip outlived its cell");
	list->RecheckCellToolTip();
	Check(list->ShownTip().empty(), "Recheck added a tooltip the pointer never asked for");
	// A click hides it; resting again brings it back.
	list->MoveTo(tipCell);
	list->ShowCellToolTipNow();
	list->Send(wxEVT_LEFT_DOWN);
	Check(list->ShownTip().empty(), "Cell tooltip outlived a click");
	list->ShowCellToolTipNow();
	Check(list->ShownTip() == "tip 1", "Cell tooltip not shown again after a click");
	list->MoveTo(wxPoint(-5, -5));
	list->RecheckCellToolTip();
	Check(list->ShownTip().empty(), "Cell tooltip outlived the pointer leaving the list");
	wxDataViewItemArray sample;
	list->GetColumnFitRows(sample, 512);
	Check(sample.size() == 512, "Fit sample is not bounded");
	Check(list->ItemAt(list->GetModelRow(sample.front())) == 1 &&
			list->ItemAt(list->GetModelRow(sample.back())) == 4096,
		"Fit sample omitted either end of the list");
	list->FitColumnWidths(-1);
	wxTheApp->Yield(true);
	for (int attempt = 0; attempt < 100 && list->GetColumn(1)->GetWidth() < 350; ++attempt) {
		wxMilliSleep(10);
		wxTheApp->Yield(true);
	}
	Check(list->GetColumn(0)->GetWidth() > 100, "Long sampled text was not fitted");
	Check(list->GetColumn(1)->GetWidth() >= 350,
		"Composite cell used a fixed bar width instead of measured content");
	const int barWidth = list->GetColumn(2)->GetWidth();
	const int nameWidth = list->GetColumn(1)->GetWidth();
	list->FitColumnWidths(-1);
	wxTheApp->Yield(true);
	Check(list->GetColumn(2)->GetWidth() == barWidth && list->GetColumn(1)->GetWidth() == nameWidth,
		"Repeated fit grows widths using their previous values");
	list->SetColumnHidden(1, true, 0);
	list->FitColumnWidths(-1);
	wxTheApp->Yield(true);
	Check(list->IsColumnHidden(1), "Fitting revealed a hidden column");
}
