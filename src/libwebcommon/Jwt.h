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

#ifndef LIBWEBCOMMON_JWT_H
#define LIBWEBCOMMON_JWT_H

#include <ctime>
#include <string>
#include <vector>

#include "../WarningsPush_CryptoPP.h"
#include <cryptopp/secblock.h>
#include "../WarningsPop.h"

#include "Role.h"

// HS256 JWT machinery for the /api/v1 surface. Token shape per RFC 7519:
// <base64url(header)>.<base64url(payload)>.<base64url(sig)>
//
//   header  = {"alg":"HS256","typ":"JWT"}
//   payload = {"role":"admin"|"guest","iat":<unix>,"exp":<unix>,"jti":"<random base64url>"}
//   optional claims: "sub":"<user>" for proxy sign-in or "address_session":true for a listed peer
//   sig     = HMAC-SHA-256(secret, header_b64 + "." + payload_b64)
//
// The owning binary supplies the HMAC secret at construction (amuleapi loads it from
// `${config_dir}/amuleapi-jwt-secret`); this class never touches the filesystem.
//
// `jti` (RFC 7519 4.1.7) is a 128-bit random identifier emitted per Issue() and surfaced through
// Verify() so the owning binary can run a server-side revocation list -- `/auth/logout` adds the
// jti, Verify rejects on the next request. The revocation set lives in the owner, not here.
class CJwt
{
public:
	// `secret` is the HMAC-SHA-256 key. amuleapi loads 32 random bytes (256 bits, matching the
	// digest size) from amuleapi-jwt-secret; the test-only constructor passes a deterministic
	// fill so test vectors are reproducible.
	explicit CJwt(std::vector<unsigned char> secret);

	struct IssuedToken
	{
		std::string token;
		std::string jti;        // emitted in the `jti` claim
		std::time_t expires_at; // matches the `exp` claim
	};

	// Generates a fresh JWT for the given role with a 24 h expiry.
	// Each call returns a fresh `jti`. A non-empty `sub` is the user a reverse proxy named; password
	// and address sessions have none. Address sessions require a peer check on every use.
	IssuedToken Issue(Role role, const std::string &sub = std::string(), bool address_session = false);

	struct VerifyResult
	{
		Role role;
		std::time_t exp;
		std::string jti; // for revocation-list lookup
		// Issued-at, already mandatory in the payload. Surfaced so a caller can reject
		// every token minted before some event -- which is how changing a password ends the
		// sessions the old password opened.
		std::time_t iat;
		std::string sub; // empty when the claim is absent
		bool address_session = false;
	};

	// Verifies a token's signature, header `alg`/`typ`, and payload shape. True and fills `out`
	// on success; false on bad signature, expired `exp`, malformed base64, malformed JSON, or
	// wrong algorithm. The constant-time MAC compare runs before the header `alg` parse, so the
	// timing channel does not distinguish "wrong MAC" from "malformed header".
	bool Verify(const std::string &token, VerifyResult &out) const;

private:
	// CryptoPP::SecBlock zeros its backing buffer at destruction (and on reallocation via
	// AlignedAllocator), so a coredump or swap from a long-lived amuleapi process will not leak
	// the HMAC signing key the way a plain std::vector<unsigned char> would. The constructor
	// accepts a vector for caller convenience -- config-load does not want SecBlock in its
	// surface -- and copies into the SecBlock once.
	CryptoPP::SecByteBlock m_secret;
};

#endif // LIBWEBCOMMON_JWT_H
