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

inline bool NeedsConfirmation(
	const wxString &raw, const wxString &homeKey, const std::set<wxString> &saved, wxPathFormat format)
{
	const wxString key = DirectoryKey(raw, format);
	// The core already excludes the current home itself from sharing.
	if (key.empty() || key == homeKey || saved.count(key) != 0) {
		return false;
	}
	const auto dirs = wxFileName::DirName(key, format).GetDirs();
	if (dirs.empty()) {
		return true; // filesystem root
	}

	// Non-recursive sharing does not expose nested folders: don't warn for
	// the ordinary Music/Videos subfolders of a user profile.
	const bool windows = format == wxPATH_DOS;
	const wxString &first = dirs[0];
	if (windows) {
		if (first == "windows" || first == "programdata" ||
			(first == "users" && (dirs.size() <= 2 || dirs[2] == "appdata")) ||
			(!homeKey.empty() && key.StartsWith(homeKey + "appdata\\"))) {
			return true;
		}
	} else if (first == "etc" || first == "boot" || first == "System" || first == "root" ||
		   ((first == "home" || first == "Users") && dirs.size() <= 2)) {
		return true;
	}

	for (const wxString &part : dirs) {
		if (part == ".ssh" || part == ".gnupg" || part == ".aws" || part == ".kube") {
			return true; // conventional credential directories, not similarly named files
		}
	}
	return !windows && !homeKey.empty() && key.StartsWith(homeKey + "Library/Keychains/");
}

} // namespace SensitiveShareSelection

#endif // SENSITIVESHARESELECTION_H
