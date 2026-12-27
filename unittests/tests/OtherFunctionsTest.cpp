#include <muleunit/test.h>
#include <OtherFunctions.h>
#include <common/Path.h>

#include <cstring>

using namespace muleunit;

DECLARE_SIMPLE(Base16)

// Valid hex string round-trips correctly
TEST(Base16, RoundTrip)
{
	const unsigned char input[] = { 0xDE, 0xAD, 0xBE, 0xEF };
	wxString encoded = EncodeBase16(input, 4);
	ASSERT_EQUALS(wxString(wxT("DEADBEEF")), encoded);

	unsigned char decoded[4];
	unsigned int len = DecodeBase16(encoded, encoded.Length(), decoded);
	ASSERT_EQUALS(4u, len);
	ASSERT_TRUE(memcmp(input, decoded, 4) == 0);
}

// Characters ':' through '@' (ASCII 58-64) are not valid hex digits;
// DecodeBase16 must return 0 instead of silently mapping them to 0x9.
TEST(Base16, RejectsNonHexChars)
{
	unsigned char buf[4] = {};
	ASSERT_EQUALS(0u, DecodeBase16(wxT("DE:D"), 4, buf));
	ASSERT_EQUALS(0u, DecodeBase16(wxT("DE;D"), 4, buf));
	ASSERT_EQUALS(0u, DecodeBase16(wxT("DE<D"), 4, buf));
	ASSERT_EQUALS(0u, DecodeBase16(wxT("DE=D"), 4, buf));
	ASSERT_EQUALS(0u, DecodeBase16(wxT("DE>D"), 4, buf));
	ASSERT_EQUALS(0u, DecodeBase16(wxT("DE?D"), 4, buf));
	ASSERT_EQUALS(0u, DecodeBase16(wxT("DE@D"), 4, buf));
}

// Odd-length input is not valid Base16
TEST(Base16, RejectsOddLength)
{
	unsigned char buf[4] = {};
	ASSERT_EQUALS(0u, DecodeBase16(wxT("ABC"), 3, buf));
}

DECLARE_SIMPLE(Base64)

// EncodeBase64 with a header must include both the encoded content and the
// footer -- regression for the pbBufferOut = vs += bug.
TEST(Base64, HeaderAndFooterBothPresent)
{
	SetBase64Header(wxT("TEST"));
	wxString result = EncodeBase64("Man", 3);
	SetBase64Header(wxEmptyString); // restore global state

	// "Man" encodes to "TWFu" in standard Base64
	ASSERT_TRUE(result.Contains(wxT("-----BEGIN TEST-----")));
	ASSERT_TRUE(result.Contains(wxT("TWFu")));
	ASSERT_TRUE(result.Contains(wxT("-----END TEST-----")));

	// Encoded content must appear before the footer
	ASSERT_TRUE(result.Find(wxT("TWFu")) < result.Find(wxT("-----END TEST-----")));
}

// Without a header, EncodeBase64 produces plain Base64 with no PEM framing
TEST(Base64, NoHeaderProducesPlainBase64)
{
	SetBase64Header(wxEmptyString);
	wxString result = EncodeBase64("Man", 3);

	ASSERT_FALSE(result.Contains(wxT("-----")));
	ASSERT_TRUE(result.Contains(wxT("TWFu")));
}

// CompareLatestReleaseVersion -- the shared release-tag parse and version comparison the daemon
// check (CamuleApp::CheckNewVersion) and the GUI check (CVersionCheck) use. Comparisons use extreme
// tags (999.x / 0.0.1) so the up-to-date / outdated results are deterministic regardless of the
// version this test binary was compiled with.

DECLARE_SIMPLE(VersionCompare)

TEST(VersionCompare, ParsesTagAndReportsOutdated)
{
	CVersionCompareResult r = CompareLatestReleaseVersion(wxT("{\"tag_name\": \"999.5.3\"}"));
	ASSERT_TRUE(r.state == CVersionCompareResult::Outdated);
	ASSERT_EQUALS(999, r.major);
	ASSERT_EQUALS(5, r.minor);
	ASSERT_EQUALS(3, r.update);
	ASSERT_EQUALS(wxString(wxT("999.5.3")), r.latest);
}

TEST(VersionCompare, ReportsUpToDate)
{
	CVersionCompareResult r = CompareLatestReleaseVersion(wxT("{\"tag_name\": \"0.0.1\"}"));
	ASSERT_TRUE(r.state == CVersionCompareResult::UpToDate);
}

// A leading v/V is tolerated.
TEST(VersionCompare, StripsVPrefix)
{
	CVersionCompareResult r = CompareLatestReleaseVersion(wxT("{\"tag_name\": \"v999.5.3\"}"));
	ASSERT_TRUE(r.state == CVersionCompareResult::Outdated);
	ASSERT_EQUALS(999, r.major);
	ASSERT_EQUALS(5, r.minor);
	ASSERT_EQUALS(3, r.update);
}

// A pre-release / build-metadata suffix is stripped before comparison.
TEST(VersionCompare, StripsSuffix)
{
	CVersionCompareResult a = CompareLatestReleaseVersion(wxT("{\"tag_name\": \"999.5.3-rc1\"}"));
	ASSERT_EQUALS(999, a.major);
	ASSERT_EQUALS(5, a.minor);
	ASSERT_EQUALS(3, a.update);

	CVersionCompareResult b = CompareLatestReleaseVersion(wxT("{\"tag_name\": \"999.5.3+build42\"}"));
	ASSERT_EQUALS(3, b.update);
}

// Tags with fewer than three components are valid; missing fields are 0.
TEST(VersionCompare, FewerComponents)
{
	CVersionCompareResult r = CompareLatestReleaseVersion(wxT("{\"tag_name\": \"999.5\"}"));
	ASSERT_TRUE(r.state == CVersionCompareResult::Outdated);
	ASSERT_EQUALS(999, r.major);
	ASSERT_EQUALS(5, r.minor);
	ASSERT_EQUALS(0, r.update);
	ASSERT_EQUALS(wxString(wxT("999.5.0")), r.latest);
}

// Whitespace around the JSON colon is tolerated (regex match, not full parse).
TEST(VersionCompare, WhitespaceTolerant)
{
	CVersionCompareResult r = CompareLatestReleaseVersion(wxT("{ \"tag_name\"  :   \"999.5.3\" }"));
	ASSERT_TRUE(r.state == CVersionCompareResult::Outdated);
	ASSERT_EQUALS(999, r.major);
}

// No tag_name field at all is a ParseError.
TEST(VersionCompare, ParseErrorNoTag)
{
	CVersionCompareResult r = CompareLatestReleaseVersion(wxT("{\"name\": \"whatever\"}"));
	ASSERT_TRUE(r.state == CVersionCompareResult::ParseError);
}

// A tag that reduces to empty after prefix/suffix strip is a ParseError.
TEST(VersionCompare, ParseErrorEmptyAfterStrip)
{
	CVersionCompareResult r = CompareLatestReleaseVersion(wxT("{\"tag_name\": \"v\"}"));
	ASSERT_TRUE(r.state == CVersionCompareResult::ParseError);
}

// A non-numeric version component is a ParseError.
TEST(VersionCompare, ParseErrorNonNumeric)
{
	CVersionCompareResult r = CompareLatestReleaseVersion(wxT("{\"tag_name\": \"3.x.0\"}"));
	ASSERT_TRUE(r.state == CVersionCompareResult::ParseError);
}

DECLARE_SIMPLE(MediaCodec)

// FFmpeg names and eMule peers differ in case, and both have to land on the same label -- the GUI
// and the API render this string side by side for the same file.
TEST(MediaCodec, MapsKnownCodecsWhateverTheCase)
{
	ASSERT_EQUALS(wxT("H.264"), FormatMediaCodec(wxT("h264")));
	ASSERT_EQUALS(wxT("H.264"), FormatMediaCodec(wxT("H264")));
	ASSERT_EQUALS(wxT("H.264"), FormatMediaCodec(wxT("avc1")));
	ASSERT_EQUALS(wxT("H.265"), FormatMediaCodec(wxT("hevc")));
	ASSERT_EQUALS(wxT("Vorbis"), FormatMediaCodec(wxT("VORBIS")));
}

// Kept from the earlier table in case a peer still sends them.
TEST(MediaCodec, MapsLegacyIds)
{
	ASSERT_EQUALS(wxT("Vorbis"), FormatMediaCodec(wxT("VORB")));
	ASSERT_EQUALS(wxT("WMA 1"), FormatMediaCodec(wxT("WMA1")));
	ASSERT_EQUALS(wxT("WMA 2"), FormatMediaCodec(wxT("wma2")));
}

// One label per format, whether FFmpeg or an eMule peer named it, and whoever encoded it.
TEST(MediaCodec, LabelsTheFormatNotTheEncoder)
{
	ASSERT_EQUALS(wxT("H.264"), FormatMediaCodec(wxT("x264")));
	ASSERT_EQUALS(wxT("MPEG-4"), FormatMediaCodec(wxT("mpeg4")));
	ASSERT_EQUALS(wxT("MPEG-4"), FormatMediaCodec(wxT("XviD")));
	ASSERT_EQUALS(wxT("MS MPEG-4 v3"), FormatMediaCodec(wxT("div3")));
	ASSERT_EQUALS(wxT("MS MPEG-4 v3"), FormatMediaCodec(wxT("msmpeg4v3")));
	ASSERT_EQUALS(wxT("AAC"), FormatMediaCodec(wxT("MPEG_ADTS_AAC")));
	ASSERT_EQUALS(wxT("WMA 2"), FormatMediaCodec(wxT("wmav2")));
	ASSERT_EQUALS(wxT("WMA 2"), FormatMediaCodec(wxT("WMAUDIO2")));
}

TEST(MediaCodec, CollapsesPcmAndAdpcmVariants)
{
	ASSERT_EQUALS(wxT("PCM"), FormatMediaCodec(wxT("pcm_s16le")));
	ASSERT_EQUALS(wxT("ADPCM"), FormatMediaCodec(wxT("adpcm_ima_wav")));
	ASSERT_EQUALS(wxT("PCM"), FormatMediaCodec(wxT("pcm")));
	ASSERT_EQUALS(wxT("PCM"), FormatMediaCodec(wxT("PCM_S16LE")));
}

// A-law and mu-law are G.711, not linear PCM, even under the pcm_ prefix.
TEST(MediaCodec, LabelsCompandedPcmAsG711)
{
	ASSERT_EQUALS(wxT("G.711"), FormatMediaCodec(wxT("pcm_alaw")));
	ASSERT_EQUALS(wxT("G.711"), FormatMediaCodec(wxT("pcm_mulaw")));
	ASSERT_EQUALS(wxT("G.711"), FormatMediaCodec(wxT("ALAW")));
	ASSERT_EQUALS(wxT("G.711"), FormatMediaCodec(wxT("MULAW")));
}

// An unmapped codec still has to show something, and an empty one stays empty rather than becoming
// a label for nothing.
TEST(MediaCodec, PassesThroughWhatItDoesNotKnow)
{
	ASSERT_EQUALS(wxT("hap"), FormatMediaCodec(wxT("hap")));
	ASSERT_EQUALS(wxT("pc"), FormatMediaCodec(wxT("pc")));
	ASSERT_EQUALS(wxT(""), FormatMediaCodec(wxT("")));
}

DECLARE_SIMPLE(FileTypeClassification)

TEST(FileTypeClassification, WindowsShortcutsArePrograms)
{
	for (const char *name : { "shortcut.lnk",
		     "movie.mp4.lnk",
		     "movie.mp4.LNK",
		     "program.pif",
		     "movie.mp4.pif",
		     "movie.mp4.PIF" }) {
		const CPath path(wxString::FromUTF8(name));
		ASSERT_EQUALS(ED2KFT_PROGRAM, GetED2KFileTypeID(path));
		ASSERT_EQUALS(ftProgram, GetFiletype(path));
	}
	ASSERT_EQUALS(ftVideo, GetFiletype(CPath("movie.mp4")));
	ASSERT_EQUALS(ftAny, GetFiletype(CPath("movie.unknownext")));
}

DECLARE_SIMPLE(UploadCompression)

static bool Compressible(const char *name)
{
	return IsUploadCompressible(CPath(wxString::FromUTF8(name)));
}

TEST(UploadCompression, SkipsCompressedFormats)
{
	ASSERT_FALSE(Compressible("movie.mkv"));
	ASSERT_FALSE(Compressible("clip.MP4"));
	ASSERT_FALSE(Compressible("song.mp3"));
	ASSERT_FALSE(Compressible("album.flac"));
	ASSERT_FALSE(Compressible("photo.JPG"));
	ASSERT_FALSE(Compressible("set.zip"));
	ASSERT_FALSE(Compressible("backup.tar.gz"));
}

// Compressed by design, in categories that also hold uncompressed formats.
TEST(UploadCompression, SkipsCompressedFormatsInEveryCategory)
{
	for (const char *name : { "book.aax",
		     "voice.amr",
		     "track.mpa",
		     "stream.oga",
		     "clip.weba",
		     "photo.jpe",
		     "frame.j2k",
		     "anim.apng",
		     "report.docx",
		     "sheet.ods",
		     "book.epub",
		     "help.chm",
		     "scan.djvu",
		     "app.apk",
		     "lib.jar",
		     "pkg.deb",
		     "pkg.rpm",
		     "app.snap",
		     "disk.dmg",
		     "install.wim" }) {
		ASSERT_FALSE(Compressible(name));
	}
}

// Uncompressed formats share the audio, image and archive categories with compressed ones.
TEST(UploadCompression, KeepsCompressibleFormats)
{
	ASSERT_TRUE(Compressible("track.wav"));
	ASSERT_TRUE(Compressible("scan.bmp"));
	ASSERT_TRUE(Compressible("layers.psd"));
	ASSERT_TRUE(Compressible("sources.tar"));
	ASSERT_TRUE(Compressible("disc.iso"));
	ASSERT_TRUE(Compressible("paper.pdf"));
	ASSERT_TRUE(Compressible("setup.msi"));
	ASSERT_TRUE(Compressible("photo.tiff"));
	ASSERT_TRUE(Compressible("notes.txt"));
	ASSERT_TRUE(Compressible("README"));
	ASSERT_TRUE(Compressible("data.unknownext"));
}

DECLARE_SIMPLE(VideoResolution)

TEST(VideoResolution, ExplicitHeightLabels)
{
	ASSERT_EQUALS(4320u, ExtractVideoResolution(CPath(wxT("Doc.4320p.mkv"))));
	ASSERT_EQUALS(2160u, ExtractVideoResolution(CPath(wxT("Movie.2024.2160p.WEB-DL.mkv"))));
	ASSERT_EQUALS(1440u, ExtractVideoResolution(CPath(wxT("Clip-1440p.mp4"))));
	ASSERT_EQUALS(1080u, ExtractVideoResolution(CPath(wxT("Film_1080p_x264.avi"))));
	ASSERT_EQUALS(1080u, ExtractVideoResolution(CPath(wxT("Concert [1080i].ts"))));
	ASSERT_EQUALS(720u, ExtractVideoResolution(CPath(wxT("Show (720P).mkv"))));
	ASSERT_EQUALS(576u, ExtractVideoResolution(CPath(wxT("DVD.576p.mpg"))));
	ASSERT_EQUALS(576u, ExtractVideoResolution(CPath(wxT("Broadcast.576i.ts"))));
	ASSERT_EQUALS(540u, ExtractVideoResolution(CPath(wxT("Video.540p.mp4"))));
	ASSERT_EQUALS(480u, ExtractVideoResolution(CPath(wxT("Episode 480p.avi"))));
	ASSERT_EQUALS(480u, ExtractVideoResolution(CPath(wxT("VHS.480i.mpg"))));
	ASSERT_EQUALS(360u, ExtractVideoResolution(CPath(wxT("Stream.360p.webm"))));
	ASSERT_EQUALS(240u, ExtractVideoResolution(CPath(wxT("Old.240p.flv"))));
}

TEST(VideoResolution, PrefixedAndFramerateVariants)
{
	ASSERT_EQUALS(1080u, ExtractVideoResolution(CPath(wxT("Pelicula.[m1080p].mkv"))));
	ASSERT_EQUALS(720u, ExtractVideoResolution(CPath(wxT("Serie.m720p.mkv"))));
	ASSERT_EQUALS(2160u, ExtractVideoResolution(CPath(wxT("Film.m2160p.mkv"))));
	ASSERT_EQUALS(1080u, ExtractVideoResolution(CPath(wxT("Trailer.HD1080p.mov"))));
	ASSERT_EQUALS(720u, ExtractVideoResolution(CPath(wxT("Trailer.HD720p.mp4"))));
	ASSERT_EQUALS(2160u, ExtractVideoResolution(CPath(wxT("Demo.UHD2160p.mkv"))));
	ASSERT_EQUALS(1080u, ExtractVideoResolution(CPath(wxT("Game.1080p60.mp4"))));
	ASSERT_EQUALS(2160u, ExtractVideoResolution(CPath(wxT("Demo.2160p60fps.mkv"))));
}

TEST(VideoResolution, ExplicitDimensionsAndCinemaScope)
{
	ASSERT_EQUALS(2160u, ExtractVideoResolution(CPath(wxT("Movie.3840x2160.mkv"))));
	ASSERT_EQUALS(2160u, ExtractVideoResolution(CPath(wxT("Movie.3840x1600.mkv"))));
	ASSERT_EQUALS(1080u, ExtractVideoResolution(CPath(wxT("Movie.1920x1080.mp4"))));
	ASSERT_EQUALS(1080u, ExtractVideoResolution(CPath(wxT("Movie.1920x800.mkv"))));
	ASSERT_EQUALS(720u, ExtractVideoResolution(CPath(wxT("Movie.1280x720.avi"))));
	ASSERT_EQUALS(720u, ExtractVideoResolution(CPath(wxT("Movie.1280x534.mkv"))));
	ASSERT_EQUALS(576u, ExtractVideoResolution(CPath(wxT("Movie.720x576.mpg"))));
	ASSERT_EQUALS(480u, ExtractVideoResolution(CPath(wxT("Movie.640x480.avi"))));
	ASSERT_EQUALS(240u, ExtractVideoResolution(CPath(wxT("Movie.320x240.avi"))));
	const wxString timesName = wxString::FromUTF8("Movie.1920\xC3\x97" "1080.mkv");
	ASSERT_EQUALS(1080u, ExtractVideoResolution(CPath(timesName)));
}

TEST(VideoResolution, NamedAliases)
{
	ASSERT_EQUALS(4320u, ExtractVideoResolution(CPath(wxT("Nature.8K.mkv"))));
	ASSERT_EQUALS(2160u, ExtractVideoResolution(CPath(wxT("Movie.4K.HDR.mkv"))));
	ASSERT_EQUALS(2160u, ExtractVideoResolution(CPath(wxT("Movie.4KUHD.mkv"))));
	ASSERT_EQUALS(2160u, ExtractVideoResolution(CPath(wxT("Movie.UHD.BluRay.mkv"))));
	ASSERT_EQUALS(2160u, ExtractVideoResolution(CPath(wxT("Movie.UHDRip.mkv"))));
	ASSERT_EQUALS(2160u, ExtractVideoResolution(CPath(wxT("Movie.UHDremux.mkv"))));
	ASSERT_EQUALS(2160u, ExtractVideoResolution(CPath(wxT("Movie.UltraHD.mkv"))));
	ASSERT_EQUALS(2160u, ExtractVideoResolution(CPath(wxT("Movie.Ultra.HD.mkv"))));
	ASSERT_EQUALS(1440u, ExtractVideoResolution(CPath(wxT("Gameplay.QHD.mp4"))));
	ASSERT_EQUALS(1440u, ExtractVideoResolution(CPath(wxT("Gameplay.WQHD.mp4"))));
	ASSERT_EQUALS(1080u, ExtractVideoResolution(CPath(wxT("Film.FullHD.mkv"))));
	ASSERT_EQUALS(1080u, ExtractVideoResolution(CPath(wxT("Film.Full-HD.mkv"))));
	ASSERT_EQUALS(1080u, ExtractVideoResolution(CPath(wxT("Film.Full HD.mkv"))));
	ASSERT_EQUALS(1080u, ExtractVideoResolution(CPath(wxT("Film.FHD.mkv"))));
}

TEST(VideoResolution, PrecedenceRules)
{
	ASSERT_EQUALS(1080u, ExtractVideoResolution(CPath(wxT("Movie.1999.4K.Remaster.1080p.BluRay.mkv"))));
	ASSERT_EQUALS(1080u, ExtractVideoResolution(CPath(wxT("Movie.4K.1920x1080.mkv"))));
}

TEST(VideoResolution, RejectsNonVideoAndFalsePositives)
{
	ASSERT_EQUALS(0u, ExtractVideoResolution(CPath(wxT("Song.4K.Remaster.mp3"))));
	ASSERT_EQUALS(0u, ExtractVideoResolution(CPath(wxT("Wallpaper.1920x1080.jpg"))));
	ASSERT_EQUALS(0u, ExtractVideoResolution(CPath(wxT("Manual.1080p.pdf"))));
	ASSERT_EQUALS(0u, ExtractVideoResolution(CPath(wxT("Game.4K.exe"))));
	ASSERT_EQUALS(0u, ExtractVideoResolution(CPath(wxT("Wallpapers.4K.zip"))));

	ASSERT_EQUALS(0u, ExtractVideoResolution(CPath(wxT("2001.A.Space.Odyssey.1968.x264.mkv"))));
	ASSERT_EQUALS(0u, ExtractVideoResolution(CPath(wxT("Series.10x24.H265.mkv"))));
	ASSERT_EQUALS(0u, ExtractVideoResolution(CPath(wxT("Movie.1080.x264.mkv"))));
	ASSERT_EQUALS(0u, ExtractVideoResolution(CPath(wxT("Movie.1080px.mkv"))));
	ASSERT_EQUALS(0u, ExtractVideoResolution(CPath(wxT("Movie.720part1.mkv"))));
	ASSERT_EQUALS(0u, ExtractVideoResolution(CPath(wxT("Movie.4kids.mkv"))));
	ASSERT_EQUALS(0u, ExtractVideoResolution(CPath(wxT("Movie.HDTV.mkv"))));
}

TEST(VideoResolution, IgnoresDirectoryComponents)
{
	ASSERT_EQUALS(720u, ExtractVideoResolution(CPath(wxT("/4K/Movie.720p.mkv"))));
	ASSERT_EQUALS(0u, ExtractVideoResolution(CPath(wxT("/4K/Movie.mkv"))));
}

TEST(VideoResolution, FormatsResolutionLabel)
{
	ASSERT_EQUALS(wxEmptyString, FormatVideoResolution(0));
	ASSERT_EQUALS(wxString(wxT("2160p")), FormatVideoResolution(2160));
	ASSERT_EQUALS(wxString(wxT("1080p")), FormatVideoResolution(1080));
	ASSERT_EQUALS(wxString(wxT("720p")), FormatVideoResolution(720));
}
