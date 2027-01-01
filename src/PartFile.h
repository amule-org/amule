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

#ifndef PARTFILE_H
#define PARTFILE_H

#include "KnownFile.h"     // Needed for CKnownFile
#include "FileAutoClose.h" // Needed for CFileAutoClose
#include "WriteBufferBudget.h"
#include "FileArea.h" // Needed for CFileArea (PartFileBufferedData)
#include <array>      // Needed for std::array (m_ecTickState)
#include <atomic>     // Needed for std::atomic (m_iWrites, flushed)
#include <map>        // Needed for std::multimap (m_BufferedData_list)
#include <memory>     // Needed for std::shared_ptr (m_metSave)
#include <mutex>      // Needed for std::mutex (m_hpartfileMutex)
#include <set>        // Needed for std::set (m_aichWaitingParts)

#include "OtherStructs.h"   // Needed for Requested_Block_Struct
#include "DeadSourceList.h" // Needed for CDeadSourceList
#include "GapList.h"
#include <vector>

class CSearchFile;
class CMemFile;
class CFileDataIO;
class CED2KFileLink;
class CNetworkAddress;
namespace ExtSX
{
struct SRecord;
}
struct CPartMetGen;

// #define BUFFER_SIZE_LIMIT	500000 // Max bytes before forcing a flush
#define BUFFER_TIME_LIMIT 60000 // Max milliseconds before forcing a flush

// eMule and aMule used to build incompatible backup files: aMule wrote ".BAK", eMule ".bak".
#define PARTMET_BAK_EXT ".bak"

enum EPartFileFormat
{
	PMT_UNKNOWN = 0,
	PMT_DEFAULTOLD,
	PMT_SPLITTED,
	PMT_NEWOLD,
	PMT_SHAREAZA,
	PMT_BADFORMAT
};

class SourcenameItem
{
public:
	wxString name;
	int count;

public:
	SourcenameItem(const wxString &n = EmptyString, int c = 0)
	: name(n)
	, count(c)
	{
	}
};

typedef std::map<uint32, SourcenameItem> SourcenameItemMap;

class PartFileBufferedData
{
public:
	WriteBufferBudget::Credit writeCredit;
	CFileArea area;                // File area to be written
	uint64 start;                  // This is the start offset of the data
	uint64 end;                    // This is the end offset of the data
	Requested_Block_Struct *block; // This is the requested block that this data relates to
	// eMule ref: 0=ready 1=pending 2=error 3=written. Atomic: the write thread publishes the
	// result, and the main thread frees the area once it reads PB_WRITTEN.
	std::atomic<uint8> flushed;

	PartFileBufferedData(CFileAutoClose &file,
		uint8_t *data,
		uint64 _start,
		uint64 _end,
		Requested_Block_Struct *_block,
		WriteBufferBudget::Credit credit)
	: writeCredit(std::move(credit))
	, start(_start)
	, end(_end)
	, block(_block)
	, flushed(0)
	{
		area.StartWriteAt(file, start, end - start + 1);
		memcpy(area.GetBuffer(), data, end - start + 1);
	}
};

class CPartFile : public CKnownFile
{
	friend class CPartFileWriteThread;
	friend class CPartFileHashThread;
	friend class CUploadDiskIOThread;
	friend struct ReadRequest_Struct; // releases a worker-owned upload read pin

public:
	typedef std::list<Requested_Block_Struct *> CReqBlockPtrList;

	CPartFile();
#ifdef CLIENT_GUI
	CPartFile(const CEC_PartFile_Tag *tag);
#else
	virtual void SetFileName(const CPath &filename);
#endif
	CPartFile(CSearchFile *searchresult); // used when downloading a new file
	CPartFile(const CED2KFileLink *fileLink);
	virtual ~CPartFile();

	virtual bool LoadFromFile(const CFileDataIO *WXUNUSED(file)) { return false; }
	bool WriteToFile(CFileDataIO *WXUNUSED(file)) { return false; }

	// virtual functions for CKnownFile and CPartFile:
	bool IsPartFile() const { return status != PS_COMPLETE; }  // true if not completed
	bool IsCompleted() const { return status == PS_COMPLETE; } // true if completed
	bool IsCPartFile() const { return true; }                  // true if it's a CPartFile

	uint32 Process(uint8 m_icounter);
	uint8 LoadPartFile(const CPath &in_directory,
		const CPath &filename,
		bool from_backup = false,
		bool getsizeonly = false);
	// Writes the .part.met on CPartMetWriter, or before returning if @a now.
	bool SavePartFile(bool now = false);
	const std::shared_ptr<class CPartMetSaveSlot> &GetMetSave() const { return m_metSave; }

	// Mark/clear the in-memory dirty state of the .part.met file. See m_metGen in the private
	// section for the contract.
	void MarkMetDirty() { ++m_metGen; }
	void ClearMetDirty() { m_metSavedGen = m_metGen.load(); }

	// Soft-dirty state for upload-stat counters (AllTimeRequests, AllTimeAccepts,
	// AllTimeTransferred), marked by CFileStatistic so a popular sharer does not re-dirty the
	// partfile on every served chunk. See m_statsGen.
	void MarkStatsDirty() { ++m_statsGen; }
	void ClearStatsDirty() { m_statsSavedGen = m_statsGen.load(); }
	//! result is NULL if the file could not be read.
	void PartFileHashFinished(CKnownFile *result);
	bool HashSinglePart(uint16 partnumber); // true = ok , false = corrupted

	bool CheckShowItemInGivenCat(int inCategory);

	bool IsComplete(uint64 start, uint64 end) { return m_gaplist.IsComplete(start, end); }
	bool IsComplete(uint16 part) { return m_gaplist.IsComplete(part); }

	void UpdateCompletedInfos();

	bool GetNextRequestedBlock(CUpDownClient *sender,
		std::vector<Requested_Block_Struct *> &toadd,
		uint16 &count,
		bool *writeLimited = nullptr);
#ifndef CLIENT_GUI
	// Not 'override': no other override in this class is marked, and Clang builds error out on
	// the mix (-Werror=inconsistent-missing-override).
	virtual void WritePartStatus(CMemFile *file);
#endif
	void WriteCompleteSourcesCount(CMemFile *file);
	static bool CanAddSource(uint32 userid,
		uint16 port,
		uint32 serverip,
		uint16 serverport,
		uint8 *pdebug_lowiddropped = NULL,
		bool ed2kID = true,
		bool keepLowIdSource = false);
	// ownIPv6: every IPv6 this server session advertised, if any; only then may sentinel records
	// appear. Server UDP answers never carry one: aMule's server UDP is IPv4 only.
	void AddSources(CMemFile &sources,
		uint32 serverip,
		uint16 serverport,
		unsigned origin,
		bool bWithObfuscationAndHash,
		const std::vector<CNetworkAddress> *ownIPv6 = nullptr);
#ifdef CLIENT_GUI
	uint8 GetStatus() const { return status; }
	uint8 GetStatus(bool /*ignorepause = false*/) const { return status; }
#else
	uint8 GetStatus(bool ignorepause = false) const;
#endif
	virtual void UpdatePartsInfo();
	const CPath &GetPartMetFileName() const { return m_partmetfilename; }

	/// Tells CreatePartFile that the number of this .part.met is free again.
	static void ReleasePartMetNumber(const CPath &partMet);

	/// Cached partmet basename (filename without the `.met` extension). Used by EC
	/// GET_SHARED_FILES / GET_UPDATE for a partfile's EC_TAG_KNOWNFILE_FILENAME tag -- that
	/// path went through `CFormat("%s") % GetPartMetFileName().RemoveExt()` on every call,
	/// allocating a CPath (two wxStrings via DeepCopy) plus a CFormat round-trip per file per
	/// EC cycle. The basename never changes after the partfile is created, so this is a
	/// populate-once cache.
	const wxString &GetCachedPartMetBasename() const;
	uint16 GetPartMetNumber() const;
	uint64 GetTransferred() const { return transferred; }
	const CPath &GetFullName() const { return m_fullname; }
	// Smoothed rate retained for the time-remaining estimate.
	float GetKBpsDown() const { return kBpsDown; }
	uint32 GetDisplayDownloadRate() const
	{
#ifdef CLIENT_GUI
		return m_kbpsDown;
#else
		return m_displayDownloadRate;
#endif
	}
	float GetDisplayKBpsDown() const { return static_cast<float>(GetDisplayDownloadRate()) / 1024.0f; }
	double GetPercentCompleted() const { return percentcompleted; }

#ifndef CLIENT_GUI
	uint16 GetSourceCount() const { return (uint16)m_SrcList.size(); }
	uint16 GetSrcA4AFCount() const { return (uint16)m_A4AFsrclist.size(); }
#else
	uint16 m_source_count, m_a4af_source_count;
	uint16 GetSourceCount() const { return m_source_count; }
	uint16 GetSrcA4AFCount() const { return m_a4af_source_count; }
#endif
	uint16 GetTransferingSrcCount() const { return transferingsrc; }
	uint16 GetNotCurrentSourcesCount() const { return m_notCurrentSources; };
	uint16 GetValidSourcesCount() const { return m_validSources; };

	uint64 GetNeededSpace();

	virtual wxString GetFeedback() const;

	wxString getPartfileStatus() const; //<<--9/21/02
	sint32 getTimeRemaining() const;    //<<--9/21/02
	time_t lastseencomplete;
	int getPartfileStatusRang() const;

	// Barry - Added as replacement for BlockReceived to buffer data before writing to disk
	uint32 WriteToBuffer(uint32 transize,
		uint8_t *data,
		uint64 start,
		uint64 end,
		Requested_Block_Struct *block,
		const CUpDownClient *client);
	void FlushBuffer(bool fromAICHRecoveryDataAvailable = false);

	// True when m_aChangedPart has dirty entries and the write thread is idle. CDownloadQueue
	// uses this to drive FlushBuffer for paused or insufficient files, which Process() does not
	// run for.
	bool HasPendingHashWork() const;

	// Called from CamuleApp's wxEVT_PARTFILE_HASH_RESULT handler when CPartFileHashThread
	// reports a HashSinglePart result for this file. Runs the Phase 3 success/failure logic:
	// AICH recovery on a bad part, SafeAddKFile on a good complete one.
	void OnAsyncHashComplete(uint16 partNumber, bool ok, bool fromAICHRecoveryDataAvailable);

	// Barry - Added to prevent list containing deleted blocks on shutdown
	void RemoveAllRequestedBlocks(void);

	void RemoveBlockFromList(uint64 start, uint64 end);
	void RemoveAllSources(bool bTryToSwap);
	void Delete();
	void StopFile(bool bCancel = false);
	void PauseFile(bool bInsufficient = false);
	void ResumeFile();

	virtual CPacket *CreateSrcInfoPacket(
		const CUpDownClient *forClient, uint8 byRequestedVersion, uint16 nRequestedOptions);
	void AddClientSources(CMemFile *sources,
		unsigned nSourceFrom,
		uint8 uClientSXVersion,
		bool bSourceExchange2,
		const CUpDownClient *pClient = NULL);

	bool PreviewAvailable();
	uint16 GetAvailablePartCount() const { return m_availablePartsCount; }
	uint64 GetLastAnsweredTime() const { return m_ClientSrcAnswered; }
	void SetLastAnsweredTime();
	void SetLastAnsweredTimeTimeout();
	uint64 GetLostDueToCorruption() const { return m_iLostDueToCorruption; }
	uint64 GetGainDueToCompression() const { return m_iGainDueToCompression; }
	uint32 TotalPacketsSavedDueToICH() const { return m_iTotalPacketsSavedDueToICH; }
	bool IsStopped() const { return m_stopped; }
	bool IsPaused() const { return m_paused; }
	void UpdateFileRatingCommentAvail();

	int GetCommonFilePenalty();
	void UpdateDisplayedInfo(bool force = false, bool deferGUI = false);

	uint32 GetCategory() const { return m_category; }
	void SetCategory(uint32 cat);
	void RemoveCategory(uint32 cat);

	void SetDownPriority(uint8 newDownPriority, bool bSave = true, bool bRefresh = true);
	bool IsAutoDownPriority() const { return m_bAutoDownPriority; }
	// EC exports the priority with the auto flag folded in via EC_TAG_PARTFILE_PRIO; mark the
	// change so remote clients see it without waiting for the next Process() tick -- and at all
	// when the file is paused or stopped, where Process() does not run.
	void SetAutoDownPriority(bool flag)
	{
		if (m_bAutoDownPriority != flag) {
			MarkMetDirty();
			MarkECChanged();
		}
		m_bAutoDownPriority = flag;
	}
	void UpdateAutoDownPriority();
	uint8 GetDownPriority() const { return m_iDownPriority; }
	void SetActive(bool bActive);
	uint32 GetDlActiveTime() const;
	bool GetInsufficient() const { return m_insufficient; }

	void CompleteFileEnded(bool errorOccured, const CPath &newname);

	bool RemoveSource(CUpDownClient *toremove, bool updatewindow = true, bool bDoStatsUpdate = true);

	void RequestAICHRecovery(uint16 nPart);
	void AICHRecoveryDataAvailable(uint16 nPart);

	/// Updates source counts for a client of this file that changed state. @a oldState or @a
	/// newState may be -1 to ignore that side. AddSource and DelSource call this themselves, so
	/// there is no need to call it around either.
	void ClientStateChanged(int oldState, int newState);

	bool AddSource(CUpDownClient *client);
	bool DelSource(CUpDownClient *client);

	/// Updates the frequency list of file parts from @a client's parts-status, incrementing or
	/// decrementing per @a increment. Clients should call it whenever they update their parts-
	/// status, and when they are added to or removed from the file.
	void UpdatePartsFrequency(CUpDownClient *client, bool increment);

	ArrayOfUInts16 m_SrcpartFrequency;

	const SourceSet &GetSourceList() const { return m_SrcList; }
	const SourceSet &GetA4AFList() const { return m_A4AFsrclist; }
	void ClearA4AFList() { m_A4AFsrclist.clear(); }

	const CReqBlockPtrList GetRequestedBlockList() const { return m_requestedblocks_list; }

	const CGapList &GetGapList() const { return m_gaplist; }

	/// Records @a client as a dead source for this file.
	void AddDeadSource(const CUpDownClient *client);

	/// Sets the current hashing progress and displays it in the download list control. @a part
	/// is the part being hashed, 0 for no hashing in progress.
	virtual void SetHashingProgress(uint16 part) const;

	/// True if @a client is recorded as a dead source for this file. Dead sources are not valid
	/// sources and must not be added to the partfile.
	bool IsDeadSource(const CUpDownClient *client);

	/* Kad Stuff */
	uint16 GetMaxSources() const;
	uint16 GetMaxSourcePerFileSoft() const;
	uint16 GetMaxSourcePerFileUDP() const;

#ifndef CLIENT_GUI
	// Daemon override: prepend the connected-source comments to the Kad notes. On amulegui the
	// inherited CAbstractFile version returns the EC-streamed cache, so no override is needed
	// there.
	void GetRatingAndComments(FileRatingList &list) const;
#endif

	void AllocationFinished();

private:
	void AddExtendedSources(CMemFile &sources, unsigned nSourceFrom);
	// False once the file has as many sources as it may take.
	bool AddExtendedSource(const ExtSX::SRecord &record, unsigned nSourceFrom);
	CUpDownClient *FindSourceByBuddyID(const uint8_t *buddyID) const;
	// The source has our trusted AICH master hash, so it can answer an OP_AICHREQUEST.
	bool HasOurAICHHash(const CUpDownClient *src) const;

#ifndef CLIENT_GUI
	// partfile handle (opened on demand)
	CFileAutoClose m_hpartfile;
	//! A local list of sources that are invalid for this file.
	CDeadSourceList m_deadSources;

	class CCorruptionBlackBox *m_CorruptionBlackBox;
#endif

	uint16 m_notCurrentSources;

	uint32 m_validSources;

	void AddGap(uint64 start, uint64 end);
	void AddGap(uint16 part);
	void FillGap(uint64 start, uint64 end);
	void FillGap(uint16 part);
	bool GetNextEmptyBlockInPart(uint16 partnumber, Requested_Block_Struct *result);
	bool IsAlreadyRequested(uint64 start, uint64 end);
	void CompleteFile(bool hashingdone);
	void CreatePartFile(bool isImporting = false);
	void Init();

	//! Probes the file's directory: blocks on a busy or hung mount. Off the main thread, or at
	//! startup and shutdown.
	bool CheckFreeDiskSpace(uint64 neededSpace = 0);
	//! The same rule from CFreeSpaceThread's sample; false without a recent one taken since the
	//! file was paused for space.
	bool CachedFreeSpaceAllows() const;
	//! Puts the writes the write thread refused for lack of space back in the buffer. True if
	//! there were any.
	bool PutBackRefusedWrites();
	//! Logs the warning and pauses the file as insufficient.
	void PauseForSpace();
	// Write buffers that did not reach the disk: free them, and open their ranges again.
	void DropUnwrittenData();

	bool IsCorruptedPart(uint16 partnumber);

	uint32 m_iLastPausePurge;
	uint16 m_count;
	uint16 transferingsrc;
	uint64 completedsize;
	uint64 transferred;

	uint64 m_iLostDueToCorruption;
	uint64 m_iGainDueToCompression;
	uint32 m_iTotalPacketsSavedDueToICH;
	float kBpsDown;
#ifndef CLIENT_GUI
	void PublishDisplayDownloadRate();
	uint32 m_displayDownloadRate = 0;
#endif
	CPath m_fullname;        // path/name of the met file
	CPath m_partmetfilename; // name of the met file
	CPath m_PartPath;        // path/name of the partfile
	// Cache for EC EC_TAG_KNOWNFILE_FILENAME -- see GetCachedPartMetBasename(). Populate-once:
	// m_partmetfilename never changes for the lifetime of the partfile, the basename being the
	// partfile's allocation number.
	mutable wxString m_cachedPartMetBasename;
	bool m_paused;
	bool m_stopped;
	bool m_insufficient;
	//! When the file was last paused for lack of space (GetTickCount64).
	uint64 m_insufficientSince = 0;
	uint8 m_iDownPriority;
	bool m_bAutoDownPriority;
	uint8 status;
	uint64 lastpurgetime;
	uint64 m_LastNoNeededCheck;
	CGapList m_gaplist;
	CReqBlockPtrList m_requestedblocks_list;
	double percentcompleted;
	std::list<uint16> m_corrupted_list;
	uint16 m_availablePartsCount;
	uint64 m_ClientSrcAnswered;
	bool m_bPercentUpdated;

	void PerformFileComplete();
	void WaitForUploadReads();
	//! Until the write thread uses neither this file nor its buffers. After DropReferencesTo().
	void WaitForWrites();

	// Handles the .part.met saves CPartMetWriter finished: logs failures, and clears the dirty
	// bits once the file on disk holds the current state. Main thread.
	void ReapMetSaves();
	bool HandleMetSaveResult(const CPartMetGen &gen, const struct CPartMetSaveResult &result);
	CPartMetGen CurrentMetGen() const;
	CPartMetGen SavedMetGen() const;
	// Drops a queued .part.met save and waits for one being written, so neither lands after
	// the files are moved or removed.
	void WaitForMetSave();

	uint64 m_lastRefreshedDLDisplay;

	// Buffered data to be written, keyed by end offset. Inserts stay logarithmic when a
	// source sends many tiny packets.
	std::multimap<uint64, class PartFileBufferedData *> m_BufferedData_list;

	uint32 m_nTotalBufferData;
	uint32 m_nBufferedSinceFlush = 0;
	size_t m_nWritesSinceFlush = 0;
	uint64 m_nLastBufferFlushTime;
	std::atomic<int32> m_iWrites; // eMule ref: count of items queued to write thread (not yet PB_WRITTEN)
	std::vector<bool> m_aChangedPart; // eMule ref: persistent tracking of parts needing hash verification

	// GetTickCount() at last WriteToBuffer; FlushBuffer's Phase 3
	// quiescent guard reads this to defer hashing during active receive.
	uint64 m_nLastBlockReceivedTick = 0;

	// Set in ~CPartFile so Phase 3 skips its SafeAddKFile branch
	// during destruction (avoids re-sharing a partfile being deleted).
	bool m_inDestructor = false;

	// Tick (GetTickCount) of the last successful SavePartFile. Used with m_statsGen to
	// throttle soft-stat persistence to the STATS_HEARTBEAT_MS cadence (see FlushBuffer).
	uint64 m_lastMetSaveTick = 0;

	// Counts changes to upload-stat counters that increment every time a peer requests,
	// accepts or transfers a chunk. Promoted to a save only on the STATS_HEARTBEAT_MS cadence,
	// since a pure seeder with active uploads would otherwise re-dirty every partfile on every
	// block served.
	std::atomic<uint64> m_statsGen{ 0 };

	// Counts changes to in-memory partfile state that ends up in the .met. Gates the periodic
	// FlushBuffer-driven SavePartFile, so idle partfiles do not rewrite their .met every 60 s
	// with byte-identical content.
	//
	// Bumped by MarkMetDirty() at every mutation of a field that ends up in the .met (gap list,
	// status, priorities, category, hashset, AICH state, corrupted list, lastseencomplete,
	// filename). The destructor skips a clean file, so a mutation that is not marked is lost.
	// Stat counters have their own count (m_statsGen). Download active time and the Kad publish
	// times deliberately mark nothing: they persist with the next save, if there is one.
	//
	// A successful save records the counts it was serialised at in m_metSavedGen and
	// m_statsSavedGen, and the .met is dirty while a count is ahead of its saved one. So a
	// change made while a save was on its way stays dirty, and one that was not does not.
	// LoadPartFile explicitly ClearMetDirty()s before each successful return, to undo
	// MarkMetDirty()s produced incidentally by setters during tag parsing.
	std::atomic<uint64> m_metGen{ 0 };
	std::atomic<uint64> m_metSavedGen{ 0 };
	std::atomic<uint64> m_statsSavedGen{ 0 };

	// The .part's mtime the live .part.met records, or -1 if not known. Lets the destructor skip
	// a clean download only while the next load would still find that mtime.
	time_t m_savedPartDate = -1;

	// This file's queue entry in CPartMetWriter. Shared, so a save in flight outlives the file.
	std::shared_ptr<class CPartMetSaveSlot> m_metSave;

	// Set by Delete, which removes the files: no save is worth writing then.
	std::atomic<bool> m_deleting{ false }; // read by the write thread

	// Count of HashJobs in flight on CPartFileHashThread for this file. Incremented before
	// enqueue, decremented by the worker after HashSinglePart and the event post complete.
	// ~CPartFile waits for it to reach 0, so the worker is never reading m_hpartfile while the
	// destructor closes it.
	std::atomic<int32> m_pendingHashes{ 0 };

	// Count of CUploadDiskIOThread reads in flight on this file. They run without the
	// uploading-list lock, so Delete() and ~CPartFile wait for 0 before freeing the object.
	std::atomic<int32> m_pendingUploadReads{ 0 };

	// Serialises access to m_hpartfile across the main thread, CPartFileWriteThread and
	// CPartFileHashThread. With ENABLE_MMAP=OFF (the default), CFileAutoClose::ReadAt / WriteAt
	// are Seek+Read / Seek+Write on the same OS fd, so concurrent hash reads and disk writes
	// would race on the file position. Held by CPartFileWriteThread::Entry,
	// CPartFileHashThread::Entry, ~CPartFile's sync-hash drain, and FlushBuffer Phase 2's
	// PB_READY synchronous fallback.
	std::mutex m_hpartfileMutex;

	/// The EC-exported values Process() can move in a single tick, as of the last tick that
	/// moved any of them. Lets the per-tick mark tell a file that actually did something from
	/// one that merely got a second older -- see the comment on the comparison in Process().
	/// Ordered to match the capture there; the values only exist to be compared, so a plain
	/// array avoids naming ten fields twice.
	std::array<uint64, 13> m_ecTickState{};

	uint32 m_category;
	uint32 m_nDlActiveTime;
	time_t m_tActivated;
	bool m_is_A4AF_auto;

	SourceSet m_SrcList;
	SourceSet m_A4AFsrclist;
	bool m_hashsetneeded;
	// When the outstanding hashset request was sent; 0 when none is pending.
	uint64 m_hashsetRequestedAt = 0;
	// The downloaded data failed the whole-file hash and there was no part hashset to tell
	// which part is bad, so completion waits for one.
	bool m_completionAwaitsHashset = false;
	bool m_hashFailed = false; //!< The file could not be read, so it is not checked yet.
	// Corrupt parts whose AICH sources may not be asked yet, retried at m_aichRetryAt.
	std::set<uint16> m_aichWaitingParts;
	uint64 m_aichRetryAt = 0;
	uint64 m_lastsearchtime;
	bool m_localSrcReqQueued;

#ifdef CLIENT_GUI
	// Ratings/comments cache + accessors live on CAbstractFile now (shared with
	// shared files and search results).

	uint32 m_kbpsDown;
	bool m_hasSmoothedDownloadRateEC = false;
	uint8 m_iDownPriorityEC;
	bool m_isShared;
	SourcenameItemMap m_SourcenameItemMap;

public:
	bool IsShared() const { return m_isShared; }
	SourcenameItemMap &GetSourcenameItemMap() { return m_SourcenameItemMap; }
	PartFileEncoderData m_PartFileEncoderData;
#endif

public:
	bool IsHashSetNeeded() const { return m_hashsetneeded; }
	void SetHashSetNeeded(bool value) { m_hashsetneeded = value; }
	void HashsetRequested();
	// Sources asked while there was nothing to download are asked again now.
	void AskQueuedSourcesAgain(bool paced = true);
	void HashsetReceived();

	uint64 GetCompletedSize() const { return completedsize; }
	void SetCompletedSize(uint64 size) { completedsize = size; }

	bool IsLocalSrcRequestQueued() const { return m_localSrcReqQueued; }
	void SetLocalSrcRequestQueued(bool value) { m_localSrcReqQueued = value; }

	// EC exports the list via EC_TAG_PARTFILE_A4AF_SOURCES; mark on change.
	void AddA4AFSource(CUpDownClient *src)
	{
		if (m_A4AFsrclist.insert(CCLIENTREF(src, "A4AFSource")).second) {
			MarkECChanged();
		}
	}
	bool RemoveA4AFSource(CUpDownClient *src)
	{
		if (m_A4AFsrclist.erase(CCLIENTREF(src, "")) == 0) {
			return false;
		}
		MarkECChanged();
		return true;
	}

	uint64 GetLastSearchTime() const { return m_lastsearchtime; }
	void SetLastSearchTime(uint64 time) { m_lastsearchtime = time; }

	void AddDownloadingSource(CUpDownClient *client);

	void RemoveDownloadingSource(CUpDownClient *client);
	void SetStatus(uint8 in);
	void StopPausedFile();

	// [sivka / Tarod] Imported from eMule 0.30c (Creteil) ...
	// EC exports the flag via EC_TAG_PARTFILE_A4AFAUTO; mark on change.
	void SetA4AFAuto(bool in)
	{
		if (m_is_A4AF_auto != in) {
			MarkECChanged();
		}
		m_is_A4AF_auto = in;
	}
	bool IsA4AFAuto() const { return m_is_A4AF_auto; }

	// Kry -Sources seeds
	void SaveSourceSeeds();
	void LoadSourceSeeds();

	// Dropping slow sources
	CUpDownClient *GetSlowerDownloadingClient(uint32 speed, CUpDownClient *caller);

	/**
	 * Reads part-file data into @a area, @a toread bytes from absolute offset @a offset.
	 *
	 * @param handleClosed Set when the read failed only because the completion path had already
	 * closed the file. That is the one recoverable failure; every other one is a real error and
	 * must not be silently swallowed by the caller.
	 * @return true on success, false on any failure.
	 */
	bool ReadData(class CFileArea &area, uint64 offset, uint32 toread, bool *handleClosed = nullptr);

private:
	/* downloading sources list */
	CClientRefList m_downloadingSourcesList;

	/* Kad Stuff */
	uint64 m_LastSearchTimeKad;
	uint8 m_TotalSearchesKad;

	friend class CKnownFilesRem;
	friend class CPartFileConvert;
};

#endif // PARTFILE_H
// File_checked_for_headers
