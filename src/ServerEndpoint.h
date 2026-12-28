//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
//
// Any parts of this program contributed by third-party developers are copyrighted
// by their respective authors.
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
// Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
//
// The one rule that tells whether a server-list entry is the server of the connection. Pure and
// templated, so a test can use fake servers: CServer needs the whole application to build.

#ifndef AMULE_SERVER_ENDPOINT_H
#define AMULE_SERVER_ENDPOINT_H

#include <cstdint>

namespace ServerEndpoint
{
// Whether @a entry, a server-list entry, is the server the connection @a connected holds a copy
// of. The connection copies the entry (CServerSocket::ConnectToServer), so pointers never match:
// compare the TCP port and then the dynamic address when both have one, else the IP. Both: an
// ST_DYNIP in OP_SERVER_DESC_RES reaches the entry only, after the copy was made. Same rule as
// CServerConnect::IsCurrentServer().
template <class Entry, class Connected> bool Matches(const Entry &entry, const Connected &connected)
{
	return entry.GetPort() == connected.GetPort() &&
	       (entry.HasDynIP() && connected.HasDynIP() ? entry.GetDynIP() == connected.GetDynIP()
							 : entry.GetIP() == connected.GetIP());
}

// Whether one of these login attempts, a map of server sockets, is to the server at ip:port. That
// server is ours before IsLocalServer() knows it, so it takes no cross-server request.
template <typename Attempts, typename ServerOf>
bool IsLoginAttemptTo(const Attempts &attempts, ServerOf serverOf, std::uint32_t ip, std::uint16_t port)
{
	for (const auto &attempt : attempts) {
		const auto *server = attempt.second != nullptr ? serverOf(*attempt.second) : nullptr;
		if (server != nullptr && server->GetIP() == ip && server->GetPort() == port) {
			return true;
		}
	}
	return false;
}
} // namespace ServerEndpoint

#endif // AMULE_SERVER_ENDPOINT_H
