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

#ifndef SENSITIVESHARESELECTION_H
#define SENSITIVESHARESELECTION_H

#include <set>
#include <vector>
#include <wx/filename.h>

namespace SensitiveShareSelection
{

inline bool IsWindowsDriveRoot(const wxString &path)
{
	if ((path.length() != 2 && path.length() != 3) || path[1] != ':') {
		return false;
	}
	const auto drive = path[0];
	return ((drive >= 'A' && drive <= 'Z') || (drive >= 'a' && drive <= 'z')) &&
	       (path.length() == 2 || path[2] == '\\' || path[2] == '/');
}

// An advisory check of the selected path only. No directory enumeration,
// symlink resolution, or file inspection. Keep both path formats testable.
inline wxString DirectoryKey(const wxString &raw, wxPathFormat format)
{
	// The native directory tree records bare drive labels such as "C:".
	// Treat them as roots, as CPath does for directory operations.
	if (format == wxPATH_DOS && IsWindowsDriveRoot(raw)) {
		return raw.Left(2).Lower() + "\\";
	}
	if (raw.empty() || !wxFileName(raw, format).IsAbsolute(format)) {
		return {};
	}
	wxFileName path = wxFileName::DirName(raw, format);
	if (!path.Normalize(wxPATH_NORM_DOTS, wxEmptyString, format)) {
		return {};
	}
	const wxString key = path.GetPath(wxPATH_GET_VOLUME | wxPATH_GET_SEPARATOR, format);
	return format == wxPATH_DOS ? key.Lower() : key;
}

struct SensitiveRoot
{
	wxString key;
	bool recursiveDescendantsOnly;
};

// A single advisory list for recursive and direct selections. Home directories
// and their parents warn for recursive descendants; ordinary direct children
// such as Music do not. Specific private subtrees warn in either mode.
inline std::vector<SensitiveRoot> BuildSensitivePathList(
	const wxString &key, const wxString &homeKey, wxPathFormat format)
{
	std::vector<SensitiveRoot> roots;
	const bool windows = format == wxPATH_DOS;
	const wxString sep = windows ? "\\" : "/";
	auto add = [&](const wxString &path, bool recursiveDescendantsOnly = false) {
		const wxString root = DirectoryKey(path, format);
		if (!root.empty()) {
			roots.push_back({ root, recursiveDescendantsOnly });
		}
	};
	auto addProfile = [&](const wxString &profile) {
		if (profile.empty()) {
			return;
		}
		add(profile, true);
		for (const char *folder :
			{ "Documents", "Desktop", "Pictures", "Library", "AppData", ".aMule", ".config" }) {
			add(profile + folder);
		}
	};
	addProfile(homeKey);

	// Recognize conventional home parents and the selected user's home below
	// them, not only the current user's home.
	auto addProfileParent = [&](const wxString &path) {
		const wxString parent = DirectoryKey(path, format);
		add(parent, true);
		if (key.StartsWith(parent)) {
			const wxString relative = key.Mid(parent.length());
			const int boundary = relative.Find(sep);
			if (boundary > 0) {
				addProfile(parent + relative.Left(boundary) + sep);
			}
		}
	};

	if (windows) {
		// DOS keys start with the actual drive, so system folders on a
		// non-C: drive also retain the existing warning.
		if (key.length() >= 3 && key[1] == ':') {
			const wxString drive = key.Left(3);
			for (const char *folder :
				{ "Windows", "Program Files", "Program Files (x86)", "ProgramData" }) {
				add(drive + folder);
			}
			addProfileParent(drive + "Users");
		}
	} else {
		for (const char *folder :
			{ "/etc", "/var", "/tmp", "/boot", "/usr", "/root", "/Applications", "/System" }) {
			add(folder);
		}
		addProfileParent("/home");
		addProfileParent("/Users");
	}

	// Conventional credential directory names anywhere in the selected path.
	// Match a complete component rather than, for example, ".ssh-backup".
	for (const char *folder : { ".ssh", ".gnupg", ".aws", ".kube" }) {
		const wxString component = sep + folder + sep;
		const int position = key.Find(component);
		if (position != wxNOT_FOUND) {
			add(key.Left(position + component.length()));
		}
	}
	return roots;
}

inline bool NeedsConfirmation(const wxString &raw,
	const wxString &homeKey,
	const std::set<wxString> &saved,
	wxPathFormat format,
	bool recursive = false)
{
	const wxString key = DirectoryKey(raw, format);
	// The core already excludes the current home itself from direct sharing.
	if (key.empty() || (!recursive && key == homeKey) || saved.count(key) != 0) {
		return false;
	}
	if (wxFileName::DirName(key, format).GetDirs().empty()) {
		return true; // filesystem or drive root, not every descendant
	}

	for (const SensitiveRoot &root : BuildSensitivePathList(key, homeKey, format)) {
		// DirectoryKey includes a trailing separator, so prefix matching
		// cannot confuse a sibling with a descendant.
		if (key == root.key ||
			((recursive || !root.recursiveDescendantsOnly) && key.StartsWith(root.key))) {
			return true;
		}
	}
	return false;
}

} // namespace SensitiveShareSelection

#endif // SENSITIVESHARESELECTION_H
