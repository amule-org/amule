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

#ifndef FILEFUNCTIONS_H
#define FILEFUNCTIONS_H

#include "../../Types.h"
#include "Path.h"

#include <wx/dir.h>

#include <functional>
#include <vector>

// Dir iterator: needed because wxWidget's wxFindNextFile and
// wxFindFirstFile are bugged like hell.
class CDirIterator : private wxDir
{
public:
	enum FileType
	{
		FileNoHidden = wxDIR_FILES,
		DirNoHidden = wxDIR_DIRS,
		File = wxDIR_FILES | wxDIR_HIDDEN,
		Dir = wxDIR_DIRS | wxDIR_HIDDEN,
		Any = wxDIR_FILES | wxDIR_DIRS | wxDIR_HIDDEN
	};

	CDirIterator(const CPath &dir);
	~CDirIterator();

	// False when the directory could not be opened, e.g. without read permission.
	using wxDir::IsOpened;

	// extraFlags is OR'd into the wxDir search flags on top of `type`, so a caller can pass any
	// wx flag without this common library knowing about application-level preferences. With
	// wxDIR_NO_FOLLOW, links (see CPath::IsLink) are not listed at all: wxDir alone still lists a
	// link to a file, and ignores the flag on Windows.
	CPath GetFirstFile(FileType type, const wxString &mask = "", int extraFlags = 0);
	CPath GetNextFile();

	bool HasSubDirs(const wxString &spec = "");

private:
	CPath SkipLinks(bool found, const wxString &fileName);

	bool m_skipLinks = false;
};

// The subdirectory names CDirIterator(dir) lists for Dir, hidden ones included, without its
// stat() per entry: that cost one stat per file just to skip the file. Links to folders are
// listed only with `followLinks`. `onEntries`, if set, is called every few entries, so a caller
// can keep answering while a huge folder is read.
std::vector<CPath> ListSubdirectories(
	const CPath &dir, bool followLinks = true, const std::function<void()> &onEntries = nullptr);

//! Filetypes understood by UnpackArchive
enum EFileType
{
	//! Text files, will be left unchanged.
	EFT_Text,
	//! Zip archive, will be unpacked
	EFT_Zip,
	//! GZip archives, will be unpacked
	EFT_GZip,
	//! Tar archive, will be unpacked
	EFT_Tar,
	//! Met file, will be left unchanged.
	EFT_Met,
	//! Unknown filetype, will be left unchanged.
	EFT_Unknown,
	//! This is returned when trying to unpack a broken archive.
	EFT_Error
};

typedef std::pair<bool, EFileType> UnpackResult;

/**
 * Unpacks a single file from an archive, replacing the archive.
 *
 * @param file The archive.
 * @param files Filenames to unpack, terminated by a NULL entry. Wildcards (`*.mmdb`) are allowed.
 * @return True if the archive was unpacked, plus the resulting filetype.
 *
 * A file that is not an archive is left unchanged and its type returned. A GZip archive is unpacked
 * and replaced by the new file. In a Zip or Tar archive the first file whose name, without its
 * folder, matches any in @a files (case-insensitively) is unpacked over the archive. A member
 * larger than 256 MiB, or nesting deeper than three archives, fails the unpack.
 */
UnpackResult UnpackArchive(const CPath &file, const char *files[]);

/**
 * Restrict @a file to owner read/write (0600) if it is currently looser.
 *
 * For config files holding credentials. aMule's own configs are created with whatever the umask
 * allows -- 0644 on macOS, and 0664 under the 0002 umask Debian and Ubuntu ship, which leaves the
 * file group-*writable*.
 *
 * Called at startup rather than at creation so existing installs are fixed on the first run of a
 * version that does this, not just new ones. Safe to repeat: it stats first and only acts when
 * something needs tightening. wxFileConfig replaces the file on save but carries the mode across,
 * so one call holds.
 *
 * No-op on Windows, which has no POSIX mode bits; there the file is protected by the profile
 * directory's ACL, the same compromise Credentials.cpp makes.
 *
 * @return true only when permissions were actually tightened, so the caller can say so once; this
 *         library sits below the logger.
 */
bool RestrictToOwner(const CPath &file);

#endif
// File_checked_for_headers
