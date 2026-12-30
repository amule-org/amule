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

#include <muleunit/test.h>

#include "InstanceLock.h"

#include <wx/file.h>
#include <wx/filefn.h>
#include <wx/filename.h>

#ifdef __WINDOWS__
#include <windows.h>
#endif

using namespace muleunit;

namespace
{
// A folder of its own in the temporary folder, with a separator at the end as aMule passes it.
class TempFolder
{
public:
	TempFolder()
	{
		m_path = wxFileName::CreateTempFileName("amule-lock");
		wxRemoveFile(m_path);
		wxMkdir(m_path);
		m_path += wxFileName::GetPathSeparator();
	}
	~TempFolder() { wxFileName::Rmdir(m_path, wxPATH_RMDIR_RECURSIVE); }
	const wxString &Path() const { return m_path; }

private:
	wxString m_path;
};
} // namespace

DECLARE_SIMPLE(InstanceLock)

TEST(InstanceLock, EachFolderHasItsOwnInstance)
{
	const TempFolder first;
	const TempFolder second;
	InstanceLock a;
	InstanceLock b;
	ASSERT_TRUE(a.Acquire("muleLock", first.Path(), "amuled") == InstanceLock::LOCK_ACQUIRED);
	ASSERT_TRUE(b.Acquire("muleLock", second.Path(), "amuled") == InstanceLock::LOCK_ACQUIRED);
}

#ifdef __WINDOWS__
// Only here: a POSIX lock does not stop the process that holds it.
TEST(InstanceLock, OneFolderHasOneInstanceHoweverItIsSpelled)
{
	const TempFolder folder;
	wxString slashes = folder.Path();
	slashes.Replace("\\", "/");
	{
		InstanceLock holder;
		ASSERT_TRUE(
			holder.Acquire("muleLock", folder.Path(), "amuled") == InstanceLock::LOCK_ACQUIRED);
		for (const wxString &spelling :
			{ folder.Path(), folder.Path().BeforeLast('\\'), folder.Path().Upper(), slashes }) {
			InstanceLock other;
			ASSERT_TRUE(other.Acquire("muleLock", spelling, "amule") == InstanceLock::LOCK_HELD);
		}
		// The refused ones left the holder's record in place.
		InstanceLock last;
		ASSERT_TRUE(last.Acquire("muleLock", folder.Path(), "amule") == InstanceLock::LOCK_HELD);
		ASSERT_EQUALS(wxString("amuled"), last.HolderKind());
	}
	InstanceLock next;
	ASSERT_TRUE(next.Acquire("muleLock", folder.Path(), "amule") == InstanceLock::LOCK_ACQUIRED);
}

TEST(InstanceLock, AnOldVersionHoldsOnlyTheFolderWithItsRecord)
{
	// Not the real name, which an installed aMule may hold.
	const wxString name = "InstanceLockTest";
	const TempFolder used;
	const TempFolder other;
	wxFile(used.Path() + name, wxFile::write).Write("1\namuled\n");
	const HANDLE old = ::CreateMutexW(NULL, FALSE, name.wc_str());
	ASSERT_TRUE(old != NULL);
	{
		InstanceLock lock;
		ASSERT_TRUE(lock.Acquire(name, used.Path(), "amule") == InstanceLock::LOCK_HELD);
		ASSERT_EQUALS(wxString("amuled"), lock.HolderKind());
		InstanceLock free;
		ASSERT_TRUE(free.Acquire(name, other.Path(), "amule") == InstanceLock::LOCK_ACQUIRED);
	}
	::CloseHandle(old);
	InstanceLock lock;
	ASSERT_TRUE(lock.Acquire(name, used.Path(), "amule") == InstanceLock::LOCK_ACQUIRED);
}
#endif
