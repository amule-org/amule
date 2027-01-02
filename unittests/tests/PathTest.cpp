#include <muleunit/test.h>

#include <common/Path.h>
#include <common/StringFunctions.h>

#include "TestScratchDir.h"

#include <wx/filename.h>

#ifndef __WXMSW__
#include <unistd.h> // symlink() for the containment test
#endif

using namespace muleunit;

#if 0
/*
 * The validity of this test is at least questionable. The result depends on
 * - the current system locale and character encoding used, and
 * - the way wxConvFileName reports error conditions and its fallback behaviour.

struct STestStr
{
	//! Specifies the "source" of the string (user/fs)
	const bool fromFS;
	//! Input filename
	const wxString input;
	//! The expected result.
	const wxString expected;
};

const STestStr g_fromFSTests[] = {
	// From filesystem
	{ true, wxConvFile.cMB2WC("\xe1\x62\x63"), "\xe1\x62\x63" },
	{ true, wxConvFile.cMB2WC("\xe6\xf8\xe5"), "\xe6\xf8\xe5" },
	{ true, wxConvFile.cMB2WC("\xd8\xa7\xd9\x84\xd8\xb9"), "\u0627\u0644\u0639" },

	// From User
	{ false, "\u0627\u0644\u0639", "\u0627\u0644\u0639" }
};

enum UsesEncoding {
	UE_Unknown,
	UE_Broken,
	UE_NonBroken
};

wxString GetExpectedString(const wxString& src)
{
	// Determine how the filenames are expected to be mangled
	static UsesEncoding encoding = UE_Unknown;

	if (encoding == UE_Unknown) {
		wxCharBuffer fn = wxConvFile.cWC2MB("\u0627\u0644\u0639");

		if (fn) {
			encoding = UE_NonBroken;
		} else {
			encoding = UE_Broken;
		}
	}

	if ((encoding == UE_Broken) && !wxConvFile.cWC2MB(src)) {
		// See CPath::CPath for rationale ...
		wxCharBuffer fn = wxConvUTF8.cWC2MB(src);
		return wxConvFile.cMB2WC(fn);
	} else {
		return src;
	}
}
*/
#endif

wxString StringFrom(const CPath &prt)
{
	return prt.GetPrintable();
}

DECLARE_SIMPLE(GenericPathFunctions)

TEST(GenericPathFunctions, JoinPaths)
{
	const wxString seps = wxFileName::GetPathSeparators();
	const wxString sep = wxFileName::GetPathSeparator();

	for (size_t i = 0; i < seps.Length(); ++i) {
		const wxString cur_sep = seps.Mid(i, 1);

		ASSERT_EQUALS("a" + sep + "b", JoinPaths("a", "b"));
		ASSERT_EQUALS("a" + sep + "b", JoinPaths("a" + cur_sep, "b"));
		ASSERT_EQUALS("a" + sep + "b", JoinPaths("a", cur_sep + "b"));
		ASSERT_EQUALS("a" + sep + "b", JoinPaths("a" + cur_sep, cur_sep + "b"));
		ASSERT_EQUALS("a", JoinPaths("a", ""));
		ASSERT_EQUALS("b", JoinPaths("", "b"));
		ASSERT_EQUALS("", JoinPaths("", ""));
	}
}

DECLARE_SIMPLE(CPath)

TEST(CPath, DefaultConstructor)
{
	CPath tmp;

	ASSERT_FALSE(tmp.IsOk());
	ASSERT_EQUALS(tmp, CPath());

	ASSERT_FALSE(tmp.FileExists());
	ASSERT_FALSE(tmp.DirExists());

	ASSERT_EQUALS("", tmp.GetRaw());
	ASSERT_EQUALS("", tmp.GetPrintable());
	ASSERT_EQUALS(CPath(), tmp.GetPath());
	ASSERT_EQUALS(CPath(), tmp.GetFullName());
}

TEST(CPath, PathConstructor)
{
	{
		CPath tmp("");

		ASSERT_FALSE(tmp.IsOk());
		ASSERT_EQUALS(tmp, CPath());
	}

#if 0
/*
 * See the note above

	for (size_t i = 0; i < ArraySize(g_fromFSTests); ++i) {
		const wxString input = g_fromFSTests[i].input;
		const wxString result = g_fromFSTests[i].expected;

		ASSERT_TRUE(result.Length());
		ASSERT_TRUE(input.Length());

		CPath tmp(input);

		ASSERT_TRUE(tmp.IsOk());
		ASSERT_EQUALS(CPath(input), tmp);

		ASSERT_EQUALS(::GetExpectedString(input), tmp.GetRaw());
		ASSERT_EQUALS(result, tmp.GetPrintable());

		ASSERT_EQUALS(tmp, tmp.GetFullName());
		ASSERT_EQUALS(CPath(), tmp.GetPath());
	}
*/
#endif
}

TEST(CPath, CopyConstructor)
{
	const char *tmpPath = "foobar.tgz";

	{
		CPath a(tmpPath);

		ASSERT_TRUE(a.IsOk());
		ASSERT_EQUALS(tmpPath, a.GetRaw());
		ASSERT_EQUALS(tmpPath, a.GetPrintable());
		ASSERT_EQUALS(CPath(), a.GetPath());
		ASSERT_EQUALS(CPath(tmpPath), a.GetFullName());

		CPath b(a);
		ASSERT_TRUE(b.IsOk());
		ASSERT_EQUALS(tmpPath, b.GetRaw());
		ASSERT_EQUALS(tmpPath, b.GetPrintable());
		ASSERT_EQUALS(CPath(), b.GetPath());
		ASSERT_EQUALS(CPath(tmpPath), b.GetFullName());

		ASSERT_EQUALS(a, b);
	}

	{
		CPath a;
		CPath b(a);

		ASSERT_EQUALS(a, b);
		ASSERT_FALSE(a.IsOk());
		ASSERT_FALSE(b.IsOk());
	}
}

TEST(CPath, Operators)
{
	const char *tmpPath1 = "foobar.tgz";
	const char *tmpPath2 = "barfoo.tar";

	{
		CPath a, b;
		ASSERT_EQUALS(a, b);
		ASSERT_FALSE(a.IsOk());
		ASSERT_FALSE(b.IsOk());

		a = CPath(tmpPath1);
		ASSERT_EQUALS(tmpPath1, a.GetRaw());
		ASSERT_EQUALS(tmpPath1, a.GetPrintable());
		ASSERT_EQUALS(CPath(), a.GetPath());
		ASSERT_EQUALS(CPath(tmpPath1), a.GetFullName());
		ASSERT_TRUE(a.IsOk());
		ASSERT_TRUE(a != b);

		b = a;
		ASSERT_EQUALS(tmpPath1, b.GetRaw());
		ASSERT_EQUALS(tmpPath1, b.GetPrintable());
		ASSERT_EQUALS(CPath(), b.GetPath());
		ASSERT_EQUALS(CPath(tmpPath1), b.GetFullName());
		ASSERT_TRUE(a.IsOk());
		ASSERT_TRUE(b.IsOk());
		ASSERT_EQUALS(a, b);

		a = CPath(tmpPath2);
		ASSERT_TRUE(a.IsOk());
		ASSERT_TRUE(b.IsOk());
		ASSERT_TRUE(a != b);

		ASSERT_EQUALS(tmpPath2, a.GetRaw());
		ASSERT_EQUALS(tmpPath2, a.GetPrintable());
		ASSERT_EQUALS(CPath(), a.GetPath());
		ASSERT_EQUALS(CPath(tmpPath2), a.GetFullName());
		ASSERT_EQUALS(tmpPath1, b.GetRaw());
		ASSERT_EQUALS(tmpPath1, b.GetPrintable());
		ASSERT_EQUALS(CPath(), b.GetPath());
		ASSERT_EQUALS(CPath(tmpPath1), b.GetFullName());
	}

// See note in CPath::operator==
#if 0
	{
		CPath a = CPath("/home/amule");
		CPath b = CPath("/hone/amule/");

		ASSERT_EQUALS(a, b);
	}
#endif

	// TODO: Less than
}

/** Return the path normalized for the current platform. */
CPath Norm(wxString str)
{
	str.Replace("/", wxString(wxFileName::GetPathSeparator()));

	return CPath(str);
}

TEST(CPath, JoinPaths)
{
	const CPath expected1 = Norm("/home/amule/");
	const CPath expected2 = Norm("/home/amule");

	// Note: Just a few checks, as ::JoinPaths is tested above
	ASSERT_EQUALS(expected1, Norm("/home").JoinPaths(Norm("amule/")));
	ASSERT_EQUALS(expected1, Norm("/home").JoinPaths(Norm("/amule/")));
	ASSERT_EQUALS(expected1, Norm("/home/").JoinPaths(Norm("/amule/")));
	ASSERT_EQUALS(expected1, Norm("/home/").JoinPaths(Norm("amule/")));

	ASSERT_EQUALS(expected2, Norm("/home").JoinPaths(Norm("amule")));
	ASSERT_EQUALS(expected2, Norm("/home").JoinPaths(Norm("/amule")));
	ASSERT_EQUALS(expected2, Norm("/home/").JoinPaths(Norm("/amule")));
	ASSERT_EQUALS(expected2, Norm("/home/").JoinPaths(Norm("amule")));

	ASSERT_EQUALS(expected1, expected1.JoinPaths(CPath()));
	ASSERT_EQUALS(expected1, CPath().JoinPaths(expected1));

	ASSERT_EQUALS(expected2, expected2.JoinPaths(CPath()));
	ASSERT_EQUALS(expected2, CPath().JoinPaths(expected2));
}

TEST(CPath, StartsWith)
{
	const CPath test = Norm("/home/amule/");

	ASSERT_FALSE(test.StartsWith(CPath()));
	ASSERT_FALSE(CPath().StartsWith(test));

	ASSERT_TRUE(test.StartsWith(Norm("/")));
	ASSERT_TRUE(test.StartsWith(Norm("/home")));
	ASSERT_TRUE(test.StartsWith(Norm("/home/")));
	ASSERT_TRUE(test.StartsWith(Norm("/home/amule")));
	ASSERT_TRUE(test.StartsWith(Norm("/home/amule/")));

	ASSERT_FALSE(test.StartsWith(Norm("")));
	ASSERT_FALSE(test.StartsWith(Norm("~")));
	ASSERT_FALSE(test.StartsWith(Norm("/ho")));
	ASSERT_FALSE(test.StartsWith(Norm("/home/am")));
	ASSERT_FALSE(test.StartsWith(Norm("/home/amule2")));
	ASSERT_FALSE(test.StartsWith(Norm("/home/amule/foo")));
}

TEST(CPath, IsSameDir)
{
	ASSERT_TRUE(Norm("/root").IsSameDir(Norm("/root")));
	ASSERT_TRUE(Norm("/root/").IsSameDir(Norm("/root")));
	ASSERT_TRUE(Norm("/root").IsSameDir(Norm("/root/")));
	ASSERT_TRUE(Norm("/root/").IsSameDir(Norm("/root/")));

	ASSERT_FALSE(CPath().IsSameDir(Norm("/")));
	ASSERT_FALSE(Norm("/").IsSameDir(CPath()));

	ASSERT_FALSE(Norm("/root").IsSameDir(Norm("/home")));
}

TEST(CPath, GetDirKeyMatchesIsSameDir)
{
	// CSharedFileList groups directories by GetDirKey() instead of comparing every pair with
	// IsSameDir() (issue #898). That is only valid while the two agree, so assert the
	// equivalence directly rather than the key's contents, which are platform-dependent by
	// design.
	const wxString paths[] = {
		"/root",
		"/root/",
		"/root//",
		"/home",
		"/home/",
		"/home/amule",
		"/home/amule/",
		"/home/./amule",
		"/home/amule/../amule",
		"/home/other/../amule",
		// Case variants: the same directory on Windows, different ones elsewhere. Asserting
		// the equivalence rather than the key's value covers both without a platform #ifdef
		// -- and it is the case where a hand-rolled key would diverge from IsSameDir(),
		// because the folding lives inside wxPATH_NORM_CASE.
		"/Home/AMule",
		"/HOME/AMULE/",
		"/ROOT",
	};
	const size_t count = sizeof(paths) / sizeof(paths[0]);

	for (size_t i = 0; i < count; ++i) {
		for (size_t j = 0; j < count; ++j) {
			const CPath a = Norm(paths[i]);
			const CPath b = Norm(paths[j]);
			ASSERT_EQUALS(a.IsSameDir(b), a.GetDirKey() == b.GetDirKey());
		}
	}
}

TEST(CPath, GetDirKeyGroupsEqualDirs)
{
	// The property the grouping actually relies on: paths the old pairwise walk would have put
	// together produce one key, and different directories produce different ones.
	ASSERT_EQUALS(Norm("/root").GetDirKey(), Norm("/root/").GetDirKey());
	ASSERT_EQUALS(Norm("/home/amule").GetDirKey(), Norm("/home/amule/").GetDirKey());
	ASSERT_EQUALS(Norm("/home/amule").GetDirKey(), Norm("/home/./amule").GetDirKey());
	ASSERT_EQUALS(Norm("/home/amule").GetDirKey(), Norm("/home/other/../amule").GetDirKey());

	ASSERT_TRUE(Norm("/root").GetDirKey() != Norm("/home").GetDirKey());
	ASSERT_TRUE(Norm("/home/amule").GetDirKey() != Norm("/home/amulf").GetDirKey());
}

TEST(CPath, IsSameAsUnchangedByKeyExtraction)
{
	// NormalizedKey() was lifted out of IsSameAs() (issue #898). Both branches it kept are
	// asserted here so the extraction cannot quietly change either: bare filenames still
	// compare through PATHCMP, and anything with a separator still normalises both sides.
	ASSERT_TRUE(CPath("foobar.tgz") == CPath("foobar.tgz"));
	ASSERT_TRUE(CPath("foobar.tgz") != CPath("barfoo.tar"));

	ASSERT_TRUE(Norm("/home/amule/x.dat") == Norm("/home/amule/x.dat"));
	ASSERT_TRUE(Norm("/home/amule/x.dat") == Norm("/home/./amule/x.dat"));
	ASSERT_TRUE(Norm("/home/amule/x.dat") == Norm("/home/other/../amule/x.dat"));
	ASSERT_TRUE(Norm("/home/amule/x.dat") != Norm("/home/amule/y.dat"));

	// A bare name against a path: the fast path does not apply, and both
	// sides go through normalisation, as before the extraction.
	ASSERT_TRUE(CPath("x.dat") != Norm("/home/amule/x.dat"));
}

TEST(CPath, GetPath_FullName)
{
	{
		ASSERT_EQUALS(CPath(), CPath().GetPath());
		ASSERT_EQUALS(CPath(), CPath().GetFullName());
	}

	{
		const CPath path = Norm("/home/mule/");

		ASSERT_EQUALS(Norm("/home/mule"), path.GetPath());
		ASSERT_EQUALS(CPath(), path.GetFullName());
	}

	{
		const CPath path = Norm("/home/mule");

		ASSERT_EQUALS(Norm("/home"), path.GetPath());
		ASSERT_EQUALS(Norm("mule"), path.GetFullName());
	}

	{
		const CPath path = Norm("mule");

		ASSERT_EQUALS(CPath(), path.GetPath());
		ASSERT_EQUALS(Norm("mule"), path.GetFullName());
	}

	{
		const CPath path = Norm("mule.ext");

		ASSERT_EQUALS(CPath(), path.GetPath());
		ASSERT_EQUALS(Norm("mule.ext"), path.GetFullName());
	}

#ifdef __WXMSW__
	{
		const CPath path("C:\\mule\\file.bin");

		ASSERT_EQUALS(CPath("C:\\mule"), path.GetPath());
		ASSERT_EQUALS(CPath("file.bin"), path.GetFullName());
	}

	// A UNC volume takes no ':' (#2377).
	{
		const CPath path("\\\\nas\\share\\mule\\file.bin");

		ASSERT_EQUALS(CPath("\\\\nas\\share\\mule"), path.GetPath());
		ASSERT_EQUALS(CPath("file.bin"), path.GetFullName());
		ASSERT_EQUALS(path, path.GetPath().JoinPaths(path.GetFullName()));
	}

	// Nor does an extended-length one.
	{
		const CPath path("\\\\?\\C:\\mule\\file.bin");

		ASSERT_EQUALS(CPath("\\\\?\\C:\\mule"), path.GetPath());
		ASSERT_EQUALS(CPath("file.bin"), path.GetFullName());
		ASSERT_EQUALS(path, path.GetPath().JoinPaths(path.GetFullName()));
	}
#endif
}

TEST(CPath, Cleanup)
{
	const CPath initial = CPath(" /a\"b*c* <d>?e|\\:f ");

	ASSERT_EQUALS(Norm("\%20a\"b*c*\%20<d>?e|\\:f\%20"), initial.Cleanup(false, false));
	ASSERT_EQUALS(Norm("\%20abc\%20def\%20"), initial.Cleanup(false, true));
	ASSERT_EQUALS(Norm(" a\"b*c* <d>?e|\\:f "), initial.Cleanup(true, false));
	ASSERT_EQUALS(Norm(" abc def "), initial.Cleanup(true, true));
}

TEST(CPath, AddPostFix)
{
	ASSERT_EQUALS(Norm("/foo_1.bar"), Norm("/foo.bar").AddPostfix("_1"));
	ASSERT_EQUALS(Norm("/foo.bar"), Norm("/foo.bar").AddPostfix(""));
	ASSERT_EQUALS(Norm("/.bar_1"), Norm("/.bar").AddPostfix("_1"));
	ASSERT_EQUALS(Norm("/_1"), Norm("/").AddPostfix("_1"));
}

TEST(CPath, Extensions)
{
	const CPath initial = Norm("/home/amule.foo.bar");

	ASSERT_EQUALS(Norm("/home/amule.foo"), initial.RemoveExt());
	ASSERT_EQUALS(Norm("/home/amule"), initial.RemoveExt().RemoveExt());
	ASSERT_EQUALS(Norm("/home/amule"), initial.RemoveExt().RemoveExt().RemoveExt());
	ASSERT_EQUALS(Norm("/home/amule"), initial.RemoveAllExt());

	ASSERT_EQUALS("bar", initial.GetExt());
	ASSERT_EQUALS("foo", initial.RemoveExt().GetExt());
	ASSERT_EQUALS("", initial.RemoveExt().RemoveExt().GetExt());
	ASSERT_EQUALS("", initial.RemoveAllExt().GetExt());

	ASSERT_EQUALS(Norm("/home/amule.foo.bar"), initial.AppendExt(""));
	ASSERT_EQUALS(Norm("/home/amule.foo.bar.zod"), initial.AppendExt("zod"));
	ASSERT_EQUALS(Norm("/home/amule.foo.bar.zod"), initial.AppendExt(".zod"));
	ASSERT_EQUALS(Norm("/home/amule.zod"), initial.RemoveAllExt().AppendExt("zod"));
	ASSERT_EQUALS(Norm("/home/amule.zod"), initial.RemoveAllExt().AppendExt(".zod"));
}

namespace
{
//! The display form of the paths that each function rebuilds next to the file system form. Each
//! expected value is the display form of a CPath built from the wanted string, so it does not
//! depend on how the platform normalises a name for display.
void CheckDisplayForms(const wxString &dirName, const wxString &baseName)
{
	// RemoveExt(), AddPostfix() and JoinPaths() return the separator of the system.
	const wxString sep = wxFileName::GetPathSeparator();
	const wxString dir = sep + "tmp" + sep + dirName;
	const wxString file = baseName + ".avi";
	const CPath path(dir + sep + file);

	ASSERT_EQUALS(CPath(dir).GetPrintable(), path.GetPath().GetPrintable());
	ASSERT_EQUALS(CPath(file).GetPrintable(), path.GetFullName().GetPrintable());
	ASSERT_EQUALS(path.GetPrintable() + ".new", path.AppendExt("new").GetPrintable());
	ASSERT_EQUALS(path.GetPrintable() + ".new", path.AppendExt(".new").GetPrintable());
	ASSERT_EQUALS(CPath(dir + sep + baseName).GetPrintable(), path.RemoveExt().GetPrintable());
	ASSERT_EQUALS(
		CPath(dir + sep + baseName + "_1.avi").GetPrintable(), path.AddPostfix("_1").GetPrintable());
	ASSERT_EQUALS(CPath(file).GetPrintable(), CPath(file).Cleanup(true, false).GetPrintable());
	ASSERT_EQUALS(path.GetPrintable(), CPath(dir).JoinPaths(CPath(file)).GetPrintable());
}
} // namespace

TEST(CPath, DisplayFormsOfEqualNames)
{
	// The display form equals the file system form, so the CPath keeps only one of them.
	CheckDisplayForms("dir", "movie");
	// A name a locale may display differently, as macOS does with a precomposed letter.
	CheckDisplayForms(wxString::FromUTF8("d\xC3\xB6r"), wxString::FromUTF8("M\xC3\xB6t"));
}

#ifndef __WXMSW__
TEST(CPath, DisplayFormsOfDifferentNames)
{
	// With Latin-1 as the file system encoding, U+00C3 U+00B6 are the bytes of the UTF-8 for U+00F6:
	// the CPath shows that letter and hands the system the name as typed.
	struct ConvGuard
	{
		wxMBConv *saved = wxConvFileName;
		ConvGuard() { wxConvFileName = &wxConvISO8859_1; }
		~ConvGuard() { wxConvFileName = saved; }
	} guard;

	wxString name = "M";
	name += wxChar(0xC3);
	name += wxChar(0xB6);
	name += "t";
	const CPath probe("/tmp/" + name);
	// Skip it where the two forms are the same, so that it cannot pass without using both.
	if (probe.GetRaw() == probe.GetPrintable()) {
		return;
	}

	CheckDisplayForms(name, name);
}
#endif

TEST(CPath, TruncatePath)
{
	const CPath testPath = Norm("/home/amule/truncate");

	ASSERT_EQUALS(Norm("/home/amule/truncate").GetPrintable(), testPath.TruncatePath(21));
	ASSERT_EQUALS(Norm("/home/amule/truncate").GetPrintable(), testPath.TruncatePath(20));
	ASSERT_EQUALS(Norm("/home/amule/tr[...]").GetPrintable(), testPath.TruncatePath(19));
	ASSERT_EQUALS(Norm("/h[...]").GetPrintable(), testPath.TruncatePath(7));
	ASSERT_EQUALS(Norm("/[...]").GetPrintable(), testPath.TruncatePath(6));
	ASSERT_EQUALS("", testPath.TruncatePath(5));
	ASSERT_EQUALS("", testPath.TruncatePath(4));

	ASSERT_EQUALS(Norm("/home/amule/truncate").GetPrintable(), testPath.TruncatePath(21, true));
	ASSERT_EQUALS(Norm("/home/amule/truncate").GetPrintable(), testPath.TruncatePath(20, true));
	ASSERT_EQUALS(Norm("[...]amule/truncate").GetPrintable(), testPath.TruncatePath(19, true));
	ASSERT_EQUALS(Norm("[...]e/truncate").GetPrintable(), testPath.TruncatePath(15, true));
	ASSERT_EQUALS("truncate", testPath.TruncatePath(14, true));
	ASSERT_EQUALS("truncate", testPath.TruncatePath(13, true));
	ASSERT_EQUALS("truncate", testPath.TruncatePath(9, true));
	ASSERT_EQUALS("truncate", testPath.TruncatePath(8, true));
	ASSERT_EQUALS("tr[...]", testPath.TruncatePath(7, true));
	ASSERT_EQUALS("t[...]", testPath.TruncatePath(6, true));
	ASSERT_EQUALS("", testPath.TruncatePath(5, true));
}

TEST(CPath, UnivRoundTrip)
{
	// ToUniv()/FromUniv() stores the filesystem bytes verbatim and is the one representation
	// guaranteed to reproduce the path. The display form is not: on macOS wxConvFileName
	// normalises to NFD, so GetPrintable() hands back a different byte sequence for the same
	// characters, and a CPath rebuilt from it is a different path to any filesystem that
	// compares bytes -- a Linux daemon's, or an SMB/NFS mount. Anything carrying a path through
	// another medium (a config file, a list control's cells) therefore has to move this pair
	// around rather than what it displayed.
	const wxString inputs[] = {
		"/tmp/plain",
		// Precomposed U+00F6, which is what NFD decomposes.
		wxString::FromUTF8("/tmp/M\xC3\xB6t"),
		// CJK has no decomposition, so normalisation leaves it alone.
		wxString::FromUTF8("/tmp/\xE9\x9F\xB3\xE6\xA5\xBD"),
		// Not valid UTF-8: the mangled-name case the raw/printable split
		// exists for in the first place.
		wxString::From8BitData("/tmp/M\xF6t"),
	};

	for (const wxString &input : inputs) {
		const CPath path(input);
		ASSERT_EQUALS(path.GetRaw(), CPath::FromUniv(CPath::ToUniv(path)).GetRaw());
	}
}

TEST(CPath, IsBareFileName)
{
	// Plain file names are accepted.
	ASSERT_TRUE(CPath(wxT("file")).IsBareFileName());
	ASSERT_TRUE(CPath(wxT("file.ext")).IsBareFileName());
	ASSERT_TRUE(CPath(wxT("a file.name.ext")).IsBareFileName());

	// Anything with a directory component is rejected -- this is the path-traversal guard for
	// externally-supplied names (CWE-22): "../" must never be joinable onto a trusted directory.
	ASSERT_FALSE(CPath(wxT("../file")).IsBareFileName());
	ASSERT_FALSE(CPath(wxT("a/b")).IsBareFileName());
	ASSERT_FALSE(CPath(wxT("a/../b")).IsBareFileName());
	ASSERT_FALSE(CPath(wxT("sub/file")).IsBareFileName());
	ASSERT_FALSE(CPath(wxT("/etc/passwd")).IsBareFileName());

	// The directory entries and the empty/invalid path are not file names.
	ASSERT_FALSE(CPath(wxT("..")).IsBareFileName());
	ASSERT_FALSE(CPath(wxT(".")).IsBareFileName());
	ASSERT_FALSE(CPath().IsBareFileName());
}

TEST(CPath, IsContainedIn)
{
	// Build a real directory tree in a unique temp workspace: the containment test resolves ".."
	// and symlinks against the filesystem, so it needs actual directories.
	const wxString sep = wxFileName::GetPathSeparator();
	const TestScratchDir scratch(wxT("amule-roots"));
	const wxString ws = scratch.WxPath();
	const wxString data = ws + sep + wxT("data");
	const wxString database = ws + sep + wxT("database");
	const wxString outside = ws + sep + wxT("outside");
	wxFileName::Mkdir(data, 0700, wxPATH_MKDIR_FULL);
	wxFileName::Mkdir(database, 0700, wxPATH_MKDIR_FULL);
	wxFileName::Mkdir(outside, 0700, wxPATH_MKDIR_FULL);

	const CPath root(data);

	// Equal to the root, and descendants (whether or not they exist yet), are contained.
	ASSERT_TRUE(CPath(data).IsContainedIn(root));
	ASSERT_TRUE(CPath(data + sep + wxT("sub")).IsContainedIn(root));                // not yet created
	ASSERT_TRUE(CPath(data + sep + wxT("a") + sep + wxT("b")).IsContainedIn(root)); // deeper, not created

	// A sibling that merely shares a name prefix is NOT contained (whole-component compare).
	ASSERT_FALSE(CPath(database).IsContainedIn(root));

	// "../" escapes are rejected once resolved, as is an unrelated folder.
	ASSERT_FALSE(CPath(data + sep + wxT("..") + sep + wxT("database")).IsContainedIn(root));
	ASSERT_FALSE(CPath(data + sep + wxT("..")).IsContainedIn(root));
	ASSERT_FALSE(CPath(outside).IsContainedIn(root));

#ifndef __WXMSW__
	// A symlink inside the root that points outside it is rejected (symlinks are resolved).
	const wxString link = data + sep + wxT("link");
	ASSERT_TRUE(symlink(outside.fn_str(), link.fn_str()) == 0);
	ASSERT_FALSE(CPath(link).IsContainedIn(root));
	// A symlink followed by "..": lexically "<root>/link/../escape" cancels to "<root>/escape"
	// (inside the root) while the kernel resolves the link first and lands at "<ws>/escape",
	// outside it. Refused outright because of the ".." component -- the exact bypass that a
	// lexical "collapse .. then resolve" check let through.
	ASSERT_FALSE(CPath(link + sep + wxT("..") + sep + wxT("escape")).IsContainedIn(root));
	// A symlink that stays inside the root is still contained.
	wxFileName::Mkdir(data + sep + wxT("sub2"), 0700, wxPATH_MKDIR_FULL);
	const wxString inlink = data + sep + wxT("inlink");
	ASSERT_TRUE(symlink((data + sep + wxT("sub2")).fn_str(), inlink.fn_str()) == 0);
	ASSERT_TRUE(CPath(inlink).IsContainedIn(root));
#endif
}

TEST(CPath, CanonicalForContainmentStripsTrailingSeparator)
{
	// The stored canonical path must round-trip what a client sent (/.../x, not /.../x/), so it
	// carries no trailing separator -- except a bare root, which is not a usable path without one.
	const wxString sep = wxFileName::GetPathSeparator();
	const wxString seps = wxFileName::GetPathSeparators();
	const TestScratchDir scratch(wxT("amule-canon"));
	const wxString ws = scratch.WxPath();
	const wxString sub = ws + sep + wxT("x");
	wxFileName::Mkdir(sub, 0700, wxPATH_MKDIR_FULL);

	const wxString canon = CPath(sub).CanonicalForContainment().GetRaw();
	ASSERT_FALSE(canon.IsEmpty());
	ASSERT_FALSE(seps.Contains(canon.Last()));
	ASSERT_TRUE(canon.EndsWith(wxT("x")));

	// A not-yet-created descendant is stored the same way (no trailing separator).
	const wxString canonChild = CPath(sub + sep + wxT("notyet")).CanonicalForContainment().GetRaw();
	ASSERT_FALSE(seps.Contains(canonChild.Last()));
	ASSERT_TRUE(canonChild.EndsWith(wxT("notyet")));

#ifndef __WXMSW__
	// A bare root keeps its separator.
	ASSERT_EQUALS(sep, CPath(sep).CanonicalForContainment().GetRaw());
#endif
}

DECLARE_SIMPLE(CDirKeySet)

TEST(CDirKeySet, ContainsMatchesIsSameDir)
{
	// The shared-dir watcher swapped an IsSameDir() scan for this lookup.
	const wxString paths[] = {
		"/root",
		"/root/",
		"/home",
		"/home/amule",
		"/home/amule/",
		"/home/./amule",
		"/home/other/../amule",
		"/home/amulf",
		"/Home/AMule",
		"/HOME/AMULE/",
	};
	const std::vector<CPath> members = { Norm("/root/"), Norm("/home/amule") };
	CDirKeySet set;
	set.Assign(members);

	for (const wxString &path : paths) {
		const CPath query = Norm(path);
		bool listed = false;
		for (const CPath &member : members) {
			listed = listed || member.IsSameDir(query);
		}
		ASSERT_EQUALS(listed, set.Contains(query));
	}
}

TEST(CDirKeySet, CountsDuplicates)
{
	CDirKeySet set;
	set.Assign({ Norm("/home/amule"), Norm("/home/amule/") });

	set.Remove(Norm("/home/amule/"));
	ASSERT_TRUE(set.Contains(Norm("/home/amule")));
	set.Remove(Norm("/home/./amule"));
	ASSERT_FALSE(set.Contains(Norm("/home/amule")));

	// Removing an absent directory leaves no count behind.
	set.Remove(Norm("/home/amule"));
	set.Add(Norm("/home/amule"));
	ASSERT_TRUE(set.Contains(Norm("/home/amule/")));
	set.Remove(Norm("/home/amule"));
	ASSERT_FALSE(set.Contains(Norm("/home/amule")));

	set.Add(Norm("/home/amule"));
	set.Assign({});
	ASSERT_FALSE(set.Contains(Norm("/home/amule")));
}

/** The raw paths, joined, for one comparison. */
wxString Raws(const std::vector<CPath> &dirs)
{
	wxString out;
	for (const CPath &dir : dirs) {
		out += dir.GetRaw() + "|";
	}
	return out;
}

TEST(CDirKeySet, EraseSubdirsTakesWhatIsInside)
{
	std::vector<CPath> dirs = {
		Norm("/home/amule"),
		Norm("/home/amule/a"),
		Norm("/home/amule/"),
		Norm("/home/amulex"),
		Norm("/home/amulex/a"),
		Norm("/home/amule/a/b/"),
		Norm("/home/amule/../amulex/b"),
		Norm("/home/other/../amule/c"),
		Norm("/HOME/AMULE/D"),
		Norm("/home"),
	};
	CDirKeySet set;
	set.Assign(dirs);
	const wxString erased = Raws(set.EraseSubdirs(dirs, Norm("/home/amule/")));

	std::vector<CPath> inside = {
		Norm("/home/amule/a"), Norm("/home/amule/a/b/"), Norm("/home/other/../amule/c")
	};
	std::vector<CPath> outside = { Norm("/home/amule"),
		Norm("/home/amule/"),
		Norm("/home/amulex"),
		Norm("/home/amulex/a"),
		Norm("/home/amule/../amulex/b") };
	// Inside too where case does not count.
	const bool caseCounts = !Norm("/HOME").IsSameDir(Norm("/home"));
	(caseCounts ? outside : inside).push_back(Norm("/HOME/AMULE/D"));
	outside.push_back(Norm("/home"));
	ASSERT_EQUALS(Raws(inside), erased);
	ASSERT_EQUALS(Raws(outside), Raws(dirs));

	// The set follows the list.
	ASSERT_TRUE(set.Contains(Norm("/home/amule")));
	ASSERT_FALSE(set.Contains(Norm("/home/amule/a")));
	ASSERT_FALSE(set.Contains(Norm("/home/amule/c")));
	ASSERT_TRUE(set.Contains(Norm("/home/amulex/a")));
	ASSERT_TRUE(set.EraseSubdirs(dirs, Norm("/home/amule")).empty());
}

TEST(CDirKeySet, IgnoresInvalidPaths)
{
	CDirKeySet set;
	set.Add(CPath());
	ASSERT_FALSE(set.Contains(CPath()));

	set.Add(Norm("/home"));
	set.Remove(CPath());
	ASSERT_TRUE(set.Contains(Norm("/home")));
}
