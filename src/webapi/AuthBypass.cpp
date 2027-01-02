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

#include "AuthBypass.h"

#include <boost/algorithm/string/predicate.hpp>

#include <algorithm>

namespace webapi
{

namespace ip = boost::asio::ip;

namespace
{
// Winsock accepts IPv4 shorthand such as 127.1 and can read a port as part of
// an address. Require dotted decimal, including the IPv4 tail of an IPv6 literal.
bool ParseLiteral(const std::string &text, ip::address &addr)
{
	if (text.empty() || text.find_first_not_of("0123456789abcdefABCDEF:.") != std::string::npos) {
		return false;
	}
	boost::system::error_code ec;
	const auto colon = text.rfind(':');
	if (colon == std::string::npos) {
		addr = ip::make_address_v4(text, ec);
		return !ec && addr.to_string() == text;
	}
	if (text.find('.') != std::string::npos) {
		const auto tail = text.substr(colon + 1);
		const auto v4 = ip::make_address_v4(tail, ec);
		if (ec || v4.to_string() != tail) {
			return false;
		}
	}
	addr = ip::make_address_v6(text, ec);
	return !ec;
}

bool ParseEndpoint(const std::string &peer, ip::address &addr)
{
	// The socket may report a link-local IPv6 peer as fe80::1%eth0.
	// The zone is local to the server and never part of a configured network.
	const auto zone = peer.find('%');
	if (!ParseLiteral(peer.substr(0, zone), addr) ||
		(zone != std::string::npos && (!addr.is_v6() || zone + 1 == peer.size()))) {
		return false;
	}
	if (addr.is_v6() && addr.to_v6().is_v4_mapped()) {
		addr = ip::make_address_v4(ip::v4_mapped, addr.to_v6());
	}
	return true;
}
} // namespace

bool AuthBypass::Add(const std::string &entry)
{
	const auto slash = entry.find('/');
	ip::address addr;
	if (!ParseLiteral(entry.substr(0, slash), addr)) {
		return false;
	}
	const unsigned short width = addr.is_v4() ? 32 : 128;
	unsigned short bits = width;
	if (slash != std::string::npos) {
		bits = 0;
		for (std::size_t i = slash + 1; i < entry.size(); ++i) {
			if (entry[i] < '0' || entry[i] > '9') {
				return false;
			}
			bits = static_cast<unsigned short>(bits * 10 + (entry[i] - '0'));
			if (bits > width) {
				return false;
			}
		}
		if (bits == 0) {
			return false; // Reject both a missing prefix and /0.
		}
	}

	// Keep IPv4-mapped prefixes narrower than the entire IPv4 address space.
	if (addr.is_v4() || addr.to_v6().is_v4_mapped()) {
		if (addr.is_v6() && bits <= 96) {
			return false;
		}
		const auto v4 =
			addr.is_v4() ? addr.to_v4() : ip::make_address_v4(ip::v4_mapped, addr.to_v6());
		const ip::network_v4 net(v4, addr.is_v4() ? bits : bits - 96);
		if (net.network() != v4) {
			return false; // Do not silently broaden an address with host bits set.
		}
		m_v4.push_back(net);
	} else {
		const ip::network_v6 net(addr.to_v6(), bits);
		if (net.network() != addr.to_v6()) {
			return false;
		}
		m_v6.push_back(net);
	}
	return true;
}

bool AuthBypass::CoversLoopback() const
{
	// A network can contain all of 127/8 or be a smaller range anywhere inside it.
	return Contains(ip::address_v4::loopback()) || Contains(ip::address_v6::loopback()) ||
	       std::any_of(
		       m_v4.begin(), m_v4.end(), [](const auto &net) { return net.network().is_loopback(); });
}

bool AuthBypass::AllowsPeer(const std::string &peer, const std::string &local) const
{
	ip::address remoteAddr, localAddr;
	if (Empty() || !ParseEndpoint(peer, remoteAddr) || !ParseEndpoint(local, localAddr)) {
		return false;
	}
	// A local proxy can also connect to the server's own LAN address.
	if (!allow_loopback && (remoteAddr.is_loopback() || remoteAddr == localAddr)) {
		return false;
	}
	return Contains(remoteAddr);
}

bool AuthBypass::Contains(const std::string &peer) const
{
	ip::address addr;
	return ParseEndpoint(peer, addr) && Contains(addr);
}

bool AuthBypass::Contains(const ip::address &addr) const
{
	if (addr.is_v4()) {
		const auto v4 = addr.to_v4();
		for (const auto &net : m_v4) {
			if (ip::network_v4(v4, net.prefix_length()).network() == net.network()) {
				return true;
			}
		}
	} else {
		for (const auto &net : m_v6) {
			if (ip::network_v6(addr.to_v6(), net.prefix_length()).network() == net.network()) {
				return true;
			}
		}
	}
	return false;
}

bool AllowBypassOrigin(const std::string &host,
	const std::string &origin,
	const std::string &site,
	const std::string &extra_host)
{
	if ((!site.empty() && site != "same-origin" && site != "none") ||
		(!origin.empty() && !boost::iequals(origin, "http://" + host) &&
			!boost::iequals(origin, "https://" + host))) {
		return false;
	}
	// A DNS-rebound page also looks same-origin. Only trust a name the operator
	// configured explicitly, localhost or a literal IP. Never resolve a name here.
	if (host.empty() || host.find('%') != std::string::npos) {
		return false;
	}
	if (boost::iequals(host, extra_host)) {
		return true;
	}
	const bool bracketed = !host.empty() && host.front() == '[';
	const auto colon = host.find(':', bracketed ? host.find(']') : 0);
	if (colon != std::string::npos &&
		(colon + 1 == host.size() ||
			host.find_first_not_of("0123456789", colon + 1) != std::string::npos)) {
		return false;
	}
	const auto name = host.substr(0, colon);
	if (boost::iequals(name, "localhost")) {
		return true;
	}
	ip::address addr;
	if (bracketed) {
		return name.back() == ']' && ParseLiteral(name.substr(1, name.size() - 2), addr) &&
		       addr.is_v6();
	}
	return ParseLiteral(name, addr) && addr.is_v4();
}

} // namespace webapi
