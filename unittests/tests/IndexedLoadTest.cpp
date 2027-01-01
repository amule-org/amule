// Tests the production disk parser and main-thread adoption without a running app.
#include <muleunit/test.h>
#include "TestScratchDir.h"
#include <kademlia/kademlia/Indexed.h>
#include <kademlia/kademlia/Kademlia.h>
#include <kademlia/net/KademliaUDPListener.h>
#include <CFile.h>
#include <Preferences.h>
#include <wx/filename.h>
#include <wx/file.h>
#include <thread>
#include <chrono>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include <tags/FileTags.h>
#include <protocol/kad/Constants.h>
#ifdef __linux__
#include <unistd.h>
#endif

using namespace muleunit;
using namespace Kademlia;
DECLARE_SIMPLE(IndexedLoad)

// The standalone index never sends a packet or calls the default app constructor.
CKademlia *CKademlia::instance = nullptr;
CPacketTracking::~CPacketTracking() = default;
CKademliaUDPListener::~CKademliaUDPListener() = default;
void CKademliaUDPListener::ProcessPacket(
	const uint8_t *, uint32_t, uint32_t, uint16_t, bool, const CKadUDPKey &)
{
	throw std::runtime_error("unexpected packet");
}
wxString CPreferences::s_configDir;
bool CKademliaUDPListener::SendPacket(
	const CMemFile &, uint8_t, uint32_t, uint16_t, const CKadUDPKey &, const CUInt128 *)
{
	throw std::runtime_error("unexpected packet");
}

class TempIndex
{
	const TestScratchDir m_dir{ "amule-kad-index-" };

public:
	const wxString path = m_dir.WxPath() + wxFileName::GetPathSeparator();
};
static bool WaitForLoad(CIndexed &index)
{
	while (index.GetLoadState() == CIndexed::LoadState::Loading) {
		index.ProcessIndexLoad();
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	return index.IsReady();
}
class DiskEntry : public CKeyEntry
{
public:
	explicit DiskEntry(const wxString &name = "fixture.bin")
	: CKeyEntry(std::make_shared<PublishTracking>())
	{
		m_uSize = 123;
		SetFileName(name);
		AddTag(new CTagString(TAG_FILETYPE, "Program"), 0);
		m_publishingIPs = new PublishingIPList;
		m_publishingIPs->push_back({ 0x01020304, time(nullptr), CKadAICHHashList::INVALID_INDEX });
		AdjustGlobalPublishTracking(0x01020304, true, "fixture");
	}
	void DropPublishers() { m_publishingIPs->clear(); }
	void ExpirePublishers()
	{
		for (auto &publisher : *m_publishingIPs) {
			publisher.m_lastPublish = time(nullptr) - KADEMLIAREPUBLISHTIMEK - 10;
		}
	}
};
static void WriteKeywordIndex(const wxString &path, DiskEntry &entry)
{
	CFile file(path + "key_index.dat", CFile::write);
	file.WriteUInt32(4);
	file.WriteUInt32(time(nullptr) + 3600);
	file.WriteUInt128(CUInt128(1u));
	file.WriteUInt32(1);
	file.WriteUInt128(CUInt128(2u));
	file.WriteUInt32(1);
	file.WriteUInt128(CUInt128(3u));
	file.WriteUInt32(1);
	file.WriteUInt32(time(nullptr) + 3600);
	entry.WritePublishTrackingDataToFile(&file, true);
	entry.WriteTagList(&file);
}
TEST(IndexedLoad, KeywordVersionsThreeAndFourRoundTrip)
{
	const bool old = CPreferences::GetKadProtocol10();
	for (uint32_t version : { 3u, 4u }) {
		TempIndex temp;
		CPreferences::SetKadProtocol10(version == 4);
		{
			CFile file(temp.path + "key_index.dat", CFile::write);
			file.WriteUInt32(version);
			file.WriteUInt32(time(nullptr) + 3600);
			file.WriteUInt128(CUInt128(1u));
			file.WriteUInt32(1);
			file.WriteUInt128(CUInt128(2u));
			file.WriteUInt32(1);
			file.WriteUInt128(CUInt128(3u));
			file.WriteUInt32(1);
			file.WriteUInt32(time(nullptr) + 3600);
			DiskEntry entry(wxString::FromUTF8("Клим café 東京.bin"));
			entry.AddTag(new CTagString("artist", wxString::FromUTF8("Ñandú 서울 中国")), 0);
			entry.WritePublishTrackingDataToFile(&file, version == 4);
			entry.WriteTagList(&file);
		}
		{
			CIndexed index(temp.path, CUInt128(1u));
			ASSERT_FALSE(index.IsReady());
			ASSERT_EQUALS(0u, index.m_totalIndexKeyword);
			ASSERT_TRUE(WaitForLoad(index));
			ASSERT_EQUALS(1u, index.m_totalIndexKeyword);
			ASSERT_EQUALS(size_t(1), index.GetFileKeyCount());
		}
		for (unsigned cycle = 0; cycle < 3; ++cycle) {
			// Check the saved bytes as well as the entry count: a Latin-1 read
			// preserves the entry but encodes its strings again on every save.
			CFile saved(temp.path + "key_index.dat");
			std::string bytes(saved.GetLength(), '\0');
			saved.Read(bytes.data(), bytes.size());
			ASSERT_TRUE(bytes.find("Клим café 東京.bin") != std::string::npos);
			ASSERT_TRUE(bytes.find("Ñandú 서울 中国") != std::string::npos);
			saved.Close();
			CIndexed reloaded(temp.path, CUInt128(1u));
			ASSERT_TRUE(WaitForLoad(reloaded));
			ASSERT_EQUALS(1u, reloaded.m_totalIndexKeyword);
		}
	}
	CPreferences::SetKadProtocol10(old);
}
TEST(IndexedLoad, KeywordEntryWithoutPublishersIsDroppedOnLoad)
{
	TempIndex temp;
	{
		DiskEntry entry;
		entry.DropPublishers();
		WriteKeywordIndex(temp.path, entry);
	}
	CIndexed index(temp.path, CUInt128(1u));
	ASSERT_TRUE(WaitForLoad(index));
	ASSERT_EQUALS(0u, index.m_totalIndexKeyword);
	ASSERT_EQUALS(size_t(0), index.GetFileKeyCount());
}
TEST(IndexedLoad, ExpiredPublishersRemoveTheKeywordEntry)
{
	TempIndex temp;
	{
		DiskEntry entry;
		entry.ExpirePublishers();
		WriteKeywordIndex(temp.path, entry);
	}
	CIndexed index(temp.path, CUInt128(1u));
	ASSERT_TRUE(WaitForLoad(index));
	ASSERT_EQUALS(1u, index.m_totalIndexKeyword);
	index.Expire(time(nullptr));
	ASSERT_EQUALS(0u, index.m_totalIndexKeyword);
	ASSERT_EQUALS(size_t(0), index.GetFileKeyCount());
}
TEST(IndexedLoad, SourcesAndLoadEntriesAreAdopted)
{
	TempIndex temp;
	{
		CFile file(temp.path + "src_index.dat", CFile::write);
		file.WriteUInt32(2);
		file.WriteUInt32(time(nullptr) + 3600);
		file.WriteUInt32(1);
		file.WriteUInt128(CUInt128(2u));
		file.WriteUInt32(1);
		file.WriteUInt128(CUInt128(3u));
		file.WriteUInt32(1);
		file.WriteUInt32(time(nullptr) + 3600);
		file.WriteUInt8(3);
		file.WriteTag(CTagVarInt(TAG_SOURCEIP, 0x01020304));
		file.WriteTag(CTagVarInt(TAG_SOURCEPORT, 4662));
		file.WriteTag(CTagVarInt(TAG_SOURCEUPORT, 4672));
	}
	{
		CFile file(temp.path + "load_index.dat", CFile::write);
		file.WriteUInt32(1);
		file.WriteUInt32(time(nullptr));
		file.WriteUInt32(1);
		file.WriteUInt128(CUInt128(2u));
		file.WriteUInt32(time(nullptr) + 3600);
	}
	CIndexed index(temp.path, CUInt128(1u));
	ASSERT_TRUE(WaitForLoad(index));
	ASSERT_EQUALS(1u, index.m_totalIndexSource);
	ASSERT_EQUALS(1u, index.m_totalIndexLoad);
}
// Another client on the same address and port replaces the record, and its ID must follow it to disk.
TEST(IndexedLoad, ReplacedSourceIsSavedUnderItsNewID)
{
	TempIndex temp;
	const CUInt128 fileID(2u);
	const auto publish = [&fileID](CIndexed &index, const CUInt128 &sourceID) {
		auto entry = std::make_unique<CEntry>();
		entry->m_bSource = true;
		entry->m_uIP = 0x01020304;
		entry->m_uTCPport = 4662;
		entry->m_uUDPport = 4672;
		entry->m_uKeyID = fileID;
		entry->m_uSourceID = sourceID;
		entry->m_tLifeTime = time(nullptr) + 3600;
		entry->AddTag(new CTagVarInt(TAG_SOURCEIP, entry->m_uIP), 0);
		entry->AddTag(new CTagVarInt(TAG_SOURCEPORT, entry->m_uTCPport), 0);
		entry->AddTag(new CTagVarInt(TAG_SOURCEUPORT, entry->m_uUDPport), 0);
		uint8_t load = 0;
		ASSERT_TRUE(index.AddSources(fileID, sourceID, entry.get(), load));
		entry.release();
	};
	{
		CIndexed index(temp.path, CUInt128(1u));
		ASSERT_TRUE(WaitForLoad(index));
		publish(index, CUInt128(3u));
		publish(index, CUInt128(4u));
		ASSERT_EQUALS(1u, index.m_totalIndexSource);
	}
	CFile file(temp.path + "src_index.dat");
	ASSERT_EQUALS(2u, file.ReadUInt32());
	file.ReadUInt32(); // save time
	ASSERT_EQUALS(1u, file.ReadUInt32());
	ASSERT_TRUE(file.ReadUInt128() == fileID);
	ASSERT_EQUALS(1u, file.ReadUInt32());
	ASSERT_TRUE(file.ReadUInt128() == CUInt128(4u));
}
TEST(IndexedLoad, TruncatedIndexIsQuarantinedAndReplaced)
{
	TempIndex temp;
	{
		CFile file(temp.path + "key_index.dat", CFile::write);
		file.WriteUInt32(4);
	}
	{
		CIndexed index(temp.path, CUInt128(1u));
		ASSERT_TRUE(WaitForLoad(index));
		ASSERT_TRUE(index.IsReady());
		ASSERT_TRUE(index.AddLoad(CUInt128(2u), time(nullptr) + 3600));
		ASSERT_EQUALS(0u, index.m_totalIndexKeyword);
	}
	CFile file(temp.path + "key_index.dat.bad");
	ASSERT_EQUALS(uint64_t(4), file.GetLength());
	ASSERT_EQUALS(4u, file.ReadUInt32());
	CIndexed reloaded(temp.path, CUInt128(1u));
	ASSERT_TRUE(WaitForLoad(reloaded));
	ASSERT_EQUALS(1u, reloaded.m_totalIndexLoad);
	ASSERT_EQUALS(0u, reloaded.m_totalIndexKeyword);
}
TEST(IndexedLoad, StopBeforeAdoptionDoesNotRewriteFiles)
{
	TempIndex temp;
	{
		CFile file(temp.path + "load_index.dat", CFile::write);
		file.WriteUInt32(1);
		file.WriteUInt32(123);
		file.WriteUInt32(0);
	}
	{
		CIndexed index(temp.path, CUInt128(1u));
	}
	CFile file(temp.path + "load_index.dat");
	ASSERT_EQUALS(1u, file.ReadUInt32());
	ASSERT_EQUALS(123u, file.ReadUInt32());
	ASSERT_FALSE(wxFileExists(temp.path + "key_index.dat"));
}
TEST(IndexedLoad, WrongIdentitySkipsKeywordIndex)
{
	TempIndex temp;
	{
		CFile file(temp.path + "key_index.dat", CFile::write);
		file.WriteUInt32(3);
		file.WriteUInt32(time(nullptr) + 3600);
		file.WriteUInt128(CUInt128(99u));
		file.WriteUInt32(0);
	}
	CIndexed index(temp.path, CUInt128(1u));
	ASSERT_TRUE(WaitForLoad(index));
	ASSERT_EQUALS(0u, index.m_totalIndexKeyword);
}

TEST(IndexedLoad, UnsupportedVersionIsQuarantined)
{
	TempIndex temp;
	{
		CFile file(temp.path + "src_index.dat", CFile::write);
		file.WriteUInt32(99);
	}
	{
		CIndexed index(temp.path, CUInt128(1u));
		ASSERT_TRUE(WaitForLoad(index));
		ASSERT_TRUE(index.IsReady());
	}
	CFile file(temp.path + "src_index.dat.bad");
	ASSERT_EQUALS(uint64_t(4), file.GetLength());
	ASSERT_EQUALS(99u, file.ReadUInt32());
}

TEST(IndexedLoad, PartiallyDecodedKeywordIsDiscarded)
{
	TempIndex temp;
	uint64_t truncatedSize;
	{
		CFile file(temp.path + "key_index.dat", CFile::write);
		file.WriteUInt32(4);
		file.WriteUInt32(time(nullptr) + 3600);
		file.WriteUInt128(CUInt128(1u));
		file.WriteUInt32(1);
		file.WriteUInt128(CUInt128(2u));
		file.WriteUInt32(1);
		file.WriteUInt128(CUInt128(3u));
		file.WriteUInt32(1);
		file.WriteUInt32(time(nullptr) + 3600);
		DiskEntry entry;
		entry.WritePublishTrackingDataToFile(&file, true);
		file.WriteUInt8(1); // incomplete string tag, after publisher data was loaded
		truncatedSize = file.GetLength();
	}
	{
		CIndexed index(temp.path, CUInt128(1u));
		ASSERT_TRUE(WaitForLoad(index));
		ASSERT_EQUALS(0u, index.m_totalIndexKeyword);
	}
	CFile file(temp.path + "key_index.dat.bad");
	ASSERT_EQUALS(truncatedSize, file.GetLength());
}

TEST(IndexedLoad, WrongTypeSourceTagIsDiscarded)
{
	TempIndex temp;
	uint64_t originalSize;
	{
		CFile file(temp.path + "src_index.dat", CFile::write);
		file.WriteUInt32(2);
		file.WriteUInt32(time(nullptr) + 3600);
		file.WriteUInt32(1);
		file.WriteUInt128(CUInt128(2u));
		file.WriteUInt32(1);
		file.WriteUInt128(CUInt128(3u));
		file.WriteUInt32(1);
		file.WriteUInt32(time(nullptr) + 3600);
		file.WriteUInt8(1);
		file.WriteTag(CTagString(TAG_SOURCEIP, "invalid integer"));
		originalSize = file.GetLength();
	}
	{
		CIndexed index(temp.path, CUInt128(1u));
		ASSERT_TRUE(WaitForLoad(index));
		ASSERT_TRUE(index.IsReady());
		ASSERT_EQUALS(0u, index.m_totalIndexSource);
	}
	CFile file(temp.path + "src_index.dat.bad");
	ASSERT_EQUALS(originalSize, file.GetLength());
}

TEST(IndexedLoad, LargeLoadIndexAdoptsAndRoundTripsAsOneResult)
{
	TempIndex temp;
	constexpr uint32_t count = 50000;
	{
		CFile file(temp.path + "load_index.dat", CFile::write);
		file.WriteUInt32(1);
		file.WriteUInt32(time(nullptr));
		file.WriteUInt32(count);
		for (uint32_t i = 1; i <= count; ++i) {
			file.WriteUInt128(CUInt128(i));
			file.WriteUInt32(time(nullptr) + 3600);
		}
	}
	// Repeated stops before adoption cancel/join the production worker. A new
	// worker must still load the full original index, without quarantine or saves.
	for (int cycle = 0; cycle < 10; ++cycle) {
		CIndexed stopped(temp.path, CUInt128(1u));
	}
	ASSERT_FALSE(wxFileExists(temp.path + "load_index.dat.bad"));
	ASSERT_FALSE(wxFileExists(temp.path + "key_index.dat"));
	{
		CFile original(temp.path + "load_index.dat");
		ASSERT_EQUALS(1u, original.ReadUInt32());
		original.ReadUInt32();
		ASSERT_EQUALS(count, original.ReadUInt32());
		ASSERT_EQUALS(uint64_t(12 + count * 20), original.GetLength());
	}
	{
		CIndexed index(temp.path, CUInt128(1u));
		ASSERT_EQUALS(0u, index.m_totalIndexLoad);
		ASSERT_TRUE(WaitForLoad(index));
		ASSERT_EQUALS(count, index.m_totalIndexLoad);
	}
	CIndexed reloaded(temp.path, CUInt128(1u));
	ASSERT_TRUE(WaitForLoad(reloaded));
	ASSERT_EQUALS(count, reloaded.m_totalIndexLoad);
}

TEST(IndexedLoad, PublisherDecoderHonorsCancellation)
{
	TempIndex temp;
	const wxString path = temp.path + "publisher.dat";
	{
		CFile file(path, CFile::write);
		DiskEntry entry;
		entry.WritePublishTrackingDataToFile(&file, true);
	}
	CFile file(path);
	const auto position = file.GetPosition();
	std::atomic<bool> cancel{ true };
	CKeyEntry entry(std::make_shared<CKeyEntry::PublishTracking>());
	bool cancelled = false;
	try {
		entry.ReadPublishTrackingDataFromFile(&file, true, &cancel);
	} catch (const std::runtime_error &) {
		cancelled = true;
	}
	ASSERT_TRUE(cancelled);
	ASSERT_EQUALS(position, file.GetPosition());
}

class CancellingPublisherFile : public CFile
{
	std::atomic<bool> &m_cancel;

public:
	CancellingPublisherFile(const wxString &path, std::atomic<bool> &cancel)
	: CFile(path)
	, m_cancel(cancel)
	{
	}
	void Read(void *buffer, size_t count) const override
	{
		CFile::Read(buffer, count);
		if (GetPosition() >= 20) {
			m_cancel.store(true);
		}
	}
};
TEST(IndexedLoad, CancellationStopsInsidePublisherListAndReleasesTracking)
{
	TempIndex temp;
	const wxString path = temp.path + "publishers.dat";
	{
		CFile file(path, CFile::write);
		file.WriteUInt16(0); // no AICH hashes
		file.WriteUInt32(0); // no names
		file.WriteUInt32(10000);
		for (uint32_t i = 0; i < 10000; ++i) {
			file.WriteUInt32(0x01020304 + i);
			file.WriteUInt32(time(nullptr));
			file.WriteUInt16(CKadAICHHashList::INVALID_INDEX);
		}
	}
	std::atomic<bool> cancel{ false };
	CancellingPublisherFile file(path, cancel);
	auto tracking = std::make_shared<CKeyEntry::PublishTracking>();
	{
		CKeyEntry entry(tracking);
		bool stopped = false;
		try {
			entry.ReadPublishTrackingDataFromFile(&file, true, &cancel);
		} catch (const std::runtime_error &) {
			stopped = true;
		}
		ASSERT_TRUE(stopped);
		ASSERT_EQUALS(uint64_t(20), file.GetPosition());
		ASSERT_EQUALS(size_t(1), tracking->size());
	}
	ASSERT_TRUE(tracking->empty());
}

TEST(IndexedLoad, FailedSavePreservesPreviousLoadIndex)
{
	TempIndex temp;
	{
		CFile file(temp.path + "load_index.dat", CFile::write);
		file.WriteUInt32(1);
		file.WriteUInt32(123);
		file.WriteUInt32(0);
	}
	{
		CIndexed index(temp.path, CUInt128(1u));
		ASSERT_TRUE(WaitForLoad(index));
		ASSERT_TRUE(index.AddLoad(CUInt128(2u), time(nullptr) + 3600));
		// Prevent creation of the staging file without touching the original.
		ASSERT_TRUE(wxMkdir(temp.path + "load_index.dat.new"));
	}
	ASSERT_TRUE(wxFileExists(temp.path + "key_index.dat"));
	ASSERT_TRUE(wxFileExists(temp.path + "src_index.dat"));
	CFile original(temp.path + "load_index.dat");
	ASSERT_EQUALS(uint64_t(12), original.GetLength());
	ASSERT_EQUALS(1u, original.ReadUInt32());
	ASSERT_EQUALS(123u, original.ReadUInt32());
	ASSERT_EQUALS(0u, original.ReadUInt32());
}

#ifdef __linux__
TEST(IndexedLoad, DiskFullDuringSavePreservesPreviousLoadIndex)
{
	TempIndex temp;
	{
		CFile file(temp.path + "load_index.dat", CFile::write);
		file.WriteUInt32(1);
		file.WriteUInt32(123);
		file.WriteUInt32(0);
	}
	{
		CIndexed index(temp.path, CUInt128(1u));
		ASSERT_TRUE(WaitForLoad(index));
		ASSERT_TRUE(index.AddLoad(CUInt128(2u), time(nullptr) + 3600));
		ASSERT_EQUALS(0, symlink("/dev/full", (temp.path + "load_index.dat.new").fn_str()));
	}
	ASSERT_FALSE(wxFileExists(temp.path + "load_index.dat.new"));
	ASSERT_TRUE(wxFileExists(temp.path + "key_index.dat"));
	ASSERT_TRUE(wxFileExists(temp.path + "src_index.dat"));
	CFile original(temp.path + "load_index.dat");
	ASSERT_EQUALS(uint64_t(12), original.GetLength());
	ASSERT_EQUALS(1u, original.ReadUInt32());
	ASSERT_EQUALS(123u, original.ReadUInt32());
	ASSERT_EQUALS(0u, original.ReadUInt32());
}
#endif

TEST(IndexedLoad, LargeKeywordAndSourceIndexesRoundTrip)
{
	TempIndex temp;
	constexpr uint32_t count = 10000;
	{
		CFile keys(temp.path + "key_index.dat", CFile::write);
		keys.WriteUInt32(4);
		keys.WriteUInt32(time(nullptr) + 3600);
		keys.WriteUInt128(CUInt128(1u));
		keys.WriteUInt32(count);
		CFile sources(temp.path + "src_index.dat", CFile::write);
		sources.WriteUInt32(2);
		sources.WriteUInt32(time(nullptr) + 3600);
		sources.WriteUInt32(count);
		DiskEntry entry;
		for (uint32_t i = 1; i <= count; ++i) {
			keys.WriteUInt128(CUInt128(i));
			keys.WriteUInt32(1);
			keys.WriteUInt128(CUInt128(i + count));
			keys.WriteUInt32(1);
			keys.WriteUInt32(time(nullptr) + 3600);
			entry.WritePublishTrackingDataToFile(&keys, true);
			entry.WriteTagList(&keys);
			sources.WriteUInt128(CUInt128(i));
			sources.WriteUInt32(1);
			sources.WriteUInt128(CUInt128(i + count));
			sources.WriteUInt32(1);
			sources.WriteUInt32(time(nullptr) + 3600);
			sources.WriteUInt8(3);
			sources.WriteTag(CTagVarInt(TAG_SOURCEIP, 0x01020304));
			sources.WriteTag(CTagVarInt(TAG_SOURCEPORT, 4662));
			sources.WriteTag(CTagVarInt(TAG_SOURCEUPORT, 4672));
		}
	}
	for (int cycle = 0; cycle < 2; ++cycle) {
		CIndexed index(temp.path, CUInt128(1u));
		// Outgoing keyword publishing continues and records its delays; incoming
		// publications wait for adoption.
		ASSERT_TRUE(index.SendStoreRequest(CUInt128(1u)));
		ASSERT_TRUE(index.AddLoad(CUInt128(count + 1), time(nullptr) + 3600));
		ASSERT_FALSE(index.SendStoreRequest(CUInt128(count + 1)));
		uint8_t load = 0;
		auto entry = std::unique_ptr<CKeyEntry>(index.CreateKeyEntry());
		ASSERT_FALSE(index.AddKeyword(CUInt128(count + 1), CUInt128(2u), entry.get(), load));
		ASSERT_EQUALS(0u, index.m_totalIndexKeyword);
		ASSERT_EQUALS(0u, index.m_totalIndexSource);
		ASSERT_TRUE(WaitForLoad(index));
		ASSERT_EQUALS(count, index.m_totalIndexKeyword);
		ASSERT_EQUALS(count, index.m_totalIndexSource);
		ASSERT_EQUALS(size_t(count), index.GetFileKeyCount());
		// The second cycle reads the same delay back from disk and merges it.
		ASSERT_EQUALS(1u, index.m_totalIndexLoad);
		ASSERT_FALSE(index.SendStoreRequest(CUInt128(count + 1)));
	}
}

TEST(IndexedLoad, KeywordsStopAtGlobalCap)
{
	TempIndex temp;
	CIndexed index(temp.path, CUInt128(1u));
	ASSERT_TRUE(WaitForLoad(index));
	const time_t now = time(nullptr);
	uint8_t load = 0;
	CKeyEntry *stored = nullptr;
	auto publish = [&](uint32_t keyword, uint32_t file, uint64_t size) {
		auto entry = std::unique_ptr<CKeyEntry>(index.CreateKeyEntry());
		entry->m_uIP = 0x01020304;
		entry->m_uSize = size;
		entry->m_tLifeTime = now + 3600;
		entry->SetFileName("fixture.bin");
		entry->AddTag(new CTagString(TAG_FILETYPE, "Program"), 0);
		load = 0;
		if (!index.AddKeyword(CUInt128(keyword), CUInt128(file), entry.get(), load)) {
			return false;
		}
		stored = entry.release();
		return true;
	};
	// Filling the index for real would take over 150 MB, so the counter stands in for it.
	index.m_totalIndexKeyword = 60001; // past the old cap
	ASSERT_TRUE(publish(3, 2, 123));
	index.m_totalIndexKeyword = KADEMLIAMAXENTRIES - 1;
	ASSERT_TRUE(publish(4, 2, 123));
	CKeyEntry *const expiring = stored;
	ASSERT_EQUALS(uint32_t(KADEMLIAMAXENTRIES), index.m_totalIndexKeyword);

	ASSERT_FALSE(publish(5, 2, 123)); // new keyword
	ASSERT_EQUALS(100u, unsigned(load));
	ASSERT_FALSE(publish(3, 6, 123)); // new file
	ASSERT_EQUALS(100u, unsigned(load));
	ASSERT_FALSE(publish(3, 2, 124)); // new size
	ASSERT_EQUALS(100u, unsigned(load));
	ASSERT_EQUALS(size_t(2), index.GetFileKeyCount());

	ASSERT_TRUE(publish(3, 2, 123));
	ASSERT_EQUALS(0u, unsigned(load));
	ASSERT_EQUALS(uint32_t(KADEMLIAMAXENTRIES), index.m_totalIndexKeyword);

	expiring->m_tLifeTime = now - 1;
	index.Expire(now);
	// Expire() counts the real entries, so add the pretended ones again: one place is free.
	ASSERT_EQUALS(1u, index.m_totalIndexKeyword);
	index.m_totalIndexKeyword += KADEMLIAMAXENTRIES - 2;
	ASSERT_TRUE(publish(5, 2, 123));
	ASSERT_FALSE(publish(7, 2, 123));
	ASSERT_EQUALS(100u, unsigned(load));
}

// A keyword entry as key_index.dat holds it, so the tests can save what this build would not.
struct SavedKeyword
{
	std::vector<wxString> names;
	std::vector<std::shared_ptr<CTag>> tags;

	std::vector<const CTag *> Find(const wxString &name) const
	{
		std::vector<const CTag *> found;
		for (const auto &tag : tags) {
			if (tag->GetName() == name) {
				found.push_back(tag.get());
			}
		}
		return found;
	}
	size_t Count(const wxString &name) const { return Find(name).size(); }
};
using SavedKeywords = std::map<uint32_t, SavedKeyword>;

static SavedKeyword NamedKeyword(const wxString &name)
{
	return { { name },
		{ std::make_shared<CTagString>(TAG_FILENAME, name),
			std::make_shared<CTagVarInt>(TAG_FILESIZE, 123) } };
}

static void SaveKeywords(const wxString &path, const SavedKeywords &keywords)
{
	CFile file(path + "key_index.dat", CFile::write);
	file.WriteUInt32(3);
	file.WriteUInt32(time(nullptr) + 3600);
	file.WriteUInt128(CUInt128(1u));
	file.WriteUInt32(keywords.size());
	for (const auto &keyword : keywords) {
		file.WriteUInt128(CUInt128(keyword.first));
		file.WriteUInt32(1);
		file.WriteUInt128(CUInt128(2u));
		file.WriteUInt32(1);
		file.WriteUInt32(time(nullptr) + 3600);
		file.WriteUInt32(keyword.second.names.size());
		for (const wxString &name : keyword.second.names) {
			file.WriteString(name, utf8strRaw, 2);
			file.WriteUInt32(1);
		}
		file.WriteUInt32(1);
		file.WriteUInt32(0x01020304);
		file.WriteUInt32(time(nullptr));
		file.WriteUInt8(keyword.second.tags.size());
		for (const auto &tag : keyword.second.tags) {
			file.WriteTag(*tag);
		}
	}
}

static SavedKeywords ReadKeywords(const wxString &path)
{
	SavedKeywords saved;
	CFile file(path + "key_index.dat");
	const uint32_t version = file.ReadUInt32();
	file.ReadUInt32();
	file.ReadUInt128();
	for (uint32_t keys = file.ReadUInt32(); keys; keys--) {
		SavedKeyword &keyword = saved[file.ReadUInt128().Get32BitChunk(3)];
		file.ReadUInt32();
		file.ReadUInt128();
		file.ReadUInt32();
		file.ReadUInt32();
		if (version >= 4) {
			file.ReadUInt16();
		}
		for (uint32_t names = file.ReadUInt32(); names; names--) {
			keyword.names.emplace_back(file.ReadString(true, 2));
			file.ReadUInt32();
		}
		for (uint32_t publishers = file.ReadUInt32(); publishers; publishers--) {
			file.ReadUInt64();
			if (version >= 4) {
				file.ReadUInt16();
			}
		}
		for (uint32_t tags = file.ReadUInt8(); tags; tags--) {
			keyword.tags.emplace_back(file.ReadTag(true));
		}
	}
	return saved;
}

// Loads the saved keywords into an index and returns what it saves again.
static SavedKeywords ReloadKeywords(const SavedKeywords &keywords)
{
	TempIndex temp;
	SaveKeywords(temp.path, keywords);
	{
		CIndexed index(temp.path, CUInt128(1u));
		if (!WaitForLoad(index)) {
			return {};
		}
	}
	return ReadKeywords(temp.path);
}

TEST(IndexedLoad, SavedKeywordNamesAreLimited)
{
	const wxString longest = wxString(wxT('n'), 768);
	const wxString tooLong = longest + "n";
	SavedKeyword mixed = NamedKeyword(tooLong);
	mixed.names.emplace_back("kept.bin");
	const SavedKeywords saved = ReloadKeywords({ { 10u, NamedKeyword(longest) },
		{ 11u, NamedKeyword(tooLong) },
		{ 12u, mixed },
		{ 13u, NamedKeyword("after.bin") } });
	ASSERT_EQUALS(size_t(3), saved.size());
	ASSERT_EQUALS(size_t(0), saved.count(11u));
	ASSERT_EQUALS(longest, saved.at(10u).names.at(0));
	ASSERT_EQUALS(size_t(1), saved.at(12u).names.size());
	ASSERT_EQUALS(wxString("kept.bin"), saved.at(12u).names.at(0));
	ASSERT_EQUALS(wxString("after.bin"), saved.at(13u).names.at(0));
}

// Names of 768 characters, the most that one can have. Five of them fit in one entry.
static std::vector<wxString> LongestNames(size_t count)
{
	std::vector<wxString> names;
	for (size_t i = 0; i < count; ++i) {
		names.emplace_back(static_cast<wxChar>(wxT('a') + i), 768);
	}
	return names;
}

TEST(IndexedLoad, SavedKeywordNamesAreLimitedTogether)
{
	const std::vector<wxString> five = LongestNames(5);
	SavedKeyword six = NamedKeyword(five[0]);
	six.names = LongestNames(6);
	SavedKeyword atLimit = NamedKeyword(five[0]);
	const wxString fits = wxString(wxT('z'), 256); // 4,096 characters with the five
	atLimit.names = five;
	atLimit.names.insert(atLimit.names.end(), { fits + "z", fits });
	const SavedKeywords saved = ReloadKeywords({ { 10u, six }, { 11u, atLimit } });
	ASSERT_EQUALS(size_t(2), saved.size());
	ASSERT_TRUE(saved.at(10u).names == five);
	ASSERT_EQUALS(size_t(6), saved.at(11u).names.size());
	ASSERT_EQUALS(fits, saved.at(11u).names.back());
}

TEST(IndexedLoad, RefreshedKeywordNamesAreLimitedTogether)
{
	TempIndex temp;
	{
		CIndexed index(temp.path, CUInt128(1u));
		ASSERT_TRUE(WaitForLoad(index));
		for (const wxString &name : LongestNames(6)) {
			auto entry = std::unique_ptr<CKeyEntry>(index.CreateKeyEntry());
			entry->m_uIP = 0x01020304;
			entry->m_uSize = 123;
			entry->m_tLifeTime = time(nullptr) + 3600;
			entry->SetFileName(name);
			uint8_t load = 0;
			ASSERT_TRUE(index.AddKeyword(CUInt128(10u), CUInt128(2u), entry.get(), load));
			entry.release();
		}
		ASSERT_EQUALS(1u, index.m_totalIndexKeyword);
	}
	ASSERT_TRUE(ReadKeywords(temp.path).at(10u).names == LongestNames(5));
}

TEST(IndexedLoad, SavedKeywordWithWrongAddressTagTypeKeepsTheIndex)
{
	SavedKeywords keywords{ { 10u, NamedKeyword("before.bin") }, { 14u, NamedKeyword("after.bin") } };
	uint32_t key = 11;
	for (const wxString &name :
		{ wxString(TAG_SOURCEIP), wxString(TAG_SOURCEPORT), wxString(TAG_SOURCEUPORT) }) {
		keywords[key] = NamedKeyword("odd.bin");
		keywords[key++].tags.push_back(std::make_shared<CTagString>(name, "text"));
	}
	ASSERT_EQUALS(size_t(5), ReloadKeywords(keywords).size());
}

TEST(IndexedLoad, SavedKnownKeywordTagsAreLimited)
{
	const wxString texts[] = { TAG_FILETYPE,
		TAG_FILEFORMAT,
		TAG_MEDIA_ARTIST,
		TAG_MEDIA_ALBUM,
		TAG_MEDIA_TITLE,
		TAG_MEDIA_CODEC };
	const wxString numbers[] = { TAG_SOURCES, TAG_MEDIA_LENGTH, TAG_MEDIA_BITRATE };
	const wxString longest = wxString(wxT('t'), 128);
	SavedKeyword atLimit = NamedKeyword("limit.bin");
	SavedKeyword over = NamedKeyword("over.bin");
	SavedKeyword repeated = NamedKeyword("repeated.bin");
	for (const wxString &name : texts) {
		atLimit.tags.push_back(std::make_shared<CTagString>(name, longest));
		over.tags.push_back(std::make_shared<CTagString>(name, longest + "t"));
		repeated.tags.push_back(std::make_shared<CTagVarInt>(name, 1));
		repeated.tags.push_back(std::make_shared<CTagString>(name, "first"));
		repeated.tags.push_back(std::make_shared<CTagString>(name, "second"));
	}
	for (const wxString &name : numbers) {
		atLimit.tags.push_back(std::make_shared<CTagInt64>(name, 7));
		over.tags.push_back(std::make_shared<CTagString>(name, "7"));
		repeated.tags.push_back(std::make_shared<CTagString>(name, "text"));
		repeated.tags.push_back(std::make_shared<CTagVarInt>(name, 1));
		repeated.tags.push_back(std::make_shared<CTagVarInt>(name, 2));
	}
	const SavedKeywords saved = ReloadKeywords({ { 10u, atLimit }, { 11u, over }, { 12u, repeated } });
	ASSERT_EQUALS(size_t(3), saved.size());
	for (const wxString &name : texts) {
		ASSERT_EQUALS(size_t(1), saved.at(10u).Count(name));
		ASSERT_EQUALS(longest, saved.at(10u).Find(name).at(0)->GetStr());
		ASSERT_EQUALS(size_t(0), saved.at(11u).Count(name));
		ASSERT_EQUALS(size_t(1), saved.at(12u).Count(name));
		ASSERT_EQUALS(wxString("first"), saved.at(12u).Find(name).at(0)->GetStr());
	}
	for (const wxString &name : numbers) {
		ASSERT_EQUALS(size_t(1), saved.at(10u).Count(name));
		ASSERT_EQUALS(uint64_t(7), saved.at(10u).Find(name).at(0)->GetInt());
		ASSERT_EQUALS(size_t(0), saved.at(11u).Count(name));
		ASSERT_EQUALS(size_t(1), saved.at(12u).Count(name));
		ASSERT_EQUALS(uint64_t(1), saved.at(12u).Find(name).at(0)->GetInt());
	}
}

TEST(IndexedLoad, SavedUnknownKeywordTagsAreLimited)
{
	// A string tag takes 5 bytes besides its name and text.
	const auto text = [](const wxString &name, size_t bytes) {
		return std::make_shared<CTagString>(name, wxString(wxT('x'), bytes - 5 - name.length()));
	};
	SavedKeyword atLimit = NamedKeyword("limit.bin");
	atLimit.tags.insert(atLimit.tags.end(), { text("xa", 200), text("xb", 56) });
	SavedKeyword over = NamedKeyword("over.bin");
	over.tags.insert(over.tags.end(),
		{ text("xa", 200),
			text("xb", 57),
			text("xc", 10),
			std::make_shared<CTagString>(TAG_FILETYPE, "Program") });
	// Each counts as at least 32 bytes, so eight fit.
	SavedKeyword small = NamedKeyword("small.bin");
	for (const char *name : { "a", "b", "c", "d", "e", "f", "g", "h", "i" }) {
		small.tags.push_back(std::make_shared<CTagVarInt>(name, 1));
	}
	const SavedKeywords saved = ReloadKeywords({ { 10u, atLimit }, { 11u, over }, { 12u, small } });
	ASSERT_EQUALS(size_t(3), saved.size());
	ASSERT_EQUALS(size_t(2 + 8), saved.at(12u).tags.size()); // with the name and the size
	ASSERT_EQUALS(size_t(0), saved.at(12u).Count("i"));
	ASSERT_EQUALS(size_t(1), saved.at(10u).Count("xa"));
	ASSERT_EQUALS(size_t(1), saved.at(10u).Count("xb"));
	ASSERT_EQUALS(size_t(1), saved.at(11u).Count("xa"));
	ASSERT_EQUALS(size_t(0), saved.at(11u).Count("xb"));
	ASSERT_EQUALS(size_t(0), saved.at(11u).Count("xc"));
	ASSERT_EQUALS(size_t(1), saved.at(11u).Count(TAG_FILETYPE));
}

TEST(IndexedLoad, CorruptPartDoesNotDiscardHealthyParts)
{
	for (bool truncated : { false, true }) {
		for (const wxString bad : { wxString("load_index.dat"),
			     wxString("key_index.dat"),
			     wxString("src_index.dat") }) {
			TempIndex temp;
			{
				CIndexed seed(temp.path, CUInt128(1u));
				ASSERT_TRUE(WaitForLoad(seed));
				ASSERT_TRUE(seed.AddLoad(CUInt128(2u), time(nullptr) + 3600));
				uint8_t load = 0;
				auto key = std::unique_ptr<CKeyEntry>(seed.CreateKeyEntry());
				key->m_tLifeTime = time(nullptr) + 3600;
				key->m_uSize = 123;
				key->m_uIP = 0x01020304;
				key->SetFileName("healthy.bin");
				key->AddTag(new CTagString(TAG_FILETYPE, "Program"), 0);
				ASSERT_TRUE(seed.AddKeyword(CUInt128(2u), CUInt128(3u), key.get(), load));
				key.release();
				auto source = std::make_unique<CEntry>();
				source->m_tLifeTime = time(nullptr) + 3600;
				source->m_bSource = true;
				source->m_uIP = 0x01020304;
				source->m_uTCPport = 4662;
				source->m_uUDPport = 4672;
				source->AddTag(new CTagVarInt(TAG_SOURCEIP, source->m_uIP), 0);
				source->AddTag(new CTagVarInt(TAG_SOURCEPORT, source->m_uTCPport), 0);
				source->AddTag(new CTagVarInt(TAG_SOURCEUPORT, source->m_uUDPport), 0);
				ASSERT_TRUE(seed.AddSources(CUInt128(2u), CUInt128(3u), source.get(), load));
				source.release();
			}
			{
				CFile file(temp.path + bad, truncated ? CFile::read_write : CFile::write);
				if (truncated) {
					// Announce a second key after the first complete entry: the loader
					// must clear the inserted entry and its publisher counts on EOF.
					file.Seek(bad == "key_index.dat" ? 24 : 8);
					file.WriteUInt32(2);
				} else {
					file.WriteUInt32(99);
				}
			}
			{
				CIndexed index(temp.path, CUInt128(1u));
				ASSERT_TRUE(WaitForLoad(index));
				ASSERT_EQUALS(bad == "key_index.dat" ? 0u : 1u, index.m_totalIndexKeyword);
				ASSERT_EQUALS(bad == "src_index.dat" ? 0u : 1u, index.m_totalIndexSource);
				ASSERT_EQUALS(bad == "load_index.dat" ? 0u : 1u, index.m_totalIndexLoad);
				ASSERT_TRUE(wxFileExists(temp.path + bad + ".bad"));
				ASSERT_TRUE(index.AddLoad(CUInt128(4u), time(nullptr) + 3600));
				ASSERT_TRUE(index.SendStoreRequest(CUInt128(5u)));
			}
			CIndexed reloaded(temp.path, CUInt128(1u));
			ASSERT_TRUE(WaitForLoad(reloaded));
			ASSERT_EQUALS(bad == "load_index.dat" ? 1u : 2u, reloaded.m_totalIndexLoad);
		}
	}
}

TEST(IndexedLoad, PublishDelaysRecordedWhileLoadingAreKept)
{
	TempIndex temp;
	const uint32_t now = time(nullptr);
	{
		CFile file(temp.path + "load_index.dat", CFile::write);
		file.WriteUInt32(1);
		file.WriteUInt32(now);
		file.WriteUInt32(2);
		file.WriteUInt128(CUInt128(2u));
		file.WriteUInt32(now + 3600);
		file.WriteUInt128(CUInt128(4u));
		file.WriteUInt32(now + 3600);
	}
	{
		CIndexed index(temp.path, CUInt128(1u));
		// Our own publishes end while the worker reads: one new delay, one that extends a
		// saved delay, and one shorter than the saved delay, which must not cut it.
		ASSERT_TRUE(index.AddLoad(CUInt128(2u), now + 7200));
		ASSERT_TRUE(index.AddLoad(CUInt128(3u), now + 3600));
		ASSERT_TRUE(index.AddLoad(CUInt128(4u), now + 600));
		ASSERT_FALSE(index.SendStoreRequest(CUInt128(3u)));
		ASSERT_TRUE(WaitForLoad(index));
		ASSERT_EQUALS(3u, index.m_totalIndexLoad);
		for (uint32_t key : { 2u, 3u, 4u }) {
			ASSERT_FALSE(index.SendStoreRequest(CUInt128(key)));
		}
	}
	CFile saved(temp.path + "load_index.dat");
	ASSERT_EQUALS(1u, saved.ReadUInt32());
	saved.ReadUInt32();
	ASSERT_EQUALS(3u, saved.ReadUInt32());
	for (const auto &expected : { std::make_pair(2u, now + 7200),
		     std::make_pair(3u, now + 3600),
		     std::make_pair(4u, now + 3600) }) {
		ASSERT_TRUE(saved.ReadUInt128() == CUInt128(expected.first));
		ASSERT_EQUALS(expected.second, saved.ReadUInt32());
	}
}

TEST(IndexedLoad, PartialLoadMapIsClearedOnError)
{
	TempIndex temp;
	{
		CFile file(temp.path + "load_index.dat", CFile::write);
		file.WriteUInt32(1);
		file.WriteUInt32(time(nullptr));
		file.WriteUInt32(2);
		file.WriteUInt128(CUInt128(2u));
		file.WriteUInt32(time(nullptr) + 3600);
		// Truncated after a complete entry was inserted into the worker map.
	}
	CIndexed index(temp.path, CUInt128(1u));
	ASSERT_TRUE(WaitForLoad(index));
	ASSERT_EQUALS(0u, index.m_totalIndexLoad);
	ASSERT_TRUE(index.SendStoreRequest(CUInt128(2u)));
}

TEST(IndexedLoad, FailedQuarantinePreservesOriginalButAllowsNewEntries)
{
	TempIndex temp;
	{
		CFile file(temp.path + "key_index.dat", CFile::write);
		file.WriteUInt32(99);
	}
	// An existing directory prevents renaming to .bad.
	ASSERT_TRUE(wxMkdir(temp.path + "key_index.dat.bad"));
	{
		CIndexed index(temp.path, CUInt128(1u));
		ASSERT_TRUE(WaitForLoad(index));
		ASSERT_TRUE(index.AddLoad(CUInt128(2u), time(nullptr) + 3600));
	}
	CFile original(temp.path + "key_index.dat");
	ASSERT_EQUALS(uint64_t(4), original.GetLength());
	ASSERT_EQUALS(99u, original.ReadUInt32());
	ASSERT_TRUE(wxFileExists(temp.path + "load_index.dat"));
}

TEST(IndexedLoad, StopBeforeAdoptionDoesNotQuarantineCorruption)
{
	TempIndex temp;
	{
		CFile file(temp.path + "key_index.dat", CFile::write);
		file.WriteUInt32(99);
	}
	{
		CIndexed index(temp.path, CUInt128(1u));
		// Even if the worker finishes first, only adoption can touch disk.
	}
	ASSERT_FALSE(wxFileExists(temp.path + "key_index.dat.bad"));
	CFile original(temp.path + "key_index.dat");
	ASSERT_EQUALS(uint64_t(4), original.GetLength());
	ASSERT_EQUALS(99u, original.ReadUInt32());
}

static CEntry *NoteEntry(uint32_t ip, time_t lifetime)
{
	CEntry *entry = new CEntry();
	entry->m_uIP = ip;
	entry->m_uUDPport = 4672;
	entry->m_tLifeTime = lifetime;
	entry->AddTag(new CTagString(TAG_DESCRIPTION, "note"), ip);
	return entry;
}

TEST(IndexedLoad, NotesExpire)
{
	TempIndex temp;
	CIndexed index(temp.path, CUInt128(1u));
	ASSERT_TRUE(WaitForLoad(index));
	uint8_t load = 0;
	const time_t now = time(nullptr);
	// AddNotes refuses an entry that has already expired, so this one ages out after insertion.
	CEntry *stale = NoteEntry(0x01020304, now + 1);
	ASSERT_TRUE(index.AddNotes(CUInt128(2u), CUInt128(3u), stale, load));
	stale->m_tLifeTime = now - 1;
	ASSERT_TRUE(index.AddNotes(CUInt128(4u), CUInt128(5u), NoteEntry(0x01020305, now + 3600), load));
	ASSERT_EQUALS(2u, index.m_totalIndexNotes);
	index.Expire(now);
	ASSERT_EQUALS(1u, index.m_totalIndexNotes);
	CEntry *expired = NoteEntry(0x01020306, now - 1);
	ASSERT_FALSE(index.AddNotes(CUInt128(6u), CUInt128(7u), expired, load));
	delete expired;
}

TEST(IndexedLoad, NotesStopAtGlobalCap)
{
	TempIndex temp;
	CIndexed index(temp.path, CUInt128(1u));
	ASSERT_TRUE(WaitForLoad(index));
	uint8_t load = 0;
	const time_t lifetime = time(nullptr) + 3600;
	for (uint32_t i = 0; i < KADEMLIAMAXNOTES; ++i) {
		ASSERT_TRUE(index.AddNotes(CUInt128(i + 10), CUInt128(1u), NoteEntry(i + 1, lifetime), load));
	}
	ASSERT_EQUALS(uint32_t(KADEMLIAMAXNOTES), index.m_totalIndexNotes);
	CEntry *refused = NoteEntry(0x7f000001, lifetime);
	ASSERT_FALSE(index.AddNotes(CUInt128(9u), CUInt128(1u), refused, load));
	ASSERT_EQUALS(100u, unsigned(load));
	delete refused;
	// A publisher refreshing its own note still gets through.
	ASSERT_TRUE(index.AddNotes(CUInt128(10u), CUInt128(1u), NoteEntry(1, lifetime), load));
	ASSERT_EQUALS(uint32_t(KADEMLIAMAXNOTES), index.m_totalIndexNotes);
}

static CEntry *SourceEntry(uint32_t ip, time_t lifetime, uint32_t extraTagBytes)
{
	CEntry *entry = new CEntry();
	entry->m_uIP = ip;
	entry->m_uTCPport = 4662;
	entry->m_uUDPport = 4672;
	entry->m_tLifeTime = lifetime;
	entry->m_extraTagBytes = extraTagBytes;
	entry->AddTag(new CTagVarInt(TAG_SOURCETYPE, 1), ip);
	return entry;
}

TEST(IndexedLoad, ExtraTagBytesAreCountedAndRecounted)
{
	TempIndex temp;
	CIndexed index(temp.path, CUInt128(1u));
	ASSERT_TRUE(WaitForLoad(index));
	uint8_t load = 0;
	const time_t now = time(nullptr);
	CEntry *stale = SourceEntry(0x01020304, now + 1, 1000);
	ASSERT_TRUE(index.AddSources(CUInt128(2u), CUInt128(3u), stale, load));
	ASSERT_TRUE(
		index.AddSources(CUInt128(4u), CUInt128(5u), SourceEntry(0x01020305, now + 3600, 500), load));
	ASSERT_EQUALS(1500u, index.GetExtraTagBytes());
	ASSERT_TRUE(index.HasRoomForExtraTags(KADEMLIAMAXEXTRATAGBYTES - 1500));
	ASSERT_FALSE(index.HasRoomForExtraTags(KADEMLIAMAXEXTRATAGBYTES - 1499));
	stale->m_tLifeTime = now - 1;
	index.Expire(now);
	ASSERT_EQUALS(500u, index.GetExtraTagBytes());
}
