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
#include "SensitiveShareSelection.h"

using namespace muleunit;
using SensitiveShareSelection::DirectoryKey;
using SensitiveShareSelection::NeedsConfirmation;

DECLARE_SIMPLE(SensitiveShareSelection)

TEST(SensitiveShareSelection, WarnsForUnixRootsAndCredentialFolders)
{
	const auto format = wxPATH_UNIX;
	const auto home = DirectoryKey("/people/demo", format);
	ASSERT_TRUE(NeedsConfirmation("/", home, {}, format));
	ASSERT_TRUE(NeedsConfirmation("/etc/", home, {}, format));
	ASSERT_TRUE(NeedsConfirmation("/home", home, {}, format));
	ASSERT_TRUE(NeedsConfirmation("/home/another", home, {}, format));
	ASSERT_TRUE(NeedsConfirmation("/Users/other", home, {}, format));
	ASSERT_FALSE(NeedsConfirmation("/people/demo", home, {}, format)); // already reserved by the core
	ASSERT_TRUE(NeedsConfirmation("/people/demo/.ssh", home, {}, format));
	ASSERT_TRUE(NeedsConfirmation("/people/demo/.ssh/keys", home, {}, format));
	ASSERT_TRUE(NeedsConfirmation("/people/demo/.gnupg", home, {}, format));
	ASSERT_TRUE(NeedsConfirmation("/people/demo/Library/Keychains", home, {}, format));
	ASSERT_TRUE(NeedsConfirmation("/people/demo/Library/Media", home, {}, format));
	ASSERT_FALSE(NeedsConfirmation("/home/another/Music", home, {}, format));
	ASSERT_FALSE(NeedsConfirmation("/homework", home, {}, format));
	ASSERT_FALSE(NeedsConfirmation("/etcetera", home, {}, format));
	ASSERT_FALSE(NeedsConfirmation("/people/demo/.ssh-backup-movies", home, {}, format));
	ASSERT_FALSE(NeedsConfirmation("", home, {}, format));
	ASSERT_FALSE(NeedsConfirmation("relative/.ssh", home, {}, format));
}

TEST(SensitiveShareSelection, WarnsForWindowsRootsAndProfileStorage)
{
	const auto format = wxPATH_DOS;
	const auto home = DirectoryKey(R"(D:\Profiles\Demo)", format);
	ASSERT_TRUE(NeedsConfirmation(R"(Z:\)", home, {}, format));
	ASSERT_FALSE(NeedsConfirmation(R"(D:\PROFILES\demo\)", home, {}, format));
	ASSERT_TRUE(NeedsConfirmation(R"(C:\Users\Other)", home, {}, format));
	ASSERT_TRUE(NeedsConfirmation(R"(C:\Users\Other\AppData\Roaming)", home, {}, format));
	ASSERT_TRUE(NeedsConfirmation(R"(D:\Profiles\Demo\AppData)", home, {}, format));
	ASSERT_TRUE(NeedsConfirmation(R"(D:\Profiles\Demo\.SSH)", home, {}, format));
	ASSERT_TRUE(NeedsConfirmation(R"(C:\WINDOWS\System32)", home, {}, format));
	ASSERT_FALSE(NeedsConfirmation(R"(C:\Users\Other\Videos)", home, {}, format));
	ASSERT_FALSE(NeedsConfirmation(R"(C:\Windows-Movies)", home, {}, format));
	ASSERT_TRUE(NeedsConfirmation("Z:", home, {}, format)); // drive label emitted by the native tree
	ASSERT_FALSE(NeedsConfirmation("Z:", home, { DirectoryKey("z:/", format) }, format));
	ASSERT_FALSE(NeedsConfirmation(R"(Z:.ssh)", home, {}, format));
}

TEST(SensitiveShareSelection, WarnsOnlyForNewExplicitSelections)
{
	const auto format = wxPATH_UNIX;
	const auto home = DirectoryKey("/home/demo", format);
	const std::set<wxString> saved{ DirectoryKey("/etc/", format),
		DirectoryKey("/home/demo/.ssh", format) };
	ASSERT_FALSE(NeedsConfirmation("/etc", home, saved, format));
	ASSERT_FALSE(NeedsConfirmation("/home/demo/./.ssh/", home, saved, format));
	ASSERT_TRUE(NeedsConfirmation("/home/demo/.ssh/backups", home, saved, format));
	ASSERT_FALSE(NeedsConfirmation("/home/demo/Videos", home, saved, format));

	const auto windows = wxPATH_DOS;
	const std::set<wxString> savedWindows{ DirectoryKey(R"(C:\Users\Demo\.ssh)", windows) };
	ASSERT_FALSE(NeedsConfirmation("c:/users/demo/.SSH/", {}, savedWindows, windows));
}

TEST(SensitiveShareSelection, BothModesUseTheSameSensitiveSubtrees)
{
	const auto format = wxPATH_UNIX;
	const auto home = DirectoryKey("/people/demo", format);
	for (const char *path : { "/people/demo/Documents",
		     "/people/demo/Desktop",
		     "/people/demo/Pictures/Travel",
		     "/people/demo/.config",
		     "/people/demo/.aMule",
		     "/var/log",
		     "/usr/local",
		     "/other/.aws/keys",
		     "/other/.kube",
		     "/home/another/Documents",
		     "/Users/other/Library" }) {
		ASSERT_TRUE(NeedsConfirmation(path, home, {}, format));
		ASSERT_TRUE(NeedsConfirmation(path, home, {}, format, true));
	}
	ASSERT_FALSE(NeedsConfirmation("/people/demo/Music", home, {}, format));
	ASSERT_TRUE(NeedsConfirmation("/people/demo/Music", home, {}, format, true));
	ASSERT_FALSE(NeedsConfirmation("/home/another/Music", home, {}, format));
	ASSERT_TRUE(NeedsConfirmation("/home/another/Music", home, {}, format, true));
	ASSERT_FALSE(NeedsConfirmation("/people/demo/Documents-old", home, {}, format));
	ASSERT_FALSE(NeedsConfirmation("/variable", home, {}, format, true));

	const auto windows = wxPATH_DOS;
	const auto windowsHome = DirectoryKey(R"(D:\Profiles\Demo)", windows);
	for (const char *path : { R"(D:\Profiles\Demo\Documents)",
		     R"(D:\Profiles\Demo\Desktop)",
		     R"(D:\Profiles\Demo\PICTURES)",
		     R"(D:\Profiles\Demo\.config)",
		     R"(D:\Profiles\Demo\.aMule)",
		     R"(C:\Program Files)",
		     R"(D:\Windows)",
		     R"(C:\Users\Other\AppData\Roaming)" }) {
		ASSERT_TRUE(NeedsConfirmation(path, windowsHome, {}, windows));
		ASSERT_TRUE(NeedsConfirmation(path, windowsHome, {}, windows, true));
	}
	ASSERT_FALSE(NeedsConfirmation(R"(D:\Profiles\Demo\Music)", windowsHome, {}, windows));
	ASSERT_TRUE(NeedsConfirmation(R"(D:\Profiles\Demo\Music)", windowsHome, {}, windows, true));
	ASSERT_FALSE(NeedsConfirmation(R"(C:\Program Files-Movies)", windowsHome, {}, windows, true));
}

TEST(SensitiveShareSelection, RecursiveConfirmationOnlyForNewRecursiveRoots)
{
	const auto format = wxPATH_UNIX;
	const auto home = DirectoryKey("/home/demo", format);
	const std::set<wxString> savedRecursive{ DirectoryKey("/home/demo/Music/", format) };
	const std::set<wxString> savedExplicit{ DirectoryKey("/home/demo/Documents/", format) };
	ASSERT_FALSE(NeedsConfirmation("/home/demo/./Music", home, savedRecursive, format, true));
	ASSERT_TRUE(NeedsConfirmation("/home/demo/Documents", home, savedRecursive, format, true));
	ASSERT_FALSE(NeedsConfirmation("/home/demo/Documents", home, savedExplicit, format));
	ASSERT_TRUE(NeedsConfirmation("/home/demo/Music", home, {}, format, true));

	const auto windows = wxPATH_DOS;
	const std::set<wxString> savedDrive{ DirectoryKey("D:", windows) };
	ASSERT_FALSE(NeedsConfirmation("d:/", {}, savedDrive, windows, true));
	ASSERT_TRUE(NeedsConfirmation("E:", {}, savedDrive, windows, true));
}
