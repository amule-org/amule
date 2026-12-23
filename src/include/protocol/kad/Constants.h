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

#ifndef KADCONSTANTS_H
#define KADCONSTANTS_H

#include <common/Macros.h>

// MOD Note: Do not change this part - Merkur

#define KADEMLIAASKTIME SEC2MS(1) // 1 second
// The concurrent-file cap (formerly KADEMLIATOTALFILE) and per-file re-search interval (formerly
// KADEMLIAREASKTIME) are now preferences: thePrefs::GetKadMaxSourceSearches() and
// GetKadSourceReaskTime(). The source and keyword publish caps (formerly KADEMLIATOTALSTORESRC and
// KADEMLIATOTALSTOREKEY) grow with the library: CSharedFileList::KadSourcePublishSlots().
#define KADEMLIAPUBLISHTIME SEC(2)        // 2 second
#define KADEMLIATOTALSTORENOTES 1         // Total hashes to store.
#define KADEMLIAREPUBLISHTIMES HR2S(5)    // 5 hours
#define KADEMLIAREPUBLISHTIMEN HR2S(24)   // 24 hours
#define KADEMLIAREPUBLISHTIMEK HR2S(24)   // 24 hours
#define KADEMLIADISCONNECTDELAY MIN2S(20) // 20 mins
#define KADEMLIAMAXINDEX 50000            // Total keyword indexes.
#define KADEMLIAMAXENTRIES 100000         // Total keyword entries, ~1.7 KB of RAM each.
#define KADEMLIAMAXSOURCEPERFILE 1000     // Max number of sources per file in index.
#define KADEMLIAMAXNOTESPERFILE 150       // Max number of notes per entry in index.
#define KADEMLIAMAXSOURCES 100000         // Total source entries in index (~820 bytes each).
#define KADEMLIAMAXNOTES 20000            // Total note entries in index (up to ~2.2 KB each).
#define KADEMLIAMAXSOURCESTRLEN 64        // Characters in a known string tag of a source.
#define KADEMLIAMAXSOURCEEXTRABYTES 2048  // Unknown tag bytes kept per source, as sent.
#define KADEMLIAMAXEXTRATAGBYTES 8388608  // Unknown source tag bytes kept index-wide, as sent.
#define KADEMLIAMAXNOTENAMELEN 255        // Characters in a published note's file name.
#define KADEMLIAMAXNOTECOMMENTLEN 128     // Characters in a published note's comment, as eMule.
#define KADEMLIAMAXKEYWORDNAMELEN 768     // Characters in a keyword entry's file name.
#define KADEMLIAMAXKEYWORDNAMESLEN 4096   // Characters in all file names of a keyword entry.
#define KADEMLIAMAXKEYWORDSTRLEN 128      // Characters in a known string tag of a keyword entry.
#define KADEMLIAMAXKEYWORDEXTRABYTES 256  // Unknown tag bytes kept per keyword entry, as sent,
#define KADEMLIAMINKEYWORDEXTRABYTES 32   // but each tag counts as at least this many.
#define KADEMLIAFIREWALLCHECKS 4          // Firewallcheck Request at a time
// MOD Note: end

// Kad parameters
#define KADEMLIA_FIND_VALUE 0x02
#define KADEMLIA_STORE 0x04
#define KADEMLIA_FIND_NODE 0x0B
#define KADEMLIA_FIND_VALUE_MORE KADEMLIA_FIND_NODE

#endif // KADCONSTANTS_H
