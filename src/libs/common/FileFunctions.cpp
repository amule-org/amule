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

#include <wx/dir.h>      // Needed for wxDir
#include <wx/fs_zip.h>   // Needed for wxZipFSHandler
#include <wx/tarstrm.h>  // Needed for wxTarInputStream
#include <wx/wfstream.h> // wxFileInputStream
#include <wx/zipstrm.h>  // Needed for wxZipInputStream
#include <wx/zstream.h>  // Needed for wxZlibInputStream
#include <wx/log.h>      // Needed for wxSysErrorMsg

#ifdef __WXMAC__
#include <zlib.h> // Do_not_auto_remove
#endif
#include <algorithm> // Needed for std::min
#include <cstring>   // Needed for memcmp
#include <memory>    // Needed for std::unique_ptr

#ifndef __WINDOWS__
#include <dirent.h>   // opendir / readdir for ListSubdirectories
#include <sys/stat.h> // chmod / stat for RestrictToOwner
#endif

#include "FileFunctions.h"
#include "StringFunctions.h"
#include "SmartPtr.h" // Needed for CSmartPtr

// This class assumes that the following line has been executed:
//
//	wxConvFileName = &aMuleConvBrokenFileNames;
//
// It is necessary for wxWidgets to handle unix file names correctly.
CDirIterator::CDirIterator(const CPath &dir)
: wxDir(dir.GetRaw())
{
}

CDirIterator::~CDirIterator() {}

CPath CDirIterator::GetFirstFile(FileType type, const wxString &mask, int extraFlags)
{
	if (!IsOpened()) {
		return CPath();
	}

	m_skipLinks = (extraFlags & wxDIR_NO_FOLLOW) != 0;
	wxString fileName;
	return SkipLinks(GetFirst(&fileName, mask, type | extraFlags), fileName);
}

CPath CDirIterator::GetNextFile()
{
	wxString fileName;
	return SkipLinks(GetNext(&fileName), fileName);
}

CPath CDirIterator::SkipLinks(bool found, const wxString &fileName)
{
	wxString name = fileName;
	while (found && m_skipLinks && CPath(GetName()).JoinPaths(CPath(name)).IsLink()) {
		found = GetNext(&name);
	}
	return found ? CPath(name) : CPath();
}

std::vector<CPath> ListSubdirectories(
	const CPath &dir, bool followLinks, const std::function<void()> &onEntries)
{
	std::vector<CPath> subdirs;
#if !defined(__WINDOWS__) && defined(DT_DIR)
	// readdir() already says what each entry is. Only a symlink, or an entry the filesystem
	// leaves untyped, needs a stat(); it follows the link, as wxDir does, unless links are
	// skipped. Paths and names go through wxConvFileName both ways, again as wxDir does.
	const wxCharBuffer base = dir.GetRaw().mb_str(wxConvFile);
	DIR *handle = opendir(base.data());
	if (handle == nullptr) {
		return subdirs;
	}
	const std::string prefix = std::string(base.data()) + '/';
	unsigned entries = 0;
	for (const dirent *entry = readdir(handle); entry != nullptr; entry = readdir(handle)) {
		if (onEntries && ++entries % 16 == 0) {
			onEntries();
		}
		const char *name = entry->d_name;
		if (name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0'))) {
			continue;
		}
		bool isDir = entry->d_type == DT_DIR;
		if (entry->d_type == DT_LNK && !followLinks) {
			continue;
		}
		if (entry->d_type == DT_LNK || entry->d_type == DT_UNKNOWN) {
			struct stat st;
			const std::string full = prefix + name;
			const int rc = followLinks ? ::stat(full.c_str(), &st) : ::lstat(full.c_str(), &st);
			isDir = rc == 0 && S_ISDIR(st.st_mode);
		}
		if (isDir) {
			const wxString converted(name, wxConvFile);
			if (!converted.empty()) {
				subdirs.emplace_back(converted);
			}
		}
	}
	closedir(handle);
#else
	// FindNextFile() hands wxDir each entry's attributes, so there is no per-entry cost here.
	CDirIterator it(dir);
	const int extraFlags = followLinks ? 0 : wxDIR_NO_FOLLOW;
	for (CPath sub = it.GetFirstFile(CDirIterator::Dir, wxEmptyString, extraFlags); sub.IsOk();
		sub = it.GetNextFile()) {
		subdirs.push_back(sub);
	}
#endif
	return subdirs;
}

bool CDirIterator::HasSubDirs(const wxString &spec)
{
	// Checking IsOpened() in case we don't have permissions to read that dir.
	return IsOpened() && wxDir::HasSubDirs(spec);
}

static EFileType GuessFiletype(const wxString &file)
{
	wxFile archive(file, wxFile::read);
	if (!archive.IsOpened()) {
		return EFT_Error;
	}
	static const uint8 UTF8bom[3] = { 0xEF, 0xBB, 0xBF };
	uint8 head[10] = { 0, 0 };
	int read = archive.Read(head, std::min<off_t>(10, archive.Length()));

	if (read == wxInvalidOffset || read == 0) {
		return EFT_Unknown;
	} else if ((head[0] == 'P') && (head[1] == 'K')) {
		// Zip-archives have a header of "PK".
		return EFT_Zip;
	} else if (head[0] == 0x1F && head[1] == 0x8B) {
		// Gzip-archives have a header of 0x1F8B
		return EFT_GZip;
	} else if (head[0] == 0xE0 || head[0] == 0x0E) {
		// MET files have either of these headers
		return EFT_Met;
	}

	// Tar has no magic at the start: the header opens with the member's name, which would pass
	// the text check below. POSIX ("ustar\0") and GNU ("ustar  ") both put "ustar" at 257.
	char tarMagic[5];
	if (archive.Seek(257) == 257 && archive.Read(tarMagic, 5) == 5 && memcmp(tarMagic, "ustar", 5) == 0) {
		return EFT_Tar;
	}

	// Check at most the first ten chars, if all are printable,
	// then we can probably assume it is ascii text-file.
	for (int i = 0; i < read; ++i) {
		if (!(isprint(head[i]) || isspace(head[i]) || (i < 3 && head[i] == UTF8bom[i]))) {
			return EFT_Unknown;
		}
	}

	return EFT_Text;
}

// Update archives come from a URL a server-list link can name. The real files (ipfilter.dat,
// server.met, GeoIP databases) stay far below this cap, and nesting deeper than .tar.gz is
// refused, so a small archive cannot fill the disk or unpack to itself forever.
static const size_t MAX_UNPACKED_SIZE = 256 * 1024 * 1024;
static const int MAX_UNPACK_DEPTH = 3;

/**
 * True if the member's name, without its folder, matches any pattern in @a files.
 */
static bool IsWantedMember(const wxString &internalName, const char *files[])
{
	const wxString name = internalName.AfterLast('/').Lower();
	for (int i = 0; files[i]; i++) {
		if (wxMatchWild(wxString(files[i]).Lower(), name, false)) {
			return true;
		}
	}
	return false;
}

/**
 * Replaces the zip archive with the first member matching @a files.
 */
static bool UnpackZipFile(const wxString &file, const char *files[])
{
	wxTempFile target(file);
	CSmartPtr<wxZipEntry> entry;
	wxFFileInputStream fileInputStream(file);
	wxZipInputStream zip(fileInputStream);
	while (true) {
		entry.reset(zip.GetNextEntry());
		if (entry.get() == NULL) {
			break;
		}
		// We only care about the files specified in the array
		// probably needed to weed out included nfos
		if (entry->IsDir() || !IsWantedMember(entry->GetInternalName(), files)) {
			continue;
		}
		char buffer[10240];
		size_t written = 0;
		while (!zip.Eof()) {
			zip.Read(buffer, sizeof(buffer));
			if (zip.LastRead() == 0) {
				// Stream stuck, e.g. an unsupported compression
				// method on this entry. wxZipInputStream does not
				// advance its EOF flag then, so the original loop
				// spun forever -- on a malformed eMule-security
				// IPFilter feed it emitted gigabytes of "Error:
				// unsupported Zip compression method" within
				// seconds (#376). Bail and let the caller treat
				// this download as failed; the next fetch picks up
				// the clean copy.
				break;
			}
			written += zip.LastRead();
			if (written > MAX_UNPACKED_SIZE) {
				return false;
			}
			target.Write(buffer, zip.LastRead());
		}
		break;
	}

	if (target.Length()) {
		target.Commit();
		return true;
	}

	return false;
}

/**
 * Replaces the tar archive with the first member matching @a files.
 */
static bool UnpackTarFile(const wxString &file, const char *files[])
{
	wxTempFile target(file);
	wxFFileInputStream fileInputStream(file);
	wxTarInputStream tar(fileInputStream);
	while (true) {
		std::unique_ptr<wxTarEntry> entry(tar.GetNextEntry());
		if (!entry) {
			return false;
		}
		if (entry->IsDir() || !IsWantedMember(entry->GetInternalName(), files)) {
			continue;
		}
		char buffer[10240];
		size_t written = 0;
		while (tar.Read(buffer, sizeof(buffer)).LastRead() > 0) {
			written += tar.LastRead();
			if (written > MAX_UNPACKED_SIZE || !target.Write(buffer, tar.LastRead())) {
				return false;
			}
		}
		// A truncated download ends the member early: keep nothing rather than half a file.
		return written > 0 && written == static_cast<size_t>(entry->GetSize()) && target.Commit();
	}
}

/**
 * Unpacks a GZip file and replaces the archive.
 */
static bool UnpackGZipFile(const wxString &file)
{
	wxTempFile target(file);

	bool write = false;
	size_t written = 0;

#ifdef __WXMAC__
	// AddDebugLogLineN( logFileIO, "Reading gzip stream" );

	gzFile inputFile = gzopen(filename2char(file), "rb");
	if (inputFile != NULL) {
		char buffer[10240];
		write = true;

		while (int bytesRead = gzread(inputFile, buffer, sizeof(buffer))) {
			if (bytesRead > 0) {
				// AddDebugLogLineN(logFileIO, CFormat("Read %u bytes") % bytesRead);
				written += bytesRead;
				if (written > MAX_UNPACKED_SIZE) {
					write = false;
					break;
				}
				target.Write(buffer, bytesRead);
			} else if (bytesRead < 0) {
				wxString errString;
				int gzerrnum;
				const char *gzerrstr = gzerror(inputFile, &gzerrnum);
				if (gzerrnum == Z_ERRNO) {
					errString = wxSysErrorMsg();
				} else {
					errString = wxString::FromAscii(gzerrstr);
				}

				// AddDebugLogLineN( logFileIO, "Error reading gzip stream (" + errString +
				// ")" );
				write = false;
				break;
			}
		}

		// AddDebugLogLineN( logFileIO, "End reading gzip stream" );
		gzclose(inputFile);
	} else {
		// AddDebugLogLineN( logFileIO, "Error opening gzip file (" + wxString(wxSysErrorMsg()) + ")"
		// );
	}
#else
	{
		// AddDebugLogLineN( logFileIO, "Reading gzip stream" );

		wxFileInputStream source(file);
		wxZlibInputStream inputStream(source);

		while (!inputStream.Eof()) {
			char buffer[10240];
			inputStream.Read(buffer, sizeof(buffer));

			// AddDebugLogLineN(logFileIO, CFormat("Read %u bytes") % inputStream.LastRead());
			if (inputStream.LastRead()) {
				written += inputStream.LastRead();
				if (written > MAX_UNPACKED_SIZE) {
					break;
				}
				target.Write(buffer, inputStream.LastRead());
			} else {
				break;
			}
		};

		// AddDebugLogLineN( logFileIO, "End reading gzip stream" );

		write = written <= MAX_UNPACKED_SIZE && (inputStream.IsOk() || inputStream.Eof());
	}
#endif

	if (write) {
		target.Commit();
		// AddDebugLogLineN( logFileIO, "Committed gzip stream" );
	}

	return write;
}

static UnpackResult UnpackArchiveAt(const CPath &path, const char *files[], int depth)
{
	const wxString file = path.GetRaw();

	// Attempt to discover the filetype and uncompress
	EFileType type = GuessFiletype(file);
	if ((type == EFT_Zip || type == EFT_GZip || type == EFT_Tar) && depth >= MAX_UNPACK_DEPTH) {
		return UnpackResult(false, EFT_Error);
	}
	switch (type) {
	case EFT_Zip:
		if (UnpackZipFile(file, files)) {
			// Unpack nested archives if needed.
			return UnpackResult(true, UnpackArchiveAt(path, files, depth + 1).second);
		} else {
			return UnpackResult(false, EFT_Error);
		}

	case EFT_GZip:
		if (UnpackGZipFile(file)) {
			// Unpack nested archives if needed.
			return UnpackResult(true, UnpackArchiveAt(path, files, depth + 1).second);
		} else {
			return UnpackResult(false, EFT_Error);
		}

	case EFT_Tar:
		if (UnpackTarFile(file, files)) {
			// Unpack nested archives if needed.
			return UnpackResult(true, UnpackArchiveAt(path, files, depth + 1).second);
		} else {
			return UnpackResult(false, EFT_Error);
		}

	default:
		return UnpackResult(false, type);
	}
}

UnpackResult UnpackArchive(const CPath &path, const char *files[])
{
	return UnpackArchiveAt(path, files, 0);
}
bool RestrictToOwner(const CPath &file)
{
#ifdef __WINDOWS__
	(void)file;
	return false;
#else
	if (!file.FileExists()) {
		return false;
	}
	const wxCharBuffer path = file.GetRaw().mb_str(wxConvFile);
	struct stat st;
	if (::stat(path.data(), &st) != 0) {
		return false;
	}
	// Only act when something is actually loose, so the common case is a
	// single stat and no write to the filesystem.
	const mode_t loose = st.st_mode & (S_IRWXG | S_IRWXO);
	if (loose == 0) {
		return false;
	}
	// mulecommon sits below the logger, so report the outcome to the caller
	// rather than logging here.
	return ::chmod(path.data(), S_IRUSR | S_IWUSR) == 0;
#endif
}

// File_checked_for_headers
