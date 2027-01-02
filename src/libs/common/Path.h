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

#ifndef FILENAME_H
#define FILENAME_H

#include "../../Types.h"
#include "Format.h"

#include <map>
#include <vector>

/**
 * Wraps a path/filename much as wxFileName does, but also handles "broken"
 * filenames: they print meaningfully while the real file stays reachable.
 *
 * Read-only, and every function returning a wxString or CPath builds a fresh
 * object, so it sidesteps wxString's thread-unsafe reference counting.
 *
 * Prefer this over wxFileName for both reasons, and so cross-platform quirks
 * are worked around in one place.
 */
class CPath
{
public:
	/** Default constructor. */
	CPath();

	/** Constructor. */
	explicit CPath(const wxString &path);

	/** Copy constructor. Creates a deep-copy of the passed object. */
	CPath(const CPath &other);

	/**
	 * Creates a path from one saved in the 'universal' format.
	 *
	 * Use for paths written to the local machine, so a locale change cannot
	 * lose previously known files. Not for paths sent to other clients or
	 * (currently) the core/gui.
	 */
	static CPath FromUniv(const wxString &path);
	/** Creates an 'universal' path from the specified CPath. */
	static wxString ToUniv(const CPath &path);

	/** Assignment operator. */
	CPath &operator=(const CPath &other);
	/** Less-than operator. */
	bool operator<(const CPath &other) const;
	/** Note that only exact matches are considered equal, see IsSameDir. */
	bool operator==(const CPath &other) const;
	/** Note that only exact matches are considered equal, see IsSameDir. */
	bool operator!=(const CPath &other) const;

	/** Returns true if the filename is valid, false otherwise. */
	bool IsOk() const;
	/** Returns true if the path exists and is a file, false otherwise. */
	bool FileExists() const;
	/** Returns true if the path exists and is a directory, false otherwise. */
	bool DirExists() const;
	/** True for a symbolic link, broken or not, and on Windows for a junction. */
	bool IsLink() const;

	enum EAccess
	{
		//! Only check of the file or dir exists.
		exists,
		//! If set, checks if a file is readable, or if a dir can be accessed.
		readable,
		//! If set, checks if a file or directory can be written to,
		writable,
		//! Combination of the two checks above.
		readwritable = readable | writable
	};

	/** Returns if if the path is a dir, and the checks were positive. */
	bool IsDir(EAccess mode) const;
	/** Returns if if the path is a dir, and the checks were positive. */
	bool IsFile(EAccess mode) const;

	/** Returns the contents of the object in a form suitable for use with wx system-calls. */
	wxString GetRaw() const;
	/** Returns the contents of the object in a form suitable for use in the UI. */
	wxString GetPrintable() const;
	/** Returns the (raw) last extension, empty if none is found. */
	wxString GetExt() const;

	/** Returns the full path, excluding the filename. */
	CPath GetPath() const;
	/** Returns the full filename, excluding the path. */
	CPath GetFullName() const;

	/**
	 * True if this is a single bare file name with no directory component -- i.e. safe to JoinPaths()
	 * onto a directory without escaping it. False for an empty/invalid path, anything containing a
	 * path separator (its leaf would differ from the whole), and the "." / ".." directory entries.
	 * Use it to validate an externally-supplied name before joining it to a trusted directory, so a
	 * caller cannot use "../" to traverse out (CWE-22).
	 */
	bool IsBareFileName() const;

	/**
	 * Canonical form for a containment test: made absolute, with "." / ".." collapsed and (on POSIX)
	 * symlinks resolved. A path that does not exist yet is resolved through its deepest existing
	 * ancestor, the remaining components re-appended. Returns an invalid CPath when this one is
	 * invalid. Pair with IsContainedIn().
	 */
	CPath CanonicalForContainment(bool requireResolved = false) const;

	/**
	 * True iff this path, canonicalised, is equal to or inside `root` (also canonicalised). The
	 * comparison is whole-component -- "/data" does not match "/database" -- and case-insensitive
	 * where the platform's filesystem is. Use it to confine an externally-supplied directory to a
	 * configured root, so a "../" or a symlink cannot escape it (CWE-22).
	 */
	bool IsContainedIn(const CPath &root) const;

	/** Returns the size of the specified file, or wxInvalidSize on failure. */
	sint64 GetFileSize() const;

	/**
	 * Existence, modification time and size from a single stat().
	 *
	 * False when the path is not an existing regular file: a broken symlink, a
	 * directory, or permissions too strict to stat.
	 *
	 * Asking separately costs four round-trips, one of which opens the file.
	 * The share scan asks once per file, where that is most of a cold walk.
	 */
	bool GetFileStat(time_t &mtime, sint64 &size) const;

	/**
	 * Compares as directories, with or without a trailing separator. An empty
	 * CPath is still not equal to the root path.
	 */
	bool IsSameDir(const CPath &other) const;

	/**
	 * The canonical string IsSameDir() reduces this path to.
	 *
	 * For paths with a separator, equal keys mean IsSameDir() would say true, so
	 * a caller can group many in one pass instead of comparing every pair. Bare
	 * filenames are not covered: IsSameDir() uses PATHCMP while this normalises,
	 * and on Windows wxPATH_NORM_LONG gives PROGRA~1 and "Program Files" the same
	 * key where PATHCMP calls them different.
	 *
	 * For CSharedFileList, where a browse was O(directories x files) calls to
	 * IsSameDir(), each normalising both sides (issue #898).
	 */
	wxString GetDirKey() const;

	/** Returns a CPath created from joining the two objects. */
	CPath JoinPaths(const CPath &other) const;
	/** Returns a CPath with invalid chars removed, and spaces escaped if specified. */
	CPath Cleanup(bool keepSpaces = true, bool isFAT32 = false) const;
	/** Returns a CPath with a postfix before the file-extension. Must be ASCII. */
	CPath AddPostfix(const wxString &postfix) const;

	/** Returns a CPath object with the extension appended. Empty strings are ignored. */
	CPath AppendExt(const wxString &ext) const;
	/** Returns a CPath with the (last, if multiple) extension removed. */
	CPath RemoveExt() const;
	/** Returns a CPath object with all extensions removed. */
	CPath RemoveAllExt() const;

	/** Returns true if the the passed path makes up an prefix of this object. */
	bool StartsWith(const CPath &other) const;

	/**
	 * Get truncated path. Truncates the file's @em name, not the file.
	 *
	 * @param isFilePath  keep the last part (the file name) if possible.
	 */
	wxString TruncatePath(size_t length, bool isFilePath = false) const;

	/**
	 * Renames src to dst. Cannot cross volumes; use CFile::CloneFile for that.
	 */
	static bool RenameFile(const CPath &src, const CPath &dst, bool overwrite = false);

	/**
	 * Replaces the directory entry dst with src on the same volume.
	 * Creates dst if absent; leaves an existing destination intact on failure.
	 * Does not fall back to copying or flushing file data to stable storage.
	 * Clears detail on success; on failure, fills it with the OS error if requested.
	 * On Windows, retries once after a short wait for sharing/access violations.
	 */
	static bool ReplaceEntry(const CPath &src, const CPath &dst, wxString *detail = nullptr);

	/** Makes a backup of a file, by copying the original file to 'src' + 'appendix' */
	static bool BackupFile(const CPath &src, const wxString &appendix);

	/** Deletes the specified file, returning true on success. */
	static bool RemoveFile(const CPath &file);
	/** Deletes the specified directory, returning true on success. */
	static bool RemoveDir(const CPath &file);
	/** Creates the specified directory, returning true on success. */
	static bool MakeDir(const CPath &file);

	/** Returns true if the path exists, and is a file. */
	static bool FileExists(const wxString &file);
	/** Returns true if the path exists, and is a directory. */
	static bool DirExists(const wxString &path);

	/** Returns the size of the specified file, or wxInvalidOffset on failure. */
	static sint64 GetFileSize(const wxString &file);
	/** Returns the modification time the specified file, or (time_t)-1 on failure. */
	static time_t GetModificationTime(const CPath &file);
	/** Returns the free diskspace at the specified path, or wxInvalidOffset on failure. */
	static sint64 GetFreeSpaceAt(const CPath &path);

private:
	//! Contains the printable filename, for use in the UI.
	wxString m_printable;
	//! m_printable is left empty when it equals m_filesystem, which it nearly always does, instead of
	//! holding a second copy of the name. Read it through Printable().
	const wxString &Printable() const { return m_printable.empty() ? m_filesystem : m_printable; }
	void Squash()
	{
		if (m_printable == m_filesystem) {
			m_printable.clear();
		}
	}
	//! Contains the "raw" filename, for use in system-calls,
	//! as well as in wxWidgets file functions.
	wxString m_filesystem;

	// Is made a friend to avoid needless copying of strings.
	friend int CmpAny(const CPath &ArgA, const CPath &ArgB);
};

// Make CPath printable in CFormat
template <> inline CFormat &CFormat::operator%(CPath value)
{
	return this->operator% <const wxString &>(value.GetPrintable());
}

/**
 * CmpAny for CPaths. Compares the printable filename, since this is mostly
 * used in the UI and should sort the way the user sees it.
 */
inline int CmpAny(const CPath &ArgA, const CPath &ArgB)
{
	return ArgA.Printable().CmpNoCase(ArgB.Printable());
}

/**
 * Directories matched as IsSameDir() matches them, within GetDirKey()'s limits,
 * with one GetDirKey() per query instead of one per member. Counts duplicates,
 * so removing one spelling of a directory listed twice keeps it. Invalid paths
 * are ignored.
 */
class CDirKeySet
{
public:
	void Assign(const std::vector<CPath> &dirs);
	void Add(const CPath &dir);
	void Remove(const CPath &dir);
	bool Contains(const CPath &dir) const;
	// Erases from dirs, the list this set counts, every entry strictly inside parent, and
	// returns those entries.
	std::vector<CPath> EraseSubdirs(std::vector<CPath> &dirs, const CPath &parent);

private:
	bool HasKeyStartingWith(const wxString &prefix) const;
	void RemoveKey(const wxString &key);

	// Ordered, so the keys inside a directory form one range.
	std::map<wxString, unsigned> m_counts;
};

/**
 * Strips all path separators from one end of a path. Type must be leading
 * or trailing.
 */
wxString StripSeparators(wxString path, wxString::stripType type);

/**
 * Joins two paths with the platform separator. An empty parameter returns
 * the other unchanged.
 */
wxString JoinPaths(const wxString &path, const wxString &file);

#endif
