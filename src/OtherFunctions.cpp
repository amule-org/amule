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

// The backtrace functions contain modified code from libYaMa, (c) Venkatesha Murthy G.
// You can check libYaMa at http://personal.pavanashree.org/libyama/

#include <tags/FileTags.h>

#include <wx/filename.h> // Needed for wxFileName
#include <wx/log.h>      // Needed for wxLogNull
#include "config.h"      // Needed for a number of defines

#include <wx/stdpaths.h>    // Do_not_auto_remove
#include <wx/regex.h>       // Needed for CompareLatestReleaseVersion tag parse
#include <wx/tokenzr.h>     // Needed for CompareLatestReleaseVersion tokenizer
#include <wx/translation.h> // Needed for wxTranslations
#include <common/StringFunctions.h>
#include <common/ClientVersion.h>
#include <common/MediaCodecName.h> // Needed for MediaCodecLabel
#include <common/MD5Sum.h>
#include <common/Path.h>
#include "Logger.h"
#include "BitVector.h" // Needed for BitVector

#include "OtherFunctions.h" // Interface declarations

#include <clocale> // Needed for setlocale
#include <map>
#include <set>

#ifdef __WXBASE__
#include <cerrno>
#else
#include <wx/utils.h>
#endif

// Formats a filesize in bytes for display. IEC units, because the arithmetic below is binary: every
// step divides by 1024, so a figure labelled "GB" was really gibibytes and read about 7% high
// against anything measuring in powers of 1000 (issue #930).
wxString CastItoXBytes(uint64 count)
{

	if (count < 1024)
		return wxString(CFormat("%u ") % count) + wxPLURAL("byte", "bytes", count);
	else if (count < 1048576)
		return wxString(CFormat("%u ") % (count >> 10)) + _("KiB");
	else if (count < 1073741824)
		return wxString(CFormat("%.2f ") % ((float)(uint32)count / 1048576)) + _("MiB");
	else if (count < 1099511627776LL)
		return wxString(CFormat("%.3f ") % ((float)((uint32)(count / 1024)) / 1048576)) + _("GiB");
	else
		return wxString(CFormat("%.3f ") % ((float)count / 1099511627776.0f)) + _("TiB");
}

wxString CastItoIShort(uint64 count)
{

	if (count < 1000)
		return CFormat("%u") % count;
	else if (count < 1000000)
		return wxString(CFormat("%.0f") % ((float)(uint32)count / 1000)) + _("k");
	else if (count < 1000000000)
		return wxString(CFormat("%.2f") % ((float)(uint32)count / 1000000)) + _("M");
	else if (count < 1000000000000LL)
		return wxString(CFormat("%.2f") % ((float)((uint32)(count / 1000)) / 1000000)) + _("G");
	else
		return wxString(CFormat("%.2f") % ((float)count / 1.0e12f)) + _("T");
}

wxString CastItoSpeed(uint32 bytes)
{
	if (bytes < 1024)
		return wxString(CFormat("%u ") % bytes) + wxPLURAL("byte/sec", "bytes/sec", bytes);
	else if (bytes < 1048576)
		return wxString(CFormat("%.2f ") % (bytes / 1024.0)) + _("KiB/s");
	else
		return wxString(CFormat("%.2f ") % (bytes / 1048576.0)) + _("MiB/s");
}

// Make a time value in seconds suitable for displaying
wxString CastSecondsToHM(uint32 count, uint16 msecs)
{
	if (count < 60) {
		if (!msecs) {
			return CFormat("%02u %s") % count % _("secs");
		} else {
			return CFormat("%.3f %s") % (count + ((float)msecs / 1000)) % _("secs");
		}
	} else if (count < 3600) {
		return CFormat("%u:%02u %s") % (count / 60) % (count % 60) % _("mins");
	} else if (count < 86400) {
		return CFormat("%u:%02u %s") % (count / 3600) % ((count % 3600) / 60) % _("hours");
	} else {
		return CFormat("%u %s %02u:%02u %s") % (count / 86400) % _("days") %
		       ((count % 86400) / 3600) % ((count % 3600) / 60) % _("hours");
	}
}

wxString CastItoBitrate(uint32 kbps)
{
	/* TRANSLATORS:
	   Bitrate of an audio or video file. kbps is kilobits per second, 1000 bits
	   each -- not kilobytes, and not the KiB/s used for transfer speeds. */
	return CFormat(_("%u kbps")) % kbps;
}

wxString LabelWithColon(const wxString &label)
{
	/* TRANSLATORS:
	   Punctuation for a "label: value" pair. %s is the already-translated
	   label. Place the colon as your language requires -- e.g. "%s :" with a
	   space in French, "%s:" without one in Russian and English. */
	return CFormat(_("%s:")) % label;
}

wxString SharedFolderHint()
{
	return _("(All files in this folder are shared with other peers)");
}

wxString FormatLocalDateTime(const wxDateTime &when)
{
	// %x %X: both halves come from LC_TIME, so a locale that writes the day first, or separates
	// with dots, or wants a 12-hour clock, gets what it writes -- and every timestamp in the
	// interface agrees, because they all arrive here.
	return when.Format("%x %X");
}

wxString FormatLocalDate(const wxDateTime &when)
{
	return when.Format("%x");
}

wxString FormatMediaCodec(const wxString &raw)
{
	return wxString::FromUTF8(MediaCodecLabel(std::string(raw.utf8_str())).c_str());
}

namespace
{

bool IsStandardResolutionHeight(uint32 h)
{
	switch (h) {
	case 4320:
	case 2160:
	case 1440:
	case 1080:
	case 720:
	case 576:
	case 540:
	case 480:
	case 360:
	case 240:
		return true;
	default:
		return false;
	}
}

bool IsAsciiDigit(wxUniChar ch)
{
	return ch >= wxT('0') && ch <= wxT('9');
}

bool ParseAsciiUInt(const wxString &s, size_t start, size_t len, uint32 &out)
{
	if (len < 3 || len > 4 || start + len > s.Length()) {
		return false;
	}
	uint32 val = 0;
	for (size_t i = 0; i < len; ++i) {
		const wxUniChar ch = s[start + i];
		if (ch < wxT('0') || ch > wxT('9')) {
			return false;
		}
		val = val * 10u + static_cast<uint32>(ch.GetValue() - static_cast<wxUint32>('0'));
	}
	out = val;
	return true;
}

// Parse an explicit vertical-resolution token such as "1080P", "720I",
// "M1080P", "HD720P", "UHD2160P", "1080P60", or "2160P60FPS". Input is
// already uppercased.
uint32 ParseExplicitHeightToken(const wxString &tok)
{
	enum PrefixKind
	{
		kNone,
		kMicro,
		kHd,
		kUhd
	};

	PrefixKind prefix = kNone;
	size_t pos = 0;
	if (tok.StartsWith(wxT("UHD")) && tok.Length() > 3 && IsAsciiDigit(tok[3])) {
		prefix = kUhd;
		pos = 3;
	} else if (tok.StartsWith(wxT("HD")) && tok.Length() > 2 && IsAsciiDigit(tok[2])) {
		prefix = kHd;
		pos = 2;
	} else if (tok.StartsWith(wxT("M")) && tok.Length() > 1 && IsAsciiDigit(tok[1])) {
		prefix = kMicro;
		pos = 1;
	}

	const size_t digitStart = pos;
	while (pos < tok.Length() && tok[pos] >= wxT('0') && tok[pos] <= wxT('9')) {
		++pos;
	}
	uint32 h = 0;
	if (!ParseAsciiUInt(tok, digitStart, pos - digitStart, h) || !IsStandardResolutionHeight(h)) {
		return 0;
	}
	if (prefix == kUhd && h != 2160) {
		return 0;
	}
	if (prefix == kHd && h != 720 && h != 1080) {
		return 0;
	}
	if (prefix == kMicro && h != 720 && h != 1080 && h != 2160) {
		return 0;
	}

	if (pos >= tok.Length() || (tok[pos] != wxT('P') && tok[pos] != wxT('I'))) {
		return 0;
	}
	++pos;

	wxString rest = tok.Mid(pos);
	if (rest.IsEmpty()) {
		return h;
	}
	if (rest.EndsWith(wxT("FPS"))) {
		rest.RemoveLast(3);
	}
	if (rest == wxT("24") || rest == wxT("25") || rest == wxT("30") || rest == wxT("50") ||
		rest == wxT("60") || rest == wxT("120")) {
		return h;
	}
	return 0;
}

// Parse explicit "WxH" dimensions (with U+00D7 already normalized to 'X').
// Maps cropped CinemaScope aspect ratios (e.g. 1920x800 -> 1080) to their
// standard tier. Input is already uppercased.
uint32 ParseDimensionsToken(const wxString &tok)
{
	const size_t xPos = tok.find(wxT('X'));
	if (xPos == wxString::npos) {
		return 0;
	}
	if (tok.find(wxT('X'), xPos + 1) != wxString::npos) {
		return 0;
	}

	uint32 w = 0;
	uint32 h = 0;
	if (!ParseAsciiUInt(tok, 0, xPos, w) || !ParseAsciiUInt(tok, xPos + 1, tok.Length() - xPos - 1, h)) {
		return 0;
	}
	if (w < 320 || w > 8192 || h < 200 || h > 4608 || w <= h) {
		return 0;
	}

	if (w >= 7600 || h >= 4320) {
		return 4320;
	}
	if (w >= 3800 || h >= 2160) {
		return 2160;
	}
	if (w >= 2500 || h >= 1440) {
		return 1440;
	}
	if (w >= 1900 || h >= 1080) {
		return 1080;
	}
	if (w >= 1260 || h >= 720) {
		return 720;
	}
	if (h >= 570) {
		return 576;
	}
	if (h >= 530) {
		return 540;
	}
	if (h >= 470) {
		return 480;
	}
	if (h >= 350) {
		return 360;
	}
	if (h >= 230) {
		return 240;
	}
	return 0;
}

uint32 ParseResolutionAlias(const wxString &tok, const wxString &prevTok)
{
	if (tok == wxT("8K") || tok == wxT("8KUHD")) {
		return 4320;
	}
	if (tok == wxT("4K") || tok == wxT("4KUHD") || tok == wxT("UHD") || tok == wxT("UHDRIP") ||
		tok == wxT("UHDREMUX") || tok == wxT("UHDBLURAY") || tok == wxT("ULTRAHD")) {
		return 2160;
	}
	if (prevTok == wxT("ULTRA") && tok == wxT("HD")) {
		return 2160;
	}
	if (tok == wxT("QHD") || tok == wxT("WQHD")) {
		return 1440;
	}
	if (tok == wxT("FULLHD") || tok == wxT("FHD")) {
		return 1080;
	}
	if (prevTok == wxT("FULL") && tok == wxT("HD")) {
		return 1080;
	}
	return 0;
}

} // anonymous namespace

uint32 ExtractVideoResolution(const CPath &filename)
{
	if (GetFiletype(filename) != ftVideo) {
		return 0;
	}

	const wxString stem = filename.GetFullName().RemoveExt().GetPrintable();
	uint32 dimRes = 0;
	uint32 aliasRes = 0;
	wxString tok;
	wxString prevTok;

	auto flushToken = [&]() -> uint32 {
		if (tok.IsEmpty()) {
			return 0;
		}
		if (uint32 explicitRes = ParseExplicitHeightToken(tok)) {
			return explicitRes;
		}
		if (!dimRes) {
			dimRes = ParseDimensionsToken(tok);
		}
		if (!dimRes && !aliasRes) {
			aliasRes = ParseResolutionAlias(tok, prevTok);
		}
		prevTok = tok;
		tok.clear();
		return 0;
	};

	for (wxUniChar ch : stem) {
		if (wxIsalnum(ch) || ch == wxUniChar(0x00D7)) {
			if (ch == wxUniChar(0x00D7)) {
				tok += wxT('X');
			} else if (ch >= wxT('a') && ch <= wxT('z')) {
				tok += static_cast<wxChar>(ch.GetValue() - wxT('a') + wxT('A'));
			} else {
				tok += ch;
			}
		} else {
			if (uint32 explicitRes = flushToken()) {
				return explicitRes;
			}
		}
	}
	if (uint32 explicitRes = flushToken()) {
		return explicitRes;
	}

	return dimRes ? dimRes : aliasRes;
}

wxString FormatVideoResolution(uint32 height)
{
	if (height == 0) {
		return wxEmptyString;
	}
	return CFormat(wxT("%up")) % height;
}

// Examines a filename and determines the filetype
FileType GetFiletype(const CPath &filename)
{
	// FIXME: WTF do we have two such functions in the first place?
	switch (GetED2KFileTypeID(filename)) {
	case ED2KFT_AUDIO:
		return ftAudio;
	case ED2KFT_VIDEO:
		return ftVideo;
	case ED2KFT_IMAGE:
		return ftPicture;
	case ED2KFT_PROGRAM:
		return ftProgram;
	case ED2KFT_DOCUMENT:
		return ftText;
	case ED2KFT_ARCHIVE:
		return ftArchive;
	case ED2KFT_CDIMAGE:
		return ftCDImage;
	default:
		return ftAny;
	}
}

// Returns the (translated) description associated with a FileType
wxString GetFiletypeDesc(FileType type, bool translated)
{
	switch (type) {
	case ftVideo:
		if (translated) {
			return _("Videos");
		} else {
			return "Videos";
		}
		break;
	case ftAudio:
		if (translated) {
			return _("Audio");
		} else {
			return "Audio";
		}
		break;
	case ftArchive:
		if (translated) {
			return _("Archives");
		} else {
			return "Archives";
		}
		break;
	case ftCDImage:
		if (translated) {
			return _("Disc images");
		} else {
			return "Disc images";
		}
		break;
	case ftPicture:
		if (translated) {
			return _("Pictures");
		} else {
			return "Pictures";
		}
		break;
	case ftText:
		if (translated) {
			return _("Texts");
		} else {
			return "Texts";
		}
		break;
	case ftProgram:
		if (translated) {
			return _("Programs");
		} else {
			return "Programs";
		}
		break;
	default:
		if (translated) {
			return _("Any");
		} else {
			return "Any";
		}
		break;
	}
}

wxString GetFiletypeByName(const CPath &filename, bool translated)
{
	return GetFiletypeDesc(GetFiletype(filename), translated);
}

// Return the text associated with a rating of a file
wxString GetRateString(uint16 rate)
{
	switch (rate) {
	case 0:
		return _("Not rated");
	case 1:
		return _("Invalid / Corrupt / Fake");
	case 2:
		return _("Poor");
	case 3:
		return _("Fair");
	case 4:
		return _("Good");
	case 5:
		return _("Excellent");
	default:
		return _("Not rated");
	}
}

// Base16 chars for encode an decode functions
static wxChar base16Chars[17] = L"0123456789ABCDEF";
static wxChar base32Chars[33] = L"ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
#define BASE16_LOOKUP_MAX 23
static wxChar base16Lookup[BASE16_LOOKUP_MAX][2] = { { '0', 0x0 },
	{ '1', 0x1 },
	{ '2', 0x2 },
	{ '3', 0x3 },
	{ '4', 0x4 },
	{ '5', 0x5 },
	{ '6', 0x6 },
	{ '7', 0x7 },
	{ '8', 0x8 },
	{ '9', 0x9 },
	{ ':', 0xFF },
	{ ';', 0xFF },
	{ '<', 0xFF },
	{ '=', 0xFF },
	{ '>', 0xFF },
	{ '?', 0xFF },
	{ '@', 0xFF },
	{ 'A', 0xA },
	{ 'B', 0xB },
	{ 'C', 0xC },
	{ 'D', 0xD },
	{ 'E', 0xE },
	{ 'F', 0xF } };

// Returns a BASE16 encoded byte array.
wxString EncodeBase16(const unsigned char *buffer, unsigned int bufLen)
{
	wxString Base16Buff;

	for (unsigned int i = 0; i < bufLen; ++i) {
		Base16Buff += base16Chars[buffer[i] >> 4];
		Base16Buff += base16Chars[buffer[i] & 0xf];
	}

	return Base16Buff;
}

// Decodes a BASE16 string into `buffer`.
unsigned int DecodeBase16(const wxString &base16Buffer, unsigned int base16BufLen, uint8_t *buffer)
{
	if (base16BufLen & 1) {
		return 0;
	}
	unsigned int ret = base16BufLen >> 1;
	memset(buffer, 0, ret);
	for (unsigned int i = 0; i < base16BufLen; ++i) {
		int lookup = toupper(base16Buffer[i]) - '0';
		// Check to make sure that the given word falls inside a valid range
		uint8_t word = (lookup < 0 || lookup >= BASE16_LOOKUP_MAX) ? 0xFF : base16Lookup[lookup][1];
		if (word == 0xFF)
			return 0;
		unsigned idx = i >> 1;
		buffer[idx] = (i & 1) ? // odd or even?
				      (buffer[idx] | word)
				      : (word << 4);
	}

	return ret;
}

// Returns a BASE32 encoded byte array.
wxString EncodeBase32(const unsigned char *buffer, unsigned int bufLen)
{
	wxString Base32Buff;
	unsigned int i, index;
	unsigned char word;

	for (i = 0, index = 0; i < bufLen;) {
		// Is the current word going to span a byte boundary?
		if (index > 3) {
			word = (buffer[i] & (0xFF >> index));
			index = (index + 5) % 8;
			word <<= index;
			if (i < bufLen - 1) {
				word |= buffer[i + 1] >> (8 - index);
			}
			++i;
		} else {
			word = (buffer[i] >> (8 - (index + 5))) & 0x1F;
			index = (index + 5) % 8;
			if (index == 0) {
				++i;
			}
		}
		Base32Buff += (char)base32Chars[word];
	}

	return Base32Buff;
}

// Decodes a BASE32 string into `buffer`, returning the decoded length.
unsigned int DecodeBase32(const wxString &base32Buffer, unsigned int base32BufLen, unsigned char *buffer)
{
	size_t nInputLen = base32Buffer.Length();
	uint32 nDecodeLen = (nInputLen * 5) / 8;
	if ((nInputLen * 5) % 8 > 0) {
		++nDecodeLen;
	}
	if (base32BufLen == 0) {
		return nDecodeLen;
	}
	if (nDecodeLen > base32BufLen) {
		return 0;
	}

	uint32 nBits = 0;
	int nCount = 0;
	for (size_t i = 0; i < nInputLen; ++i) {
		if (base32Buffer[i] >= 'A' && base32Buffer[i] <= 'Z') {
			nBits |= (base32Buffer[i] - 'A');
		} else if (base32Buffer[i] >= 'a' && base32Buffer[i] <= 'z') {
			nBits |= (base32Buffer[i] - 'a');
		} else if (base32Buffer[i] >= '2' && base32Buffer[i] <= '7') {
			nBits |= (base32Buffer[i] - '2' + 26);
		} else {
			return 0;
		}
		nCount += 5;
		if (nCount >= 8) {
			*buffer++ = (uint8_t)(nBits >> (nCount - 8));
			nCount -= 8;
		}
		nBits <<= 5;
	}

	return nDecodeLen;
}

/*
 * base64.c -- Base64 encoding/decoding command line filter
 *
 * Copyright (c) 2002-2011 Matthias Gaertner
 * Adapted to use wxWidgets by Copyright (c) 2005-2011 Marcelo Roberto Jimenez ( phoenix@amule.org )
 */
static const wxString to_b64(
	/*   0000000000111111111122222222223333333333444444444455555555556666 */
	/*   0123456789012345678901234567890123456789012345678901234567890123 */
	"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/");

/* Option variables */
static bool g_fUseCRLF = false;
static unsigned int g_nCharsPerLine = 72;
static wxString strHeaderLine;

void SetBase64Header(const wxString &header)
{
	strHeaderLine = header;
}

wxString EncodeBase64(const char *pbBufferIn, unsigned int bufLen)
{
	wxString pbBufferOut;
	wxString strHeader;

	if (!strHeaderLine.IsEmpty()) {
		strHeader = "-----BEGIN " + strHeaderLine + "-----";
		if (g_fUseCRLF) {
			strHeader += "\r";
		}
		strHeader += "\n";
	}

	unsigned long nDiv = ((unsigned long)bufLen) / 3;
	unsigned long nRem = ((unsigned long)bufLen) % 3;
	unsigned int NewLineSize = g_fUseCRLF ? 2 : 1;

	// Allocate enough space in the output buffer to speed up things
	pbBufferOut.Alloc(strHeader.Len() * 2 +          // header/footer
			  (bufLen * 4) / 3 + 1 +         // Number of codes
			  nDiv * NewLineSize +           // Number of new lines
			  (nRem ? 1 : 0) * NewLineSize); // Last line
	pbBufferOut = strHeader;

	unsigned long nChars = 0;
	const unsigned char *pIn = (unsigned char *)pbBufferIn;
	while (nDiv > 0) {
		pbBufferOut += to_b64[(pIn[0] >> 2) & 0x3f];
		pbBufferOut += to_b64[((pIn[0] << 4) & 0x30) | ((pIn[1] >> 4) & 0xf)];
		pbBufferOut += to_b64[((pIn[1] << 2) & 0x3c) | ((pIn[2] >> 6) & 0x3)];
		pbBufferOut += to_b64[pIn[2] & 0x3f];
		pIn += 3;
		nDiv--;
		nChars += 4;
		if (nChars >= g_nCharsPerLine && g_nCharsPerLine != 0) {
			nChars = 0;
			if (g_fUseCRLF) {
				pbBufferOut += "\r";
			}
			pbBufferOut += "\n";
		}
	}
	switch (nRem) {
	case 2:
		pbBufferOut += to_b64[(pIn[0] >> 2) & 0x3f];
		pbBufferOut += to_b64[((pIn[0] << 4) & 0x30) | ((pIn[1] >> 4) & 0xf)];
		pbBufferOut += to_b64[(pIn[1] << 2) & 0x3c];
		pbBufferOut += "=";
		nChars += 4;
		if (nChars >= g_nCharsPerLine && g_nCharsPerLine != 0) {
			nChars = 0;
			if (g_fUseCRLF) {
				pbBufferOut += "\r";
			}
			pbBufferOut += "\n";
		}
		break;
	case 1:
		pbBufferOut += to_b64[(pIn[0] >> 2) & 0x3f];
		pbBufferOut += to_b64[(pIn[0] << 4) & 0x30];
		pbBufferOut += "=";
		pbBufferOut += "=";
		nChars += 4;
		if (nChars >= g_nCharsPerLine && g_nCharsPerLine != 0) {
			nChars = 0;
			if (g_fUseCRLF) {
				pbBufferOut += "\r";
			}
			pbBufferOut += "\n";
		}
		break;
	}

	if (nRem > 0) {
		if (nChars > 0) {
			if (g_fUseCRLF) {
				pbBufferOut += "\r";
			}
			pbBufferOut += "\n";
		}
	}

	if (!strHeaderLine.IsEmpty()) {
		pbBufferOut += "-----END " + strHeaderLine + "-----";
		if (g_fUseCRLF) {
			pbBufferOut += "\r";
		}
		pbBufferOut += "\n";
	}

	return pbBufferOut;
}

unsigned int DecodeBase64(const wxString &base64Buffer, unsigned int base64BufLen, unsigned char *buffer)
{
	int z = 0; // 0 Normal, 1 skip MIME separator (---) to end of line
	unsigned int nData = 0;
	unsigned int i = 0;

	if (base64BufLen == 0) {
		*buffer = 0;
		nData = 1;
	}

	for (unsigned int j = 0; j < base64BufLen; ++j) {
		wxChar c = base64Buffer[j];
		wxChar bits = 'z';
		if (z > 0) {
			if (c == '\n') {
				z = 0;
			}
		} else if (c >= 'A' && c <= 'Z') {
			bits = c - 'A';
		} else if (c >= 'a' && c <= 'z') {
			bits = c - 'a' + (wxChar)26;
		} else if (c >= '0' && c <= '9') {
			bits = c - '0' + (wxChar)52;
		} else if (c == '+') {
			bits = (wxChar)62;
		} else if (c == '/') {
			bits = (wxChar)63;
		} else if (c == '-') {
			z = 1;
		} else if (c == '=') {
			break;
		} else {
			bits = 'y';
		}

		// Skips anything that was not recognized
		// as a base64 valid char ('y' or 'z')
		if (bits < (wxChar)64) {
			switch (nData++) {
			case 0:
				buffer[i + 0] = (bits << 2) & 0xfc;
				break;
			case 1:
				buffer[i + 0] |= (bits >> 4) & 0x03;
				buffer[i + 1] = (bits << 4) & 0xf0;
				break;
			case 2:
				buffer[i + 1] |= (bits >> 2) & 0x0f;
				buffer[i + 2] = (bits << 6) & 0xc0;
				break;
			case 3:
				buffer[i + 2] |= bits & 0x3f;
				break;
			}
			if (nData == 4) {
				nData = 0;
				i += 3;
			}
		}
	}
	if (nData == 1) {
		// Syntax error or buffer was empty
		*buffer = 0;
		nData = 0;
		i = 0;
	} else {
		buffer[i + nData] = 0;
	}

	return i + nData;
}

// Returns the text associated with a category type
wxString GetCatTitle(AllCategoryFilter cat)
{
	switch (cat) {
	case acfAll:
		return _("all");
	case acfAllOthers:
		return _("all others");
	case acfIncomplete:
		return _("Incomplete");
	case acfCompleted:
		return _("Completed");
	case acfWaiting:
		return _("Waiting");
	case acfDownloading:
		return _("Downloading");
	case acfErroneous:
		return _("Erroneous");
	case acfPaused:
		return _("Paused");
	case acfStopped:
		return _("Stopped");
	case acfVideo:
		return _("Video");
	case acfAudio:
		return _("Audio");
	case acfArchive:
		return _("Archive");
	case acfCDImages:
		return _("Disc images");
	case acfPictures:
		return _("Pictures");
	case acfText:
		return _("Text");
	case acfActive:
		return _("Active");
	default:
		return "?";
	}
}

typedef std::map<wxString, EED2KFileTypeClass> SED2KFileTypeMap;
typedef SED2KFileTypeMap::value_type SED2KFileTypeMapElement;
static SED2KFileTypeMap ED2KFileTypesMap;

class CED2KFileTypes
{
public:
	CED2KFileTypes()
	{
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".669", ED2KFT_AUDIO)); // 8 channel tracker module
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".aa", ED2KFT_AUDIO)); // Audible Audiobook File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".aac", ED2KFT_AUDIO)); // Advanced Audio Coding File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".aax", ED2KFT_AUDIO)); // Audible Enhanced Audiobook File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".ac3", ED2KFT_AUDIO)); // Audio Codec 3 File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".aif", ED2KFT_AUDIO)); // Audio Interchange File Format
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".aifc", ED2KFT_AUDIO)); // Audio Interchange File Format
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".aiff", ED2KFT_AUDIO)); // Audio Interchange File Format
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".amf", ED2KFT_AUDIO)); // DSMI Advanced Module Format
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".amr", ED2KFT_AUDIO)); // Adaptive Multi-Rate Codec File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".ams", ED2KFT_AUDIO)); // Extreme Tracker Module
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".ape", ED2KFT_AUDIO)); // Monkey's Audio Lossless Audio File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".au", ED2KFT_AUDIO)); // Audio File (Sun, Unix)
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".aud", ED2KFT_AUDIO)); // General Audio File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".audio", ED2KFT_AUDIO)); // General Audio File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".caf", ED2KFT_AUDIO)); // Apple Core Audio Format File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".cda", ED2KFT_AUDIO)); // CD Audio Track
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".dbm", ED2KFT_AUDIO));
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".dff", ED2KFT_AUDIO)); // DSDIFF Audio File (high-res)
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".dmf", ED2KFT_AUDIO)); // Delusion Digital Music File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".dsf", ED2KFT_AUDIO)); // DSD Stream Audio File (high-res)
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".dsm", ED2KFT_AUDIO)); // Digital Sound Module
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".dts", ED2KFT_AUDIO)); // DTS Encoded Audio File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".far", ED2KFT_AUDIO)); // Farandole Composer Module
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".flac", ED2KFT_AUDIO)); // Free Lossless Audio Codec File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".it", ED2KFT_AUDIO)); // Impulse Tracker Module
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".m1a", ED2KFT_AUDIO)); // MPEG-1 Audio File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".m2a", ED2KFT_AUDIO)); // MPEG-2 Audio File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".m4a", ED2KFT_AUDIO)); // MPEG-4 Audio File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(
			".m4b", ED2KFT_AUDIO)); // MPEG-4 Audiobook File (M4A audio with chapters)
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".mdl", ED2KFT_AUDIO)); // DigiTrakker Module
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".med", ED2KFT_AUDIO)); // Amiga MED Sound File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".mid", ED2KFT_AUDIO));  // MIDI File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".midi", ED2KFT_AUDIO)); // MIDI File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".mka", ED2KFT_AUDIO)); // Matroska Audio File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".mod", ED2KFT_AUDIO)); // Amiga Music Module File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".mol", ED2KFT_AUDIO));
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".mp1", ED2KFT_AUDIO)); // MPEG-1 Audio File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".mp2", ED2KFT_AUDIO)); // MPEG-2 Audio File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".mp3", ED2KFT_AUDIO)); // MPEG-1/2 Audio Layer 3 File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".mpa", ED2KFT_AUDIO)); // MPEG Audio File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".mpc", ED2KFT_AUDIO)); // Musepack Compressed Audio File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".mpp", ED2KFT_AUDIO));
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".mtm", ED2KFT_AUDIO)); // MultiTracker Module
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".nst", ED2KFT_AUDIO)); // NoiseTracker
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".oga", ED2KFT_AUDIO)); // Ogg Audio File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".ogg", ED2KFT_AUDIO)); // Ogg Vorbis Compressed Audio File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".okt", ED2KFT_AUDIO)); // Oktalyzer Module (Amiga)
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".opus", ED2KFT_AUDIO)); // Opus Audio File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".psm", ED2KFT_AUDIO)); // Protracker Studio Module
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".ptm", ED2KFT_AUDIO)); // PolyTracker Module
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".ra", ED2KFT_AUDIO));  // Real Audio File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".rmi", ED2KFT_AUDIO)); // MIDI File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".s3m", ED2KFT_AUDIO)); // Scream Tracker 3 Module
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".snd", ED2KFT_AUDIO)); // Audio File (Sun, Unix)
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".stm", ED2KFT_AUDIO)); // Scream Tracker 2 Module
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".ult", ED2KFT_AUDIO)); // UltraTracker
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".umx", ED2KFT_AUDIO)); // Unreal Music Package
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".wav", ED2KFT_AUDIO));  // WAVE Audio File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".weba", ED2KFT_AUDIO)); // WebM Audio File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".wma", ED2KFT_AUDIO)); // Windows Media Audio File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".wow", ED2KFT_AUDIO)); // Grave Composer audio tracker
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".wv", ED2KFT_AUDIO)); // WavPack Lossless Audio File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".xm", ED2KFT_AUDIO)); // Fasttracker 2 Extended Module

		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".3g2", ED2KFT_VIDEO)); // 3GPP Multimedia File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".3gp", ED2KFT_VIDEO)); // 3GPP Multimedia File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".3gp2", ED2KFT_VIDEO)); // 3GPP Multimedia File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".3gpp", ED2KFT_VIDEO)); // 3GPP Multimedia File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".asf", ED2KFT_VIDEO)); // Advanced Systems Format (MS)
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".amv", ED2KFT_VIDEO)); // Anime Music Video File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".avi", ED2KFT_VIDEO)); // Audio Video Interleave File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".bik", ED2KFT_VIDEO)); // BINK Video File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".divx", ED2KFT_VIDEO)); // DivX-Encoded Movie File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(
			".dvr-ms", ED2KFT_VIDEO)); // Microsoft Digital Video Recording
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".f4v", ED2KFT_VIDEO)); // Flash MP4 Video File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".flc", ED2KFT_VIDEO));  // FLIC Video File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".fli", ED2KFT_VIDEO));  // FLIC Video File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".flic", ED2KFT_VIDEO)); // FLIC Video File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".flv", ED2KFT_VIDEO));  // Flash Video File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".h264", ED2KFT_VIDEO)); // H.264 Raw Video Stream
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".h265", ED2KFT_VIDEO)); // H.265 Raw Video Stream
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".hdmov", ED2KFT_VIDEO)); // High-Definition QuickTime Movie
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".hevc", ED2KFT_VIDEO)); // HEVC Raw Video Stream
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".ifo", ED2KFT_VIDEO)); // DVD-Video Disc Information File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".m1v", ED2KFT_VIDEO)); // MPEG-1 Video File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".m2t", ED2KFT_VIDEO)); // MPEG-2 Video Transport Stream
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".m2ts", ED2KFT_VIDEO)); // MPEG-2 Video Transport Stream
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".m2v", ED2KFT_VIDEO)); // MPEG-2 Video File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".m4v", ED2KFT_VIDEO)); // MPEG-4 Video File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".mkv", ED2KFT_VIDEO)); // Matroska Video File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".mov", ED2KFT_VIDEO)); // QuickTime Movie File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".movie", ED2KFT_VIDEO)); // QuickTime Movie File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".mp1v", ED2KFT_VIDEO)); // MPEG-1 Video File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".mp2v", ED2KFT_VIDEO)); // MPEG-2 Video File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".mp4", ED2KFT_VIDEO));  // MPEG-4 Video File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".mpe", ED2KFT_VIDEO));  // MPEG-1 Video File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".mpeg", ED2KFT_VIDEO)); // MPEG Video File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".mpg", ED2KFT_VIDEO));  // MPEG Video File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".mps", ED2KFT_VIDEO));  // MPEG Video File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".mpv", ED2KFT_VIDEO));  // MPEG Video File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".mpv1", ED2KFT_VIDEO)); // MPEG-1 Video File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".mpv2", ED2KFT_VIDEO)); // MPEG-2 Video File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".mts", ED2KFT_VIDEO));  // AVCHD Video File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".mxf", ED2KFT_VIDEO)); // Material Exchange Format File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".ogm", ED2KFT_VIDEO)); // Ogg Media File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".ogv", ED2KFT_VIDEO)); // Ogg Theora Video File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".pva", ED2KFT_VIDEO)); // MPEG Video File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".qt", ED2KFT_VIDEO));  // QuickTime Movie
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".ram", ED2KFT_VIDEO)); // Real Audio Media
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".ratdvd", ED2KFT_VIDEO));              // RatDVD Disk Image
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".rm", ED2KFT_VIDEO));  // Real Media File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".rmm", ED2KFT_VIDEO)); // Real Media File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".rmvb", ED2KFT_VIDEO)); // Real Video Variable Bit Rate File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".rv", ED2KFT_VIDEO)); // Real Video File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".rv9", ED2KFT_VIDEO));
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".smil", ED2KFT_VIDEO)); // SMIL Presentation File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".smk", ED2KFT_VIDEO)); // Smacker Compressed Movie File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".swf", ED2KFT_VIDEO)); // Macromedia Flash Movie
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".tp", ED2KFT_VIDEO)); // Video Transport Stream File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".ts", ED2KFT_VIDEO)); // Video Transport Stream File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".vid", ED2KFT_VIDEO)); // General Video File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".video", ED2KFT_VIDEO)); // General Video File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".vivo", ED2KFT_VIDEO)); // VivoActive Video File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".vob", ED2KFT_VIDEO)); // DVD Video Object File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".vp6", ED2KFT_VIDEO)); // TrueMotion VP6 Video File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".webm", ED2KFT_VIDEO)); // WebM Video File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".wm", ED2KFT_VIDEO)); // Windows Media Video File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".wmv", ED2KFT_VIDEO)); // Windows Media Video File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".xvid", ED2KFT_VIDEO)); // Xvid-Encoded Video File

		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".apng", ED2KFT_IMAGE)); // Animated PNG File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".arw", ED2KFT_IMAGE)); // Sony Alpha RAW Image
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".avif", ED2KFT_IMAGE)); // AV1 Image File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".bmp", ED2KFT_IMAGE));  // Bitmap Image File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".cr2", ED2KFT_IMAGE));  // Canon RAW 2 Image
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".cr3", ED2KFT_IMAGE));  // Canon RAW 3 Image
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".dcx", ED2KFT_IMAGE)); // FAXserve Fax Document
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".dng", ED2KFT_IMAGE)); // Digital Negative RAW Image
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".emf", ED2KFT_IMAGE)); // Enhanced Windows Metafile
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".gif", ED2KFT_IMAGE)); // Graphical Interchange Format File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".heic", ED2KFT_IMAGE)); // High Efficiency Image File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".heif", ED2KFT_IMAGE)); // High Efficiency Image Format File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".ico", ED2KFT_IMAGE)); // Icon File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".j2k", ED2KFT_IMAGE)); // JPEG 2000 Code Stream
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".jfif", ED2KFT_IMAGE)); // JPEG File Interchange Format
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".jp2", ED2KFT_IMAGE)); // JPEG 2000 Image File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".jpe", ED2KFT_IMAGE));  // JPEG Image File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".jpeg", ED2KFT_IMAGE)); // JPEG Image File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".jpg", ED2KFT_IMAGE));  // JPEG Image File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".jxl", ED2KFT_IMAGE));  // JPEG XL Image File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".nef", ED2KFT_IMAGE)); // Nikon Electronic Format RAW Image
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".orf", ED2KFT_IMAGE)); // Olympus RAW Image
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".pct", ED2KFT_IMAGE)); // PICT Picture File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".pcx", ED2KFT_IMAGE)); // Paintbrush Bitmap Image File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".pic", ED2KFT_IMAGE));  // PICT Picture File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".pict", ED2KFT_IMAGE)); // PICT Picture File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".png", ED2KFT_IMAGE)); // Portable Network Graphic
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".psd", ED2KFT_IMAGE)); // Photoshop Document
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".psp", ED2KFT_IMAGE)); // Paint Shop Pro Image File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".raf", ED2KFT_IMAGE)); // Fujifilm RAW Image
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".rw2", ED2KFT_IMAGE)); // Panasonic RAW Image
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".svg", ED2KFT_IMAGE)); // Scalable Vector Graphics File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".tga", ED2KFT_IMAGE));  // Targa Graphic
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".tif", ED2KFT_IMAGE));  // Tagged Image File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".tiff", ED2KFT_IMAGE)); // Tagged Image File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(
			".wbmp", ED2KFT_IMAGE)); // Wireless Application Protocol Bitmap Format
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".webp", ED2KFT_IMAGE)); // Weppy Photo File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".wmf", ED2KFT_IMAGE));  // Windows Metafile
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".wmp", ED2KFT_IMAGE)); // Windows Media Photo File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".xcf", ED2KFT_IMAGE)); // GIMP Image File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(
			".xif", ED2KFT_IMAGE)); // ScanSoft Pagis Extended Image Format File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".xpm", ED2KFT_IMAGE)); // X-Windows Pixmap

		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".7z", ED2KFT_ARCHIVE)); // 7-Zip Compressed File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".ace", ED2KFT_ARCHIVE)); // WinAce Compressed File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".alz", ED2KFT_ARCHIVE)); // ALZip Archive
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".arc", ED2KFT_ARCHIVE)); // Compressed File Archive
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".arj", ED2KFT_ARCHIVE)); // ARJ Compressed File Archive
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".bz2", ED2KFT_ARCHIVE)); // Bzip Compressed File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".cab", ED2KFT_ARCHIVE)); // Cabinet File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".cb7", ED2KFT_ARCHIVE)); // Comic Book 7-Zip Archive
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".cba", ED2KFT_ARCHIVE)); // Comic Book ACE Archive
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".cbr", ED2KFT_ARCHIVE)); // Comic Book RAR Archive
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".cbt", ED2KFT_ARCHIVE)); // Comic Book Tarball
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".cbz", ED2KFT_ARCHIVE)); // Comic Book ZIP Archive
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".gz", ED2KFT_ARCHIVE)); // Gnu Zipped File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".hqx", ED2KFT_ARCHIVE)); // BinHex 4.0 Encoded File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".lha", ED2KFT_ARCHIVE)); // LHARC Compressed Archive
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".lz", ED2KFT_ARCHIVE)); // Lzip Compressed File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".lz4", ED2KFT_ARCHIVE)); // LZ4 Compressed File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".lzh", ED2KFT_ARCHIVE)); // LZH Compressed File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".lzma", ED2KFT_ARCHIVE)); // LZMA Compressed File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".pak", ED2KFT_ARCHIVE)); // PAK (Packed) File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".par", ED2KFT_ARCHIVE)); // Parchive Index File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".par2", ED2KFT_ARCHIVE)); // Parchive 2 Index File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".rar", ED2KFT_ARCHIVE)); // WinRAR Compressed Archive
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".sea", ED2KFT_ARCHIVE)); // Self-Extracting Archive (Mac)
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".sit", ED2KFT_ARCHIVE)); // Stuffit Archive
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".sitx", ED2KFT_ARCHIVE)); // Stuffit X Archive
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".tar", ED2KFT_ARCHIVE)); // Consolidated Unix File Archive
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".tbz2", ED2KFT_ARCHIVE)); // Tar BZip 2 Compressed File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".tgz", ED2KFT_ARCHIVE)); // Gzipped Tar File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".tlz", ED2KFT_ARCHIVE)); // Tar LZMA Compressed File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".txz", ED2KFT_ARCHIVE)); // Tar XZ Compressed File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".uc2", ED2KFT_ARCHIVE)); // UltraCompressor 2 Archive
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".xz", ED2KFT_ARCHIVE)); // XZ Compressed File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".z", ED2KFT_ARCHIVE)); // Unix Compressed File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".zip", ED2KFT_ARCHIVE)); // Zipped File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".zoo", ED2KFT_ARCHIVE)); // Zoo Archive
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".zst", ED2KFT_ARCHIVE)); // Zstandard Compressed File

		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".apk", ED2KFT_PROGRAM)); // Android Application Package
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".app", ED2KFT_PROGRAM)); // macOS Application Bundle
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".appimage", ED2KFT_PROGRAM)); // Linux AppImage Application
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".appx", ED2KFT_PROGRAM)); // Windows App Package
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".bat", ED2KFT_PROGRAM)); // Batch File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".cmd", ED2KFT_PROGRAM)); // Command File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".com", ED2KFT_PROGRAM)); // COM File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".cpl", ED2KFT_PROGRAM)); // Windows Control Panel Applet
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".deb", ED2KFT_PROGRAM)); // Debian Software Package
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".exe", ED2KFT_PROGRAM)); // Executable File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".flatpak", ED2KFT_PROGRAM)); // Flatpak Application Package
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".hta", ED2KFT_PROGRAM)); // HTML Application
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(
			".jar", ED2KFT_PROGRAM)); // Java Archive (application/library)
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".js", ED2KFT_PROGRAM)); // Java Script
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".jse", ED2KFT_PROGRAM)); // Encoded  Java Script
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".lnk", ED2KFT_PROGRAM)); // Windows Shortcut
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".msc", ED2KFT_PROGRAM)); // Microsoft Common Console File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".msi", ED2KFT_PROGRAM)); // Microsoft Installer Package
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".msix", ED2KFT_PROGRAM)); // Windows App Package
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".pif", ED2KFT_PROGRAM)); // Windows Program Information File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".ps1", ED2KFT_PROGRAM)); // PowerShell Script
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".psd1", ED2KFT_PROGRAM)); // PowerShell Data File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".psm1", ED2KFT_PROGRAM)); // PowerShell Module File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".rpm", ED2KFT_PROGRAM)); // RPM Software Package
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".scr", ED2KFT_PROGRAM)); // Windows Screensaver Executable
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".sh", ED2KFT_PROGRAM)); // Unix Shell Script
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".snap", ED2KFT_PROGRAM)); // Snap Application Package
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".vbe", ED2KFT_PROGRAM)); // Encoded Visual Basic Script File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".vbs", ED2KFT_PROGRAM)); // Visual Basic Script File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".wsf", ED2KFT_PROGRAM)); // Windows Script File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".wsh", ED2KFT_PROGRAM)); // Windows Scripting Host File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".xpi", ED2KFT_PROGRAM)); // Mozilla browser extension package

		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".b5t", ED2KFT_CDIMAGE)); // BlindWrite 5 Disc Image
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".b6t", ED2KFT_CDIMAGE)); // BlindWrite 6 Disc Image
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".bin", ED2KFT_CDIMAGE)); // CD Image
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".bwa", ED2KFT_CDIMAGE)); // BlindWrite Disk Information File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".bwi", ED2KFT_CDIMAGE)); // BlindWrite CD/DVD Disc Image
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".bws", ED2KFT_CDIMAGE)); // BlindWrite Sub Code File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".bwt", ED2KFT_CDIMAGE)); // BlindWrite 4 Disk Image
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".ccd", ED2KFT_CDIMAGE)); // CloneCD Disk Image
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".cdi", ED2KFT_CDIMAGE)); // DiscJuggler Disc Image
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".cue", ED2KFT_CDIMAGE)); // Cue Sheet File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".daa", ED2KFT_CDIMAGE)); // PowerISO Disc Image
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".dmg", ED2KFT_CDIMAGE)); // Mac OS X Disk Image
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".img", ED2KFT_CDIMAGE)); // Disk Image Data File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".iso", ED2KFT_CDIMAGE)); // Disc Image File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".isz", ED2KFT_CDIMAGE)); // Compressed ISO Disc Image
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".mdf", ED2KFT_CDIMAGE)); // Media Disc Image File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".mds", ED2KFT_CDIMAGE)); // Media Descriptor File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".mdx", ED2KFT_CDIMAGE)); // DAEMON Tools Disc Image
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".nrg", ED2KFT_CDIMAGE)); // Nero CD/DVD Image File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".qcow2", ED2KFT_CDIMAGE)); // QEMU Copy-On-Write Disk Image
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".sub", ED2KFT_CDIMAGE)); // CloneCD subchannel data file
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".toast", ED2KFT_CDIMAGE)); // Toast Disc Image
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".uif", ED2KFT_CDIMAGE)); // MagicISO Disc Image
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".vcd", ED2KFT_CDIMAGE)); // Virtual CD Disc Image
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".vdi", ED2KFT_CDIMAGE)); // VirtualBox Virtual Disk Image
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".vhd", ED2KFT_CDIMAGE)); // Virtual Hard Disk Image
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".vhdx", ED2KFT_CDIMAGE)); // Hyper-V Virtual Hard Disk Image
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".vmdk", ED2KFT_CDIMAGE)); // VMware Virtual Disk Image
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".wim", ED2KFT_CDIMAGE)); // Windows Imaging Format File

		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".azw", ED2KFT_DOCUMENT)); // EBook File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".azw3", ED2KFT_DOCUMENT)); // Amazon Kindle KF8 E-Book
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".chm", ED2KFT_DOCUMENT)); // Compiled HTML Help File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".css", ED2KFT_DOCUMENT)); // Cascading Style Sheet
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".csv", ED2KFT_DOCUMENT)); // Comma-Separated Values File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".diz", ED2KFT_DOCUMENT)); // Description in Zip File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".djvu", ED2KFT_DOCUMENT)); // DjVu Document
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".doc", ED2KFT_DOCUMENT));  // Document File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(
			".docm", ED2KFT_DOCUMENT)); // Microsoft Word Macro-Enabled Document
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".docx", ED2KFT_DOCUMENT)); // Microsoft Word Document (OOXML)
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".dot", ED2KFT_DOCUMENT)); // Document Template File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".dotx", ED2KFT_DOCUMENT)); // Microsoft Word Template (OOXML)
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".epub", ED2KFT_DOCUMENT)); // EBook File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".fb2", ED2KFT_DOCUMENT)); // FictionBook 2 E-Book
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".hlp", ED2KFT_DOCUMENT));  // Help File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".htm", ED2KFT_DOCUMENT));  // HTML File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".html", ED2KFT_DOCUMENT)); // HTML File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".json", ED2KFT_DOCUMENT)); // JSON File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".key", ED2KFT_DOCUMENT)); // Apple Keynote Presentation
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".kfx", ED2KFT_DOCUMENT)); // Amazon Kindle KFX E-Book
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".markdown", ED2KFT_DOCUMENT));           // Markdown Document
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".md", ED2KFT_DOCUMENT)); // Markdown Document
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".mobi", ED2KFT_DOCUMENT)); // EBook File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".nfo", ED2KFT_DOCUMENT)); // Warez Information File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".numbers", ED2KFT_DOCUMENT)); // Apple Numbers Spreadsheet
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".odp", ED2KFT_DOCUMENT)); // OpenDocument Presentation
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".ods", ED2KFT_DOCUMENT)); // OpenDocument Spreadsheet
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".odt", ED2KFT_DOCUMENT)); // OpenDocument File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(
			".otp", ED2KFT_DOCUMENT)); // OpenDocument Presentation Template
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".ott", ED2KFT_DOCUMENT)); // OpenDocument Template File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(
			".ots", ED2KFT_DOCUMENT)); // OpenDocument Spreadsheet Template
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".oxps", ED2KFT_DOCUMENT)); // OpenXPS Document
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".pages", ED2KFT_DOCUMENT)); // Apple Pages Document
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".pdf", ED2KFT_DOCUMENT)); // Portable Document Format File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(
			".potx", ED2KFT_DOCUMENT)); // Microsoft PowerPoint Template (OOXML)
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".pps", ED2KFT_DOCUMENT)); // PowerPoint Slide Show
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(
			".ppsx", ED2KFT_DOCUMENT)); // Microsoft PowerPoint Slide Show (OOXML)
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".ppt", ED2KFT_DOCUMENT)); // PowerPoint Presentation
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(
			".pptm", ED2KFT_DOCUMENT)); // Microsoft PowerPoint Macro-Enabled Presentation
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(
			".pptx", ED2KFT_DOCUMENT)); // Microsoft PowerPoint Presentation (OOXML)
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".ps", ED2KFT_DOCUMENT)); // PostScript File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".rtf", ED2KFT_DOCUMENT)); // Rich Text Format File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(
			".stc", ED2KFT_DOCUMENT)); // OpenOffice.org 1.0 Spreadsheet Template
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(
			".sti", ED2KFT_DOCUMENT)); // OpenOffice.org 1.0 Presentation Template
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(
			".stw", ED2KFT_DOCUMENT)); // OpenOffice.org 1.0 Document Template File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".sxc", ED2KFT_DOCUMENT)); // OpenOffice.org 1.0 Spreadsheet
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".sxi", ED2KFT_DOCUMENT)); // OpenOffice.org 1.0 Presentation
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".sxw", ED2KFT_DOCUMENT)); // OpenOffice.org 1.0 Document File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".tex", ED2KFT_DOCUMENT)); // LaTeX Source Document
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".text", ED2KFT_DOCUMENT)); // General Text File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".txt", ED2KFT_DOCUMENT)); // Text File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".wri", ED2KFT_DOCUMENT)); // Windows Write Document
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".xls", ED2KFT_DOCUMENT)); // Microsoft Excel Spreadsheet
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(
			".xlsm", ED2KFT_DOCUMENT)); // Microsoft Excel Macro-Enabled Spreadsheet
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(
			".xlsx", ED2KFT_DOCUMENT)); // Microsoft Excel Spreadsheet (OOXML)
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".xlt", ED2KFT_DOCUMENT)); // Microsoft Excel Template
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(
			".xltx", ED2KFT_DOCUMENT)); // Microsoft Excel Template (OOXML)
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".xml", ED2KFT_DOCUMENT)); // XML File
		ED2KFileTypesMap.insert(
			SED2KFileTypeMapElement(".xps", ED2KFT_DOCUMENT)); // XML Paper Specification Document
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".yaml", ED2KFT_DOCUMENT)); // YAML File
		ED2KFileTypesMap.insert(SED2KFileTypeMapElement(".yml", ED2KFT_DOCUMENT));  // YAML File
	}
};

// get the list initialized *before* any code is accessing it
CED2KFileTypes theED2KFileTypes;

bool IsMediaProbeCandidate(const CPath &fileName)
{
	const EED2KFileType type = GetED2KFileTypeID(fileName);
	return type == ED2KFT_AUDIO || type == ED2KFT_VIDEO;
}

bool IsUploadCompressible(const CPath &fileName)
{
	// Formats that are compressed by design, in categories that also hold uncompressed ones
	// (wav, bmp, iso...). Formats whose compression varies per file (tiff, pdf, msi) stay out.
	static const std::set<wxString> compressed{
		// Audio
		"aa",
		"aac",
		"aax",
		"ac3",
		"amr",
		"ape",
		"dts",
		"flac",
		"m1a",
		"m2a",
		"m4a",
		"m4b",
		"mka",
		"mp1",
		"mp2",
		"mp3",
		"mpa",
		"mpc",
		"mpp",
		"oga",
		"ogg",
		"opus",
		"ra",
		"weba",
		"wma",
		"wv",
		// Images
		"apng",
		"avif",
		"gif",
		"heic",
		"heif",
		"j2k",
		"jfif",
		"jp2",
		"jpe",
		"jpeg",
		"jpg",
		"jxl",
		"png",
		"webp",
		"wmp",
		// Zip-based and other compressed documents
		"chm",
		"djvu",
		"docm",
		"docx",
		"dotx",
		"epub",
		"key",
		"numbers",
		"odp",
		"ods",
		"odt",
		"otp",
		"ots",
		"ott",
		"oxps",
		"pages",
		"potx",
		"ppsx",
		"pptm",
		"pptx",
		"stc",
		"sti",
		"stw",
		"sxc",
		"sxi",
		"sxw",
		"xlsm",
		"xlsx",
		"xltx",
		"xps",
		// Packages
		"apk",
		"appx",
		"deb",
		"jar",
		"msix",
		"rpm",
		"snap",
		"xpi",
		// Disk images
		"daa",
		"dmg",
		"isz",
		"wim",
	};
	const wxString ext = fileName.GetExt().Lower();
	if (compressed.count(ext) != 0) {
		return false;
	}
	switch (GetED2KFileTypeID(fileName)) {
	case ED2KFT_ARCHIVE:
		// The one archive format that does not compress its contents.
		return ext == "tar";
	case ED2KFT_VIDEO:
		return false;
	default:
		return true;
	}
}

EED2KFileType GetED2KFileTypeID(const CPath &fileName)
{
	const wxString ext = fileName.GetExt().Lower();
	if (ext.IsEmpty()) {
		return ED2KFT_ANY;
	}

	SED2KFileTypeMap::iterator it = ED2KFileTypesMap.find("." + ext);
	if (it != ED2KFileTypesMap.end()) {
		return it->second.GetType();
	} else {
		return ED2KFT_ANY;
	}
}

// Returns the ed2k file type term which is to be used in server searches
wxString GetED2KFileTypeSearchTerm(EED2KFileType iFileID)
{
	if (iFileID == ED2KFT_AUDIO)
		return ED2KFTSTR_AUDIO;
	if (iFileID == ED2KFT_VIDEO)
		return ED2KFTSTR_VIDEO;
	if (iFileID == ED2KFT_IMAGE)
		return ED2KFTSTR_IMAGE;
	if (iFileID == ED2KFT_DOCUMENT)
		return ED2KFTSTR_DOCUMENT;
	if (iFileID == ED2KFT_PROGRAM)
		return ED2KFTSTR_PROGRAM;
	// NOTE: Archives and disc images are published with file type "Pro"
	if (iFileID == ED2KFT_ARCHIVE)
		return ED2KFTSTR_PROGRAM;
	if (iFileID == ED2KFT_CDIMAGE)
		return ED2KFTSTR_PROGRAM;

	return "";
}

// Returns a file type which is used eMule internally only, examining the extension of the given filename
wxString GetFileTypeByName(const CPath &fileName)
{
	EED2KFileType iFileType = GetED2KFileTypeID(fileName);
	switch (iFileType) {
	case ED2KFT_AUDIO:
		return ED2KFTSTR_AUDIO;
	case ED2KFT_VIDEO:
		return ED2KFTSTR_VIDEO;
	case ED2KFT_IMAGE:
		return ED2KFTSTR_IMAGE;
	case ED2KFT_DOCUMENT:
		return ED2KFTSTR_DOCUMENT;
	case ED2KFT_PROGRAM:
		return ED2KFTSTR_PROGRAM;
	case ED2KFT_ARCHIVE:
		return ED2KFTSTR_ARCHIVE;
	case ED2KFT_CDIMAGE:
		return ED2KFTSTR_CDIMAGE;
	default:
		return "";
	}
}

// Returns the ed2k file type integer ID which is to be used for publishing+searching
EED2KFileType GetED2KFileTypeSearchID(EED2KFileType iFileID)
{
	switch (iFileID) {
	case ED2KFT_AUDIO:
		return ED2KFT_AUDIO;
	case ED2KFT_VIDEO:
		return ED2KFT_VIDEO;
	case ED2KFT_IMAGE:
		return ED2KFT_IMAGE;
	case ED2KFT_DOCUMENT:
		return ED2KFT_DOCUMENT;
	case ED2KFT_PROGRAM:
		return ED2KFT_PROGRAM;
	// NOTE: Archives and disc images are published+searched with file type "Pro"
	// NOTE: If this gets changed, the function 'GetED2KFileTypeSearchTerm' also needs to get updated!
	case ED2KFT_ARCHIVE:
		return ED2KFT_PROGRAM;
	case ED2KFT_CDIMAGE:
		return ED2KFT_PROGRAM;
	default:
		return ED2KFT_ANY;
	}
}

/**
 * Dumps a buffer to a wxString.
 */
wxString DumpMemToStr(const void *buff, int n, const wxString &msg, bool ok)
{
	const unsigned char *p = (const unsigned char *)buff;
	int lines = (n + 15) / 16;

	wxString result;
	result.Alloc((lines + 1) * 80);
	if (!msg.IsEmpty()) {
		result += msg + " - ok=" + (ok ? "true, " : "false, ");
	}

	result += CFormat("%d bytes\n") % n;
	for (int i = 0; i < lines; ++i) {
		result += CFormat("%08x  ") % (i * 16);

		for (int j = 0; j < 2; ++j) {
			for (int k = 0; k < 8; ++k) {
				int pos = 16 * i + 8 * j + k;

				if (pos < n) {
					result += CFormat("%02x ") % p[pos];
				} else {
					result += "   ";
				}
			}
			result += " ";
		}
		result += "|";
		for (int k = 0; k < 16; ++k) {
			int pos = 16 * i + k;

			if (pos < n) {
				if (isspace(p[pos])) {
					result += " ";
				} else if (!isgraph(p[pos])) {
					result += ".";
				} else {
					result += (wxChar)p[pos];
				}
			} else {
				result += " ";
			}
		}
		result += "|\n";
	}
	result.Shrink();

	return result;
}

/**
 * Dumps a buffer to stdout.
 */
void DumpMem(const void *buff, int n, const wxString &msg, bool ok)
{
	printf("%s\n", (const char *)unicode2char(DumpMemToStr(buff, n, msg, ok)));
}

//
// Dump mem in dword format
void DumpMem_DW(const uint32 *ptr, int count)
{
	for (int i = 0; i < count; i++) {
		printf("%08x ", ptr[i]);
		if ((i % 4) == 3)
			printf("\n");
	}
	printf("\n");
}

CVersionCompareResult CompareLatestReleaseVersion(const wxString &json)
{
	CVersionCompareResult result;

	// Extract the `tag_name` string. /releases/latest excludes pre-releases, so the tag names a
	// stable release, and a regex on the one well-known field is robust against whitespace and
	// field order without a full JSON parser.
	wxRegEx tagRe(wxT("\"tag_name\"[[:space:]]*:[[:space:]]*\"([^\"]+)\""));
	if (!tagRe.IsValid() || !tagRe.Matches(json)) {
		return result; // ParseError
	}
	wxString tag = tagRe.GetMatch(json, 1);

	// Tolerate an optional leading v/V (aMule tags are bare semver, but be
	// defensive in case a future maintainer switches to vX.Y.Z).
	if (tag.StartsWith(wxT("v")) || tag.StartsWith(wxT("V"))) {
		tag = tag.Mid(1);
	}
	// Strip any pre-release / build-metadata suffix so the integer compare
	// sees only MAJOR.MINOR.UPDATE.
	size_t suffixPos = tag.find_first_of(wxT("-+"));
	if (suffixPos != wxString::npos) {
		tag = tag.Mid(0, suffixPos);
	}
	if (tag.IsEmpty()) {
		return result; // ParseError
	}

	long fields[] = { 0, 0, 0 };
	wxStringTokenizer tkz(tag, wxT("."));
	for (int i = 0; i < 3 && tkz.HasMoreTokens(); ++i) {
		// Tags with fewer than three components (e.g. "3.1") are valid;
		// the missing fields stay 0.
		if (!tkz.GetNextToken().ToLong(&fields[i])) {
			return result; // ParseError
		}
	}

	result.major = fields[0];
	result.minor = fields[1];
	result.update = fields[2];
	result.latest = wxString::Format(wxT("%ld.%ld.%ld"), fields[0], fields[1], fields[2]);

	const long curVer = make_full_ed2k_version(VERSION_MJR, VERSION_MIN, VERSION_UPDATE);
	const long newVer = make_full_ed2k_version(
		static_cast<int>(fields[0]), static_cast<int>(fields[1]), static_cast<int>(fields[2]));
	result.state = (curVer < newVer) ? CVersionCompareResult::Outdated : CVersionCompareResult::UpToDate;
	return result;
}

wxString GetConfigDir(const wxString &configFileBase)
{
	wxString configPath;

	// "Portable aMule", run from an external USB drive: check for ./config/amule.conf, or
	// whatever gets passed as configFile, and use that configuration if found.
	const wxString configDir = JoinPaths(wxFileName::GetCwd(), "config");
	const wxString configFile = JoinPaths(configDir, configFileBase);

	if (CPath::DirExists(configDir) && CPath::FileExists(configFile)) {
		AddLogLineN(CFormat(_("Using config dir: %s")) % configDir);

		configPath = configDir;
	} else {
		configPath = wxStandardPaths::Get().GetUserDataDir();
	}

	configPath += wxFileName::GetPathSeparator();

	return configPath;
}

/*************************** Locale specific stuff ***************************/

#ifndef __WINDOWS__
#define SETWINLANG(LANG, SUBLANG)
#else
#define SETWINLANG(LANG, SUBLANG) \
	info.WinLang = LANG; \
	info.WinSublang = SUBLANG;
#endif

#define CUSTOMLANGUAGE(wxid, iso, winlang, winsublang, dir, desc) \
	info.Language = wxid; \
	info.CanonicalName = iso; \
	info.LayoutDirection = dir; \
	info.Description = desc; \
	SETWINLANG(winlang, winsublang) \
	wxLocale::AddLanguage(info);

void InitCustomLanguages()
{
	wxLanguageInfo info;
}

void InitLocale(wxLocale &locale, int language)
{
	// The wx catalog loads below, once the bundled catalog directory is a lookup prefix.
	locale.Init(language, wxLOCALE_DONT_LOAD_DEFAULT);

#ifdef __WXMAC__
	// Init() also sets LC_NUMERIC. Under a decimal-comma locale (LANG=it_IT.UTF-8 from a terminal)
	// macOS 27 AppKit then aborts laying out the window. A Finder launch has no LANG and stays C.
	std::setlocale(LC_NUMERIC, "C");
#endif

#if defined(__WXMAC__) || defined(__WINDOWS__)
	// On macOS, GetDataDir() returns <bundle>/Contents/SharedSupport while the .mo catalogs
	// live under <bundle>/Contents/Resources, which is what GetResourcesDir() returns. On
	// Windows both return the .exe's directory.
	locale.AddCatalogLookupPathPrefix(JoinPaths(wxStandardPaths::Get().GetResourcesDir(), "locale"));
#elif defined(__WXGTK__) || defined(__UNIX__)
	// On Linux/*BSD the .mo catalogs are installed under
	// ${CMAKE_INSTALL_PREFIX}/share/locale/<lang>/LC_MESSAGES/amule.mo, while libintl's default
	// lookup path is baked in at wxGTK's build time. For a system install that builds the
	// binary and wxGTK against the same prefix, the two match and translations work unaided.
	//
	// In a Flatpak they do not: the bundle installs under prefix=/app while the wxGTK in the
	// GNOME runtime was built against prefix=/usr, so libintl looks under /usr/share/locale and
	// our catalogs sit untouched at /app/share/locale -- every gettext() lookup misses and the
	// UI runs in English regardless of LANG.
	//
	// Registering ${install_prefix}/share/locale as a wxLocale lookup prefix makes the binary
	// self-sufficient: it matches the Flatpak install path and is a harmless no-op on system
	// installs.
	locale.AddCatalogLookupPathPrefix(
		JoinPaths(JoinPaths(wxStandardPaths::Get().GetInstallPrefix(), "share"), "locale"));
#endif

	if (wxTranslations *translations = wxTranslations::Get()) {
		translations->AddStdCatalog();
	}
	locale.AddCatalog(PACKAGE);
}

int StrLang2wx(const wxString &language)
{
	// get rid of possible encoding and modifier
	wxString lang(language.BeforeFirst('.').BeforeFirst('@'));

	if (!lang.IsEmpty()) {
		const wxLanguageInfo *lng = wxLocale::FindLanguageInfo(lang);
		if (lng) {
			int langID = lng->Language;
			// Traditional Chinese (zh_TW, zh_HK, zh_MO) is represented by zh_TW, and
			// Simplified Chinese (zh_CN, zh_SG, zh_MY) by zh_CN, in both cases because
			// most users are there. wx maps "Traditional Chinese" to plain "Chinese",
			// which has to be corrected:
			if (langID == wxLANGUAGE_CHINESE) {
				langID = wxLANGUAGE_CHINESE_TRADITIONAL;
			}
			return langID;
		} else {
			return wxLANGUAGE_DEFAULT;
		}
	} else {
		return wxLANGUAGE_DEFAULT;
	}
}

wxString wxLang2Str(const int lang)
{
	if (lang != wxLANGUAGE_DEFAULT) {
		const wxLanguageInfo *lng = wxLocale::GetLanguageInfo(lang);
		if (lng) {
			return lng->CanonicalName;
		} else {
			return "";
		}
	} else {
		return "";
	}
}

const uint8 BitVector::s_posMask[] = { 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80 };
const uint8 BitVector::s_negMask[] = { 0xFE, 0xFD, 0xFB, 0xF7, 0xEF, 0xDF, 0xBF, 0x7F };

// File_checked_for_headers
