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
#include "SocketErrors.h"

#include <boost/asio/error.hpp>

using namespace muleunit;
namespace error = boost::asio::error;

DECLARE_SIMPLE(SocketErrors)

TEST(SocketErrors, ASilentPeer)
{
	ASSERT_TRUE(PeerStoppedAnswering(error::timed_out));
	ASSERT_TRUE(PeerStoppedAnswering(error::host_unreachable));
	ASSERT_TRUE(PeerStoppedAnswering(error::network_unreachable));
#ifdef _WIN32
	// What a read gets there when the keepalive probes fail.
	ASSERT_TRUE(PeerStoppedAnswering(ERROR_SEM_TIMEOUT));
#endif
}

TEST(SocketErrors, APeerThatLeft)
{
	ASSERT_FALSE(PeerStoppedAnswering(0));
	ASSERT_FALSE(PeerStoppedAnswering(error::eof));
	ASSERT_FALSE(PeerStoppedAnswering(error::connection_reset));
	ASSERT_FALSE(PeerStoppedAnswering(error::connection_aborted));
}
