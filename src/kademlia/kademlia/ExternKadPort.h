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
#ifndef KADEMLIA_EXTERNKADPORT_H
#define KADEMLIA_EXTERNKADPORT_H

#include <algorithm>
#include <cstdint>
#include <vector>

namespace Kademlia
{

/**
 * Our outside Kad UDP port, as the contacts we ping report it in KADEMLIA2_PONG. Header-only so a
 * test can drive it.
 *
 * A measurement asks up to three contacts: two equal answers set the port, three different ones
 * mean our NAT maps a port per destination, and the port is 0. Once measured, each answer checks
 * the port. Another port means our NAT moved the mapping: that answer starts a new measurement, and
 * the old port stays until two answers agree.
 */
class CExternKadPort
{
public:
	static constexpr unsigned kAskIPs = 3;
	//! An answer vouches for the port this long; Kad asks every minute while it uses the port.
	static constexpr uint64_t kFreshMs = 5 * 60 * 1000;

	enum class EAnswer
	{
		Repeated,   //!< This IP already answered in this measurement.
		Pending,    //!< A measurement answer that settles nothing yet.
		Agreed,     //!< Two answers agree: the port is set.
		Unreliable, //!< Three answers, all different: the port is 0.
		Confirmed,  //!< The measured port, again.
		Moved,      //!< Another port than the measured one: measuring again.
		Ignored     //!< No measurement and no port to check.
	};

	uint16_t Get() const noexcept { return m_port; }
	bool Measuring() const noexcept { return m_askedIPs.size() < kAskIPs; }
	bool PortsDisagree() const noexcept
	{
		return m_port == 0 && m_askedIPs.size() >= kAskIPs && m_ports.size() > 1;
	}
	bool IsFresh(uint64_t now) const noexcept
	{
		return m_port != 0 && m_checkedAt != 0 && now >= m_checkedAt && now - m_checkedAt < kFreshMs;
	}

	//! Keeps the port until the new measurement agrees on one.
	void StartMeasuring() noexcept
	{
		m_askedIPs.clear();
		m_ports.clear();
	}

	EAnswer Answer(uint16_t port, uint32_t fromIP, uint64_t now)
	{
		if (Measuring()) {
			return Measure(port, fromIP, now);
		}
		if (m_port == 0) {
			return EAnswer::Ignored;
		}
		if (port == m_port) {
			m_checkedAt = now;
			return EAnswer::Confirmed;
		}
		m_checkedAt = 0;
		StartMeasuring();
		Measure(port, fromIP, now);
		return EAnswer::Moved;
	}

private:
	EAnswer Measure(uint16_t port, uint32_t fromIP, uint64_t now)
	{
		if (std::find(m_askedIPs.begin(), m_askedIPs.end(), fromIP) != m_askedIPs.end()) {
			return EAnswer::Repeated;
		}
		m_askedIPs.push_back(fromIP);
		if (std::find(m_ports.begin(), m_ports.end(), port) != m_ports.end()) {
			m_port = port;
			m_checkedAt = now;
			// Ends the measurement even when fewer than three were asked.
			while (Measuring()) {
				m_askedIPs.push_back(0);
			}
			return EAnswer::Agreed;
		}
		m_ports.push_back(port);
		if (!Measuring()) {
			m_port = 0;
			return EAnswer::Unreliable;
		}
		return EAnswer::Pending;
	}

	uint16_t m_port = 0;
	uint64_t m_checkedAt = 0;
	std::vector<uint32_t> m_askedIPs;
	std::vector<uint16_t> m_ports;
};

} // namespace Kademlia

#endif // KADEMLIA_EXTERNKADPORT_H
// File_checked_for_headers
