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
// Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
//

#ifndef WEBAPI_AUTHBYPASS_H
#define WEBAPI_AUTHBYPASS_H

#include <boost/asio/ip/address.hpp>
#include <boost/asio/ip/network_v4.hpp>
#include <boost/asio/ip/network_v6.hpp>

#include <string>
#include <vector>

namespace webapi
{

// Parsed once at startup. An empty list never grants access.
class AuthBypass
{
public:
	// Optional case-insensitive Host for a named virtual host, including a non-default port.
	std::string extra_host;
	bool allow_loopback = false;

	bool Add(const std::string &entry);
	bool Empty() const { return m_v4.empty() && m_v6.empty(); }
	bool CoversLoopback() const;
	bool Contains(const std::string &peer) const;
	bool AllowsPeer(const std::string &peer, const std::string &local) const;

private:
	bool Contains(const boost::asio::ip::address &addr) const;
	std::vector<boost::asio::ip::network_v4> m_v4;
	std::vector<boost::asio::ip::network_v6> m_v6;
};

// Check the browser origin before issuing a session without a password.
bool AllowBypassOrigin(const std::string &host,
	const std::string &origin,
	const std::string &site,
	const std::string &extra_host = {});

} // namespace webapi

#endif // WEBAPI_AUTHBYPASS_H
