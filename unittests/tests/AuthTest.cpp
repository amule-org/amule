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

#include <muleunit/test.h>

#include "Auth.h"
#include "AuthBypass.h"
#include "ProxyAuth.h"

#include "Jwt.h"

#include <chrono>
#include <ctime>
#include <string>
#include <thread>
#include <vector>

using namespace muleunit;
using namespace webapi;

DECLARE_SIMPLE(Auth)

// ---------- CRevocationSet ---------------------------------------

TEST(Auth, RevocationSet_FreshIsNotRevoked)
{
	CRevocationSet rs;
	ASSERT_FALSE(rs.IsRevoked("never-seen-jti"));
	ASSERT_EQUALS(static_cast<std::size_t>(0), rs.Size());
}

TEST(Auth, RevocationSet_RevokedJtiSticks)
{
	CRevocationSet rs;
	const std::time_t hour_from_now = std::time(nullptr) + 3600;
	rs.Revoke("abc-jti", hour_from_now);

	ASSERT_TRUE(rs.IsRevoked("abc-jti"));
	ASSERT_FALSE(rs.IsRevoked("def-jti"));
	ASSERT_EQUALS(static_cast<std::size_t>(1), rs.Size());
}

TEST(Auth, RevocationSet_ExpiredEntryGcsOnNextLookup)
{
	CRevocationSet rs;
	// Revoke with exp in the PAST, simulating a token whose JWT lifetime has already elapsed.
	// IsRevoked must drop the entry rather than keep flagging it -- there is no point, the JWT
	// itself would fail Verify.
	const std::time_t two_hours_ago = std::time(nullptr) - 7200;
	rs.Revoke("stale-jti", two_hours_ago);

	ASSERT_FALSE(rs.IsRevoked("stale-jti"));
	ASSERT_EQUALS(static_cast<std::size_t>(0), rs.Size());
}

// ---------- CRateLimiter -----------------------------------------

TEST(Auth, RateLimiter_NoFailuresMeansNoLockout)
{
	CRateLimiter::Config cfg;
	cfg.window_seconds = 60;
	cfg.threshold = 3;
	cfg.lockout_seconds = 60;
	CRateLimiter rl(cfg);
	const auto d = rl.Check("192.0.2.1");
	ASSERT_FALSE(d.locked_out);
}

TEST(Auth, RateLimiter_ThresholdFailuresLockOut)
{
	CRateLimiter::Config cfg;
	cfg.window_seconds = 60;
	cfg.threshold = 3;
	cfg.lockout_seconds = 120;
	CRateLimiter rl(cfg);
	const std::string ip = "192.0.2.2";

	rl.NoteFailure(ip);
	ASSERT_FALSE(rl.Check(ip).locked_out);
	rl.NoteFailure(ip);
	ASSERT_FALSE(rl.Check(ip).locked_out);
	rl.NoteFailure(ip); // third → lockout armed
	const auto d = rl.Check(ip);
	ASSERT_TRUE(d.locked_out);
	ASSERT_TRUE(d.retry_after_seconds > 0);
	ASSERT_TRUE(d.retry_after_seconds <= 120);
}

TEST(Auth, RateLimiter_SuccessClearsBucket)
{
	CRateLimiter::Config cfg;
	cfg.window_seconds = 60;
	cfg.threshold = 2;
	cfg.lockout_seconds = 60;
	CRateLimiter rl(cfg);
	const std::string ip = "192.0.2.3";

	rl.NoteFailure(ip);
	rl.NoteSuccess(ip);
	rl.NoteFailure(ip); // only one failure since the reset

	ASSERT_FALSE(rl.Check(ip).locked_out);
}

TEST(Auth, RateLimiter_DifferentIpsTrackedSeparately)
{
	CRateLimiter::Config cfg;
	cfg.window_seconds = 60;
	cfg.threshold = 2;
	cfg.lockout_seconds = 60;
	CRateLimiter rl(cfg);

	rl.NoteFailure("198.51.100.1");
	rl.NoteFailure("198.51.100.1"); // locks out .1

	ASSERT_TRUE(rl.Check("198.51.100.1").locked_out);
	ASSERT_FALSE(rl.Check("198.51.100.2").locked_out);
}

TEST(Auth, RateLimiter_LockoutExpiresAfterLockoutSeconds)
{
	// Regression: forgetting the "lockout_until <= now -> wipe bucket" path would silently jail
	// the affected IP forever. Clock injection lets us step `now` past lockout_until without
	// burning real time on a sleep.
	CRateLimiter::Config cfg;
	cfg.window_seconds = 60;
	cfg.threshold = 1;
	cfg.lockout_seconds = 1;
	std::time_t fake_now = 1000;
	CRateLimiter rl(cfg, [&] { return fake_now; });
	const std::string ip = "203.0.113.7";

	rl.NoteFailure(ip);
	ASSERT_TRUE(rl.Check(ip).locked_out);

	fake_now += 2;

	const auto d = rl.Check(ip);
	ASSERT_FALSE(d.locked_out);
	ASSERT_EQUALS(static_cast<std::time_t>(0), d.retry_after_seconds);
}

TEST(Auth, RateLimiter_SlidingWindowSplitAttemptsStillLockOut)
{
	// Regression check for the original tumbling-window bug: threshold-1 failures in the tail of
	// window N plus threshold-1 in the head of window N+1 never tripped lockout, because the old
	// code reset failure_count whenever `now - window_start > window_seconds`. The current
	// per-stamp eviction keeps any failure within `window_seconds` live in the count.
	//
	// Sequence (window=3, threshold=3), clock-injected:
	//   t=0  NoteFailure  -> failures=[0],          count=1
	//   t=3  NoteFailure  -> failures=[0, 3],       count=2
	//   t=4  NoteFailure  -> failures=[3, 4],       count=2  (evict<1)
	//   t=5  NoteFailure  -> failures=[3, 4, 5],    count=3 -> LOCKOUT
	CRateLimiter::Config cfg;
	cfg.window_seconds = 3;
	cfg.threshold = 3;
	cfg.lockout_seconds = 60;
	std::time_t fake_now = 0;
	CRateLimiter rl(cfg, [&] { return fake_now; });
	const std::string ip = "203.0.113.9";

	rl.NoteFailure(ip); // t=0
	fake_now = 3;
	rl.NoteFailure(ip); // t=3
	fake_now = 4;
	rl.NoteFailure(ip); // t=4 (boundary crossing)
	fake_now = 5;
	rl.NoteFailure(ip); // t=5 (sliding count reaches 3)
	ASSERT_TRUE(rl.Check(ip).locked_out);
}

// ---------- Revocation × Verify cross-test -----------------------

// Each side is unit-tested separately. This case wires the two together: issue a token, mark its
// `jti` revoked, then verify the token's body. Verify itself returns true -- the token is
// structurally valid and the MAC matches -- but the caller must consult CRevocationSet AFTER Verify
// and refuse if the jti is listed. A regression where IsRevoked() short-circuits, or where Verify
// silently incorporates the revocation set, would slip past each component's own tests; this one
// catches it.
TEST(Auth, RevocationListBlocksOtherwiseValidToken)
{
	const std::vector<unsigned char> secret(32, 0xC1);
	CJwt jwt(secret);
	const CJwt::IssuedToken issued = jwt.Issue(Role::ADMIN);

	CJwt::VerifyResult vr;
	ASSERT_TRUE(jwt.Verify(issued.token, vr));
	ASSERT_EQUALS(static_cast<int>(Role::ADMIN), static_cast<int>(vr.role));

	CRevocationSet rev;
	ASSERT_FALSE(rev.IsRevoked(vr.jti));

	rev.Revoke(vr.jti, vr.exp);
	ASSERT_TRUE(rev.IsRevoked(vr.jti));

	// A second Verify of the same token still passes, cryptography being independent of the
	// revocation list. The auth gate's contract is: Verify FIRST, then check IsRevoked, and
	// refuse the request if either step rejects.
	CJwt::VerifyResult vr2;
	ASSERT_TRUE(jwt.Verify(issued.token, vr2));
	ASSERT_EQUALS(vr.jti, vr2.jti);
	ASSERT_TRUE(rev.IsRevoked(vr2.jti));
}

// ---------- Token extraction -------------------------------------

TEST(Auth, ExtractBearerToken_HappyPath)
{
	const std::string token = ExtractBearerToken("Bearer abc.def.ghi");
	ASSERT_EQUALS(std::string("abc.def.ghi"), token);
}

TEST(Auth, ExtractBearerToken_CaseInsensitiveScheme)
{
	ASSERT_EQUALS(std::string("xyz"), ExtractBearerToken("bearer xyz"));
	ASSERT_EQUALS(std::string("xyz"), ExtractBearerToken("BEARER xyz"));
}

TEST(Auth, ExtractBearerToken_RejectsMissingValue)
{
	ASSERT_TRUE(ExtractBearerToken("Bearer ").empty());
	ASSERT_TRUE(ExtractBearerToken("Bearer").empty());
	ASSERT_TRUE(ExtractBearerToken("Basic dXNlcjpwYXNz").empty());
	ASSERT_TRUE(ExtractBearerToken("").empty());
}

TEST(Auth, ExtractBearerToken_TolerantOfExtraSpaces)
{
	// Multiple OWS chars between scheme and credentials per RFC 7230 §3.2.3.
	ASSERT_EQUALS(std::string("tok"), ExtractBearerToken("Bearer   tok"));
}

TEST(Auth, ExtractCookieValue_HappyPath)
{
	ASSERT_EQUALS(std::string("xyz"), ExtractCookieValue("amuleapi_token=xyz", "amuleapi_token"));
}

TEST(Auth, ExtractCookieValue_OtherCookiesInWay)
{
	const std::string header = "foo=1; amuleapi_token=abc; bar=2";
	ASSERT_EQUALS(std::string("abc"), ExtractCookieValue(header, "amuleapi_token"));
}

TEST(Auth, ExtractCookieValue_MissingReturnsEmpty)
{
	ASSERT_TRUE(ExtractCookieValue("foo=1; bar=2", "amuleapi_token").empty());
	ASSERT_TRUE(ExtractCookieValue("", "amuleapi_token").empty());
}

// ---------- IsCrossOriginBrowserWrite (GHSA-vj9g) ----------------

namespace
{

bool Refused(const std::string &method,
	const std::string &fetchSite,
	const std::string &origin,
	bool allowlisted = false,
	const std::string &forwardedHost = "")
{
	return IsCrossOriginBrowserWrite(
		method, fetchSite, origin, allowlisted, "127.0.0.1:4713", forwardedHost);
}

} // namespace

// The report's case: a page on another port of the same host.
TEST(Auth, CrossOrigin_SameSitePageOnAnotherPortIsRefused)
{
	ASSERT_TRUE(Refused("POST", "same-site", "http://127.0.0.1:4711"));
	ASSERT_TRUE(Refused("DELETE", "cross-site", "https://evil.example"));
}

TEST(Auth, CrossOrigin_OwnWebUiIsAllowed)
{
	ASSERT_FALSE(Refused("POST", "same-origin", "http://127.0.0.1:4713"));
	ASSERT_FALSE(Refused("PATCH", "same-origin", ""));
	ASSERT_FALSE(Refused("POST", "none", ""));
}

TEST(Auth, CrossOrigin_ReadsAreNeverRefused)
{
	ASSERT_FALSE(Refused("GET", "cross-site", "https://evil.example"));
	ASSERT_FALSE(Refused("HEAD", "same-site", "http://127.0.0.1:4711"));
}

// curl, scripts and other programs send neither header.
TEST(Auth, CrossOrigin_NonBrowserClientIsAllowed)
{
	ASSERT_FALSE(Refused("POST", "", ""));
}

TEST(Auth, CrossOrigin_AllowlistedOriginIsAllowed)
{
	ASSERT_FALSE(Refused("POST", "same-site", "http://127.0.0.1:5173", true));
}

// A browser without Sec-Fetch-Site still sends Origin on a POST.
TEST(Auth, CrossOrigin_OriginAloneIsComparedWithTheHost)
{
	ASSERT_FALSE(Refused("POST", "", "http://127.0.0.1:4713"));
	ASSERT_FALSE(Refused("POST", "", "HTTP://127.0.0.1:4713"));
	ASSERT_TRUE(Refused("POST", "", "http://127.0.0.1:4711"));
	ASSERT_TRUE(Refused("POST", "", "null"));
}

// Behind a proxy that rewrites Host, the client's host arrives in X-Forwarded-Host.
TEST(Auth, CrossOrigin_ForwardedHostCountsAsOwnOrigin)
{
	ASSERT_FALSE(Refused("POST", "", "https://mule.example", false, "mule.example, 10.0.0.2"));
	ASSERT_TRUE(Refused("POST", "", "https://evil.example", false, "mule.example"));
}

// ---------- Reverse proxy sign-in --------------------------------

namespace
{

ProxyAuthPolicy TrustLoopback()
{
	ProxyAuthPolicy p;
	p.header = "Remote-User";
	p.trusted_addresses = { "127.0.0.1", "::1" };
	return p;
}

const std::set<std::string> kNone;

std::map<std::string, std::string> UserHeader(const std::string &name, const std::string &value)
{
	return { { name, value } };
}

} // namespace

TEST(Auth, CanonicalIpAddress_ReducesMappedIpv4)
{
	std::string out;
	ASSERT_TRUE(CanonicalIpAddress("::ffff:127.0.0.1", out));
	ASSERT_EQUALS(std::string("127.0.0.1"), out);
	ASSERT_TRUE(CanonicalIpAddress("0:0:0:0:0:0:0:1", out));
	ASSERT_EQUALS(std::string("::1"), out);
	ASSERT_FALSE(CanonicalIpAddress("localhost", out));
	ASSERT_FALSE(CanonicalIpAddress("127.0.0.0/8", out));
	ASSERT_FALSE(CanonicalIpAddress("", out));
}

TEST(Auth, ProxyAuthUser_TrustedPeer)
{
	const ProxyAuthPolicy p = TrustLoopback();
	ASSERT_EQUALS(std::string("alice"),
		ProxyAuthUser(p, "127.0.0.1", UserHeader("Remote-User", "alice"), kNone));
	ASSERT_EQUALS(std::string("alice"),
		ProxyAuthUser(p, "::ffff:127.0.0.1", UserHeader("remote-user", " alice "), kNone));
	ASSERT_EQUALS(
		std::string("alice"), ProxyAuthUser(p, "::1", UserHeader("REMOTE-USER", "alice"), kNone));
}

// X-Forwarded-For is the client's to set; only the TCP peer counts.
TEST(Auth, ProxyAuthUser_UntrustedPeerIgnored)
{
	const ProxyAuthPolicy p = TrustLoopback();
	auto headers = UserHeader("Remote-User", "alice");
	headers["X-Forwarded-For"] = "127.0.0.1";
	ASSERT_TRUE(ProxyAuthUser(p, "192.0.2.7", headers, kNone).empty());
	ASSERT_TRUE(ProxyAuthUser(p, "", headers, kNone).empty());
}

TEST(Auth, ProxyAuthUser_OffWithoutHeaderName)
{
	ProxyAuthPolicy p = TrustLoopback();
	p.header.clear();
	ASSERT_TRUE(ProxyAuthUser(p, "127.0.0.1", UserHeader("Remote-User", "alice"), kNone).empty());
}

TEST(Auth, ProxyAuthUser_RejectsBadValues)
{
	const ProxyAuthPolicy p = TrustLoopback();
	ASSERT_TRUE(ProxyAuthUser(p, "127.0.0.1", {}, kNone).empty());
	ASSERT_TRUE(ProxyAuthUser(p, "127.0.0.1", UserHeader("Remote-User", ""), kNone).empty());
	ASSERT_TRUE(ProxyAuthUser(p, "127.0.0.1", UserHeader("Remote-User", "  "), kNone).empty());
	ASSERT_TRUE(ProxyAuthUser(p, "127.0.0.1", UserHeader("Remote-User", "al\x01ice"), kNone).empty());
	ASSERT_TRUE(ProxyAuthUser(p, "127.0.0.1", UserHeader("Remote-User", std::string(257, 'a')), kNone)
			    .empty());
	ASSERT_EQUALS(std::string(256, 'a'),
		ProxyAuthUser(p, "127.0.0.1", UserHeader("Remote-User", std::string(256, 'a')), kNone));
	ASSERT_TRUE(ProxyAuthUser(p, "127.0.0.1", UserHeader("Remote_User", "alice"), kNone).empty());
}

// A second copy means the proxy appended to a client-sent header instead of replacing it.
TEST(Auth, ProxyAuthUser_RepeatedHeaderRejected)
{
	const ProxyAuthPolicy p = TrustLoopback();
	std::map<std::string, std::string> headers{ { "Remote-User", "alice" }, { "remote-user", "alice" } };
	ASSERT_TRUE(ProxyAuthUser(p, "127.0.0.1", headers, kNone).empty());
	// The transport keeps the first of two copies in the same spelling and names it here.
	ASSERT_TRUE(ProxyAuthUser(p, "127.0.0.1", UserHeader("Remote-User", "mallory"), { "remote-user" })
			    .empty());
	ASSERT_EQUALS(std::string("alice"),
		ProxyAuthUser(p, "127.0.0.1", UserHeader("Remote-User", "alice"), { "cookie" }));
}

TEST(Auth, AuthBypassStrictNetworkParsing)
{
	AuthBypass list;
	for (const char *invalid : { "",
		     "localhost",
		     "127.1",
		     "127.0.1",
		     "2130706433",
		     "0177.0.0.1",
		     "0x7f.0.0.1",
		     "127.0.0.1:4713",
		     "[::1]:4713",
		     "::ffff:127.1",
		     "127.0.0.1/",
		     "192.0.2.1/24",
		     "192.0.2.0/-1",
		     "192.0.2.0/33",
		     "192.0.2.0/24x",
		     "0.0.0.0/",
		     "::/",
		     "0.0.0.0/0",
		     "::/0",
		     "0.0.0.0/00",
		     "192.0.2.1/0",
		     "::1/0",
		     "*",
		     "*/0",
		     "192.0.2.*",
		     "::/129",
		     "::1/64",
		     "fe80::1%1",
		     "::ffff:0.0.0.0/96" }) {
		ASSERT_TRUE_M(!list.Add(invalid), wxString("Accepted invalid address: ") + invalid);
	}
	ASSERT_TRUE(list.Empty());
	ASSERT_TRUE(list.Add("::ffff:192.0.2.128/121"));
	ASSERT_TRUE(list.Contains("192.0.2.128"));
	ASSERT_FALSE(list.Contains("::ffff:192.0.2.127"));
	ASSERT_TRUE(list.Add("2001:db8:0:0:8000::/65"));
	ASSERT_TRUE(list.Contains("2001:db8::8000:0:0:1"));
	ASSERT_FALSE(list.Contains("2001:db8::7fff:0:0:1"));
}

TEST(Auth, AuthBypassLoopbackCoverage)
{
	for (const char *entry : { "127.0.0.1",
		     "127.255.255.255",
		     "127.2.0.0/16",
		     "127.0.0.0/8",
		     "126.0.0.0/7",
		     "0.0.0.0/1",
		     "::ffff:127.2.0.0/112",
		     "::1",
		     "::/127",
		     "::/1" }) {
		AuthBypass list;
		ASSERT_TRUE(list.Add(entry));
		ASSERT_TRUE_M(list.CoversLoopback(), wxString("Missed loopback in ") + entry);
	}
	AuthBypass list;
	for (const char *entry : { "126.0.0.0/8", "128.0.0.0/1", "192.0.2.1", "::", "::2/127", "8000::/1" }) {
		ASSERT_TRUE(list.Add(entry));
	}
	ASSERT_FALSE(list.CoversLoopback());
}

TEST(Auth, AuthBypassRequiresBothSocketAddresses)
{
	AuthBypass list;
	ASSERT_TRUE(list.Add("192.0.2.0/24"));
	ASSERT_TRUE(list.Add("fe80::/64"));
	ASSERT_TRUE(list.Add("127.0.0.1"));
	ASSERT_TRUE(list.Add("::1"));
	ASSERT_TRUE(list.AllowsPeer("192.0.2.5", "192.0.2.6"));
	ASSERT_TRUE(list.AllowsPeer("::ffff:192.0.2.5", "192.0.2.6"));
	ASSERT_TRUE(list.AllowsPeer("fe80::1%eth0", "fe80::2%eth0"));
	ASSERT_FALSE(list.AllowsPeer("192.0.2.5", "192.0.2.5"));
	ASSERT_FALSE(list.AllowsPeer("192.0.2.5", "::ffff:192.0.2.5"));
	ASSERT_FALSE(list.AllowsPeer("::ffff:192.0.2.5", "192.0.2.5"));
	ASSERT_FALSE(list.AllowsPeer("fe80::1%eth0", "fe80:0::1%3"));
	ASSERT_FALSE(list.AllowsPeer("127.0.0.1", "127.0.0.2"));
	ASSERT_FALSE(list.AllowsPeer("::1", "2001:db8::1"));

	list.allow_loopback = true;
	ASSERT_TRUE(list.AllowsPeer("192.0.2.5", "::ffff:192.0.2.5"));
	ASSERT_TRUE(list.AllowsPeer("::1", "::1"));
	ASSERT_TRUE(list.AllowsPeer("::ffff:127.0.0.1", "127.0.0.1"));
	ASSERT_FALSE(list.AllowsPeer("127.0.0.2", "127.0.0.2"));
	ASSERT_FALSE(list.AllowsPeer("192.0.3.1", "192.0.3.1"));
	ASSERT_FALSE(list.AllowsPeer("192.0.2.5", ""));
	ASSERT_FALSE(list.AllowsPeer("192.0.2.5", "invalid"));
	ASSERT_FALSE(list.AllowsPeer("", "192.0.2.5"));
	ASSERT_FALSE(list.AllowsPeer("invalid", "192.0.2.5"));
}

TEST(Auth, AuthBypassScopedPeer)
{
	AuthBypass list;
	ASSERT_TRUE(list.Add("fe80::1"));
	ASSERT_TRUE(list.Contains("fe80::1%eth0"));
	ASSERT_TRUE(list.Contains("fe80::1%3"));
	ASSERT_FALSE(list.Contains("fe80::2%eth0"));
	ASSERT_TRUE(list.Add("127.0.0.1"));
	ASSERT_FALSE(list.Contains("127.0.0.1%eth0"));
}

TEST(Auth, AuthBypassBrowserOrigin)
{
	ASSERT_TRUE(AllowBypassOrigin("localhost:4713", "http://localhost:4713", "same-origin"));
	ASSERT_TRUE(AllowBypassOrigin("[::1]:4713", "", ""));
	ASSERT_TRUE(AllowBypassOrigin(
		"nas.local:4713", "http://nas.local:4713", "same-origin", "NAS.local:4713"));
	ASSERT_TRUE(AllowBypassOrigin("NAS.local:4713", "http://nas.local:4713", "", "nas.local:4713"));
	ASSERT_FALSE(AllowBypassOrigin("nas.local:4714", "", "", "NAS.local:4713"));
	ASSERT_TRUE(AllowBypassOrigin("192.0.2.1", "", "none"));
	ASSERT_FALSE(AllowBypassOrigin("", "", ""));
	ASSERT_FALSE(AllowBypassOrigin("127.1:4713", "", ""));
	ASSERT_FALSE(AllowBypassOrigin("[127.0.0.1]", "", ""));
	ASSERT_FALSE(AllowBypassOrigin("site.example", "http://site.example", "same-origin"));
	ASSERT_FALSE(AllowBypassOrigin("127.0.0.1", "null", ""));
	ASSERT_FALSE(AllowBypassOrigin("127.0.0.1", "http://localhost", ""));
	ASSERT_FALSE(AllowBypassOrigin("localhost", "", "same-site"));
	ASSERT_FALSE(AllowBypassOrigin("localhost", "", "cross-site"));
}
