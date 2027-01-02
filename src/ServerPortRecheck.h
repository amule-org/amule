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

#ifndef SERVER_PORT_RECHECK_H
#define SERVER_PORT_RECHECK_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>

/**
 * When to ask the server to test our TCP port again (OP_RECHECKFIREWALL), in one server session.
 *
 * A server tests the port at login only, so a port that opens later leaves us with a LowID. We ask
 * only when something says that the port is open. Header-only, with the clock passed in, so a test
 * can drive it.
 */
class CServerPortRecheck
{
public:
	//! Servers take one request in 120 s and do not answer the others.
	static constexpr uint64_t kMinIntervalMs = 150 * 1000;
	static constexpr uint64_t kAnswerTimeoutMs = 30 * 1000;
	//! Kad tests our port once an hour, so asking more often than that says nothing new.
	static constexpr uint64_t kWaitsMs[] = { 5 * 60 * 1000, 15 * 60 * 1000, 60 * 60 * 1000 };

	//! What says that the port is open.
	struct SEvidence
	{
		//! Kad peers connected to our port in the last Kad test.
		bool kadOpen = false;
		//! How many times a router accepted a TCP port mapping of ours.
		unsigned int mappings = 0;
	};

	//! The login goes out now: the server tests the port with this evidence.
	void Login(const SEvidence &evidence, uint64_t now)
	{
		*this = CServerPortRecheck();
		m_seen = evidence;
		m_lastTry = now;
	}

	//! Whether to ask now. @a mayAsk: the server takes the request and can turn our LowID into a
	//! HighID.
	bool IsDue(const SEvidence &evidence, bool mayAsk, uint64_t now)
	{
		Note(evidence);
		return mayAsk && IsAnswerable(now) &&
		       (m_fresh || (evidence.kadOpen && now >= m_lastTry + kWaitsMs[m_tries]));
	}

	//! Whether the server would answer a request now.
	bool IsAnswerable(uint64_t now) const { return !m_asked || now >= m_lastTry + kMinIntervalMs; }

	void Ask(const SEvidence &evidence, uint64_t now)
	{
		Note(evidence);
		m_tries = m_fresh ? 0 : std::min(m_tries + 1, std::size(kWaitsMs) - 1);
		m_fresh = false;
		m_asked = true;
		m_pending = true;
		m_lastTry = now;
	}

	//! The server answers with OP_IDCHANGE. It may also say nothing.
	bool IsPending(uint64_t now) const { return m_pending && now < m_lastTry + kAnswerTimeoutMs; }
	void Answered() { m_pending = m_loginIfSilent = false; }
	//! Whether the server answered our last request, so that another login would bring nothing new.
	bool WasAnswered() const { return m_asked && !m_pending; }

	//! The request replaces a login, which must still come when the server does not answer.
	void LoginIfSilent() { m_loginIfSilent = true; }
	bool IsLoginDue(uint64_t now) const { return m_loginIfSilent && !IsPending(now); }

private:
	void Note(const SEvidence &evidence)
	{
		m_fresh = m_fresh || (evidence.kadOpen && !m_seen.kadOpen) ||
			  evidence.mappings != m_seen.mappings;
		m_seen = evidence;
	}

	SEvidence m_seen;
	bool m_fresh = false;
	bool m_asked = false;
	bool m_pending = false;
	bool m_loginIfSilent = false;
	std::size_t m_tries = 0;
	uint64_t m_lastTry = 0;
};

#endif // SERVER_PORT_RECHECK_H
