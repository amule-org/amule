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
#include "RehashDelay.h"

using namespace muleunit;
DECLARE_SIMPLE(RehashDelay)

namespace
{

const wxString kFile = "/share/movie.mkv";

// A file on a disk, polled every second as CSharedFileList::Process() does.
struct Disk
{
	CRehashDelay delay;
	uint64 now = 5000;
	sint64 size = 100;
	bool exists = true;
	unsigned hashes = 0;

	void Change()
	{
		++size;
		// The watcher reports a change only for a file that is shared, so not while it waits.
		if (!delay.IsWaiting(kFile)) {
			delay.OnChanged(kFile, kFile, 1, size, now);
		}
	}

	void Run(uint64 seconds)
	{
		for (uint64 i = 0; i < seconds; ++i) {
			now += 1000;
			hashes += static_cast<unsigned>(
				delay.TakeDue(now, [this](const wxString &, time_t &date, sint64 &onDisk) {
					     date = 1;
					     onDisk = size;
					     return exists;
				     }).size());
		}
	}

	void WriteEvery(uint64 seconds, unsigned times)
	{
		for (unsigned i = 0; i < times; ++i) {
			Change();
			Run(seconds);
		}
	}
};

} // namespace

TEST(RehashDelay, OneChangeIsHashedOnceAfterTheFirstWait)
{
	Disk disk;
	disk.Change();
	ASSERT_TRUE(disk.delay.IsWaiting(kFile));
	disk.Run(9);
	ASSERT_EQUALS(0u, disk.hashes);
	disk.Run(1);
	ASSERT_EQUALS(1u, disk.hashes);
	ASSERT_FALSE(disk.delay.IsWaiting(kFile));
	disk.Run(7200);
	ASSERT_EQUALS(1u, disk.hashes);
}

TEST(RehashDelay, FileBeingWrittenIsHashedOnlyOnceQuiet)
{
	Disk disk;
	disk.WriteEvery(9, 1000);
	ASSERT_EQUALS(0u, disk.hashes);
	disk.Run(20);
	ASSERT_EQUALS(1u, disk.hashes);
}

TEST(RehashDelay, SlowWriterIsNotHashedAfterEveryWrite)
{
	Disk disk;
	disk.WriteEvery(60, 1000);
	// After waits of 10, 20 and 40 s; the next one is longer than the gap between writes.
	ASSERT_TRUE(disk.hashes <= 4);
	disk.Run(3600);
	const unsigned afterwards = disk.hashes;
	ASSERT_TRUE(afterwards >= 1 && afterwards <= 5);
	disk.Run(3600);
	ASSERT_EQUALS(afterwards, disk.hashes);
}

TEST(RehashDelay, WaitStartsShortAgainAfterAnHourWithoutChanges)
{
	Disk disk;
	disk.WriteEvery(60, 10);
	disk.Run(7300);
	const unsigned before = disk.hashes;
	disk.Change();
	disk.Run(10);
	ASSERT_EQUALS(before + 1, disk.hashes);
}

TEST(RehashDelay, MissingAndForgottenFilesAreDropped)
{
	Disk disk;
	disk.Change();
	disk.exists = false;
	disk.Run(10);
	ASSERT_EQUALS(0u, disk.hashes);
	ASSERT_FALSE(disk.delay.IsWaiting(kFile));

	disk.exists = true;
	disk.Change();
	disk.delay.ForgetIf([](const wxString &key) { return key == "/share/other.mkv"; });
	ASSERT_TRUE(disk.delay.IsWaiting(kFile));
	disk.delay.ForgetIf([](const wxString &key) { return key.StartsWith("/share/"); });
	ASSERT_FALSE(disk.delay.IsWaiting(kFile));

	disk.Change();
	disk.delay.Clear();
	disk.Run(60);
	ASSERT_EQUALS(0u, disk.hashes);
}
