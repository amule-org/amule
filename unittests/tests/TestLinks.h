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

#ifndef AMULE_TEST_LINKS_H
#define AMULE_TEST_LINKS_H

#include <wx/string.h>

#ifdef _WIN32
#include <cstdlib> // _wsystem
#else
#include <unistd.h> // symlink
#endif

// A link to the folder `target`: a symlink, or on Windows a junction, which needs no privilege.
inline bool MakeDirLink(const wxString &target, const wxString &link)
{
#ifdef _WIN32
	const wxString command = "cmd /c mklink /J \"" + link + "\" \"" + target + "\" >nul";
	return _wsystem(command.wc_str()) == 0;
#else
	return symlink(target.fn_str(), link.fn_str()) == 0;
#endif
}

#endif // AMULE_TEST_LINKS_H
