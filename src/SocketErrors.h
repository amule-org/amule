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

#ifndef SOCKET_ERRORS_H
#define SOCKET_ERRORS_H

#ifdef _WIN32
#include <winsock2.h> // ERROR_* and WSAE*
#else
#include <cerrno>
#endif

//! Whether this CLibSocket::LastError() says that the peer's system stopped answering, in contrast to a
//! peer that closed or reset the connection. The unreachable codes come when a router has said so.
inline bool PeerStoppedAnswering(int error)
{
	switch (error) {
#ifdef _WIN32
	// Overlapped I/O gives its own codes: failed keepalive probes end in ERROR_SEM_TIMEOUT.
	case ERROR_SEM_TIMEOUT:
	case ERROR_HOST_UNREACHABLE:
	case ERROR_NETWORK_UNREACHABLE:
	case WSAETIMEDOUT:
	case WSAEHOSTUNREACH:
	case WSAENETUNREACH:
#else
	case ETIMEDOUT:
	case EHOSTUNREACH:
	case ENETUNREACH:
#endif
		return true;
	default:
		return false;
	}
}

#endif // SOCKET_ERRORS_H
