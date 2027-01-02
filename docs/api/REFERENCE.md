# amuleapi v1 — REST reference

This document is the contract for every REST endpoint exposed by the `amuleapi` daemon under the `/api/v1/` prefix. For the SSE stream see [EVENTS.md](EVENTS.md). For first-run setup see [../QUICKSTART-AMULEAPI.md](../QUICKSTART-AMULEAPI.md). The optional [Prometheus metrics endpoint](#get-metrics) lives at `/metrics`.

The API is versioned in the path. **`/api/v1/` is frozen**: anything that could break a conformant client is deferred to the next version rather than applied in place, and this document is its contract. See [Backward compatibility](#backward-compatibility) for what conformant means and what may still change.

## Index

**Cross-cutting concerns**
- [Base URL and transport](#base-url-and-transport)
- [Authentication](#authentication) — [Cross-origin writes](#cross-origin-writes), [Login response shape](#login-response-shape), [Role model](#role-model), [Rate limiting](#rate-limiting), [JWT structure](#jwt-structure)
- [Response model](#response-model) — [Success envelope](#success-envelope), [Mutation responses](#mutation-responses), [Idempotency](#idempotency), [IP addresses](#ip-addresses), [List pagination and sorting](#list-pagination-and-sorting), [Bulk mutations and the `results` envelope](#bulk-mutations-and-the-results-envelope), [Error envelope](#error-envelope), [ETag and conditional GET](#etag-and-conditional-get), [CORS](#cors), [Path validation](#path-validation), [Request size limits](#request-size-limits)
- [Naming rules](#naming-rules) — the conventions every path, parameter and key follows, and why rates are spelled out
- [Error code catalog](#error-code-catalog)
- [Backward compatibility](#backward-compatibility)

**System**
- [`GET /api/v1/health`](#get-apiv1health) — liveness probe; readiness flags in the body
- [`GET /api/v1/version`](#get-apiv1version) — version negotiation; identity fields are public, the `update` block needs a token
- [`POST /api/v1/version/check`](#post-apiv1versioncheck) — trigger a daemon-side version check
- [`GET /api/v1/status`](#get-apiv1status) — connection state, network state, headline counters

**Authentication**
- [`POST /api/v1/auth/login`](#post-apiv1authlogin) — mint a JWT, optionally return it in the body
- [`POST /api/v1/auth/logout`](#post-apiv1authlogout) — revoke the bearer's `jti`
- [`GET /api/v1/auth/session`](#get-apiv1authsession) — verified bearer's role and expiry; starts a reverse proxy or address-based sign-in
- [`GET /api/v1/auth/passwords`](#get-apiv1authpasswords) — which roles have a password configured
- [`PATCH /api/v1/auth/passwords`](#patch-apiv1authpasswords) — change the admin password, enable/disable guest

**Downloads**
- [`GET /api/v1/downloads`](#get-apiv1downloads) — list active queue
- [`GET /api/v1/downloads/{hash}`](#get-apiv1downloadshash) — detail view; `{hash}` is the 32-char MD4 hex hash
- [`GET /api/v1/downloads/{hash}/comments`](#get-apiv1downloadshashcomments) — per-source comments/ratings list (incl. retrieved Kad notes)
- [`POST /api/v1/downloads/{hash}/comments`](#post-apiv1downloadshashcomments) — trigger an on-demand Kad notes lookup
- [`GET /api/v1/downloads/{hash}/filenames`](#get-apiv1downloadshashfilenames) — source-reported filenames + counts
- [`GET /api/v1/downloads/{hash}/clients`](#get-apiv1downloadshashclients--get-apiv1sharedhashclients) — sources and A4AF rows of one partfile
- [`POST /api/v1/downloads/{hash}/a4af`](#post-apiv1downloadshasha4af) — force A4AF source-swapping
- [`POST /api/v1/downloads`](#post-apiv1downloads) — add ed2k link(s)
- [`PATCH /api/v1/downloads`](#patch-apiv1downloads) — bulk pause / resume / priority / category
- [`DELETE /api/v1/downloads`](#delete-apiv1downloads) — bulk cancel + remove
- [`PATCH /api/v1/downloads/{hash}`](#patch-apiv1downloadshash) — pause / resume / priority / category
- [`DELETE /api/v1/downloads/{hash}`](#delete-apiv1downloadshash) — cancel + remove
- [`POST /api/v1/downloads_clear_completed`](#post-apiv1downloads_clear_completed) — bulk-clear completed staging buffer

**Clients**
- [`GET /api/v1/clients`](#get-apiv1clients) — list clients, optional filter
- [`GET /api/v1/clients/{ecid}`](#get-apiv1clientsecid) — full detail for one client
- [`POST /api/v1/clients/{ecid}/shared_files`](#post-apiv1clientsecidshared_files) — browse a client's shared files ("View Files"), returns a `search_id`
- [`POST /api/v1/clients/{ecid}/ban`](#post-apiv1clientsecidban--delete-apiv1clientsecidban) / [`DELETE /api/v1/clients/{ecid}/ban`](#post-apiv1clientsecidban--delete-apiv1clientsecidban) — ban a client for uploads, or lift the ban

**Shared files**
- [`GET /api/v1/shared`](#get-apiv1shared) — list shared files
- [`GET /api/v1/shared/{hash}`](#get-apiv1sharedhash) — detail view; every list field plus shared-detail fields
- [`GET /api/v1/shared/{hash}/clients`](#get-apiv1downloadshashclients--get-apiv1sharedhashclients) — clients of one shared file
- [`GET /api/v1/shared/{hash}/content`](#get-apiv1sharedhashcontent) — download the shared file's bytes, with `Range` support
- [`POST /api/v1/shared_reload`](#post-apiv1shared_reload) — re-walk shared directories, or look again at one folder
- [`POST /api/v1/shared/media/refresh`](#post-apiv1sharedmediarefresh) — re-extract media metadata for the whole share
- [`POST /api/v1/shared/{hash}/media/refresh`](#post-apiv1sharedhashmediarefresh) — re-extract it for one file
- [`GET /api/v1/share_directories`](#get-apiv1share_directories) — the configured share roots
- [`PUT /api/v1/share_directories`](#put-apiv1share_directories) — replace the configured share roots
- [`POST /api/v1/share_directories`](#post-apiv1share_directories) — add one share root
- [`DELETE /api/v1/share_directories`](#delete-apiv1share_directories) — remove one share root
- [`DELETE /api/v1/shared/{hash}`](#delete-apiv1sharedhash) — delete a complete shared file from disk with explicit confirmation
- [`POST /api/v1/shared/{hash}/verify`](#post-apiv1sharedhashverify) — re-hash a shared file against its on-disk data
- [`PATCH /api/v1/shared`](#patch-apiv1shared) — bulk change upload priority
- [`PATCH /api/v1/shared/{hash}`](#patch-apiv1sharedhash) — change upload priority

**Servers**
- [`GET /api/v1/servers`](#get-apiv1servers) — list known ed2k servers
- [`POST /api/v1/servers`](#post-apiv1servers) — add server
- [`POST /api/v1/servers/{ecid}/connect`](#post-apiv1serversecidconnect--post-apiv1serversby-addressaddressconnect) — connect to specific server (by ECID, or by `ip:port` under `by-address`)
- [`DELETE /api/v1/servers/{ecid}`](#delete-apiv1serversecid--delete-apiv1serversby-addressaddress) — remove server (by ECID, or by `ip:port` under `by-address`)
- [`PATCH /api/v1/servers/{ecid}`](#patch-apiv1serversecid--patch-apiv1serversby-addressaddress) — set server priority / static flag (by ECID, or by `ip:port` under `by-address`)
- [`POST /api/v1/servers_update`](#post-apiv1servers_update) — refresh from `server.met` URL
- [`GET /api/v1/friends`](#get-apiv1friends) — list the friends list
- [`POST /api/v1/friends`](#post-apiv1friends) — add a friend, by connected client or by address
- [`DELETE /api/v1/friends/{ecid}`](#delete-apiv1friendsecid) — remove a friend
- [`PATCH /api/v1/friends/{ecid}`](#patch-apiv1friendsecid) — grant or clear the friend slot
- [`POST /api/v1/friends/{ecid}/shared_files`](#post-apiv1friendsecidshared_files) — browse a friend's shared files
- [`GET /api/v1/chats`](#get-apiv1chats) — list chat conversations
- [`GET /api/v1/chats/{address}/messages`](#get-apiv1chatsaddressmessages) — read a conversation's history
- [`POST /api/v1/chats/{address}/messages`](#post-apiv1chatsaddressmessages) — send a message to a client address
- [`DELETE /api/v1/chats/{address}`](#delete-apiv1chatsaddress) — close a conversation

**Categories**
- [`GET /api/v1/categories`](#get-apiv1categories) — list categories
- [`POST /api/v1/categories`](#post-apiv1categories) — create
- [`GET /api/v1/categories/{index}`](#get-apiv1categoriesindex) - read one category
- [`PATCH /api/v1/categories/{index}`](#patch-apiv1categoriesindex) — modify
- [`DELETE /api/v1/categories/{index}`](#delete-apiv1categoriesindex) — remove

**Preferences**
- [`GET /api/v1/preferences`](#get-apiv1preferences) — read all EC-carried preference categories
- [`PATCH /api/v1/preferences`](#patch-apiv1preferences) — update any subset of prefs

**Network control**
- [`POST /api/v1/networks/connect`](#post-apiv1networksconnect) — connect ed2k / kad / both
- [`POST /api/v1/networks/disconnect`](#post-apiv1networksdisconnect) — disconnect ed2k / kad / both
- [`POST /api/v1/kad/bootstrap`](#post-apiv1kadbootstrap) — single-contact Kad bootstrap
- [`POST /api/v1/kad/update`](#post-apiv1kadupdate) — refresh the Kad node list from a `nodes.dat` URL
- [`GET /api/v1/kad`](#get-apiv1kad) — Kad-only status subtree

**IP filter**
- [`POST /api/v1/ipfilter/reload`](#post-apiv1ipfilterreload) — re-read the on-disk IP filter files
- [`POST /api/v1/ipfilter/update`](#post-apiv1ipfilterupdate) — download a fresh `ipfilter.dat` from a URL
- [`POST /api/v1/geoip/update`](#post-apiv1geoipupdate) — download a fresh GeoIP database

**Logs**
- [`GET /api/v1/logs/amule`](#get-apiv1logsamule) — amule log buffer
- [`DELETE /api/v1/logs/amule`](#delete-apiv1logsamule) — clear amule buffer
- [`GET /api/v1/logs/server_info`](#get-apiv1logsserver_info--delete-apiv1logsserver_info) — server-info log buffer
- [`DELETE /api/v1/logs/server_info`](#get-apiv1logsserver_info--delete-apiv1logsserver_info) — clear server-info buffer

**Statistics**
- [`GET /api/v1/stats/tree`](#get-apiv1statstree) — full statistics tree
- [`GET /api/v1/stats/graphs/{graph}`](#get-apiv1statsgraphsgraph) — time-series points (`download_speed`, `upload_speed`, `connections`, `kad_nodes`)

**Search**
- [`GET /api/v1/search`](#get-apiv1search) — enumerate every search amuled currently holds, including ones this session never started
- [`POST /api/v1/search`](#post-apiv1search) — start a search (global / local / kad / all), returns its `search_id`
- [`GET /api/v1/search/{id}/results`](#get-apiv1searchidresults) — one search's results + progress envelope
- [`POST /api/v1/search/{id}/stop`](#post-apiv1searchidstop) — stop a search, keeping its results
- [`POST /api/v1/search/{id}/more`](#post-apiv1searchidmore) — widen a running Kad search
- [`DELETE /api/v1/search/{id}`](#delete-apiv1searchid) — stop a search and free it
- [`POST /api/v1/search/results/{hash}/download`](#post-apiv1searchresultshashdownload) — promote a result into the download queue
- [`GET /api/v1/search/results/{hash}/comments`](#get-apiv1searchresultshashcomments) — Kad ratings/comments for a result
- [`POST /api/v1/search/results/{hash}/comments`](#post-apiv1searchresultshashcomments) — trigger a Kad notes lookup for a result

**Assets**
- [`GET /flags/{code}.png`](#get-flagscodepng) — country-flag artwork for a `country_code`
- [`GET /licenses.txt`](#get-licensestxt) — aMule's license and the third-party notices

## Base URL and transport

`amuleapi` serves HTTP on the address declared in `amuleapi.conf[Server]/Port` (default `4713`). The server is HTTP-only by design — terminate TLS in a reverse proxy (nginx, Caddy, etc.) for any non-loopback deployment. The cookie is deliberately NOT marked `Secure` so the same Set-Cookie works whether the operator runs amuleapi behind TLS or directly. See QUICKSTART for the full bind-vs-listen story.

A proxy can also serve amuleapi under a path of a shared hostname, such as `https://home.example.com/amule/`. Set `amuleapi.conf[Server]/BasePath` to that path (`/amule`). Every path on this page then works with the prefix and without it, so the proxy can forward the prefix or strip it. `GET /amule` redirects with `308` to `/amule/`, the cookie path and every `Location` header carry the prefix, and the bundled frontend loads from `/amule/`. `BasePath` accepts letters, digits, `-`, `.`, `_`, `~` and `/`; amuleapi refuses to start on anything else.

JSON in, JSON out. Every request body that carries a payload is `Content-Type: application/json`. Every response that carries a payload is `application/json` unless explicitly noted (the SSE endpoint emits `text/event-stream`).

## Authentication

Two carriers, one token. amuleapi mints HS256 JWTs at `/auth/login`, or at `/auth/session` for [address](#address-based-authentication-bypass) or [reverse proxy](#reverse-proxy-sign-in) sign-in, and accepts them either as:

- An `Authorization: Bearer <jwt>` header (SDK / curl / server-to-server clients).
- An HttpOnly session cookie named `amuleapi_token` (browser clients).

If both arrive on the same request, the bearer header wins. The cookie attributes are `HttpOnly; SameSite=Strict; Path=/api/v1`, with the path prefixed by [`BasePath`](#base-url-and-transport) when one is set. Cookie lifetime tracks the JWT's `exp` claim (`Max-Age = expires_at - now`).

### Address-based authentication bypass

An operator can [enable passwordless admin access](../QUICKSTART-AMULEAPI.md#passwordless-access-from-trusted-addresses)
for selected TCP peers. Only the `/auth/session` endpoint can start an address session.
The Web UI uses the session cookie. Scripts can request a bearer token when
starting a session. Protected routes, including the event stream, require
a valid cookie or token even from a listed address.

amuleapi checks the current TCP peer against `AuthBypassAllowlist` on every use
of an address session. Forwarded addresses are ignored. An empty list disables
address-based sign-in. Remove an address from the list and restart amuleapi
to deny that address further use of existing address sessions.

amuleapi rejects `/0` networks. Listing any part of `127.0.0.0/8` or `::1`
requires `AuthBypassAllowLoopback=1`. This switch is also required when
the peer IP equals the socket's local IP, including a LAN address. The peer
must still be listed. The switch cannot be used if `ProxyAuthTrustedAddresses`
includes a loopback address.

Requests carrying `Forwarded`, `Via`, `X-Forwarded-For`, `X-Forwarded-Host`,
`X-Forwarded-Proto`, `X-Forwarded-Port` or `X-Real-IP` cannot start or use
an address session. Header names are case-insensitive and even an empty value
counts. Password and reverse proxy sign-in still work. This check cannot
detect SSH tunnels or TCP proxies that send no forwarding headers.

To start an address session, `Host` must be a literal IP, `localhost` or the
configured `AuthBypassHost` (case-insensitive, including any non-default port).
When present, `Origin` must match that authority and `Sec-Fetch-Site` must be
`same-origin` or `none`, even with CORS enabled. Password changes still require
the current password. The separate metrics credential is unaffected.

### Cross-origin writes

`SameSite=Strict` does not stop a page on another port of the same host: the browser treats it as the same site and sends the cookie. So a `POST`, `PUT`, `PATCH` or `DELETE` without a bearer token gets `403 forbidden` when the browser marks it as cross-origin:

- `Sec-Fetch-Site` is present and is neither `same-origin` nor `none`, or
- without `Sec-Fetch-Site`, `Origin` names a host other than `Host` or the first `X-Forwarded-Host` entry.

An origin in [`CorsOriginAllowlist`](#cors) is always accepted. Requests with a bearer token, and requests with neither header (curl, scripts), are not affected.

The `Origin` fallback only matters for browsers that do not send `Sec-Fetch-Site`, such as Safari before 16.4. Behind a reverse proxy that rewrites `Host`, as nginx does by default, have the proxy set `X-Forwarded-Host` to the original host. Otherwise those browsers get `403` on their own writes.

### Login response shape

The JSON body of `POST /auth/login` deliberately omits the token by default — XSS that can `fetch('/auth/login', ...)` and read the body would defeat the HttpOnly protection. Browser clients work entirely off the Set-Cookie attached to the response. SDK clients that need the token in the body opt in via either:

- `?include_token=true` query string, or
- `Accept: application/jwt` request header.

The two are equivalent.

| Mode | Body keys | Set-Cookie |
|------|-----------|------------|
| Default (cookie) | `role`, `expires_at`, `session_id`, `allowlisted`, `user`, `logout_url` | yes |
| Token opt-in | `token`, `role`, `expires_at`, `session_id`, `allowlisted`, `user`, `logout_url` | yes (cookie also goes out so a hybrid client can use either) |

`include_token` adds exactly the one key it names: `session_id` and `expires_at` are unconditional, so a cookie client can identify and expire its own session without asking for a token it will not use.

`allowlisted` is always present. It is `true` only for a session started by address.
`user` and `logout_url` are `null` for password and address sessions. They are set only for a session that a reverse proxy started (see [Reverse proxy sign-in](#reverse-proxy-sign-in)).

### Role model

The API supports two roles.

- `admin` — full surface, including every mutation (`POST`, `PATCH`, `DELETE`).
- `guest` — read-only surface. Any `admin`-only endpoint returns `403 forbidden`.

Password sign-in assigns the role whose password matched. Address sign-in grants admin access and reverse proxy sign-in uses `ProxyAuthRole`. The JWT carries the role and `/auth/session` reports it.

A guest password enables password sign-in as a guest. Clear it to disable that sign-in method.

**What `guest` is, and is not.** It is a read-only role for someone you already trust on the network, not a sandbox for a hostile party. A guest reads the whole read surface, and that surface includes things an operator may not think of as public: the daemon's incoming, temp and shared **filesystem paths**; the node's `user_hash`; and the raw daemon **log**, which carries peer addresses and file names as they are logged. None of that is a defect - a read-only API that hid the paths it is reading from would be hard to use - but it means guest credentials should be handed out on the same basis as read access to the machine, and a guest password is not a way to expose amuleapi to the open internet safely. If a caller should not see those, do not give them a credential at all. Credentials for other services are the exception: [`GET /preferences`](#get-apiv1preferences) does not return `connection.proxy_user`, `geoip.maxmind_license` or `geoip.custom_update_url` to a guest.

### Where the passwords live

Both are stored in `${config_dir}/amuleapi-passwords` (mode 0600), each as a salted PBKDF2-HMAC-SHA256 record rather than a reversible digest. That file is the only store; nothing is kept in `amule.conf`.

Four things write it, and all of them mean the same thing by it:

| Entry point | Used by |
|-------------|---------|
| `amuleapi --set-admin-pass-stdin` / `--set-guest-pass-stdin` | standalone operator |
| `PATCH /auth/passwords` | REST clients and the web frontend |
| aMule → *Preferences → Remote Controls* | monolithic aMule |
| the same panel in amulegui, pushed to amuled over EC | remote GUI |

A change made through any of them takes effect on the next login without restarting amuleapi.

Because the stored form is not reversible, a configured password can never be read back — only replaced. Every interface therefore treats its password field as write-only: leaving it empty means "keep the current password", and `GET /auth/passwords` reports only *whether* each role is configured.

### How password changes affect sessions

Changing the admin or guest credentials invalidates older password and address sessions, whichever entry point made the change. Protected routes reject a token from either kind of session with `401 unauthorized` (`credentials changed; please sign in again`) if its issue time (`iat`) predates the credential file's modification time.

Without this check, someone who signed in with a leaked password could stay signed in until the token expired, even after the password was changed. `PATCH /auth/passwords` sets a replacement session cookie so the caller stays signed in. A replacement address session still requires a listed peer.

A session that a reverse proxy started does not depend on a password, so a password change does not end it.

### Reverse proxy sign-in

A reverse proxy that signs users in itself (Authelia, Authentik, oauth2-proxy, nginx basic auth and similar) can pass the user name to amuleapi in a request header. Set it in `[Auth]` in `amuleapi.conf`:

| Key | Meaning |
|-----|---------|
| `ProxyAuthHeader` | Name of the header that holds the user name, for example `Remote-User`. Empty (the default) turns the feature off. |
| `ProxyAuthTrustedAddresses` | Comma-separated IP addresses of the proxy, for example `127.0.0.1,::1`. Required when `ProxyAuthHeader` is set: amuleapi refuses to start without it. |
| `ProxyAuthRole` | `admin` (the default) or `guest`. Every user the proxy lets through gets this role. |
| `ProxyAuthLogoutUrl` | Optional. The WebUI sign-out goes to this URL, which should be the proxy's own sign-out. An `http://` or `https://` URL, or a path that starts with `/`. |

How it works:

- amuleapi reads the header only when the TCP peer address is in `ProxyAuthTrustedAddresses`. It never reads `X-Forwarded-For` for this. From any other address the header is ignored, and password login works as usual.
- [`GET /auth/session`](#get-apiv1authsession) with no valid session but with the header from a trusted address starts a session and sets the normal session cookie. The header alone authenticates no other request: the proxy adds it to cross-site requests too, and the `SameSite=Strict` cookie is what keeps those out.
- Every later request with that session must come from a trusted address and carry the same, non-empty user name in the header. Otherwise it gets `401 unauthorized` (`reverse proxy sign-in does not match this session`). So signing out of the proxy, another user in the same browser, a route that skips the proxy's own login, or turning `ProxyAuthHeader` off, all end the session. A change to `ProxyAuthRole` ends it too, and the next `/auth/session` starts one with the new role.
- A header value that is empty, longer than 256 bytes, holds a control character, or comes more than once counts as no header.
- `POST /auth/logout` revokes the session as usual. Without `ProxyAuthLogoutUrl`, the next page load starts a new session from the header.
- Starting a session from the header is not rate limited: the proxy has already signed the user in, and every user behind it shares one address. Other requests count against the token limiter as usual, and revocation works as for a password session.
- An open [`/events`](EVENTS.md) stream keeps the headers it opened with, so a sign-out at the proxy does not end it. It ends at logout, revocation or expiry.

**The proxy must replace the header on every request.** If it passes a header the client sent through unchanged, anyone can sign in as any user. See the QUICKSTART for nginx examples.

### Rate limiting

Two per-IP failure counters, both with sliding-window semantics:

- **Login limiter** — drives `/auth/login`. Defaults are `[Auth]/LoginFailureWindowSeconds=60`, `LoginFailureThreshold=5`, `LoginLockoutSeconds=300`. Configurable per-deployment.
- **Generic 401 limiter** counts every rejected token (bad, missing, expired or revoked) on any other auth-protected endpoint. [`GET /api/v1/version`](#get-apiv1version) is the one exception: authentication there is optional, so a request that presents no credential at all is not counted — otherwise an anonymous poller of a public endpoint could lock real sessions out. A credential that *is* presented and rejected still counts. Defaults are `[Auth]/TokenFailureWindowSeconds=60`, `TokenFailureThreshold=30`, `TokenLockoutSeconds=300`. Configurable per-deployment, like the login limiter: this is the one a browser tab left open overnight actually trips, so an operator serving long-lived clients may want it looser.

When the bucket fills, the next request from that IP returns `429 rate_limited` with a `Retry-After: <seconds>` header. The bucket clears when the lockout expires, and individual failures age out of the window on their own.

A successful login does **not** clear the login limiter's bucket. One bucket, keyed by IP, guards both passwords, so clearing it on any success would let a holder of the guest password erase the admin-password failure streak at will and brute-force it without ever arming the lockout. The practical effect is that failed attempts from an IP keep counting for `LoginFailureWindowSeconds` even after a correct login. The generic 401 limiter does clear on success: a valid token is not a guess at another credential.

On the first `401`, stop polling and reconnecting the event stream. Repeated
requests with an invalid token can lock out the whole IP. Sign in again with
`POST /auth/login` or, for address and proxy sessions, try `GET /auth/session` once.

### JWT structure

Header: `{"alg":"HS256","typ":"JWT"}`. Payload: `{"role":"admin"|"guest","iat":<unix>,"exp":<unix>,"jti":"<base64url>"}`, plus `"sub":"<user>"` for a reverse proxy sign-in or `"address_session":true` for an address session. The signing secret is auto-generated as 32 random bytes into `${config_dir}/amuleapi-jwt-secret` on first launch (mode 0600). Delete that file and restart to invalidate every issued token. The `jti` claim drives the server-side revocation list (`/auth/logout`), the `iat` claim drives the credential-change cutoff described above, and `sub` is the user name the proxy must keep sending.

## Response model

### Success envelope

Each endpoint documents its own response shape under the endpoint section. List endpoints wrap their array under the resource plural name (`{"downloads": [...]}`, `{"shared": [...]}`) so clients can extend the envelope with sibling metadata without breaking JSON-parser pipelines.

### Mutation responses

One rule for what a mutation answers with: **a mutation carries a body only where the body says something the caller could not otherwise know.** A field echoed back out of the request URL or body is not that, and neither is a constant `ok: true` restating the status code.

That resolves to four shapes:

- **`204 No Content`** - a completed action with nothing to report. Deletes, `POST /auth/logout`, `POST /search/{id}/stop`.
- **`202 Accepted`, no body** - the daemon took the request and the outcome arrives elsewhere: on a later read, on the log channel, or on the SSE stream. Connects, URL fetches, re-hash and reload requests, and the creations whose EC op answers success or failure and nothing more (`POST /servers`, `POST /categories`, `POST /friends`) - a body there could only be reconstructed by scanning the snapshot after an inline refresh and hoping the new record had already landed.
- **`202 Accepted` with the created resource, plus a `Location` header** - the creations where the daemon really does hand one back: [`POST /search`](#post-apiv1search) and the two browse routes, which get an `EC_TAG_SEARCH_ID`. The body is the same row [`GET /search`](#get-apiv1search) lists.
- **`200 OK` with the resource** - a `PATCH`, which answers with the state the caller just produced so no re-read is needed to see it.

Three bodies are deliberate exceptions, because each reports something no later read recovers:

- the per-item [`results` envelope](#bulk-mutations-and-the-results-envelope), which carries a real outcome per input item;
- `message` on the connection-control routes, which is the daemon's own explanation of what it did with the request - and only when the daemon actually said something: with nothing to report those routes answer `202` with no body, like the URL fetches beside them, rather than an empty object;
- `ip` / `port` on [`POST /kad/bootstrap`](#post-apiv1kadbootstrap), which reports **which** address the daemon parsed.

### Idempotency

**Every endpoint is idempotent: sending the same request twice leaves the daemon in the state one request would have left it in.** A client library, a proxy or a browser can repeat a request without the caller knowing, so a surface that toggles rather than sets turns an invisible retry into a silent, wrong state change.

In practice that means a mutation names the value it wants rather than the change it wants. `PATCH /downloads/{hash}` with `{"a4af_auto": true}` reaches `true` from either starting point and stays there however many times it arrives; there is deliberately no "flip it" spelling. Where the daemon's own operation was a flip, amuleapi does not paper over it by reading the current value and deciding -- the value goes down to the core, which stores it.

Two things are idempotent without looking it: a `DELETE` of something already gone is a `404` rather than a second delete, and `POST /downloads` with a link already queued is refused per-item in the [`results` envelope](#bulk-mutations-and-the-results-envelope). Both report that the request had no effect, which is the point; neither does the work twice.

The exceptions are the endpoints whose whole purpose is to do something again: `POST /shared_reload`, `POST /shared/{hash}/verify`, `POST /shared/media/refresh`, `POST /shared/{hash}/media/refresh`, the `*/update` fetches, and `POST /search/{id}/more`. Asking twice asks for the work twice, which is what the caller meant.

### IP addresses

**Every IPv4 address on this surface, in either direction, is a dotted-quad string.** `"203.0.113.5"`, never `3405803781`, and never a byte-order the caller has to know about. That covers request bodies, query parameters and response fields alike.

An IPv6 address is in a field of its own, never in an `ip` field: `ipv6` on the client objects. It is the RFC 5952 text form, for example `"2001:db8::5"`, with no brackets and no interface scope.

The conversion to and from the integers EC carries happens inside amuleapi, in whichever byte order the daemon expects for that field. `POST /kad/bootstrap` accepts the address only as a dotted quad; a bare integer is rejected (see the endpoint's errors), so there is no byte-order ambiguity about which address reaches the daemon.

An address must be exactly four decimal octets, each `0..255` and at most three digits. Anything else is a `400`: whitespace, a fifth octet, or a trailing `:port` where a bare address is expected.

### Query parameter validation

One rule, everywhere: **a query parameter the server does not understand is a `400 bad_request`, never a silent default.** That covers both halves of "does not understand": a value that will not parse, and a value outside the parameter's documented range.

- Booleans (`include_parts`) accept `1`/`0`, `true`/`false` and `yes`/`no`. Anything else is a `400`.
- Counts (`limit`, `offset`, `tail`, `width`, `max_client_versions`, `since_message_id`) and the one duration (`interval_seconds`) accept decimal digits within the range documented for that parameter. A non-numeric value, a negative one, or one outside the range is a `400` naming the bound.
- An omitted parameter takes the documented default. Only omission does that; an empty value (`?limit=`) is a `400`, not an omission.

Nothing clamps. A count above its cap is a rejection, not a silently reduced page, so a response is never quietly altered from what was asked.

### List pagination and sorting

The list endpoints (`GET /downloads`, `/clients`, `/known_clients`, `/shared`, `/servers`, `/friends`, `/chats`, `/categories`, `/search`, the two per-file client routes, and `/search/{id}/results` — the same set as the sortable-fields table below) accept optional query parameters for server-side windowing and ordering, and always return pagination metadata beside the array:

| Param    | Default          | Notes |
|----------|------------------|-------|
| `limit`  | `100`            | Maximum items to return, `0`–`1000000000`. **Omitting it selects the first 100 items, not the whole collection.** Ask for the whole collection explicitly (`limit=1000000000`). Non-integer, negative or above the ceiling → `400 bad_request`. |
| `offset` | `0`              | Items to skip before the window, counted from the `after` anchor when one is given. Non-integer, negative or above `1000000000` → `400 bad_request`. |
| `sort`   | *(native order)* | Field to sort by; endpoint-specific (table below). Unknown field → `400 bad_request`. |
| `order`  | `asc`            | `asc` or `desc`; anything else → `400 bad_request`. |
| `after`  | *(none)*         | Keyset anchor: return the items ordered **after** this value. Requires a `sort` on that endpoint's identity column (marked in the table below) and `order=asc`; anything else → `400 bad_request`. |

**Why `limit` defaults rather than meaning "everything".** A response size is predictable from the parameter: `limit` bounds every caller, and a caller that wants everything says so explicitly (`limit=1000000000`), which an operator can also see in an access log.

**Why the ceiling is `1000000000` and not the largest integer available.** `offset + limit` has to stay inside a 32-bit `size_t` for the 32-bit builds, and `1e9 + 1e9` is the largest round pair that does. It is also inside JavaScript's exact-integer range (`2^53 - 1`), so a browser client gets back the number it sent.

Sorting is applied to the full filtered set **before** slicing, so pagination is stable across requests (a stable sort — equal keys keep native order). The response adds three sibling keys to the array:

```json
{ "shared": [ ... ], "total": 8431, "offset": 100, "limit": 50 }
```

- `total` — item count after any endpoint-specific filter (e.g. `/clients?activity=`), before slicing.
- `offset` — the offset applied.
- `limit` — the page size applied. Never `null`: every response has a real page size, so `{total, offset, limit}` round-trips straight back into the next request. It is not the row count — that is `total`.

### Paging a whole collection safely

`offset` is a **position**, and a position moves when the collection changes size below it. Delete one row from a page already fetched and every later index slides down by one, so the next request starts a row late and that row is never returned — by anything. It was not added, updated or removed, so no [SSE event](EVENTS.md) mentions it either, which is what makes the loss last for the session rather than being repaired a tick later.

`after` removes the arithmetic that fails. It anchors on a **value** instead of a count, so nothing that happens to the rows before it can move the window:

```
GET /api/v1/shared?sort=hash&limit=500
GET /api/v1/shared?sort=hash&limit=500&after=<hash of the last row returned>
...repeat until a page comes back shorter than `limit`
```

Two rules make this correct:

- **Sort on the endpoint's identity column** — the ones marked **id** below. Anchoring on a mutable column is meaningless because the anchor's own value moves between two requests, so the API rejects it rather than silently skipping rows.
- **Ascending only.** `order=desc` with `after` is a `400`.

Rows added or removed *during* a sweep are not missed: both emit an SSE event, so a client that opened the stream before starting the sweep (which is the [documented bootstrap order](EVENTS.md#bootstrap-snapshot--stream)) learns about them from the stream even when the sweep itself does not return them.

**Sortable fields per endpoint:**

| Endpoint              | `sort` values |
|-----------------------|---------------|
| `GET /downloads`      | **`hash`** (id), `name`, `size_bytes`, `completed_bytes`, `progress.percent`, `speed_bytes_per_second`, `status`, `priority` (low to high; an auto file sorts at its current level), `category_index`, `sources.total`, `last_received_at` (a download with no stamp sorts as the oldest) |
| `GET /clients`        | **`ecid`** (id), `name`, `software`, `uploaded_bytes_total`, `downloaded_bytes_total`, `upload_speed_bytes_per_second`, `download_speed_bytes_per_second` |
| `GET /downloads/{hash}/clients`<br>`GET /shared/{hash}/clients` | same keys as `/clients`, `after` included |
| `GET /known_clients`  | **`user_hash`** (id), `name`, `software`, `first_seen_at`, `last_seen_at`, `session_count`, `uploaded_bytes_total`, `downloaded_bytes_total` |
| `GET /shared`         | **`hash`** (id), `name`, `size_bytes`, `uploaded_bytes_total`, `upload_speed_bytes_per_second` |
| `GET /servers`        | **`ecid`** (id), `name`, `user_count`, `ping_ms`, `file_count` |
| `GET /friends`        | **`ecid`** (id), `name`, `connected` |
| `GET /chats`          | **`client_ecid`** (id), `last_message_at`, `name` |
| `GET /search/{id}/results` | **`hash`** (id), `name`, `size_bytes`, `sources.total`, `rating`, `directory` |
| `GET /search`         | **`search_id`** (id), `query`, `started_at`, `result_count` |
| `GET /categories`     | **`index`** (id), `name` |

The column marked **id** is the endpoint's identity: immutable for the life of the row, and the only one `after` accepts. Note that `ecid` is stable **within a daemon session** only — `CECID` hands ids out from a counter that restarts with the process — which is enough for a bootstrap sweep, since a reconnect invalidates the sweep anyway and triggers a `resync`.

### Bulk mutations and the `results` envelope

Every mutation that operates on more than one item (`POST /downloads`, `PATCH /downloads`, `DELETE /downloads`, `PATCH /shared`, `POST /downloads_clear_completed`, `PUT /share_directories`) reports one entry per input item under a unified `results` array, so a client submitting N items learns the fate of each rather than an aggregate counter or a first-error-only summary:

```json
{
  "results": [
    { "id": "8b54a3c2…", "ok": true },
    { "id": "0011…",     "ok": false, "error": { "code": "not_found", "message": "no download with that hash" } }
  ]
}
```

- `id` — the item key: the MD4 hash for `/downloads` and `/shared`, or the submitted ed2k link for `POST /downloads`.
- `ok` — whether that single item's mutation succeeded.
- `error` — present only when `ok` is false; same `{code,message}` shape as the top-level [error envelope](#error-envelope).

Processing is **best-effort per item** — each item is an independent EC roundtrip, so a mid-batch failure does not abort the rest. The **HTTP status aggregates** the batch:

| Status | Meaning |
|--------|---------|
| `200 OK` (`202 Accepted` for the async `POST /downloads` add) | every item succeeded |
| `207 Multi-Status` | a mix — inspect each `results[].ok` |
| `503 ec_unavailable` | *every* item failed because the daemon was unreachable |

A malformed **request** (missing/empty `hashes`, an invalid patch field) is still a top-level `400 bad_request` and returns the plain error envelope, not `results`. The `hashes` array is capped at 500 entries.

### Unknown values

A field whose value is not known is `null`, not a sentinel. `remaining_seconds` is `null` rather than `-1` when there is no ETA to compute; `last_upload_at`, `shared_since_at` and `last_seen_complete_at` are `null` rather than `0` when a file has never uploaded, has never been seen complete, or its `known.met` entry predates the field. On a client row, `parts_offered_count` is `null` when that client has not reported its part map -- distinct from `0`, which is a real answer and what a fresh source looks like -- and `remote_queue_position` is `null` when the client's queue is full, which the daemon signals with a `65535` sentinel rather than a position.

A key is **omitted** only where absence itself is the meaning: something the daemon never reported, rather than something known to be absent. `started_at` on [`GET /search`](#get-apiv1search) is the example, missing for a search this process did not start, and `result_count` is missing when the daemon is too old to send it, which has to stay distinguishable from a search that found nothing.

So: `null` means "no value", an absent key means "not reported", and neither is ever spelled `0` or `-1`.

This rule covers the whole surface, not just the download and shared objects. These keys are `null` when their value is unknown: `name`, `ip`, `port`, `kad_port`, `country_code`, `software`, `software_version`, `source_origin`, `obfuscation_state`, `first_seen_at` and `session_count` on [`GET /known_clients`](#get-apiv1known_clients); `part_progress_percent` and `parts_offered_count` on the client rows and the `client_*` events; `client_ecid`, `file_type`, `extension`, `min_size_bytes`, `max_size_bytes`, `min_source_count`, `min_bitrate_kilobits_per_second`, `min_duration_seconds`, `codec`, `title`, `album` and `artist` on [`GET /search`](#get-apiv1search), `client_ecid` on [`GET /friends`](#get-apiv1friends) and the `friend_*` events; `last_message` on [`GET /chats`](#get-apiv1chats); `token`, `label_value` and `extra` on the statistics tree; `ipv6`, `ipv6.state` and `ipv6.advertised` on [`GET /status`](#get-apiv1status); and `media` everywhere it appears. The address fields follow the same rule: `port` on [`GET /friends`](#get-apiv1friends) and the `friend_*` events; `ed2k.public_ip` and `ed2k.server_ip` on [`GET /status`](#get-apiv1status); `ipv6.public_ip` on [`GET /status`](#get-apiv1status); `public_ip` on [`GET /kad`](#get-apiv1kad); `server_ip` / `server_port` on [`GET /clients/{ecid}`](#get-apiv1clientsecid); `ip`, `ipv6` and `port` on [`GET /clients`](#get-apiv1clients) and the client detail row (also nulled by the `client_*` events), where `port` is `null` only when `ip` and `ipv6` both are; and `ed2k.server_port` on [`GET /status`](#get-apiv1status). The `status_changed` event nulls `ed2k.public_ip`, `ed2k.server_ip` and `ed2k.server_port` to match the REST row. Also `null` when unknown: `kad_port` on [`GET /api/v1/clients/{ecid}`](#get-apiv1clientsecid); `last_received_at` on [`GET /api/v1/downloads`](#get-apiv1downloads) and [`GET /api/v1/downloads/{hash}`](#get-apiv1downloadshash); `node_id` on [`GET /api/v1/kad`](#get-apiv1kad); and `server_name` on [`GET /status`](#get-apiv1status) and [`GET /clients/{ecid}`](#get-apiv1clientsecid), which `status_changed` nulls too. The client objects follow suit: `name`, `software`, `software_version`, `reported_os`, `download_file_name`, `upload_file_name`, `upload_file_hash`, `download_file_hash`, `obfuscation_state`, `source_origin`, `contact_route`, `connection_route`, `connection_transport` and `client_mod_name` on [`GET /clients`](#get-apiv1clients), the client detail row and the `client_*` events. And the reachability field: `connected` on [`GET /friends`](#get-apiv1friends), [`GET /chats`](#get-apiv1chats), [`GET /known_clients`](#get-apiv1known_clients) and the client objects, is `null` on a daemon that does not report peer connectivity - unknown, rather than a guessed "offline". One quantity, one key on every resource that carries it (R6). On [`GET /preferences`](#get-apiv1preferences), these read `null` while the flag in brackets is `false`: `connection.ip_versions` and `connection.ipv6_advertising` (`connection.ipv6_supported`), `connection.natt_preferred_transport` (`connection.natt_supported`), `advanced.write_buffer_limit_mebibytes` (`advanced.write_buffer_limit_supported`), `advanced.log_level` (`advanced.log_level_supported`), `advanced.kad_max_served_buddies` (`advanced.kad_max_served_buddies_supported`), and `advanced.debug_categories` and `advanced.debug_categories_enabled` (`advanced.debug_categories_supported`). The seven `remote_controls.external_connections.*` keys are `null` from a daemon that does not report them.

`media` is the one place this reaches an **object** rather than a scalar, so a client tests `media === null` before reaching into it -- which it had to do regardless, since the object's own fields can be absent.

Five keys stay omitted, because for them absence really is the meaning: `started_at` and `result_count` on [`GET /search`](#get-apiv1search) as described above, `key` on a statistics node (absent from a daemon too old to send it), `ratio_session` / `ratio_total` on the statistics ratio node (each absent when the daemon could not compute it), and `parts` under [`?include_parts=true`](#get-apiv1downloadshashclients--get-apiv1sharedhashclients) -- there the caller opted in, so the key's absence answers a question they did not ask.

Opting out is not one of them. `parts`, `next_requested_part_index` and `downloading_part_index` are all absent from a client row unless `?include_parts=true` was asked for, but that absence is a property of the request, not a fact about the client, so it is not what the null-versus-absent rule above is about. Under the flag the two index keys are *always* present — `null`, never absent, wherever the index does not apply — which is why only `parts` is in the list above.

### Priority levels

`priority` appears on four resources and accepts three different sets. The differences are deliberate rather than drift, and they reflect what the daemon can actually store:

| Resource | Accepted |
|---|---|
| Downloads (`PATCH /downloads`, `PATCH /downloads/{hash}`) | `low`, `normal`, `high`, `auto` |
| Shared files (`PATCH /shared`, `PATCH /shared/{hash}`) | `very_low`, `low`, `normal`, `high`, `release`, `auto` |
| Categories (`POST /categories`, `PATCH /categories/{index}`) | `very_low`, `low`, `normal`, `high`, `release`, `auto` |
| Servers (`PATCH /servers/{ecid}`) | `low`, `normal`, `high` |

`very_low` and `release` are upload-side levels only: the `.part.met` loader clamps anything outside low/normal/high back to normal on restart, so a download pinned to one of them would silently lose it. Categories take the full six-level set on both read and write (see below), even though they apply their priority to member files as a *download* priority. Servers have three levels and no `auto`.

A rejection names the set that endpoint accepts, so sending a wrong value tells you the right ones. Note that a file which is both downloading and shared carries two independent priorities from the two sets, and changing one does not affect the other.

**Categories read and write the same six levels.** A category's `priority` is formatted on read from the same file-priority set as downloads and shared files, so `GET /api/v1/categories` can report `very_low` or `release` -- and `POST` / `PATCH` accept them, so a read-modify-write round-trip cannot fail on a field the client never touched (R9). The narrower four-value set still applies to downloads, whose read side cannot produce the other two.

Reaching it takes a category whose stored priority was not set through this API or the desktop: the desktop's category priority control offers only Low / Normal / High / Auto, and `CDownloadQueue::SetCatPrio` applies whatever it is given as a *download* priority, which is the same four. A hand-edited `amule.conf`, or another client, is what it would take.

The asymmetry is left in place deliberately. Clamping on read would have the API report `high` for a category the daemon holds as `release`, and the client's write-back would then persist that lie; widening the write domain would let the value survive one session and be clamped to normal by the partfile loader on the next restart, which is the silent rewrite the download set refuses those two levels to avoid. Between two ways of quietly changing a user's setting and one documented sentence, the sentence wins.

### Localization and number formatting

The API is a machine contract: **all API text is English and all numbers use the C locale** (a `.` decimal separator, no digit grouping), independent of the `amuleapi`/`amuled` locale or the `--locale` option. Localization is a client concern.

- **Text** — enum-like fields (download status, priorities, upload/connection states) and the `/stats/tree` node label templates cross the wire in English. Strings relayed from amuled (for example `error.message` on an `amuled_rejected` failure, or connect/disconnect `message` fields) are passed through verbatim and are never translated by amuleapi.
- **Numbers** — every JSON number is C-locale. `/stats/tree` values are raw and typed (seconds, bytes, bytes/second, …) so the client does its own formatting and localization; nothing arrives pre-formatted with a locale's decimal separator.

Explicitly **out of scope** (not English-normalized): `GET /api/v1/logs/amule` content — daemon log lines are gettext-translated at the daemon's locale by nature — and user/external data such as file names, category names and comments, and server names and descriptions.

### Error envelope

Every non-2xx response carries the same shape:

```json
{
  "error": {
    "code": "machine_readable_token",
    "message": "human-readable explanation"
  }
}
```

`code` is stable across releases; alert on `code`, not on `message`. The catalog at the bottom of this file lists every code emitted by the dispatcher.

### ETag and conditional GET

Every `GET` or `HEAD` that returns `200` carries an `ETag` header. Clients that re-fetch should send `If-None-Match: "<etag>"` and accept `304 Not Modified` (no content, ETag preserved). `If-None-Match` accepts `*`, a comma-separated list, and weak `W/"..."` validators.

The validator is memoized for two collections only, `/downloads` and `/shared`, keyed on the target plus a revision that every writer of those bodies advances. Repeated GETs between changes skip the body hash; everything else on the surface is hashed per request. Eligibility is opt-in rather than exclusion-based, because a resource qualifies only if its body moves solely when the state moves AND is identical for every caller. Anything with its own cache, an append-only mirror, a refresh-on-read, a live daemon roundtrip per request, or a per-caller body is simply not in the set. `/auth/session` is per-caller and is additionally marked `Cache-Control: private, no-store` (see below).

`HEAD` returns the same headers as the equivalent `GET`, including `ETag` and a `Content-Length` describing the body the `GET` would return, and no content -- on every status, not only `200`. The one exception is [`GET /api/v1/events`](EVENTS.md): its body is an unbounded chunked stream, so a `HEAD` there reports the stream's headers and no length. Note that this is why `curl -X HEAD` appears to hang or fail: `-X` only changes the method string, leaving curl waiting for a body that a HEAD response correctly never sends. Use `curl --head` (or `-I`).

A validator names one representation, not one URL. When a response is compressed the `ETag` carries a `-gzip` suffix, so the gzipped and identity forms of the same resource never share a validator, and an `If-None-Match` is only a hit against the form the current request would actually receive. A client that stored `"abc123-gzip"` and then re-fetches with `Accept-Encoding: identity` gets a `200` with the identity body, which is the correct answer -- the stored entry does not describe it. Store the validator alongside the encoding you received, which is what an HTTP cache does anyway.

**Caching policy.** Any request that presented credentials -- a bearer token or the session cookie -- is answered `Cache-Control: private` with `Cookie` added to `Vary`. `private` keeps the response out of shared caches, while still letting the client's own cache hold it and revalidate with `If-None-Match`; `no-store` would forbid that too and there would be no stored entry left for the conditional GET above to match. [`GET /api/v1/auth/session`](#get-apiv1authsession) is the deliberate exception and is `private, no-store`: it carries the credential itself, which should not be written down anywhere. Requests without credentials are left cacheable. Static assets are the other case. The WebUI shell and its bundles are byte-identical for every caller, so an authenticated request for one is answered exactly as an anonymous request is, and they carry `public, no-cache`. Both tokens do work. `no-cache` means revalidate every time -- not "do not store": the copy stays cached and an unchanged bundle costs one conditional request answered `304`. `public` is what lets a shared cache in front of the daemon keep one copy rather than one per caller: RFC 9111 §3.5 bars a shared cache from reusing a response to a request that carried an `Authorization` header unless the response is marked `public`, `must-revalidate` or `s-maxage`, and `no-cache` is not on that list. The browser WebUI is not the case that engages this -- it authenticates by cookie, which is why the authenticated stamp above adds `Cookie` to `Vary` rather than relying on §3.5 at all. A bearer-token client fetching the same shell is the case that engages it.

There is no freshness lifetime on them because these filenames carry no content hash: `index.html`, `app.js` and `app.css` keep their names across a rebuild, so a `max-age` would let an upgraded daemon keep serving the old shell until the entry expired, and -- since each asset expires on its own clock -- pair a new shell with an old bundle. `must-revalidate` would not prevent that: it governs what a cache may do once an entry is *already* stale (RFC 9111 §5.2.2.2), not whether it may be used while fresh.

The [country flags](#get-flagscodepng) take the opposite trade and keep `public, max-age=86400`. That artwork is compiled into the daemon, so it changes only with a new build, and a client list is a page full of `<img>` tags: a day of freshness turns those into cache hits instead of one conditional request per distinct country per reload. The `max-age` is what bounds how long an upgraded daemon can keep serving the old art -- a day, not forever.

Mutations (`POST`/`PATCH`/`DELETE`) and error responses are never ETag-stamped; the body always ships.

### CORS

If `amuleapi.conf[Server]/AllowCORS=1`:

- Every response carries `Vary: Origin`.
- The origin is echoed in `Access-Control-Allow-Origin` if either the allowlist is empty (any-origin echo) or the request's `Origin` header matches a configured entry.
- **`Access-Control-Allow-Credentials: true` is sent only for an origin the allowlist names.** With an empty allowlist the echo is `*`-equivalent, and granting credentials there would let any site the user happens to visit call this API with their session cookie and read the replies, which is what the same-origin policy exists to prevent. Anonymous cross-origin reads still work with an empty allowlist; a **credentialed** cross-origin client needs its origin listed in `amuleapi.conf[Server]/CorsOriginAllowlist`: a comma-separated list, entries trimmed, matched by exact string equality against the request's `Origin` header. An origin is a scheme, host and port (`https://app.example.com`, or `http://localhost:5173` in development) with no path and no wildcards, so `https://example.com` does not cover `https://www.example.com` and the two ports of the same host are two entries.
- A cookie-authenticated write from an origin not in the allowlist is refused, see [Cross-origin writes](#cross-origin-writes).
- Allowed responses carry `Access-Control-Expose-Headers: ETag, Allow, Retry-After` so clients can read the validator, the supported-method list from a `405`, and the back-off hint from a `429` or `503`, from JS.
- Preflight (`OPTIONS` with `Access-Control-Request-Method`) returns `204` with `Access-Control-Allow-Methods: GET, HEAD, POST, PUT, PATCH, DELETE, OPTIONS`, `Access-Control-Allow-Headers: Authorization, Content-Type, If-None-Match, Last-Event-ID`, and `Access-Control-Max-Age: 86400`.

### Path validation

The dispatcher rejects paths containing NUL, encoded NUL (`%00`), encoded `..` (any case of `%2e%2e`), or a literal `..` segment with `400 bad_request` before routing. Defence-in-depth against a future endpoint that admits path captures.

**Trailing slash.** Under `/api/`, one trailing `/` is stripped before routing, so `/api/v1/status/` and `/api/v1/status` are the same request. Exactly one is stripped: `//` is a malformed path rather than a synonym, so `/api/v1/downloads//` does not reach `/api/v1/downloads`. The rule stops at the API prefix: a static asset path is a filesystem path, where a trailing slash means a directory.

**Empty path captures.** A segment standing in for a `{capture}` cannot be empty. Every capture names a resource (a hash, an ECID, an index, an address), so a path that binds one to the empty string matches no route and is `404 not_found`, rather than reaching a handler and being rejected there with whatever status that endpoint happens to use.

### Request size limits

- HTTP header section: hard cap 16 KiB. Exceeding it is `431 headers_too_large`.
- Request body: hard cap 1 MiB. Exceeding it is `413 payload_too_large`.
- A request that is not fully sent within 10 s is `408 request_timeout`.
- JSON nesting: `>32` opening `{` or `[` tokens → `400 bad_request`. Applies to every body parser and to the JWT header/payload sections of bearer tokens.

The first three are answered by the transport before any handler runs, and each closes the connection after answering, with `Connection: close` on the response.

## Naming rules

Every path segment, query parameter and JSON key on this surface follows the rules below. They exist so a client can predict a name instead of looking it up, and so a reviewer has something to point at other than taste.

| # | Rule |
|---|---|
| **R1** | `snake_case` for every path segment, query parameter and JSON key. |
| **R2** | **Units live in the name, spelled out.** `_bytes`, `_bytes_per_second`, `_seconds`, `_minutes`, `_ms`, `_percent` (always 0-100). A bare number is only acceptable for a dimensionless count. See the note below on why rates are spelled out rather than abbreviated. |
| **R3** | **Timestamps are integer unix seconds and end in `_at`.** One representation, not two: no parallel ISO-8601 twin. Formatting is a client concern. |
| **R4** | **Booleans carry no `is_`/`has_`/`can_` prefix.** A boolean already reads as a predicate: an adjective or past participle (`connected`, `incomplete`, `recursive`), or an `_enabled`/`_supported` suffix on a stateful noun. A boolean is never a field holding a count, a bare command-verb that reads as an imperative, or a reserved word. |
| **R5** | **Counts end in `_count`** — except inside an object that already names the thing being counted, where the parent carries it (`sources.total`, `sources.transferring`). The pagination envelope keeps `total` for "matching items before the window". |
| **R6** | **One concept, one key, everywhere.** The same quantity does not get one name on one resource and another on the next. |
| **R7** | **A `sort` value *is* the response key it orders by**, spelled identically, dotted for nested keys (`sort=sources.total`). No stripped suffixes and no per-endpoint mapping table. |
| **R8** | **No implementation vocabulary in public names.** EC tag names, C++ member names, aMule config-file section names and on-disk format details stay internal. Protocol terms aMule's own UI shows the user — `ed2k`, `kad`, `a4af`, `ich`, `aich`, `ecid` — stay, and are expanded once here. |
| **R9** | **A writable field accepts the values the same field returns.** Where a write is really a command it belongs in a differently-named key (`action`), not in the read field's name. |
| **R10** | **Always emit the key.** An unknown value is `null`, never an omitted key and never a `0`/`-1` sentinel. The few deliberate exceptions are enumerated under [Response model](#response-model). |
| **R11** | **Group by quantity, not by scope.** A sub-object earns its place when it groups *different* quantities (`sources`, `progress`, `media`). One quantity split by time window does not — the window belongs in the key, not in a wrapper. |
| **R12** | **One word for the remote party: `client`.** `address` is not used in a key, a path or an enum value. `source` is not a synonym: a source is a client *in a role with respect to one file*, so it survives only where that relation is what is being described (`sources.total`, `source_origin`). |

### Why rates are spelled out

A byte rate is `_bytes_per_second`, not `_bps`. The abbreviation was considered and rejected: in networking `bps` means **bits** per second, and every rate on this surface is bytes. The neighbouring fields make that trap concrete rather than theoretical — [`GET /downloads/{hash}`](#get-apiv1downloadshash) returns `size_bytes` and `completed_bytes` beside `speed_bytes_per_second`, and `(size_bytes - completed_bytes) / speed` is the most natural thing to compute from the object. Two adjacent, identical-looking fields differing by 8x with nothing on screen to say so is a worse failure than a long name, because a name is visible and a factor of 8 is not.

The same reasoning gives the media bitrate its full spelling. `media.bitrate_kilobits_per_second` really is kilo**bits** — the helper reports bits per second and the core divides by 1000 — so it is the one quantity on the surface that is not bytes, and the one place `kilo` means 1000 rather than 1024. Abbreviating it would put the surface's only bit-valued rate one character away from its byte-valued ones.

The bandwidth settings under `connection` are the one place a rate is not per-byte: `max_download_kibibytes_per_second`, `max_upload_kibibytes_per_second`, `upload_slot_min_kibibytes_per_second`, `download_capacity_kibibytes_per_second` and `upload_capacity_kibibytes_per_second` carry the KiB/s figure the user types, unconverted, because the core stores and enforces it in those units (`GetMaxUpload() * 1024`). `kibibytes` is spelled out for the same reason every other unit is, and it says 1024 without the reader having to guess which `k` this is.

## Endpoint catalog

The catalog below is grouped by resource. Each entry documents:

- **Method + path**
- **Auth** — `NONE`, `GUEST` (any authenticated role), or `ADMIN`
- **Query parameters** if any
- **Request body schema** for endpoints that consume one
- **Response status + body**
- **Error codes the endpoint can emit** beyond the universal `unauthorized` / `forbidden` / `rate_limited` (those are documented in §Response model above and are not repeated per endpoint)

Curl examples use `$HOST` for `127.0.0.1:4713` and `$TOKEN` for a previously-issued bearer.

---

### System

#### `GET /api/v1/health`

**Auth:** `NONE`. A probe has to work before anyone holds a token.

```json
{ "status": "ok", "ec_connected": true, "snapshot_ready": true }
```

**Liveness, not readiness.** The status is `200` whenever the HTTP server is answering, so a container, systemd or load-balancer probe never restarts a healthy process just because `amuled` went away. Readiness is in the body instead: `ec_connected` is whether the last refresh from amuled succeeded and `snapshot_ready` is whether the first refresher tick has landed. A caller that wants readiness keys on those two fields; a caller that wants liveness keys on the status code.

The handler touches no EC. amuleapi serialises EC through one worker, so a probe that waited on the daemon could block behind an unrelated slow mutation and time out, reporting the service as down when it is merely busy.

`HEAD` is supported. Any other method is `405` with `Allow: GET, HEAD`.

**Conditional requests.** The body is small and changes only when those two flags change, so the usual `ETag` applies and a probe that sends `If-None-Match` will get `304 Not Modified`. That is a healthy answer, not an outage. A checker that treats anything other than `200` as failure should either not send the header or accept `304`.

#### `GET /api/v1/version`

**Auth:** `NONE` for the identity fields, so an unauthenticated caller can negotiate versions. Use [`GET /api/v1/health`](#get-apiv1health) for liveness probing rather than this endpoint.

The `update` object is **omitted unless the request is authenticated**: it reports whether this daemon is running an outdated build, which is not something an unauthenticated caller on a deliberately reachable interface should learn. A client showing an "update available" banner is already authenticated when it does. Sending no credential is not an error here — the response is `200` with the identity fields, and it does not count against the [generic 401 limiter](#rate-limiting). Sending a *bad* one is also `200` without `update`, but does count.

```sh
curl -s http://$HOST/api/v1/version
```

**Response:** `200 OK`

```json
{
  "service": "amuleapi",
  "api_version": "v1",
  "amuleapi_version": "GIT rev. 3.0.1-773-g500293ba3",
  "daemon_version": "GIT rev. 3.0.1-773-g500293ba3",
  "update": {
    "check_enabled": true,
    "checked": true,
    "latest_version": "3.0.1",
    "available": false,
    "last_checked_at": 1783675590
  }
}
```

| Field | Meaning |
| --- | --- |
| `service` | Always `"amuleapi"`. |
| `api_version` | REST contract version served on this path (`"v1"`). |
| `amuleapi_version` | amuleapi's **own** build version. On a tagged release this is the release number (`"3.0.1"`); on a development build it is `"GIT"` followed by the revision (`"GIT rev. 3.0.1-773-g500293ba3"`), because `"GIT"` alone is the same string for every snapshot and identifies nothing. |
| `daemon_version` | Version of the **connected amuled**, from the EC handshake, in the same spelling as `amuleapi_version` above. Empty string when EC is not (yet) connected, or when the daemon is old enough not to advertise it. Normally equal to `amuleapi_version` (both are built from the same source tree), but they can differ if a mismatched amuleapi is pointed at a different amuled. On development builds the revision makes that comparison meaningful, which bare `"GIT"` could not. |
| `update` | Update-availability, **relayed from the connected daemon** — amuleapi never contacts GitHub itself. See the sub-table. |

The `update` object:

| Field | Meaning |
| --- | --- |
| `check_enabled` | `true` only when the daemon can check **and** is configured to: built with `ENABLE_VERSION_CHECK` **and** its `NewVersionCheck` preference on. `false` for OS-package builds, the preference off, or a pre-3.1 daemon. When `false`, a client should show nothing. |
| `checked` | `true` once the daemon has completed at least one check this session (so `latest_version` is known). The daemon checks at startup; use `POST /api/v1/version/check` to trigger a fresh one. |
| `latest_version` | Latest release string (e.g. `"3.0.1"`); `null` when not yet checked or unavailable. |
| `available` | `true` when a newer release exists, `false` when up to date, `null` when unknown (not yet checked or disabled). |
| `last_checked_at` | Unix time (seconds) the last check completed; `null` when never checked. Useful because checks are startup-only unless re-triggered. |

#### `POST /api/v1/version/check`

**Auth:** `ADMIN`

Triggers an on-demand version check **on the daemon** (amuleapi does not fetch GitHub itself). Fire-and-forget: the request returns as soon as the daemon accepts it, and the result appears on a subsequent `GET /api/v1/version` once the async check completes. Throttled by the daemon to respect GitHub's rate limit.

```sh
curl -s -X POST -H "Authorization: Bearer $TOKEN" http://$HOST/api/v1/version/check
```

**Response:** `202 Accepted`, with no body. The check runs asynchronously; the outcome arrives on the `logs` channel and in [`GET /api/v1/version`](#get-apiv1version).

**Errors:**

| Status | `error.code` | When |
| --- | --- | --- |
| `409` | `version_check_unavailable` | The daemon can't check (`update.check_enabled` is `false`). |
| `429` | `version_check_throttled` | A check ran too recently; retry shortly. Distinct from the auth limiter's `rate_limited`, which also answers `429` but ends the session. |
| `503` | `ec_unavailable` | The EC round-trip to amuled failed, or the first snapshot has not landed yet. |

The snapshot gate matters at startup: `version_check_available` defaults to false, so before the first EC tick this route answers `503` (a condition a client can retry) rather than `409 version_check_unavailable`, which would blame the daemon's configuration for amuleapi not having read it yet.

#### `GET /api/v1/status`

**Auth:** `GUEST`

Returns the current connection state, network state, and headline throughput counters.

```sh
curl -s -H "Authorization: Bearer $TOKEN" http://$HOST/api/v1/status
```

**Response:** `200 OK`

```json
{
  "ec_connected": true,
  "search_all_supported": true,
  "search_metadata_supported": true,
  "ed2k": {
    "state": "connected",
    "high_id": true,
    "user_id": 1234567890,
    "public_ip": "210.2.150.73",
    "connected_since_at": 1751000000,
    "server_name": "eMule Server",
    "server_ip": "203.0.113.5",
    "server_port": 4242,
    "network": { "user_count": 312000, "file_count": 75000000 }
  },
  "kad": {
    "state": "connected",
    "firewalled_tcp": false,
    "connected_since_at": 1751000000,
    "network": { "user_count": 5400000, "file_count": 1400000000, "node_count": 2400 }
  },
  "ipv6": {
    "state": "verified_by_server",
    "advertised": true,
    "public_ip": "2001:db8::1"
  },
  "speeds": {
    "download_speed_bytes_per_second": 4500000,
    "upload_speed_bytes_per_second": 50000,
    "download_overhead_bytes_per_second": 8700,
    "upload_overhead_bytes_per_second": 1100
  },
  "disk": { "temp_free_bytes": 48318382080, "incoming_free_bytes": 48318382080 },
  "queue": { "waiting_upload_client_count": 12, "download_source_count": 1843 }
}
```

`search_all_supported` reports whether the connected daemon advertises `EC_TAG_CAN_SEARCH_ALL`; use it to offer All in a search form. The capability is read from the EC handshake and is returned by REST `/status` and SSE `status_changed`.

`search_metadata_supported` does the same for `EC_TAG_CAN_SEARCH_METADATA`: whether the daemon applies the media filters of `POST /search` (`min_bitrate_kilobits_per_second`, `min_duration_seconds`, `codec`, `title`, `album`, `artist`). A client reads it to disable those fields instead of waiting for `503 ec_unsupported`. Like `search_all_supported`, it is additive and read from the EC handshake, and it is `false` while the daemon is unreachable.

`ec_connected` is `false` while amuleapi can't reach the underlying amuled, or when its last refresh failed. In that state, an endpoint that needs its own EC round-trip can return `503 ec_unavailable`. The lists that amuleapi refreshes by itself, such as `/downloads`, `/shared`, `/clients` and `/servers`, keep the rows they had.

`ed2k.connected_since_at` / `kad.connected_since_at` are unix timestamps of the most recent connect, `0` while not connected — gate on `ed2k.state` / `kad.state` rather than trust a `0` timestamp alone.

**Network figures are `null` while their network is down.** `ed2k.network.user_count` / `.file_count`, `kad.network.user_count` / `.file_count` / `.node_count`, and `kad.firewalled_tcp` are all `null` unless the corresponding `state` is `connected`. They are measurements of a network, and there is no measurement when not attached to one -- see [Unknown values](#unknown-values). `kad.network.node_count` is this node's own routing-table size, not a network estimate. Sample values above are the connected case.

**`kad.firewalled_tcp` is named for its transport.** It is the TCP half of a pair; [`GET /api/v1/kad`](#get-apiv1kad) reports `firewalled_udp` alongside it. The two are independent measurements taken by different mechanisms, not a verdict and a refinement of it. See the `/kad` field table for what each one measures.

**Our eD2k identity.** `ed2k.user_id` is the id the connected server assigned us, and `ed2k.high_id` is `true` when it is a HighID — an id `>= 16777216`, the same threshold the client-side `high_id` on [`GET /clients/{ecid}`](#get-apiv1clientsecid) uses. A HighID **is** our public IPv4 packed into that integer, which is where `ed2k.public_ip` comes from; a LowID is a small number the server picked for a firewalled client and carries no address, so `public_ip` is `null` there.

While disconnected `user_id` is `0`, `public_ip` is `null` and `high_id` is `false` — so read `high_id` **together with `state`**: `false` means "LowID" only once `state` is `"connected"`, and means "no id yet" otherwise. The transient `0xffffffff` the daemon sends mid-connect is normalized to `0` and never appears.

**`ed2k.user_id` is not the same encoding as a client's `ed2k_user_id`.** [`GET /api/v1/clients/{ecid}`](#get-apiv1clientsecid) reports `ed2k_user_id` for a remote client, and the similar name invites the assumption that the two are interchangeable. They are not. Ours is stored exactly as the server sent it and is read least-significant-byte-first to produce `public_ip`; a client's HighID is **byte-swapped** on the way in. A consumer that compares the two values, or feeds one through the other's IP decoder, gets a reversed address. The `>= 16777216` HighID threshold *is* common to both; the byte order is not.

**Our IPv6 advertising.** `ipv6` says whether the daemon gives servers and clients its IPv6 address, and why. `ipv6.public_ip` is the global IPv6 address the daemon chose from its interfaces, or `null` when it has none. The daemon chooses an address even when it does not advertise it. `ipv6.advertised` is `true` when servers and clients receive that address. `ipv6.state` gives the reason. The daemon checks the reasons in the order of this table and reports the first that applies:

| `state` | `advertised` | Meaning |
| --- | --- | --- |
| `ipv4_only` | `false` | `connection.ip_versions` is `"ipv4_only"`. |
| `proxy_enabled` | `false` | A proxy is in use. The proxy carries IPv4 only. |
| `listener_ipv4_only` | `false` | The listener does not accept IPv6: the bind address is an IPv4 address, or the host could not open an IPv6 socket. |
| `no_global_ip` | `false` | No interface has a global IPv6 address. |
| `never` | `false` | `connection.ipv6_advertising` is `"never"`. |
| `contradicted` | `false` | Several clients see us arrive from a prefix that this host does not hold (IPv6 NAT). This stops advertising for up to a day, also with `"always"`. |
| `always_probe_failed` | `true` | `connection.ipv6_advertising` is `"always"`, but the server's dial-back probe could not reach the address. |
| `always` | `true` | `connection.ipv6_advertising` is `"always"`. |
| `probe_failed` | `false` | The server's dial-back probe could not reach the address. |
| `verified_by_server` | `true` | The server's dial-back probe reached the address. |
| `verified_by_inbound_connection` | `true` | A client outside our /48 connected to the address in the last 24 hours. |
| `waiting_for_probe` | `false` | The connected server announces the dial-back probe and has not reported a result yet. |
| `unverified` | `false` | Nothing has verified the address yet, and the connected server does not probe, or there is no server. |

The last five rows apply with `"when_verified"`. A `state` that this amuleapi does not know reads `null`, and `advertised` with it. `ipv6` is `null` when the daemon does not report it: a daemon built without IPv6, or an older one. The state changes without a reconnect, so read it from the `status_changed` event rather than once.

**Overhead is additive.** `speeds.download_overhead_bytes_per_second` / `upload_overhead_bytes_per_second` are protocol and control traffic, counted **separately** from `download_speed_bytes_per_second` / `upload_speed_bytes_per_second` rather than being part of them — the desktop shows them as a second figure in parentheses. Both are `0` when the daemon reports nothing.

**Disk figures may be `null`.** `disk.temp_free_bytes` is free space on the filesystem holding the part files, `disk.incoming_free_bytes` where finished downloads land. Either is `null` when the daemon has no figure — the first seconds after startup, or a directory it cannot stat, such as an unreachable network mount. `null` rather than `0`, because `0` would read as a full disk.

The two are **equal whenever Temp and Incoming share a filesystem**, which is the default layout — that is correct, not a bug. `incoming_free_bytes` describes the **default category's** incoming directory; a category pointed at another filesystem is not covered, because the daemon publishes no per-category figure.

To reproduce the desktop's low-space warning, compare `temp_free_bytes` against the bytes still to write across the queue (`size - completed_bytes` summed over [`GET /downloads`](#get-apiv1downloads)), or against the `files.min_free_space_mebibytes` preference when `files.stop_on_low_disk_space` is on. Note that preference is in **MiB** while these fields are bytes.

**Errors:** `503 ec_unavailable` if amuleapi hasn't received its first EC snapshot yet.

---

### Authentication

#### `POST /api/v1/auth/login`

**Auth:** `NONE`

Mints a JWT for the role that matched the supplied password.

**Query parameters:** `?include_token=true` (optional) — also return the token in the body. Equivalent to sending `Accept: application/jwt`.

**Body:**

```json
{ "password": "string" }
```

**Default (cookie) request:**

```sh
curl -i -X POST http://$HOST/api/v1/auth/login \
  -H 'Content-Type: application/json' \
  -d '{"password":"adminpass"}'
```

```
HTTP/1.1 200 OK
Set-Cookie: amuleapi_token=eyJhbGciOi...; HttpOnly; SameSite=Strict; Path=/api/v1; Max-Age=86400
Content-Type: application/json

{"role":"admin","expires_at":1781434800,"session_id":"b3iY9oA1tUW2pK...","allowlisted":false,"user":null,"logout_url":null}
```

**Token opt-in request:**

```sh
curl -s -X POST "http://$HOST/api/v1/auth/login?include_token=true" \
  -H 'Content-Type: application/json' \
  -d '{"password":"adminpass"}'
```

```json
{
  "token": "eyJhbGciOi...",
  "role": "admin",
  "expires_at": 1781434800,
  "session_id": "b3iY9oA1tUW2pK...",
  "allowlisted": false,
  "user": null,
  "logout_url": null
}
```

`expires_at` is unix seconds, like every other `_at` key on this surface.

**Errors:**

- `400 bad_request` — body missing/non-object/missing `password`/non-string `password`.
- `401 invalid_credentials` — password didn't match any configured role.
- `429 rate_limited` — login limiter armed; `Retry-After` set.
- `503 login_disabled` — no admin and no guest password configured.

#### `POST /api/v1/auth/logout`

**Auth:** `GUEST`

Adds the bearer's `jti` to the server-side revocation list (TTL = JWT's `exp`) and emits a clear-cookie. An [`/events`](EVENTS.md#session-end) stream opened with the token closes too. Idempotent: a token that is already revoked still gets `204` so a double-tap on a logout button doesn't surface a confusing "session expired" toast.

`204 No Content`, no body: the clear-cookie header is the whole result, and an `{"ok": true}` body would only restate the status code.

```sh
curl -i -X POST -H "Authorization: Bearer $TOKEN" http://$HOST/api/v1/auth/logout
```

**Response headers:** `Set-Cookie: amuleapi_token=; HttpOnly; SameSite=Strict; Path=/api/v1; Max-Age=0`.

#### `GET /api/v1/auth/session`

**Auth:** `GUEST` for an existing session. Address-based and reverse proxy
sign-in can start a session without a cookie or bearer token.

Returns the session's role and expiry. Useful for SPA bootstrap.

With [address-based sign-in](#address-based-authentication-bypass), a directly
connected, listed peer with a missing, expired or rejected cookie gets a new
admin session and a `Set-Cookie` header. A valid session keeps its role,
including `guest`.
`HEAD` can also start a session and returns the same headers without a response body.
To get a token in the JSON response, start a session without sending an existing
cookie or bearer token. Use `GET` with `?include_token=true` or `Accept: application/jwt`.

```sh
TOKEN=$(curl -fsS "http://$HOST/api/v1/auth/session?include_token=true" | jq -er .token)
```

Using that token returns the details of the same address session without
issuing another token.

```sh
curl -s -H "Authorization: Bearer $TOKEN" http://$HOST/api/v1/auth/session
```

```json
{
  "role": "admin",
  "session_id": "b3iY9oA1tUW2pK...",
  "expires_at": 1781434800,
  "allowlisted": true,
  "user": null,
  "logout_url": null
}
```

`user` is the name a reverse proxy signed in, and `logout_url` is `[Auth]/ProxyAuthLogoutUrl`. Both are `null` for password and address sessions, and `logout_url` is also `null` when it is not configured.

With [reverse proxy sign-in](#reverse-proxy-sign-in) on, a request from a trusted address that carries the user header but no valid session for that user starts one. The answer is then `200` with a `Set-Cookie`, the same keys, and the same `?include_token=true` / `Accept: application/jwt` opt-in as `/auth/login`:

```sh
curl -i -H "Remote-User: alice" http://127.0.0.1:4713/api/v1/auth/session
```

```
HTTP/1.1 200 OK
Set-Cookie: amuleapi_token=eyJhbGciOi...; HttpOnly; SameSite=Strict; Path=/api/v1; Max-Age=86400
Content-Type: application/json

{"role":"admin","expires_at":1781434800,"session_id":"Xc1v8sQ0Wm3kLp...","allowlisted":false,"user":"alice","logout_url":"https://auth.example.com/logout"}
```

**Errors:** `401 unauthorized` when there is no valid session and neither address nor proxy sign-in applies.

---

#### `GET /api/v1/auth/passwords`

**Auth:** `ADMIN`

Reports which roles have a password configured. The passwords themselves are stored irreversibly and are never returned.

```sh
curl -s -H "Authorization: Bearer $TOKEN" http://$HOST/api/v1/auth/passwords
```

```json
{
  "admin_password_set": true,
  "guest_access_enabled": false
}
```

`guest_access_enabled` is simply whether a guest password exists.

---

#### `PATCH /api/v1/auth/passwords`

**Auth:** `ADMIN`

Changes the admin password, and turns guest access on or off or changes its password.

| Field | Type | Meaning |
|-------|------|---------|
| `current_password` | string | **Required.** The admin password as it is now. |
| `admin_password` | string | New admin password. Omit to leave it unchanged. |
| `guest_password` | string | New guest password. Implies `guest_access_enabled: true` unless that field says otherwise. Omit to leave it unchanged. |
| `guest_access_enabled` | bool | `false` clears the guest password, turning guest access off. Omit to leave the current state. |

Omitting a field means "leave it alone" — the same rule every other interface follows, and a necessary one, because a client cannot read a stored password back in order to resend it.

**Errors:** `400 bad_request` (body is not an object, a password field is not a string, `current_password` missing or wrong, or nothing to change), `429 rate_limited` (too many failed attempts on this IP), `500 internal_error` (the new credentials could not be written to disk).

`current_password` is required even though the caller already holds an admin token: a stolen token alone should not be enough to lock the real operator out. It is checked against the same per-IP limiter as `/auth/login`, so this is not a softer place to guess passwords.

```sh
curl -s -X PATCH -H "Authorization: Bearer $TOKEN" \
    -H 'Content-Type: application/json' \
    -d '{"current_password":"old-secret","admin_password":"new-secret"}' \
    "http://$HOST/api/v1/auth/passwords?include_token=true"
```

```json
{
  "admin_password_set": true,
  "guest_access_enabled": false,
  "token": "eyJhbGciOiJIUzI1NiIs...",
  "role": "admin",
  "expires_at": 1781521200,
  "session_id": "9pQ2xR7mLk4vTn...",
  "allowlisted": false,
  "user": null,
  "logout_url": null
}
```

The response re-issues the caller's session — same shape and same `?include_token=true` / `Accept: application/jwt` opt-in as `/auth/login`, cookie included. The replacement preserves the session source. Bearer clients should request and use the replacement token. Older password and address tokens are subject to the [credential change cutoff](#how-password-changes-affect-sessions).

**Errors**

| Status | Code | Cause |
|--------|------|-------|
| `400` | `bad_request` | no changeable field given; a password field is not a string; `admin_password` empty (the admin role cannot be removed); `guest_password` sent together with `guest_access_enabled: false` |
| `403` | `invalid_credentials` | `current_password` is not the admin password |
| `403` | `forbidden` | the token is a guest token |
| `429` | `rate_limited` | too many failed `current_password` attempts from this IP |
| `500` | `internal_error` | the credential file could not be written (permissions, full disk); the passwords are unchanged |

---

### Downloads

#### `GET /api/v1/downloads`

**Auth:** `GUEST`

Lists the current transfer queue. Completed entries (status `completed`) are excluded by default — they live in amuled's separate "awaiting clear" list and surfacing them inline confuses queue dashboards.

**Query parameters:**

- `status=active|all|completed` -- which part of the queue to list. Defaults to `active`, which is what is currently transferring; `completed` selects only finished downloads awaiting a clear, and `all` is both. Anything else is a `400`.
- `category_index=<index>` -- only the downloads in that category, by the `category_index` each download reports (`0` to `4294967295`; anything else is a `400`). `0` is the default category, not "all": leave the parameter out for every category. An index no category has gives an empty list. It combines with `status`, and `total` counts the filtered set.

```sh
curl -s -H "Authorization: Bearer $TOKEN" "http://$HOST/api/v1/downloads"
```

```json
{
  "downloads": [
    {
      "hash":          "8b54a3c2...",
      "name":          "ubuntu-26.04-desktop-amd64.iso",
      "ed2k_link":     "ed2k://|file|ubuntu...|3825..|8b54...|/",
      "size_bytes":    3825205248,
      "completed_bytes":     1142000000,
      "transferred_bytes":     1102450000,
      "speed_bytes_per_second":     4500000,
      "status":        "downloading",
      "priority":      "normal",
      "priority_auto": true,
      "category_index": 0,
      "last_received_at": 1767225600,
      "sources":  { "total": 217, "unavailable": 23, "transferring": 8, "a4af": 4 },
      "progress": { "percent": 29.85 },
      "kad_comment_lookup_running": false,
      "hashed_part_count": 0,
      "total_part_count": 394,
      "source_ecids": [ 1234, 5678 ]
    }
  ]
}
```

`progress.percent` is a float in the range **0-100** (not 0-1), per [R2](#naming-rules).

`status` is one of `"downloading"`, `"waiting"`, `"hashing"`, `"allocating"`, `"paused"`, `"stopped"`, `"completing"`, `"completed"`, `"erroneous"`, `"insufficient_disk"` or `"unknown"`. The last three are terminal-ish conditions a client must handle rather than fall through: `"erroneous"` is a failed partfile, `"insufficient_disk"` is one that ran the volume out of space, and `"unknown"` is a status code this version does not recognise. `"stopped"` is a paused file that has also dropped all its sources and reset its Kad source search (set via `PATCH` `action:"stop"`); it is distinct from `"paused"`, which retains its sources.

`priority` is the download priority — one of `"low"`, `"normal"` or `"high"` — and `priority_auto` is `true` when amuled is deriving that level automatically. Downloads never report `very_low` or `release`; those are shared/upload-side levels only. A file that is simultaneously downloading and shared carries two independent priorities: this download priority, and the upload priority reported by [`GET /api/v1/shared`](#get-apiv1shared). Changing one does not affect the other.

The list shape omits `progress.parts` to keep large libraries compact. Use the detail endpoint for per-part state.

`last_received_at` is the Unix time the daemon last received a block of the file (its own last-received stamp). It is `null` when the daemon has no stamp (see [Unknown values](#unknown-values)): a download added since the daemon started that has not received a block yet. After a restart the daemon reads the stamp from the `.part.met` file, which stores the `.part` file's modification time, so a download that has received nothing has a stamp too. Compare `completed_bytes`, not this, to learn whether any data has arrived. It is on the list so that a client can sort by it (`sort=last_received_at`, a download with no stamp counts as the oldest) without reading every file's detail.

`kad_comment_lookup_running` is `true` while an on-demand Kad notes lookup is in flight for the file (started by [`POST /downloads/{hash}/comments`](#post-apiv1downloadshashcomments)); it flips back to `false` when the lookup finishes. Because it lives on the download object, a client can watch the `download_updated` SSE event for the start → finish transition instead of polling.

`hashed_part_count` is the number of parts hashed so far by a pass running over the file — a `hashing` status, an [`AICH`](#post-apiv1sharedhashverify) hashset rebuild — and `0` when nothing is hashing. It is a count of completed parts, not the index of the part in flight, so it runs `0` → `total_part_count`; divide by `total_part_count`, which is on this row, for a percentage. No detail roundtrip is needed for it.

`source_ecids` are the ECIDs of the clients holding this file as an A4AF source — the same array, under the same name, that [`POST /downloads/{hash}/a4af`](#post-apiv1downloadshasha4af) returns, and `[]` when there are none. It is the one thing a per-file client list needs that [`GET /api/v1/clients`](#get-apiv1clients) and the `clients` SSE channel cannot say: A4AF is a relation between a client and a *file*, so it does not live on the client object. With it on the download event, a Clients panel driven by the `downloads` and `clients` channels can shade its A4AF rows from the stream instead of polling [`GET /downloads/{hash}/clients`](#get-apiv1downloadshashclients--get-apiv1sharedhashclients). Note the name is scoped to A4AF, not to sources at large — the count of *all* sources is `sources.total`.

The SSE `download_added` / `download_updated` event payload matches this object byte-for-byte.

**Errors:** `503 ec_unavailable`.

#### `GET /api/v1/downloads/{hash}`

**Auth:** `GUEST`

Detail view for a single partfile. `{hash}` is the 32-char MD4 hex hash (case-insensitive).

```sh
curl -s -H "Authorization: Bearer $TOKEN" \
  "http://$HOST/api/v1/downloads/8b54a3c20fae9e4b9f7e0c2c8c01b6b1"
```

Same envelope as the list item, plus the detail-only fields below (all omitted from the `GET /downloads` list to keep it lean):

| Field | Type | Meaning |
|---|---|---|
| `progress.parts` | array | One entry per ~9.28 MiB chunk: `{ "state": string, "sources": int }` — `state` is `complete`/`pending`/`unavailable` -- `complete` when the chunk is done, `pending` when a gap remains and at least one client offers it, `unavailable` when a gap remains and none does -- and `sources` counts clients offering that chunk. |
| `last_seen_complete_at` | int \| null | Unix ts a complete copy was last seen across sources; `null` when no complete copy has ever been seen, or the daemon does not report it. |
| `active_seconds` | int | Seconds spent actively downloading. |
| `available_part_count` | int | Number of parts available across the current sources. |
| `remaining_seconds` | int \| null | ETA in seconds, or `null` when stalled or paused (speed ≈ 0) and there is nothing to compute from. |
| `lost_to_corruption_bytes` | int | Bytes discarded to corruption. |
| `gained_by_compression_bytes` | int | Bytes saved by on-the-wire compression. |
| `ich_recovered_packet_count` | int | Packets recovered by **I.C.H.** (Intelligent Corruption Handling), the recovery pass aMule's own UI names. Packets, not bytes -- unlike its two byte-valued neighbours above. |
| `aich_hash` | string\|null | AICH master hash (base32), or `null` until the hashset exists. |
| `part_file_name` | string | The partfile's `.part` control-file basename (e.g. `001.part`). **Omitted entirely** once the download has completed (status `completed`, before `clear_completed`): a completed file structurally has no partfile, so the key is absent rather than `null`. Branch on key existence, or read `status`. |
| `directory` | string | Directory the file lives in on disk — the Temp directory while downloading, the destination directory once completed. |
| `upload_queue_count` | int | Clients waiting on this file's upload queue. |
| `my_comment` | string | The user's own comment on this file (`""` if none). Named apart from `comments[].comment`, which are *other clients'*. |
| `my_rating` | int | The user's own rating, `0`–`5` (`0` = unrated). See the [rating scale](#get-apiv1downloadshashcomments). |
| `a4af_auto` | bool | Whether automatic A4AF source-swapping is on for this file. See [A4AF](#post-apiv1downloadshasha4af). |
| `media` | object | Audio/video metadata — see [Media metadata](#media-metadata). **`null`** when the file has no probed metadata; the key is always present. |

**Errors:** `400 bad_request` (`{hash}` is not 32 hex characters), `404 not_found` (no partfile with that hash), `503 ec_unavailable`.

##### Media metadata

The `media` object (on both `GET /downloads/{hash}` and `GET /shared/{hash}`) carries the audio/video metadata amuled probed for the file. It is **`null`** when the file has not been probed (a non-media file, or one probing hasn't reached yet) -- the key is always present, so test `media === null` rather than for the key.

```json
"media": {
  "duration_seconds": 5400,
  "bitrate_kilobits_per_second": 1500,
  "codec": "H.264",
  "artist": "…",
  "album": "…",
  "title": "…"
}
```

| Field | Type | Meaning |
|---|---|---|
| `duration_seconds` | int | Duration in seconds. |
| `bitrate_kilobits_per_second` | int | Bitrate (kbps). |
| `codec` | string | Codec as the interface shows it (e.g. `"H.264"`). A display label, mapped from the codec id (the probed codec name, such as `h264`, or the FOURCC / audio format id a remote client advertised); an unmapped codec is passed through as advertised. The desktop renders the same label. |
| `artist` / `album` / `title` | string | Tag metadata; `""` when the file carries none. |

#### `GET /api/v1/downloads/{hash}/comments`

**Auth:** `GUEST`

The comments and ratings this download's **sources** report for the file (the desktop "Show all comments" list). Downloads-only — a completed/shared file has no live source list.

The list also includes any **Kad community notes** retrieved on demand via `POST` on this same path (see below). A Kad note's `username` is the responding node's IP address when the note carries one, otherwise the placeholder `Kad user`.

Entries whose comment matches the comment filter ([`message_filter.filter_comments`](#patch-apiv1preferences) with `comment_keywords`) are left out, as in the desktop list. The filter applies when the list is built, so changing it needs no new Kad lookup.

```sh
curl -s -H "Authorization: Bearer $TOKEN" \
  "http://$HOST/api/v1/downloads/8b54a3c2…/comments"
```

```json
{
  "total": 2,
  "kad_comment_lookup_running": false,
  "comments": [
    { "username": "alice",    "filename": "Some.Movie.mkv", "rating": 5, "comment": "great quality" },
    { "username": "Kad user", "filename": "some_movie.avi", "rating": 4, "comment": "" }
  ]
}
```

`kad_comment_lookup_running` is `true` while an on-demand Kad notes lookup (triggered by the `POST` below) is in flight; poll until it returns to `false` to know the lookup finished. Kad notes appear as ordinary entries whose `username` is the responding node's IP (or `Kad user` when the note carries no IP).

A per-source `rating` of `-1` means the source left a comment but no rating. Rating scale (from the desktop `GetRateString()`):

| value | meaning |
|---|---|
| 0 | Not rated |
| 1 | Invalid / Corrupt / Fake |
| 2 | Poor |
| 3 | Fair |
| 4 | Good |
| 5 | Excellent |

**Errors:** `400 bad_request` (`{hash}` is not 32 hex characters), `404 not_found` (no download with that hash), `503 ec_unavailable`.

#### `POST /api/v1/downloads/{hash}/comments`

**Auth:** `ADMIN`

Trigger an on-demand **Kad notes** lookup for this download (the desktop "Get from Kad" button). aMule asks the Kad network for community ratings/comments keyed on the file hash. The lookup is **asynchronous** on the daemon (it can take up to ~45 s); this call returns immediately with `202 Accepted`, and the retrieved notes then show up in the `GET` list above. Poll the `GET` endpoint to observe them arrive.

```sh
curl -s -X POST -H "Authorization: Bearer $TOKEN" \
  "http://$HOST/api/v1/downloads/8b54a3c2…/comments"
```

**Response:** `202 Accepted`, with no body. The lookup is asynchronous; results appear on the download's `comments` and via `kad_comment_lookup_running`.

**Errors:** `403 forbidden` (guest token — the lookup makes the daemon do network work, so it is `ADMIN`-only), `404 not_found` (no download with that hash), `503 ec_unavailable`, `400 amuled_rejected` (daemon refused, e.g. Kad not connected).

#### `GET /api/v1/downloads/{hash}/filenames`

**Auth:** `GUEST`

The distinct filenames this download's **sources** report for it, each with how many sources use that name (the desktop "File Names" list). Downloads-only — needs a live source list. Pair it with `PATCH /downloads/{hash}` `{ "name": … }` to implement the desktop "Takeover" flow (pick a source name, then rename).

```sh
curl -s -H "Authorization: Bearer $TOKEN" \
  "http://$HOST/api/v1/downloads/8b54a3c2…/filenames"
```

```json
{
  "filenames": [
    { "filename": "Some.Movie.2024.mkv", "source_count": 7 },
    { "filename": "some_movie.mkv", "source_count": 2 }
  ]
}
```

**Errors:** `404 not_found` (no download with that hash), `503 ec_unavailable`.

#### `GET /api/v1/downloads/{hash}/clients` / `GET /api/v1/shared/{hash}/clients`

**Auth:** `GUEST`

The clients of one file: sources serving it to us, clients pulling it from us, and — on the downloads side — A4AF sources parked on another file. Replaces the client-side join of the global `/clients` list against `download_file_hash` / `upload_file_hash`, which could never produce the A4AF rows.

Each entry is the [`/clients`](#get-apiv1clients) list object plus five keys:

| Key | Meaning |
|---|---|
| `role` | which direction this row moves the file: `"downloading_from"` — we pull the file from it (including queued); `"uploading_to"` — it pulls the file from us; `"both"`; `"none"` |
| `a4af` | `true` for a source parked on another file — the desktop's A4AF row |
| `parts` | the client's per-part bitmap, **only** when `?include_parts=true` |
| `next_requested_part_index` | index of the chunk queued next from this client, or `null`; **only** when `?include_parts=true` |
| `downloading_part_index` | index of the chunk currently in flight from this client, or `null`; **only** when `?include_parts=true` |

`role` and `a4af` are orthogonal: a pure A4AF row is `role: "none"`, `a4af: true`, but a client can be parked on another file *and* be pulling this one from us (`role: "uploading_to"`, `a4af: true`).

`parts` is opt-in because it is one boolean per chunk per client — a multi-TiB file is 100k+ entries each. It is exactly `total_part_count` entries, and it describes the file this row is about: the download bitmap for a `"downloading_from"` row, the upload bitmap for an `"uploading_to"` one. A client the core reports as holding every part comes back all-`true`. A pure A4AF row has no bitmap for this file and omits the key. **`parts` never appears in SSE payloads.**

`next_requested_part_index` and `downloading_part_index` are the two extra states the desktop paints on top of that bitmap — the chunk in flight in amber, the one queued behind it in pale yellow — turning a three-state bar into the desktop's five-state one. Both are `0`-based indices into `parts`, and both ride `include_parts` for the same reason: an index is meaningless without the bitmap it indexes, and a caller that did not ask for `parts` does not know the file's `total_part_count`. Under the flag both keys are always present, `null` rather than omitted whenever the index does not apply, so one query returns one row shape. `null` covers every such case: the client never reported the value, it reported the `0xffff` "nothing pending" sentinel, the index does not address a chunk of this file, the row is not a source for this file at all (`role: "uploading_to"` or a pure A4AF row, whose indices belong to whatever else that client is downloading), or the row carries no `parts` bitmap for the index to point into. `downloading_part_index` carries one further rule: it is `null` unless the client's `download_state` is `"downloading"`, because the daemon reports a stale `0` for a source that is merely connected or queued — treat a number here as "this chunk is arriving right now", which is what makes it safe to paint, and which is why it is named for the present tense rather than for a previous part. Note that `0` is a real chunk index, never a stand-in for unknown — see [`Unknown values`](#unknown-values). Neither key ever appears in SSE payloads.

The file's own three-state part view (`complete` / `pending` / `unavailable`) is on [`GET /downloads/{hash}`](#get-apiv1downloadshash); combine it with this bitmap and the two indices above to render the desktop's five-state per-source bar.

Both routes accept `limit` / `offset` / `sort` / `order` exactly as `/clients` does. A partfile with at least one completed chunk is both a download and a shared file, and then **both routes return the same body** — they differ only in which collection the hash must belong to, which is what the `404` checks.

```sh
curl -H "Authorization: Bearer $TOKEN" \
  "http://$HOST/api/v1/downloads/8b54a3c2…/clients?include_parts=true"
```

**Errors:** `404 not_found` (no download / no shared file with that hash), `400 bad_request` (bad list params, or an `include_parts` that is not a boolean), `503 ec_unavailable`.

#### `POST /api/v1/downloads/{hash}/a4af`

**Auth:** `ADMIN`

> `POST` only; a `GET` here answers `405`. A4AF sources are rows of [`GET /downloads/{hash}/clients`](#get-apiv1downloadshashclients--get-apiv1sharedhashclients), carrying the whole client object rather than a bare ECID, and `a4af_auto` is on the download detail object.

Force A4AF source-swapping for this download. Downloads-only.

**Body:** `{ "action": "<action>", "client_ecid": 1234 }`

| action | Effect |
|---|---|
| `swap_this` | Make other files' A4AF sources take over **this** file. |
| `swap_others` | Release this file's sources to the other files that want them. |

Both move sources one way. To turn automatic A4AF swapping on or off, use [`PATCH /downloads/{hash}`](#patch-apiv1downloadshash) with `{"a4af_auto": true|false}` -- the actions here move sources, they do not set that flag.

`client_ecid` is optional and valid **only with `swap_this`**, where it narrows the action from every A4AF source of this file to the single named one — the per-client "Swap to this file" of the desktop client. It must name a client in the current snapshot that is an A4AF source of *this* download; pairing it with `swap_others` is a `400`, because the core has no per-source form of it.

The swap moves the client between two files' source lists, so an SSE subscriber sees `download_updated` for **both** the client's former download and this one, plus `client_updated` for the client itself.

**Response:** `200 OK` — the post-action A4AF view of this download:

```json
{ "a4af_auto": false, "source_ecids": [ 1234, 5678 ] }
```

`source_ecids` are the ECIDs of the clients holding this file as an A4AF source, joinable against [`GET /api/v1/clients`](#get-apiv1clients). The same array, under the same name, rides the download object and its `download_updated` SSE event, so a subscriber does not have to POST here to keep it current. The array is the post-action state, so a `swap_this` naming a single client shows up as that ECID having left it. The same clients appear as rows with `"a4af": true` on [`GET /api/v1/downloads/{hash}/clients`](#get-apiv1downloadshashclients--get-apiv1sharedhashclients), which carries the whole client object rather than a bare ECID.

**Errors:** `400 bad_request` (missing or unknown `action`; a non-integer `client_ecid`; `client_ecid` with the wrong action), `400 amuled_rejected` (the daemon refused the swap — most commonly because the client is actively sending data, which it will not be swapped away from), `404 not_found` (no download with that hash, or no client with that ECID), `409 not_a4af_source` (that client is not an A4AF source of this download), `503 ec_unavailable`.

#### `POST /api/v1/downloads`

**Auth:** `ADMIN`

Adds one or more ed2k or magnet links to the transfer queue. amuled converts a magnet to an ed2k link; it needs the ed2k hash (`xt=urn:ed2k:`), the size (`xl`) and ideally the name (`dn`).

**Body:**

```json
{ "links": ["ed2k://|file|a|...|/", "ed2k://|file|b|...|/"], "category_index": 0 }
```

`links` is an array even for one link -- `{"links": ["ed2k://|file|a|...|/"]}` -- and the response is the per-item `results` envelope either way. `category_index` is optional (defaults to 0).

```sh
curl -s -X POST -H "Authorization: Bearer $TOKEN" \
  -H 'Content-Type: application/json' \
  -d '{"links":["ed2k://|file|a|...|/", "ed2k://|file|b|...|/"]}' \
  "http://$HOST/api/v1/downloads"
```

**Response:** `202 Accepted` (all links accepted — the add is asynchronous: amuled allocates and hashes the partfile before it surfaces in `GET /downloads`, typically within one refresher tick), `207 Multi-Status` (partial), or `503 ec_unavailable` (every link blocked by an EC disconnect). Per-item outcomes use the shared [bulk `results` envelope](#bulk-mutations-and-the-results-envelope), keyed by the submitted link:

```json
{
  "results": [
    { "id": "ed2k://|file|a|...|/", "ok": true },
    { "id": "ed2k://|file|b|...|/", "ok": false,
      "error": { "code": "amuled_rejected", "message": "malformed ed2k link" } }
  ]
}
```

Per-item `error.code` is `already_shared` (`409`: the link is for a finished file the daemon already shares, so there is nothing to download), `amuled_rejected` (the daemon refused the link for another reason, a malformed one for instance) or `ec_unavailable`. A link for a file that is still downloading is not an error: the daemon keeps the download and adds the sources of the link to it. The `already_shared` verdict reads the last snapshot, so a file shared only a moment ago, or a finished download cleared only a moment ago, still reads `amuled_rejected`. A download that has just finished is still in the download queue, so the daemon accepts its link and the item reads `ok: true`. A magnet link is read by the daemon, not by amuleapi, so it always reads `amuled_rejected`.

**Errors:** `400 bad_request` (malformed body, non-string link, link starting with neither `ed2k://` nor `magnet:`), `503 ec_unavailable`.

#### `PATCH /api/v1/downloads`

**Auth:** `ADMIN`

Bulk pause/resume, priority, or category change over multiple downloads — the same patch applied to every listed hash.

**Body:** `{ "hashes": ["<md4>", …], … }` — a non-empty `hashes` array (max 500) plus at least one of the single-item PATCH fields: `action` (`"pause"` | `"resume"` | `"stop"`), `priority` (`low` | `normal` | `high` | `auto`), `category_index` (integer 0–4294967295; an index past the daemon's category list fails that item with `amuled_rejected`).

```sh
curl -s -X PATCH -H "Authorization: Bearer $TOKEN" -H 'Content-Type: application/json' \
  -d '{"hashes":["8b54a3c2…","0a1b2c3d…"],"priority":"high"}' "http://$HOST/api/v1/downloads"
```

**Response:** the [bulk `results` envelope](#bulk-mutations-and-the-results-envelope) (`200` all ok / `207` partial / `503`), keyed by hash. Per-item `error.code` is `not_found`, `amuled_rejected`, or `ec_unavailable`.

**Errors:** `400 bad_request` (missing/empty `hashes`, no patch field present, invalid field value), `503 ec_unavailable`.

#### `DELETE /api/v1/downloads`

**Auth:** `ADMIN`

Bulk cancel + remove of active downloads (deletes each `.part`/`.met` from disk). Completed entries are deleted from disk through `EC_OP_KNOWNFILE_DELETE` only when `confirmed_target` is supplied. Without it they report `409 download_completed` and their Incoming files are preserved, including when a v1 client submits every hash from `GET /downloads`. Use `POST /downloads_clear_completed` to clear entries while keeping the files.

Entries still completing also report `download_completed`; wait for completion and confirm again. Entries waiting for or in a hash check (`status` `waiting` or `hashing`) report `409 download_hashing`; retry once the check has finished.

**Body:** `{ "hashes": ["<md4>", …] }` (non-empty, max 500).

An optional `confirmed_target` object maps each hash to the same confirmation precondition
accepted by single-file DELETE. All supplied preconditions are validated before any
file is mutated; stale entries report `selection_changed` per item. The Web UI freezes
this map and the selected hashes while its confirmation dialog is open.

**Response:** the [bulk `results` envelope](#bulk-mutations-and-the-results-envelope), keyed by hash. Per-item `error.code` is `not_found`, `download_completed`, `download_hashing`, `selection_changed`, `ec_unsupported`, `amuled_rejected`, `ec_protocol_error`, or `ec_unavailable`.

**Errors:** `400 bad_request` (missing/empty `hashes`), `503 ec_unavailable`.

#### `PATCH /api/v1/downloads/{hash}`

**Auth:** `ADMIN`

Mutates one or more fields of a single partfile. `{hash}` is the 32-char MD4 hex hash (case-insensitive).

**Body:** at least one of:

- `action` — `"pause"`, `"resume"` or `"stop"`. A command, not a state, which is why it is not spelled `status`: the read-side `status` has eleven values and this accepts three of them, in a different tense. `"pause"` halts transfer but keeps the file's sources; `"stop"` additionally drops all known sources and resets the Kad source search (a stopped file must rediscover sources from scratch on resume); `"resume"` clears either state. A stopped file reports `status: "stopped"` in the download object (see [`GET /downloads`](#get-apiv1downloads)).
- `priority` — `"low"` / `"normal"` / `"high"` / `"auto"`. Downloads support only these levels and any other value is a `400`; the reason is that the daemon's `.part.met` loader would clamp it back to `normal` on the next restart. (Shared files support the wider `very_low` … `release` set — see [`PATCH /shared/{hash}`](#patch-apiv1sharedhash) and [Priority levels](#priority-levels).)
- `category_index` — uint32, the index of a category the daemon has (see [`GET /categories`](#get-apiv1categories)). An index past the list is refused with `400 amuled_rejected`, and the download keeps its category.
- `a4af_auto` — bool. Turns automatic A4AF source-swapping on or off for this file. A named value, not a flip: sending `true` twice leaves it `true`. This is the only way to set the flag, because a toggle cannot survive a retry (see [Idempotency](#idempotency)).
- `my_comment` + `my_rating` — set the file's comment (string, ≤ 50 chars) and rating (integer `0`–`5`). Must be sent **together**; only settable when the partfile is also shared (≥ 1 complete chunk), else `409 not_shared`. Primarily a shared-file action — see [`PATCH /shared/{hash}`](#patch-apiv1sharedhash).
- `name` — rename the file (string). Must be non-empty and contain no path separators (`/` or `\`). See the [Takeover flow](#get-apiv1downloadshashfilenames).

```sh
curl -s -X PATCH -H "Authorization: Bearer $TOKEN" \
  -H 'Content-Type: application/json' \
  -d '{"action":"pause"}' \
  "http://$HOST/api/v1/downloads/8b54a3c2..."
```

**Response:** `200 OK` — the updated download object (full detail envelope including `progress.parts`).

All supplied fields are validated before any commands are sent, so `400 bad_request` or `409 not_shared` leaves the file unchanged by this request; a core rejection (`400 amuled_rejected`) or EC failure (`503 ec_unavailable`) can still leave earlier fields applied.

**Errors:** `400 bad_request` (`{hash}` is not 32 hex characters, no recognised field, invalid enum, or `my_comment`/`my_rating` sent alone), `409 not_shared` (comment/rating on a non-shared file), `400 amuled_rejected`, `404 not_found`, `503 ec_unavailable`.

#### `DELETE /api/v1/downloads/{hash}`

**Auth:** `ADMIN`

Cancels an **active** partfile and deletes its on-disk data. `{hash}` is the 32-char MD4 hex hash (case-insensitive). amuled runs `EC_OP_PARTFILE_DELETE` → `CPartFile::Delete()`, which removes the `.part`, `.part.met`, and `.met.bak` files and adds the hash to its `canceledfiles` list. That list only marks the file `canceled` in search results until it completes; adding the same file again is not refused. For completed entries, deletes the finished file from disk only with `confirmed_target`, stops sharing/uploads, and clears the completed row. The known-file record is retained and the hash is not marked cancelled. If unlink fails, the file stays shared and listed and the API returns `amuled_rejected`. Older cores return `503 ec_unsupported`. To keep the file, use [`POST /downloads_clear_completed`](#post-apiv1downloads_clear_completed) instead.

```sh
curl -s -X DELETE -H "Authorization: Bearer $TOKEN" \
  "http://$HOST/api/v1/downloads/8b54a3c2..."
```

**Body (required for completed entries, optional for active downloads):** `{ "confirmed_target": { "ecid": 123, "name": "file.ext", "directory": "/Incoming", "status": "completed" } }`.
Copy these values from the detail GET (`ecid` is the current daemon record ID).
A changed target returns `409 selection_changed` without deletion; malformed targets
return `400 bad_request`. The Web UI always sends this precondition after confirmation.
Requests without `confirmed_target` retain the existing v1 behavior: active downloads are cancelled, while completed entries return `409 download_completed` and keep their Incoming files. Unrecognized body fields do not opt into deletion.

**Response:** `204 No Content`.

**Errors:** `400 bad_request` (`{hash}` is not 32 hex characters), `400 amuled_rejected`, `404 not_found`, `409 download_completed` (still completing, or completed without `confirmed_target`), `409 download_hashing` (waiting for or in a hash check), `409 selection_changed`, `502 ec_protocol_error` (unexpected core acknowledgment), `503 ec_unsupported`, `503 ec_unavailable`.

#### `POST /api/v1/downloads_clear_completed`

**Auth:** `ADMIN`

Acks one or more entries in amuled's post-completion notification staging buffer. The on-disk file in the Incoming directory stays in place; this endpoint only clears amuled's "completed transfers awaiting acknowledgement" list. Active partfiles are out of scope; use [`DELETE /api/v1/downloads/{hash}`](#delete-apiv1downloadshash) instead.

Two request shapes share this endpoint:

```sh
# Bulk: no body. Clears every completed entry in one EC roundtrip.
curl -s -X POST -H "Authorization: Bearer $TOKEN" \
  "http://$HOST/api/v1/downloads_clear_completed"

# Per-entry: clear a single completed entry by hash.
curl -s -X POST -H "Authorization: Bearer $TOKEN" \
  -H "Content-Type: application/json" \
  -d '{"hash": "8b54a3c2..."}' \
  "http://$HOST/api/v1/downloads_clear_completed"
```

The response envelope is identical for both shapes:

```json
{ "results": [ { "id": "<md4>", "ok": true }, { "id": "<md4>", "ok": true } ] }
```

One entry per cleared hash, in the shared [`results` envelope](#bulk-mutations-and-the-results-envelope). Bulk form returns `200 OK` with an empty `results` array when nothing matches, which is the no-op and stays distinguishable from an amuled rejection (a 4xx with an error envelope). Per-entry form returns `404 not_found` if the hash does not exist and `409 not_completed` if it exists but is not on the completed staging list (an active partfile, where the caller probably wants `DELETE /downloads/{hash}` instead).

**Errors:** `400 amuled_rejected`, `400 bad_request` (malformed body or non-string `hash`), `404 not_found`, `409 not_completed`, `503 ec_unavailable`.

---

### Clients

#### `GET /api/v1/clients`

**Auth:** `GUEST`

Lists the clients amuled is currently exchanging with.

**Query parameters:**

- `activity=uploading` — clients we are currently uploading to (`upload_state == "uploading"`).
- `activity=downloading` — clients we are currently downloading from (`download_state == "downloading"`).
- `activity=active` — clients that are either uploading or downloading right now.
- Default (no `activity`) — every known client, including queued.

The values are spelled the way `upload_state` / `download_state` spell them, so the parameter and the field it selects on read alike. Any other value is a `400 bad_request`.

```sh
curl -s -H "Authorization: Bearer $TOKEN" \
  "http://$HOST/api/v1/clients?activity=active"
```

```json
{
  "clients": [
    {
      "ecid": 4382,
      "name": "AnonymousPeer",
      "user_hash": "1f2e3a...",
      "ip": "203.0.113.42",
      "ipv6": null,
      "country_code": "de",
      "port": 4662,
      "software": "emule",
      "software_version": "0.50a",
      "reported_os": "Linux",
      "upload_state": "uploading",
      "download_state": "idle",
      "next_ask_at": null,
      "ident_state": "identified",
      "download_file_name": null,
      "upload_file_name": "example-distribution.iso",
      "upload_file_hash": "8b54a3c20fae9e4b9f7e0c2c8c01b6b1",
      "download_file_hash": null,
      "uploaded_bytes_session": 22000000,
      "downloaded_bytes_session": 0,
      "uploaded_bytes_total": 452000000,
      "downloaded_bytes_total": 189000000,
      "upload_speed_bytes_per_second": 22000,
      "download_speed_bytes_per_second": 0,
      "upload_queue_position": 0,
      "upload_wait_started_at": null,
      "last_upload_request_at": null,
      "upload_turn_failures": 0,
      "remote_queue_position": 0,
      "upload_queue_score": 150,
      "obfuscation_state": "enabled",
      "connected": true,
      "protocol_extensions": [],
      "friend_slot": false,
      "friend": false,
      "credit_ratio": 2.34,
      "source_origin": "kad",
      "source_origins": ["local_server", "kad"],
      "contact_route": "server_callback",
      "route_unproven": false,
      "route_from_fallback": false,
      "route_ipv6": false,
      "route_attempt_ended": true,
      "connection_route": "server_callback",
      "connection_transport": "tcp",
      "connection_ipv6": false,
      "connection_proxied": false,
      "parts_offered_count": 42,
      "client_mod_name": null,
      "shared_files_browsable": false,
      "part_progress_percent": 87.5
    }
  ]
}
```

The last five are on this row and on the `client_added` / `client_updated` SSE payloads as well as the detail view, so a client rendering a client list does not have to fan out a detail request per row. `part_progress_percent` is `null`, not a sentinel, when the client is not a source for anything we are downloading — see the detail section below for what all five mean.

`ip` is the client's IPv4 address and `ipv6` its IPv6 address: the address of the live connection when that is IPv6, else the client's own address when that is. An IPv6 address the client only advertised is not shown, as nothing has proved it. A client can have both, as when it keeps an IPv4 identity over an IPv6 connection. `port` is its TCP port, `null` only when `ip` and `ipv6` both are.

`ecid` identifies the remote *client*, not a file — it's the URL key for [`GET /api/v1/clients/{ecid}`](#get-apiv1clientsecid) and the identity carried in `client_removed` SSE payloads. `user_hash` is the client's stable identity *when published* (clients without SecIdent or in their first session don't have one), so `ecid` is the always-populated handle.

`upload_file_hash` / `download_file_hash` are the 32-char MD4 hex hashes of the partfile or shared file the client is currently transferring with — directly resolvable against [`/api/v1/downloads/{hash}`](#get-apiv1downloadshash) (in-progress) or the corresponding entry in [`/api/v1/shared`](#get-apiv1shared) by `.hash`. Either field is `null` when the client is queued / idle in that direction. `download_file_name` is the filename the client advertised in `OP_REQFILENAMEANSWER` and is populated only while we're actively downloading from them. `upload_file_name` is the partfile the client is downloading **from us**, resolved locally against our own partfile list — present only while we're uploading to them.

`software` and `software_version` are locale-independent, per the API's English-only contract. `software` is one of the tokens in the enumerated-fields table below; `software_version` is the bare version string (for example, `v0.70b`); the peer's self-declared mod identity is returned separately in `client_mod_name` (for example, `AI v1.6`). The mod name is descriptive and does not establish protocol capabilities. A client the daemon could not identify reports `"software": "unknown"` and `"software_version": null` — never a daemon-localized string, since the daemon's own version formatting is gettext-translated and is deliberately not surfaced here. The two differ because `software` is an enum with an `unknown` member to name that case, while `software_version` is free text with no such member, so an unrecorded version is `null` like every other unknown value. `reported_os` is the client's *own* self-reported OS string (raw external data, not normalized by amuled) and is frequently `null`, since most clients don't send it.

`ident_state` is the client's secure-identification (SecIdent) state, one of `"not_available"` (the client does not support SecIdent, or this build has no crypto), `"id_needed"` (its public key is known but the signature exchange has not completed), `"identified"` (verified), `"id_failed"` (signature verification failed), `"bad_guy"` (verified earlier, but currently connecting from a *different* IP than the one it was verified on) or `"unknown"` (state not yet reported for a newly seen client). `"bad_guy"` is also briefly reported for a legitimate client that reconnected after an IP change and has not re-identified yet, so treat it as a hint rather than a verdict.

**Enumerated string fields.** Every client field below carries one of a fixed set of lowercase, locale-independent tokens — the daemon decodes amuled's internal enums server-side so consumers never need the lookup tables. The complete sets:

| Field | Values |
|---|---|
| `upload_state` | `uploading`, `queued`, `waiting_callback`, `connecting`, `pending`, `low_to_low_ip`, `banned`, `error`, `idle`, `unknown` |
| `download_state` | `downloading`, `queued`, `connected`, `connecting`, `waiting_callback`, `waiting_callback_kad`, `requesting_hashset`, `no_needed_parts`, `too_many_connections`, `too_many_connections_kad`, `low_to_low_ip`, `banned`, `error`, `idle`, `remote_queue_full`, `unknown` |
| `ident_state` | `not_available`, `id_needed`, `identified`, `id_failed`, `bad_guy`, `unknown` |
| `obfuscation_state` | `undefined`, `enabled`, `supported`, `not_supported`, `disabled`, `unknown` |
| `software` | `emule`, `cdonkey`, `lxmule`, `amule`, `shareaza`, `emule_plus`, `hydranode`, `mldonkey`, `lphant`, `edonkey_hybrid`, `edonkey`, `old_emule`, `compat`, `unknown` |
| `source_origin` | `local_server`, `remote_server`, `kad`, `source_exchange`, `passive`, `link`, `source_seeds`, `search_result`, `unknown` |
| `contact_route` | `dial`, `direct_udp_callback`, `server_callback`, `kad_buddy`, `foreign_nat_callback`, `server_hole_punch`, `nat_callback`, `direct_natt` |
| `connection_route` | `dial`, `inbound`, `server_callback`, `kad_buddy_callback`, `direct_udp_callback`, `foreign_nat_callback`, `server_hole_punch`, `nat_callback`, `answered_server_callback`, `answered_kad_buddy_callback`, `answered_direct_udp_callback`, `answered_nat_callback`, `kad_buddy_rendezvous`, `answered_kad_buddy_rendezvous` |
| `connection_transport` | `tcp`, `utp`, `quic` |

Every one of them falls back to `"unknown"` for a code the daemon does not map, so a client can treat `"unknown"` as its default branch and never has to handle an unexpected token. Three of them are also nullable on the live client objects: `software`, `obfuscation_state` and `source_origin` are `null` when the daemon never reported the field at all, which is a different thing from reporting a code we could not map. `upload_state`, `download_state` and `ident_state` are never `null` — the daemon always answers those. Note the two distinct sentinels on `obfuscation_state`: `"undefined"` is *the client has not told us yet*, `"unknown"` is *the daemon received a code it does not recognise*. `contact_route` and `connection_route` are the exceptions to the `"unknown"` fallback: a route this build does not know reads as `null`, the same as no contact attempted or no connection yet, because a token for it would be a guess. The authoritative mappings are the `Client*Name()` / `SourceOriginName()` / `ContactRouteName()` / `ConnectionRouteName()` functions in `src/webapi/Refresher.cpp`.

`contact_route` names the attempt to reach the client: the one in flight, or the last one tried. `connection_route` says how the connection the client is on came about, or the last one it was on, and is decided once per connection at its first hello. `dial` means we dialled the client; `inbound` means it dialled us, not in answer to anything we asked. The callback routes (`server_callback`, `kad_buddy_callback`, `direct_udp_callback`, `foreign_nat_callback`, `nat_callback`) mean it dialled us in answer to our request, and `server_hole_punch` means the two sides met through a hole our server punched. `kad_buddy_rendezvous` is the connection of a rendezvous we asked the client's Kad buddy for, whichever side dialled. The `answered_*` routes are the other side of a callback or a rendezvous: the connection answers a request that reached us through our server, our Kad buddy, the client's own UDP request, or a NAT callback or cross-server callback our server forwarded; `answered_kad_buddy_rendezvous` means the client dialled us after our Kad buddy forwarded its rendezvous. `answered_direct_udp_callback` is our TCP dial-back to the client's direct callback request or, over uTP or QUIC, the client's dial after we punched it for the NAT-T bit in that request. Over uTP or QUIC, `direct_udp_callback` is likewise the connection of a direct NAT-T request we sent a Kad type 6 source, whichever side dialled. `connection_transport` is the stream under that connection, `connection_ipv6` says it is to the client's IPv6 address, and `connection_proxied` says a proxy carried it. `connection_route` and `connection_transport` are `null` before the first connection and on a daemon that does not report it, and the two flags then read `false`.

`connected` says whether a socket to this peer is up right now. A row existing in this list does not answer that: the daemon holds a client object from the first contact attempt, so a peer it is still trying to reach - or can never reach - appears here with `connected: false`. It is `null` on a daemon that does not report peer connectivity. [`GET /friends`](#get-apiv1friends), [`GET /chats`](#get-apiv1chats) and [`GET /known_clients`](#get-apiv1known_clients) carry the same fact under the same key, so joining any of them against this list does not meet it under a second name.

`upload_wait_started_at` is the unix time at which a queued peer entered the upload queue, and `last_upload_request_at` the unix time of its last upload re-ask. Both are `null` when the peer is not in the upload queue (or for `last_upload_request_at`, before its first request), and on a daemon that does not report them. `upload_turn_failures` counts failed connection or callback attempts while the peer waited for its slot since its last re-ask; it reports `0` outside the upload queue.

`next_ask_at` is the unix time at which the daemon asks an `"idle"` source again, while it waits for that ask: for example after a failed completion rehash, while it waits for a missing hashset, or while a request would push the peer's aggressive-client score past the daemon's limit. It is `null` when no ask is scheduled, including for every source that is not `"idle"`, and on a daemon that does not report it. The time is the daemon's clock, and it moves only when the ask is rescheduled, so a countdown is the caller's to draw.

`friend` is `true` when the peer is in your friends list (`CUpDownClient::IsFriend()`). It is **distinct** from `friend_slot`, the *reserved upload slot*, which can be granted to a peer that is not a friend - a row carries either flag without the other, and a front-end that renders one as the other will mislabel both. Grant and clear the slot through [`PATCH /friends/{ecid}`](#patch-apiv1friendsecid); neither flag is writable here. Both read `false` against a daemon predating the EC tags that carry them.

`credit_ratio` is the credit modifier the core computes for this peer from its transfer history (`CClientCredits::GetCreditRatio()`), the value the desktop labels "DL/UP modifier" and both peer lists show as their Ratio column. It runs from `1` to `10`: a peer you have downloaded under 1 MB from reads `1`, and the value climbs with how much you have taken from it relative to what you sent back. It is **not** `downloaded_bytes_total / uploaded_bytes_total` - do not re-derive it, and do not expect the two to agree. [`GET /known_clients`](#get-apiv1known_clients) carries the same key computed the same way, so a peer reads the same number online or offline. `null` on a daemon that does not send it, and for a peer whose hello has not attached a credit record yet, which is not the same as a peer whose history earns exactly `1`.

`protocol_extensions` is the set of protocol extensions the peer claimed in its handshake, as stable tokens: `extended_source_exchange`, `nat_traversal_utp`, `ipv6`, `serving_buddy_pull`, `nat_traversal_quic`, `extended_source_exchange_skip_tags`, `kad_callback_crypt`. A list rather than one token because a peer claims any combination of them, and tokens rather than the `EC_TAG_CLIENT_MOD_CAPABILITIES` bitfield they arrive in so no consumer has to carry its own copy of aMule's bit meanings. The order is stable. The daemon has already dropped every extension it does not define, so a token here is one aMule names, and an extension aMule does not name is absent rather than unknown. `[]` means the peer claimed nothing, which is what nearly every peer on the network does — a peer that sent no capability tag and one that sent an all-zero word are the same state on the wire and report the same here. The desktop GUI renders the same set as its *Protocol extensions* row.

It says what the *peer* supports, never what this daemon does. The bit meanings are wire format shared with eMuleAI and are defined in `src/PeerCapabilities.h`.

`country_code` is the client's ISO 3166-1 alpha-2 country code (lowercase, e.g. `"de"`), resolved server-side from the client IP by the daemon's GeoIP database. It is `null` when GeoIP is disabled or unsupported by the build, or when the IP does not resolve — render the flag and localized country name client-side from the code. The flag image is served by [`GET /flags/{code}.png`](#get-flagscodepng); the localized name has no endpoint because the browser already has it (`Intl.DisplayNames` with `{ type: "region" }`).

**Errors:** `400 bad_request` (unknown filter token), `503 ec_unavailable`.

---

#### `GET /api/v1/clients/{ecid}`

**Auth:** `GUEST`

Returns the full detail object for a single client — every field [`GET /clients`](#get-apiv1clients) returns for that client, **plus** the detail-only fields below. `{ecid}` is the client's `ecid` (the EC connection id). Bare object, no list envelope.

`ecid`, not `user_hash`, is the resource key: not every client has a hash (unidentified / some LowID / eDonkey clients expose an empty one), a hash is not unique among a client's simultaneous connections, and it is unauthenticated unless the client uses Secure Identification. `ecid` is always present and unique per live connection. Trade-off: `ecid` is reassigned when amuled restarts, so a detail URL is **not** stable across restarts — use the `user_hash` field for a durable reference.

```sh
curl -s -H "Authorization: Bearer $TOKEN" \
  "http://$HOST/api/v1/clients/4382"
```

```json
{
  "ecid": 4382,
  "name": "AnonymousPeer",
  "user_hash": "1f2e3a...",
  "ip": "203.0.113.42",
  "country_code": "de",
  "port": 4662,
  "software": "emule",
  "software_version": "0.50a",
  "reported_os": "Linux",
  "upload_state": "uploading",
  "download_state": "idle",
  "next_ask_at": null,
  "ident_state": "identified",
  "download_file_name": null,
  "upload_file_hash": "8b54a3c20fae9e4b9f7e0c2c8c01b6b1",
  "download_file_hash": null,
  "uploaded_bytes_session": 22000000,
      "downloaded_bytes_session": 0,
      "uploaded_bytes_total": 452000000,
      "downloaded_bytes_total": 189000000,
  "upload_speed_bytes_per_second": 22000,
  "download_speed_bytes_per_second": 0,
  "upload_queue_position": 0,
  "upload_wait_started_at": null,
  "last_upload_request_at": null,
  "upload_turn_failures": 0,
  "remote_queue_position": 0,
  "upload_queue_score": 150,
  "obfuscation_state": "enabled",
  "connected": true,
  "protocol_extensions": [],
  "friend_slot": false,
  "friend": false,
  "credit_ratio": 2.34,
  "ed2k_user_id": 3232238090,
  "high_id": true,
  "server_ip": "203.0.113.9",
  "server_port": 4242,
  "server_name": "eD2K Test Server",
  "kad_port": 4672,
  "source_origin": "kad",
  "source_origins": ["local_server", "kad"],
  "contact_route": "kad_buddy",
  "route_unproven": true,
  "route_from_fallback": true,
  "route_ipv6": false,
  "route_attempt_ended": false,
  "connection_route": null,
  "connection_transport": null,
  "connection_ipv6": false,
  "connection_proxied": false,
  "upload_file_name": "example-distribution.iso",
  "parts_offered_count": 42,
  "client_mod_name": null,
  "shared_files_browsable": false,
  "part_progress_percent": 87.5
}
```

The detail fields mirror the desktop "Client Details" modal. Five of the fields below — `source_origin`, `parts_offered_count`, `client_mod_name`, `shared_files_browsable` and `part_progress_percent` — are **not** detail-only: they are on the [`GET /clients`](#get-apiv1clients) row and the SSE payload too, and are described here because this is where the rest of their neighbours live. `ed2k_user_id` is the client's hybrid eD2k id; `high_id` is `true` for a HighID client (id ≥ `16777216`, i.e. `0x1000000`) and `false` for LowID — the same threshold and the same spelling as `ed2k.high_id` on [`GET /status`](#get-apiv1status), so the value means the same thing on both ends of the API. `server_ip` / `server_port` / `server_name` describe the eD2k server the client connects through, and all three are `null` together when the server is unknown. `kad_port` is non-zero when the client is reachable on Kad, and `null` when the client has no recorded address at all — it is nulled together with `port`, when `ip` and `ipv6` are both `null`, the way [`GET /known_clients`](#get-apiv1known_clients) nulls its address fields. `source_origin` is how the client was discovered (values in the enumerated-fields table under [`GET /clients`](#get-apiv1clients)). `source_origins` is every channel it has been seen on, in the same vocabulary and in enum order: copies of one source are merged into the first one, which keeps its own `source_origin`, so a source found by a server and later offered over Kad reports one `source_origin` and two `source_origins`. It is an array, never `null`, and empty against a daemon predating the EC tag that carries it, where `source_origin` is all there is. `contact_route` is how the daemon is reaching it right now, or last tried to: a source is given up only once every route it offers has failed, so the route moves on between attempts. It is `null` until the first attempt. The last two values are the NAT-T steps taken while both ends are firewalled: they are not routes the source's own chain picks, and they are reported because such a source would otherwise show no route at all. While both ends are firewalled (`download_state` `low_to_low_ip`), `kad_buddy` is the rendezvous through the client's Kad buddy rather than the buddy's callback, and `direct_natt` is a direct NAT-T request to a Kad type 6 source (`OP_DIRECTCALLBACKREQ` with the NAT-T transports both sides share). `route_unproven` is `true` while the route comes from a record no hello has confirmed, `route_from_fallback` is `true` when the IPv4 identity came from a route the client kept for when every route of its own had failed, and `route_ipv6` is `true` when the route is a dial to the peer's IPv6 address. `route_attempt_ended` is `true` once the attempt on the route is no longer awaited: it connected, it failed, or nothing can answer it any more. A source can stay `low_to_low_ip` for hours after its last step, so a client that shows the route as a contact in progress checks this flag too. It is `false` while `contact_route` is `null`. All four are always present booleans. They read `false` against a daemon predating the EC tag that carries them, and `route_attempt_ended` also against one predating that flag. (`upload_file_name`, `friend` and `credit_ratio` are part of the base field set — see [`GET /clients`](#get-apiv1clients) above.) `parts_offered_count` is the count of parts the client holds of the linked file, or `null` when the client has not reported a part map (see [Unknown values](#unknown-values)); `client_mod_name` is the client's client-mod string (often `null`); `shared_files_browsable` is `true` when the client allows browsing its shared files, and `false` when it forbids it. `part_progress_percent` is the client's completeness of the file we are downloading **from** them (`parts_offered_count` over that file's part count) and is `null` when there is no linked download or the part count is unknown (see [Unknown values](#unknown-values)).

**Errors:** `400 bad_request` (`{ecid}` is not a non-negative integer), `404 not_found` (no client with that ecid in the current snapshot), `405 method_not_allowed` (non-GET), `503 ec_unavailable`.

---

#### `POST /api/v1/clients/{ecid}/shared_files`

**Auth:** `ADMIN`

Browse a client's shared file list — the API equivalent of "View Files" in the GUI. `{ecid}` is the client's `ecid`. amuled opens (or reuses) a direct client-to-client connection to that client and asks it to enumerate its shared directories and files.

The browse runs **asynchronously**: the client answers over the network, one directory at a time, and a HighID/reachable client may take seconds while a LowID client needs a server callback or Kad first. So this endpoint does **not** return the files — it returns a `search_id` and the results flow through the **search machinery**, exactly like a query search:

- `GET /api/v1/search/{id}/results` reads the accumulated files as they arrive (standard search-result fields, plus `directory` — the folder each file sits in inside the client's share). The browse also appears in [`GET /api/v1/search`](#get-apiv1search) with `type: "browse"` and the browsed client's `client_ecid`.
- The refresher advances `search_progress` for this `search_id` while the browse is live, and completion arrives as the terminal `search_progress` frame with `"state": "finished"` — when the client's list is complete or the browse fails (denied / client unreachable / connection lost). There is **no** `search_finished` event; a client waiting for one waits forever. A denied or failed browse finishes with zero results, so there is no distinct error event either.

Reusing the search id-space means one poll loop and one SSE stream cover both queries and browses; a client tells them apart by remembering which `search_id` it started with which verb.

```sh
curl -s -X POST -H "Authorization: Bearer $TOKEN" \
  "http://$HOST/api/v1/clients/4382/shared_files"
```

**Response:** `202 Accepted`, with a `Location: /api/v1/search/{search_id}` header and the browse as the body -- the same row [`GET /search`](#get-apiv1search) lists, with `type: "browse"` and `query` holding the client's name:

```json
{
  "search_id":   17,
  "query":       "some client",
  "type":        "browse",
  "state":       "running",
  "client_ecid": null,
  "started_at":  1750412400
}
```

`client_ecid` is `null` in this reply even though you addressed the client by ecid: the row is built locally before the daemon has reported anything about the browse, and `client_ecid` is one of the fields it fills in. [`GET /search`](#get-apiv1search) carries the client's ecid for the same browse from the next refresher tick onward.

A browse the daemon cannot even start — a LowID client it has no way to call back, for instance — is reported as `finished` immediately rather than left pending: no connection is attempted, so there is nothing to wait for. It carries no results, the same as a browse the client denied.

**Idempotent while a browse is running.** Asking again for a client that is already being browsed returns **the same `search_id`** rather than starting a second browse — amuled will not re-ask a client that is still answering, so a second id would name a browse that never happens. Two clicks therefore leave one browse, one id and one entry on [`GET /api/v1/search`](#get-apiv1search). Once that browse has settled, a fresh request starts a new one with a new id.

Status `202 Accepted` — the browse was started, not completed. Then poll:

```sh
curl -s -H "Authorization: Bearer $TOKEN" \
  "http://$HOST/api/v1/search/17/results"
```

**Errors:** `400 bad_request` (`{ecid}` is not a non-negative integer), `403 forbidden` (guest token — browsing is `ADMIN`-only), `404 not_found` (no client with that ecid), `405 method_not_allowed` (non-POST), `502 amuled_rejected` (core accepted the request but returned no `search_id`), `503 ec_unavailable`.

#### `POST /api/v1/clients/{ecid}/ban` / `DELETE /api/v1/clients/{ecid}/ban`

**Auth:** `ADMIN`

`POST` bans a client for uploads, the way amuled bans an aggressive one: its `upload_state` becomes `banned` and, when its address can be recorded, that address is refused and counted once in the `amule_banned_clients` gauge on [`GET /metrics`](#get-metrics). A client that holds an upload slot loses it, so the next client in the queue gets the slot. The address ban lasts two hours from the latest ban, as an automatic one does. `DELETE` lifts it and clears the client's aggressiveness count, so its next request does not ban it again. `{ecid}` is the client's `ecid` from [`GET /clients`](#get-apiv1clients).

```sh
curl -s -X POST -H "Authorization: Bearer $TOKEN" \
  "http://$HOST/api/v1/clients/4382/ban"
```

**Response:** `204 No Content`, whether or not the state moved. `POST` on a banned client succeeds and refreshes the recorded address ban without incrementing the gauge again. `DELETE` on a client that is not banned succeeds without changing it: a client that is uploading keeps its slot when `DELETE` finds no ban. The change reaches [`GET /clients`](#get-apiv1clients) and the `client_updated` event on the next refresher tick, which this call runs.

A recorded ban follows the address, not the client. Once the client has disconnected its `ecid` is gone, so `DELETE` answers `404` and the ban expires two hours after it was last set. Without a usable address the upload state can still be `banned`, but there is no address record to recognize on reconnection.

**Errors:** `400 bad_request` (`{ecid}` is not a non-negative integer), `403 forbidden` (guest token), `404 not_found` (no live client with that ecid), `405 method_not_allowed`, `503 ec_unsupported` (the connected amuled predates the ban operations — they are never sent to a daemon that does not advertise them), `503 ec_unavailable`.

---

### Known clients

#### `GET /api/v1/known_clients`

**Auth:** `GUEST`

Lists every client the daemon has ever exchanged data with, from its credit store.

Distinct from [`GET /clients`](#get-apiv1clients), which lists the clients connected **right now**. The two differ in identity as well as content: a live client is keyed by `ecid`, which is meaningful only within one daemon process, while a known client is keyed by `user_hash` and survives daemon restarts. Correlate the two on `user_hash`; the `connected` field, the same key the live rows carry, says whether we are actually connected to that peer at this moment.

Standard [list envelope](#list-pagination-and-sorting) under the `known_clients` key, with `limit` / `offset` / `sort` / `order`.

```sh
curl -s -H "Authorization: Bearer $TOKEN" \
  "http://$HOST/api/v1/known_clients?sort=last_seen_at&order=desc&limit=2"
```

```json
{
  "known_clients": [
    {
      "user_hash": "a1b2c3d4e5060e708090a0b0c0d06f00",
      "name": "example-client",
      "ip": "192.0.2.10",
      "port": 4665,
      "kad_port": 4675,
      "country_code": "de",
      "software": "amule",
      "software_version": "v2.3.1",
      "client_mod_name": null,
      "source_origin": "kad",
      "obfuscation_state": "supported",
      "uploaded_bytes_total": 0,
      "downloaded_bytes_total": 0,
      "credit_ratio": 1.0,
      "last_seen_at": 1786652714,
      "first_seen_at": 1786652714,
      "session_count": 1,
      "connected": false
    }
  ],
  "total": 392, "offset": 0, "limit": 2
}
```

| Field | Notes |
|---|---|
| `user_hash` | 32-char lowercase MD4. The identity; join with `/clients`. |
| `name` | Client-chosen name. `null` when never recorded. |
| `ip`, `port`, `kad_port` | Last address the client was seen at. `null` together. |
| `country_code` | ISO 3166-1 alpha-2, lowercase, resolved by the daemon's GeoIP. `null` when GeoIP is off or the address does not resolve. Artwork: [`GET /flags/{code}.png`](#get-flagscodepng). |
| `software`, `software_version` | Same tokens and bare version `GET /clients` uses. `null` together. |
| `client_mod_name` | Self-declared mod identity, as on `GET /clients`; `null` if not recorded. Older history records gain it when the peer is encountered again. |
| `source_origin` | How the client was last found as a source: `local_server`, `remote_server`, `kad`, `source_exchange`, … A later connection in which the client is not our source keeps this value. `unknown` when no source origin was recorded. |
| `obfuscation_state` | Protocol-obfuscation state as of the last session. |
| `uploaded_bytes_total`, `downloaded_bytes_total` | Lifetime bytes, from the credit record. Always present. |
| `credit_ratio` | The credit modifier the core computes from those totals, the same key and the same value [`GET /clients`](#get-apiv1clients) carries. `null` on a daemon that does not send it. Never re-derive it from the two totals above. |
| `last_seen_at` | Unix seconds. Always present. For a client that is connected this is *now* — it is being seen — so the connected records are the most recent in the store under `sort=last_seen_at&order=desc`. A client that left during the current tick carries the same timestamp and ties with them; ties keep a stable order across requests. |
| `first_seen_at`, `session_count` | `null` together, and non-null only for a record the daemon holds metadata for. |
| `connected` | Whether a connection to this peer is up right now, correlated by `user_hash`. Same key and same quantity as on [`GET /clients`](#get-apiv1clients), so a join by `user_hash` does not meet it under a second name. `null` when the daemon does not report peer connectivity. Not the same as having a row in [`GET /clients`](#get-apiv1clients): the daemon holds a client object from the first contact attempt, including for a peer it never reaches. |

**Optional fields are `null`, never omitted and never emitted empty.** Every key above is written through `Write*OrNull`, so the shape of a row does not change with what the daemon knows: a record written before the daemon kept per-client metadata carries the hash, the totals and `last_seen_at` as values and the rest as `null`, which is how a consumer tells "never recorded" from "recorded as empty". On a long-lived node most records are of that kind. This follows the surface-wide rule in [Unknown values](#unknown-values); `GET /search` is the documented exception where absence itself is the meaning.

The store is read from the daemon **once**, on the first request, and maintained from there: every refresher tick folds the connected clients back in, so later requests never touch EC at all. That is sound rather than a shortcut — a record whose client is not connected cannot change, since credit totals only move during a transfer and `last_seen_at` is written at disconnect. What the maintenance covers:

- a client that connects is added, with `first_seen_at` and `session_count` set to what the daemon recorded when it said hello;
- a connected client's `connected`, `uploaded_bytes_total`, `downloaded_bytes_total` and `credit_ratio` track the live client state;
- a client that has not said hello yet changes nothing, even when the daemon already knows its user hash (a Kad or source-exchange source, or a server callback). The daemon has no credit record for it until the hello, so it would report zero totals;
- a bare record gains its name, address, software and origin once its client identifies;
- a connected client's `last_seen_at` is now, and a client that leaves has `connected` cleared with `last_seen_at` stamped at the moment it went.

The cost is one EC roundtrip per amuleapi process, and the store stays resident from first use.

**Errors:** `405 method_not_allowed` (non-GET/HEAD), `502 amuled_response_invalid` (the daemon answered the history request with something that is not a client list), `503 ec_unavailable`, `503 ec_unsupported` (the connected amuled predates the client-history request — it is never sent to a daemon that does not advertise support).

---

### Shared files

#### `GET /api/v1/shared`

**Auth:** `GUEST`

Lists every file the local node is sharing. The `sources.complete` counter is amuled's estimate of how many clients in the swarm hold the file complete.

```sh
curl -s -H "Authorization: Bearer $TOKEN" "http://$HOST/api/v1/shared"
```

```json
{
  "shared": [
    {
      "hash":             "1a2b3c4d...",
      "name":             "release-notes.txt",
      "ed2k_link":        "ed2k://|file|release-notes.txt|3217|1a2b...|/",
      "size_bytes":       3217,
      "priority":         "normal",
      "priority_auto":    false,
      "incomplete":       false,
      "sources":          { "complete": 12 },
      "uploaded_bytes_session":         5242880,
      "uploaded_bytes_total":           314572800,
      "request_count_session":          42,
      "request_count_total":            1837,
      "accepted_request_count_session": 18,
      "accepted_request_count_total":   921,
      "upload_speed_bytes_per_second": 51200,
      "uploading_client_count": 2,
      "last_upload_at":      1700000500,
      "shared_since_at":     1699000000,
      "hashed_part_count": 0,
      "media": {
        "duration_seconds": 212,
        "bitrate_kilobits_per_second": 320,
        "codec":    "MP3",
        "artist":   "Some Artist",
        "album":    "Some Album",
        "title":    "Some Title"
      }
    }
  ]
}
```

`uploaded_bytes_session` / `uploaded_bytes_total` are bytes uploaded during the current amuled process vs over the file's lifetime. `request_count_*` counts how many clients have asked for the file; `accepted_request_count_*` counts how many of those requests were granted an upload slot. The `session` counters reset on amuled restart; `total` is persisted in `known.met`.

`upload_speed_bytes_per_second` is the file's current combined upload rate in bytes/sec (summed over the clients it is uploading to), and `uploading_client_count` is how many clients it is actively uploading to right now — together the "is this file being seeded" signal, the upload-side analogue of the `/downloads` speed + transferring-source counts. Subtract `uploading_client_count` from the queued-client count (`upload_queue_count`, on the detail view) to show `uploading / queued`. Both are live and refresh every tick. `last_upload_at` is the unix timestamp of the last time data was sent for the file, and `shared_since_at` is when the file was completed or first shared; both are persisted in `known.met` and are `null` when unknown: a file that has never uploaded, or a `known.met` entry written before these fields existed.

`priority` is the upload priority — `"very_low"` / `"low"` / `"normal"` / `"high"` / `"release"` — and `priority_auto` is `true` when amuled is deriving that level automatically from the upload queue. This mirrors the `/downloads` shape (base `priority` + separate `priority_auto` flag); on an auto file `priority` reports the current derived level, not the literal string `"auto"`. For a file that is both downloading and shared this upload priority is independent of the download priority reported by [`GET /api/v1/downloads`](#get-apiv1downloads).

`incomplete` is a boolean on shared list rows, detail objects, and `shared_added` / `shared_updated` events. It is `true` for an active or completing partfile and `false` for a complete file, including a completed download awaiting Clear. It lets clients disable complete-file actions; a completion emits `shared_updated` even when upload statistics are unchanged.

`hashed_part_count` is the number of parts hashed so far by a pass running over the file — a [`POST /shared/{hash}/verify`](#post-apiv1sharedhashverify) run, or an AICH hashset rebuild — and `0` when nothing is hashing. It is a count of completed parts, not the index of the part in flight, so it runs `0` → `total_part_count`, which is on this row.

A file that is both downloading and shared reports its progress here as well: amuled describes such a file as a partfile, so the value is read across from the download side and the two agree. That makes `hashed_part_count` usable from either list without checking which one owns the file.

`media` is an object on an audio or video file that has been probed and `null` otherwise — the key is always present, so test `media === null` rather than checking for the key. Its six fields are the same ones the detail endpoint reports, and a [media refresh](#post-apiv1sharedmediarefresh) replaces all of them, clearing any the new probe no longer finds.

The SSE `shared_added` / `shared_updated` event payload matches this object byte-for-byte, so a subscriber that received `shared_updated` does not need to re-GET to see the moved counters — including `media`, which is what makes a metadata refresh observable without polling.

**Errors:** `503 ec_unavailable`.

#### `GET /api/v1/shared/{hash}`

**Auth:** `GUEST`

Detail view for a single shared file. `{hash}` is the 32-char MD4 hex hash (case-insensitive). Returns every field of the [`GET /shared`](#get-apiv1shared) list item plus the detail-only fields below — one call for everything about a shared file.

```sh
curl -s -H "Authorization: Bearer $TOKEN" \
  "http://$HOST/api/v1/shared/8b54a3c20fae9e4b9f7e0c2c8c01b6b1"
```

| Field | Type | Meaning |
|---|---|---|
| `ecid` | uint32 | Current daemon record ID, used with name, directory, and state in the `confirmed_target` deletion precondition. |
| `file_type` | string | Category token derived from the extension: `"audio"`, `"video"`, `"archive"`, `"disc_image"`, `"picture"`, `"text"`, `"program"`, or `"unknown"`. |
| `upload_ratio` | number | `xfer.total / size`; `0` when `size == 0`. |
| `directory` | string | Directory path of the on-disk file — the temp directory while the file is still an incomplete partfile, the destination directory once it has completed. Identical to `directory` on `/downloads/{hash}` for the same file. |
| `sources.complete_min` / `sources.complete_max` | int | The low and high ends of the estimated full-copy source range behind `sources.complete`. Two scalars, not a nested object. |
| `aich_hash` | string\|null | AICH master hash (base32), or `null` until the hashset exists. |
| `total_part_count` | int | Total parts, `ceil(size / 9.28 MiB)`. |
| `parts` | array | Per-part source availability, `[{ "sources": int }, ...]`, exactly `total_part_count` entries in file order. **`null`** until the first decode has landed, so "no data yet" and "no sources for any part" stay distinguishable. The key is always present. See below. |
| `upload_queue_count` | int | Clients waiting on this file's upload queue. |
| `my_comment` | string | The user's own comment on this file (`""` if none). |
| `my_rating` | int | The user's own rating, `0`–`5` (`0` = unrated). |
| `media` | object | Audio/video metadata — see [Media metadata](#media-metadata). **`null`** when the file has no probed metadata; the key is always present. |

`hashed_part_count` comes through from the list item; pair it with `total_part_count` here for a percentage.

`parts[].sources` is how many clients currently requesting this file hold that part — an **availability** measure, not a progress one. A shared file is fully local by definition, so a part with `"sources": 0` means no other client has it and you are its only source. Counts saturate at `255`.

This is deliberately detail-only. A 100 GB file has ~10 800 parts, so carrying the array on [`GET /shared`](#get-apiv1shared) or in `shared_updated` SSE events would multiply that across the whole share on every tick — the same reason `progress.parts` is absent from the downloads list. `shared_updated` events are unaffected by source-count changes.

For a shared file that is also still downloading, the same values are available as `progress.parts[].sources` on [`GET /downloads/{hash}`](#get-apiv1downloadshash); both come from one encoder in amuled, so they agree.

**Errors:** `400 bad_request` (`{hash}` is not 32 hex characters), `404 not_found` (no shared file with that hash), `503 ec_unavailable`.

#### `GET /api/v1/shared/{hash}/content`

**Auth:** `GUEST` — `HEAD` is accepted too; any other method is `405 method_not_allowed` with `Allow: GET, HEAD`.

Downloads the bytes of a completed shared file. `{hash}` is the 32-char MD4 hex hash (case-insensitive), the same one [`GET /shared`](#get-apiv1shared) reports. This is the only route that serves library content: everything else on the surface describes files, this one hands them over.

```sh
curl -s -H "Authorization: Bearer $TOKEN" \
  "http://$HOST/api/v1/shared/8b54a3c20fae9e4b9f7e0c2c8c01b6b1/content" -o file.bin
```

**Response headers** on a `200` or `206`:

| Header | Value |
|---|---|
| `Content-Type` | `application/octet-stream`, always |
| `Content-Disposition` | `attachment; filename="<name>"; filename*=UTF-8''<name>` |
| `X-Content-Type-Options` | `nosniff` |
| `Content-Security-Policy` | `default-src 'none'; sandbox` |
| `Accept-Ranges` | `bytes` |
| `ETag` | `"<mtime>-<size>"`, hex, set by this handler rather than hashed from the body |
| `Content-Length` | the exact number of bytes the response carries |
| `Content-Range` | on a `206` and a `416` only |
| `X-Accel-Buffering` | `no` on every streamed response. A zero-byte file is answered with a buffered empty `200` and does not carry it - there is nothing to stream and nothing for a proxy to spool. |
| `Vary` | `Accept-Encoding` on every file response. |

**Never `inline`, never the file's real media type.** A completed download lands in Incoming, which is itself shared, so both the bytes and the filename came from strangers on the ed2k network — and amuleapi serves the Web UI from this same origin. A shared `evil.html`, or a scripted `.svg`, returned under its "real" type would execute against the user's own session. `octet-stream` + `attachment` + `nosniff` + a sandbox CSP are four independent reasons the browser will not run it. The filename is sanitised for the quoted form and percent-encoded for the extended one, so a name carrying quotes or control characters cannot forge further parameters or split the header.

**Ranges.** A single byte range is served as `206 Partial Content` with a `Content-Range`; `bytes=0-9` and the suffix form `bytes=-100` both work. A range that starts at or past EOF is `416 range_not_satisfiable` with `Content-Range: bytes */<size>`, so the client learns the true length without a second request.

**A multi-range request gets a `200` carrying the whole file** — not a `206`, not a `416`, and never a `multipart/byteranges` body. `Range: bytes=0-99,500-599` is answered exactly as though no `Range` header had been sent, so a client that asks for two small windows of a 4 GB file will be handed 4 GB unless it checks the status. A client that needs several windows must issue one request per window and treat any status other than `206` as "the range was not honoured".

That is one case of a general rule: everything the handler does not recognise as a single satisfiable range is **ignored** rather than refused, and answered `200` with the full body — an unrecognised range unit (per RFC 9110 §14.2), a value too large for a 64-bit offset (rejected, never wrapped), and the multi-range form above. RFC 7233 §3.1 permits a server to ignore `Range`, and never emitting `multipart/byteranges` is what makes the CVE-2011-3192 "Apache Killer" amplification shape a no-op here: a request naming hundreds of overlapping windows costs exactly one linear read of the file, the same as no `Range` header at all.

**`If-Range`.** Honoured, and evaluated between `If-None-Match` and the `Range` itself (RFC 9110 §13.1.5). A resuming client sends the validator it already holds alongside `Range: bytes=N-`; if it still matches, the range is served as usual, and if it does not, the `Range` is **dropped** and the whole current representation is returned as `200`. That is what stops the client from appending bytes of the new file to its copy of the old one and reading the `206` as confirmation that nothing changed.

The comparison is **strong**, unlike the one `If-None-Match` uses on this same route: `W/"<mtime>-<size>"` matches for a `304` and does **not** license a byte range, because a weak validator says two representations are equivalent, not byte-identical. The HTTP-date form of `If-Range` is not implemented and is treated as non-matching — a second-resolution validator compares equal across a replacement that happened inside the same second, which is the race the header exists to close, so the answer is a `200` of the whole file rather than a window taken on a guess. `If-Range` without a `Range` is ignored entirely.

**Conditional GET.** The `ETag` is `mtime-size` rather than a hash of the body — hashing a multi-gigabyte file per request would not be a slow path but an unusable one. `If-None-Match` is answered here rather than by the generic stamping described in [ETag and conditional GET](#etag-and-conditional-get), and accepts `*`, a comma-separated list, and weak `W/"..."` validators. A match is `304 Not Modified` with no content and the `ETag` preserved. It is evaluated **before** `Range`, per RFC 9110 §13.2.2, so a conditional request that also carries a `Range` answers `304`, never `206`. The validator carries no `-gzip` suffix because a file response is never compressed: there is exactly one representation to name, and `Accept-Encoding` cannot produce a `Content-Encoding` on this route.

**Concurrency.** The transport caps concurrent file responses at 6 by default, because each one pins a file descriptor and a streaming buffer for as long as the client takes to drain it. Over the cap the answer is `503 file_responses_exhausted` with a `Retry-After`, the same shape the SSE session cap uses — an honest refusal rather than a queue that grows without bound. Within the cap the body streams through a fixed 64 KiB buffer and is never held in memory, so a multi-gigabyte transfer moves the daemon's RSS by kilobytes.

The cap is `amuleapi.conf[Streaming]/MaxConcurrentFileResponses`, accepted in `1..256` and falling back to 6 for anything else. It is a **global** budget, not a per-client one: behind a reverse proxy every request arrives from the proxy's address, so six slots are six slots for the whole household, and a `X-Forwarded-For`-aware per-user allowance does not exist on this surface. Six suits one mechanical disk that the hasher and the ed2k uploader are already using; an SSD-backed NAS serving several devices can afford more. A `HEAD` never claims a slot.

**Behind a reverse proxy.** The response carries `X-Accel-Buffering: no`, nginx's opt-out from response buffering, for the same reason the [event stream](EVENTS.md#response-headers) does — with the default `proxy_buffering on`, nginx spools the response to its own disk before the client sees the first byte, up to `proxy_max_temp_file_size` (1 GB out of the box). That both delays the transfer and copies the whole file onto the proxy host, which is precisely the I/O cost streaming off disk was meant to avoid. nginx honours the header, so no configuration is needed; if your proxy does not, set `proxy_buffering off;` (or its equivalent) for this location.

**Same-host only.** The bytes are read from the filesystem **amuleapi** is running on, not amuled's. The two are usually the same machine, but the EC endpoint is configurable, so amuleapi can be pointed at a remote amuled — and then the daemon's paths mean nothing here. The desktop remote GUI carries a whole path-mapping layer for exactly this split; amuleapi has no equivalent, and does not guess. A path that resolves to nothing is `503 ec_content_unreachable`; a path that resolves to a *different* file that merely shares a name is caught by the size invariant and is `503 ec_content_mismatch` rather than being served under the wrong hash. Both say the deployment is misconfigured, not that the request was wrong. On a split deployment, download through amuled instead.

**Errors:** `401 unauthorized` (no token), `404 not_found` (no shared file with that hash — and every path-resolution refusal, collapsed into the same reply so it cannot be used to probe the share layout), `405 method_not_allowed`, `409 partfile_unsupported`, `416 range_not_satisfiable`, `503 path_unavailable`, `503 ec_content_unreachable`, `503 ec_content_mismatch`, `503 file_responses_exhausted`, `503 ec_unavailable`.

Only completed files can be downloaded. A file still downloading is rejected with `409 partfile_unsupported`: a partfile's on-disk layout is gapped and its offsets do not correspond to the completed file's, so a byte range taken out of it would be silently **wrong** rather than merely unavailable.

`503 path_unavailable` carries `Retry-After: 5` and is transient rather than an error in the request. The file's directory rides an EC tag amuled emits only on the frames where it changed, so a snapshot taken before the first such frame knows the file but not where it lives. The resource exists; it just cannot be addressed yet.

#### `POST /api/v1/shared_reload`

**Auth:** `ADMIN`

Equivalent to the desktop client's "Reload" button — amuled re-walks its shared directories and updates the file list.

```sh
curl -s -X POST -H "Authorization: Bearer $TOKEN" \
  "http://$HOST/api/v1/shared_reload"
```

Returns `202 Accepted`. amuled schedules the re-walk and answers immediately, so the response confirms only that the reload was **scheduled** — it never carries the outcome. The walk begins on amuled's next processing tick, within about a second, and a large or network-mounted share tree can take minutes to finish.

Repeated calls coalesce: requesting a reload while one is already pending, or while a walk is in progress, results in a single further walk rather than one per call.

**One folder.** The optional body `{ "path": "/home/user/media/series" }` limits the work to that folder and the shared folders below it, instead of every share root. Files that are gone stop being shared, files whose size or date changed are hashed again, and new files are shared; nothing is read outside those folders, and the log has no "Reloading shared files..." line. Under a recursive share the folder tree below `path` is read again as well, as a full reload reads it: a new subfolder is shared, a subfolder that is gone stops being shared, and one that the exclude filter matches stays out. A recursive root nested in a folder the filter excludes is read too, as a full reload reads it. So `path` can be the share root, or a folder created since the last full reload, which is how a release that arrives as a new folder is picked up; it has to be inside a recursive root once symlinks are resolved, and a path that leaves it is refused. Its files are listed as a full reload lists them, even when `path` spells the folder another way (`/` for `\` on Windows, another case where the filesystem ignores case). A path with `..` in it works only for folders that are already shared: for a folder no full reload has seen it is refused. Outside a recursive share it looks at folders that are already shared, and a folder that is not is refused (use [`POST /share_directories`](#post-apiv1share_directories) for a new root). A folder that is missing, an unmounted disk for one, keeps its files, and the log says it was skipped. If a full reload is due, it covers the request; if one is running, it may already be past the folder, so one more full reload is asked for. A daemon that predates this option ignores the body and reloads everything.

```sh
curl -s -X POST -H "Authorization: Bearer $TOKEN" -H "Content-Type: application/json" \
  -d '{"path": "/home/user/media/series"}' \
  "http://$HOST/api/v1/shared_reload"
```

**Reading the result.** The walk brackets itself with two amule log lines, so read them back from [`GET /api/v1/logs/amule`](#get-apiv1logsamule) or the `logs` SSE channel. Both are localised and the second is pluralised, so a client matching on them should pin the daemon's locale:

- `Reloading shared files...` when the walk starts
- `Found 1234 known shared files` when it ends

The resulting changes also arrive as `shared_added` / `shared_removed` events on the `shared` SSE channel, which is the better signal if you only care about the delta.

**Errors:** `400 bad_request` (a body that is not a JSON object, or a `path` that is not a non-empty string), `400 amuled_rejected` (`path` is not in a recursive share, and no shared folder is `path` or below it), `503 ec_unavailable`.

#### `POST /api/v1/shared/media/refresh`

**Auth:** `ADMIN`

Re-extract media metadata for every shared file, whether or not it already has some.

```sh
curl -s -X POST -H "Authorization: Bearer $TOKEN" \
  "http://$HOST/api/v1/shared/media/refresh"
```

```json
{ "scope": "all", "queued_file_count": 812 }
```

Returns `202 Accepted`. `queued_file_count` is how many files were **accepted for probing**, not how many produced metadata — files the scheduler drops (not audio/video by extension, an incomplete download, missing on disk) are not counted, and nothing has been extracted yet when the response returns.

This is the only way to correct metadata that is *wrong* rather than missing. The normal scheduler skips any file that already carries a media tag, so a value stored by an older build — a cover-art codec, or a preview inherited from a search result before the local probe could overwrite it — is otherwise permanent short of deleting `known.met`, which would also discard the ed2k part hashes and every per-file statistic.

A refresh also retries files a previous probe could not read. amuled records that the media helper already ran on a file and found nothing usable, so a broken or truncated one is not re-probed on every share reload and every restart; that record is what a refresh clears. Repair the file and ask for a refresh -- there is no need to touch `known.met`.

Each probe **replaces** every media field, including *clearing* one the new probe no longer finds, so a refresh corrects a value in both directions. Nothing else about a file is touched: statistics, comment, rating, upload priority, AICH hash set and share state all survive, the file is not re-hashed, its ed2k hash does not change, and it never leaves the share.

The work runs on amuled's media-probe worker, one file at a time, so downloads and uploads are unaffected and the daemon stays responsive. Shutting down mid-refresh is clean — files not yet reached keep their previous values. Progress is observable through [`GET /api/v1/logs/amule`](#get-apiv1logsamule) and, as each probe lands, `shared_updated` SSE events.

Cost is roughly 13 ms per file — a probe reads the container header, not the file — so a 10 000-file library is on the order of two minutes of background work.

**Errors:** `400 amuled_rejected` (media metadata extraction is disabled in amuled's preferences, or amuled cannot safely run its media helper; `files.media_metadata_available` is `false` in the latter case), `503 ec_unsupported` (the connected amuled predates this operation), `503 ec_unavailable`.

`queued: 0` means the share held no eligible file, which is a legitimate answer for a share with no audio or video in it. A disabled feature or unavailable helper reports itself as a `400` instead, so the two cannot be confused.

#### `POST /api/v1/shared/{hash}/media/refresh`

**Auth:** `ADMIN`

The same operation for a single file, which is the quickest way to check a fix on one file rather than a whole library.

```json
{ "scope": "file", "queued_file_count": 1 }
```

**Errors:** `404 not_found` (no shared file with that hash), `409 partfile_unsupported` (an incomplete download has no complete file to read), `400 amuled_rejected` (media metadata extraction is disabled, amuled cannot safely run its media helper, or the file is not eligible: not audio/video, or an incomplete download), `503 ec_unsupported`, `503 ec_unavailable`.

#### `GET /api/v1/share_directories`

**Auth:** `GUEST`

The share roots amuled is configured with — as opposed to [`GET /shared`](#get-apiv1shared), which lists the files those roots produced. This is the *intent*: a recursive root is one entry here however many subdirectories it covers.

```sh
curl -s -H "Authorization: Bearer $TOKEN" \
  "http://$HOST/api/v1/share_directories"
```

```json
{
  "directories": [
    { "path": "/home/user/media", "recursive": true },
    { "path": "/home/user/iso", "recursive": false }
  ]
}
```

`recursive` distinguishes the two lists amuled keeps (`shareddir-recursive.dat` vs `shareddir-explicit.dat`). The runtime union it derives from them — every expanded subdirectory — is deliberately not exposed: it is generated state, not configuration.

**Errors:** `502 amuled_rejected`, `503 ec_unavailable`.

#### `PUT /api/v1/share_directories`

**Auth:** `ADMIN`

Replace the whole set of roots. A full replace rather than a merge, because that is exactly what amuled's operation does — making it a `PUT` keeps the semantics honest instead of hiding a read-modify-write.

```sh
curl -s -X PUT -H "Authorization: Bearer $TOKEN" -H "Content-Type: application/json" \
  -d '{"directories":[{"path":"/home/user/media","recursive":true}]}' \
  "http://$HOST/api/v1/share_directories"
```

```json
{ "results": [ { "id": "/srv/share", "ok": true } ] }
```

`recursive` is optional and defaults to `false`.

amuled validates every path: a REST client cannot stat the core's filesystem, so a typo would otherwise become a silently dead share. Paths that pass are applied and persisted before the response returns, and every submitted path gets an entry either way, so **one bad entry does not discard the edit** and a caller can tell an applied path from one the response simply did not mention. A response with any rejection is `207 Multi-Status`, as with every other multi-item mutation:

```json
{
  "results": [
    { "id": "/srv/share", "ok": true },
    { "id": "/typo", "ok": false, "error": { "code": "not_found", "message": "no such directory" } },
    { "id": "/etc", "ok": false, "error": { "code": "path_not_allowed", "message": "outside the folders the daemon allows (configured on the daemon)" } }
  ]
}
```

`error.code` is `not_found` (missing, or not a directory), `not_readable` (`403`, amuled cannot read the path), or `path_not_allowed` (`403`, the path is outside the folders the daemon allows remote clients to use — see [the allowed-roots note on `PATCH /preferences`](#patch-apiv1preferences)). amuled reports these as codes and the API renders them, so its locale never leaks into your response. A folder already configured as a share is re-accepted unchecked, so re-sending the current list never drops an existing share even if it now lies outside the allowed roots or its disk is unmounted; only a **newly added** path is validated.

The **rescan is scheduled, not completed**, before the response returns: a successful reply means the new roots are validated and persisted, and that the re-walk will start on amuled's next processing tick. Until it finishes, [`GET /api/v1/shared`](#get-apiv1shared) still serves the previous file list. Observe completion the same way as [`POST /api/v1/shared_reload`](#post-apiv1shared_reload), whose notes on log lines and coalescing apply here too.

**Errors:** `400 bad_request` (`directories` not an array, an entry without a non-empty `path`, non-boolean `recursive`), `502 amuled_rejected`, `503 ec_unavailable`. A path outside the daemon's allowed roots is not a top-level error: it is a per-item `path_not_allowed` in the `results` envelope above, so the paths that pass still apply.

#### `POST /api/v1/share_directories`

**Auth:** `ADMIN`

Add a single root, leaving the others alone — the convenience path for scripts that would otherwise have to read the list, splice it and write it back.

```sh
curl -s -X POST -H "Authorization: Bearer $TOKEN" -H "Content-Type: application/json" \
  -d '{"path":"/home/user/new","recursive":true}' \
  "http://$HOST/api/v1/share_directories"
```

Idempotent: adding a path that is already configured updates its `recursive` flag rather than failing, so "ensure this folder is shared" is safe to repeat. Same `{results: [...]}` envelope as `PUT`, so a path outside the daemon's allowed roots comes back as a single-item `207` with `path_not_allowed` (see `PUT` above).

**Errors:** `400 bad_request` (missing/empty `path`, non-boolean `recursive`), `502 amuled_rejected`, `503 ec_unavailable`.

#### `DELETE /api/v1/share_directories`

**Auth:** `ADMIN`

Remove a single root. The path is a query parameter rather than a path segment because it is an absolute filesystem path.

Pass the **exact** `path` string returned by `GET /share_directories`, percent-encoded — the match is byte-for-byte, so a differing separator or drive-letter case will not match. This is what makes Windows roots work: percent-encoding carries the backslashes, the `C:` colon, and any spaces through unchanged.

```sh
# POSIX root: /home/user/new
curl -s -X DELETE -H "Authorization: Bearer $TOKEN" \
  "http://$HOST/api/v1/share_directories?path=%2Fhome%2Fuser%2Fnew"

# Windows root: C:\Users\bob\My Shares
curl -s -X DELETE -H "Authorization: Bearer $TOKEN" \
  "http://$HOST/api/v1/share_directories?path=C%3A%5CUsers%5Cbob%5CMy%20Shares"
```

Removing a path that is not configured is a `404` rather than a silent success, so a typo — or a path that does not byte-match what `GET` returned — is visible. Same `{results: [...]}` envelope as `PUT`.

**Errors:** `400 bad_request` (no `path` parameter), `404 not_found` (path not configured), `502 amuled_rejected`, `503 ec_unavailable`.

> Concurrency: `POST` and `DELETE` are read-modify-write against amuled's whole-list operation, serialised inside amuleapi so two API clients cannot lose each other's change. Nothing can make them atomic against a *simultaneous* edit from amuleGUI — the protocol has no compare-and-set — so that case is last-write-wins.

#### `DELETE /api/v1/shared/{hash}`

**Auth:** `ADMIN`

Permanently deletes a complete shared file from disk through `EC_OP_KNOWNFILE_DELETE`, including files that were never downloaded or whose completed notification was cleared. Stops sharing/uploads and removes matching completed rows; known-file history is retained and the hash is not marked cancelled. An unlink failure leaves the file shared and listed.

**Required body:** `{ "confirmed_target": { "ecid": 123, "name": "file.ext", "directory": "/Incoming", "incomplete": false } }`.
Copy all four fields from `GET /shared/{hash}` (`ecid` is the current core record ID, exposed on detail GET). The shared representation uses `incomplete` for its state precondition, while downloads use `status`. The server checks the confirmed identity against its snapshot and the core revalidates it immediately before unlinking. The core also rejects a stale completed-row target if a different shared file now owns its path. A changed identity returns `409 selection_changed`; missing or malformed confirmation returns `400 bad_request`.

```sh
curl -s -H "Authorization: Bearer $TOKEN" "http://$HOST/api/v1/shared/$HASH" > shared-target.json
jq '{confirmed_target: {ecid, name, directory, incomplete}}' shared-target.json > shared-delete.json
# Review the name and directory in shared-delete.json before deleting.
curl -s -X DELETE -H "Authorization: Bearer $TOKEN" \
  -H 'Content-Type: application/json' --data-binary @shared-delete.json \
  "http://$HOST/api/v1/shared/$HASH"
```

**Response:** `204 No Content`.

**Errors:** `400 bad_request`, `400 amuled_rejected`, `404 not_found`, `409 selection_changed`, `409 partfile_unsupported` (use Downloads to cancel an incomplete file), `502 ec_protocol_error`, `503 ec_unsupported` (older core), `503 ec_unavailable`.

#### `POST /api/v1/shared/{hash}/verify`

**Auth:** `ADMIN`

Equivalent to the desktop client's "Verify Local Data" — amuled re-hashes the file's on-disk data against the MD4 (and, where a hashset is available, AICH) hashes it has stored, reporting any blocks that no longer match.

```sh
curl -s -X POST -H "Authorization: Bearer $TOKEN" \
  "http://$HOST/api/v1/shared/$HASH/verify"
```

Returns `202 Accepted`, with no body. amuled queues the hashing task and answers immediately, so the response confirms only that the re-hash was **scheduled** — it never carries the outcome, and a large file may take minutes to finish.

**Watching it run.** While the task is hashing, `hashed_part_count` on the file's [`GET /shared`](#get-apiv1shared) row counts the parts done so far, and each advance pushes a `shared_updated` SSE event — enough to drive a progress bar without polling. It returns to `0` when the task finishes or aborts, which is the signal that the log line below is available.

**Reading the result.** The verdict is emitted as an amule log line when the task completes, so read it back from [`GET /api/v1/logs/amule`](#get-apiv1logsamule) or the `logs` SSE channel:

- `Verify Local Data (MD4 & AICH): Result OK for <path>`
- `Verify Local Data (MD4 & AICH): ERRORS FOUND! <path> Failed blocks: MD4: 3,7 AICH: 5: (0,2)`
- `Verify Local Data: ERRORS FOUND! <path> Size on disk: <n> bytes, expected: <n> bytes.` The file changed size since it was hashed, so no blocks were compared.
- A file that could not be checked still gets one `Verify Local Data:` line saying why: it could not be read, it is empty, it changed or was removed during the check, or it is larger than aMule supports.

Like all daemon log output these lines are gettext-translated at the daemon's locale and carry no correlation id tying them to a specific request, so treat them as human-readable output rather than a machine-parseable contract.

**Errors:** `400 bad_request` (`{hash}` is not 32 hex characters), `400 amuled_rejected` (the daemon refused the verify), `404 not_found` (no shared file with that hash), `409 partfile_unsupported`, `500 internal_error`, `503 ec_unavailable`.

Only completed files can be verified. A file still downloading is rejected with `409 partfile_unsupported`: the hashing task skips partfiles outright, so accepting one would promise a report that never arrives. A download that has *finished* but is still listed under `/downloads` is a valid target.

#### `PATCH /api/v1/shared`

**Auth:** `ADMIN`

Bulk upload-priority change over multiple shared files — the same `priority` applied to every listed hash.

**Body:** `{ "hashes": ["<md4>", …], "priority": "<level>" }` — a non-empty `hashes` array (max 500) plus a required `priority` (`very_low` | `low` | `normal` | `high` | `release` | `auto`).

**Response:** the [bulk `results` envelope](#bulk-mutations-and-the-results-envelope) (`200` all ok / `207` partial / `503`), keyed by hash. Per-item `error.code` is `not_found`, `amuled_rejected`, or `ec_unavailable`.

**Errors:** `400 bad_request` (missing/empty `hashes`, missing/invalid `priority`), `503 ec_unavailable`.

#### `PATCH /api/v1/shared/{hash}`

**Auth:** `ADMIN`

Changes the upload priority and/or the comment+rating of a single shared file. `{hash}` is the 32-char MD4 hex hash (case-insensitive). The body must include at least one of `priority` or the `my_comment`+`my_rating` pair.

**Body:**

```json
{
  "priority": "very_low" | "low" | "normal" | "high" | "release" | "auto",
  "my_comment":  "<string, ≤ 50 chars>",
  "my_rating":   0
}
```

Send a bare priority level to pin it (the file's `priority_auto` becomes `false`). Send `"auto"` to hand level selection to amuled — it derives the level from the upload queue, and `GET /api/v1/shared` then reports the derived base `priority` with `priority_auto: true`. The combined `"*_auto"` strings are not accepted as input, since `"auto"` is the level the daemon computes rather than one the caller pins.

`my_comment` and `my_rating` must be sent **together** (both or neither) — the daemon writes them as one atomic operation. `my_comment` is capped at 50 characters; `my_rating` is an integer `0`–`5`. Setting them requires the file to be shared. The same fields are accepted on [`PATCH /downloads/{hash}`](#patch-apiv1downloadshash) for a downloading file that is also shared.

`name` renames the file — a non-empty string with no path separators (`/` or `\`, rejected to prevent the rename escaping the file's directory). Rename works on any known file, so it is accepted on both this endpoint and [`PATCH /downloads/{hash}`](#patch-apiv1downloadshash).

All supplied fields are validated before any commands are sent, so `400 bad_request` or `409 not_shared` leaves the file unchanged by this request; a core rejection (`400 amuled_rejected`) or EC failure (`503 ec_unavailable`) can still leave earlier fields applied.

**Errors:** `400 bad_request` (`{hash}` is not 32 hex characters, missing/invalid fields, `my_comment`/`my_rating` sent alone, or a `name` that is empty or contains a path separator), `404 not_found` (no shared file with that hash), `409 not_shared` (comment/rating on a non-shared file), `400 amuled_rejected`, `503 ec_unavailable`.

---

### Servers (ed2k server list)

#### `GET /api/v1/servers`

**Auth:** `GUEST`

```json
{
  "servers": [
    {
      "ecid": 1,
      "name": "eMule Server",
      "description": "Public server",
      "software_version": "17.15",
      "address": "203.0.113.5:4242",
      "ip":      "203.0.113.5",
      "country_code": "de",
      "port": 4242,
      "user_count": 312000,
      "max_user_count": 500000,
      "file_count": 75000000,
      "soft_file_limit": 1000,
      "hard_file_limit": 5000,
      "priority": "normal",
      "ping_ms": 42,
      "failed_count": 0,
      "permanent": false,
      "tcp_flags": {
        "bitmask": 1497,
        "compression": true,
        "new_tags": true,
        "unicode": true,
        "related_search": true,
        "type_tag_integer": true,
        "large_files": true,
        "tcp_obfuscation": true
      },
      "udp_flags": {
        "bitmask": 1851,
        "get_sources": true,
        "get_files": true,
        "new_tags": true,
        "unicode": true,
        "get_sources_v2": true,
        "large_files": true,
        "udp_obfuscation": true,
        "tcp_obfuscation": true
      }
    }
  ]
}
```

`software_version` is the server software version string the server reported, or `null` when it has reported none - the same spelling `/clients` and `/known_clients` use for an unknown version. `name` and `description` are *not* nulled: an empty description is a real value a server can advertise, and a server with no name is rendered by its address.

`country_code` is the ISO 3166-1 alpha-2 code (lowercase, e.g. `"de"`) of the server host, resolved server-side from the server IP by the daemon's GeoIP database — same semantics as the client `country_code` on `/clients`, `null` when unresolved, and the same artwork route, [`GET /flags/{code}.png`](#get-flagscodepng).

`file_count` is how many files the server indexes. `soft_file_limit` and `hard_file_limit` are something else entirely: the per-user publishing limits the server advertises. Below the soft limit a client may publish every file it shares, between soft and hard only its rarest, above the hard limit nothing. Both arrive only once the server has answered a UDP status request, so **`0` means "not reported yet", not "the limit is zero"** — render it blank rather than as a number, the way the desktop's Soft Files / Hard Files columns do. `user_count`, `max_user_count` and `file_count` share that sentinel.

`failed_count` is the number of consecutive failed connection attempts, not a boolean.

`tcp_flags` and `udp_flags` are the eD2k wire capabilities the server announced, decoded server-side so a consumer never needs the protocol tables. Every key below is always present — `false` when the bit is clear — so there is no need to branch on key existence. `bitmask` carries the raw value alongside, both for diagnostics and so a bit a newer server announces that this build does not name yet is still visible. A server that has announced nothing yet reports `bitmask: 0` with every boolean `false`.

`tcp_flags`:

| Key | Bit | Meaning |
|---|---|---|
| `compression` | `0x0001` | zlib-compressed packets |
| `new_tags` | `0x0008` | compact tag encoding |
| `unicode` | `0x0010` | Unicode strings |
| `related_search` | `0x0040` | related-files search — whether a `related::<hash>` local search will work against this server |
| `type_tag_integer` | `0x0080` | integer file-type tags |
| `large_files` | `0x0100` | files larger than 4 GiB |
| `tcp_obfuscation` | `0x0400` | TCP protocol obfuscation |

`udp_flags`:

| Key | Bit | Meaning |
|---|---|---|
| `get_sources` | `0x0001` | extended GetSources request |
| `get_files` | `0x0002` | extended GetFiles request |
| `new_tags` | `0x0008` | compact tag encoding |
| `unicode` | `0x0010` | Unicode strings |
| `get_sources_v2` | `0x0020` | GetSources v2 |
| `large_files` | `0x0100` | files larger than 4 GiB |
| `udp_obfuscation` | `0x0200` | UDP obfuscation |
| `tcp_obfuscation` | `0x0400` | TCP obfuscation, announced over UDP |

Both objects spell out the transport on their obfuscation keys because `udp_flags` legitimately carries both bits; a key means exactly one wire capability in either object.

**Errors:** `503 ec_unavailable`.

#### `POST /api/v1/servers`

**Auth:** `ADMIN`

Add a server to amuled's known-server list.

**Body:**

```json
{ "address": "203.0.113.5:4242", "name": "eMule Server" }
```

`name` optional; `address` required and must parse as `host:port`.

**Response:** `202 Accepted`, no body. `EC_OP_SERVER_ADD` answers success or failure and never returns the server it made, so anything reported here would be a reconstruction from the snapshot after an inline refresh -- a guess that can silently come back short. Re-read [`GET /servers`](#get-apiv1servers) for the new entry.

**Errors:** `400 bad_request`, `400 amuled_rejected`, `503 ec_unavailable`.

#### `POST /api/v1/servers/{ecid}/connect` / `POST /api/v1/servers/by-address/{address}/connect`

**Auth:** `ADMIN`

Tells amuled to disconnect from its current server and dial the specified one. Two route shapes are equivalent — `{address}` is `<ip>:<port>`, and the address form looks up the ECID by exact `(ip, port)` match against the server cache before delegating to the ECID handler. It has its own `by-address` path rather than being sniffed out of `{ecid}`, so nothing about the URL is ambiguous. Hostname-form addresses do NOT resolve here — pass the literal IP.

```sh
curl -s -X POST -H "Authorization: Bearer $TOKEN" \
  "http://$HOST/api/v1/servers/by-address/203.0.113.5:4242/connect"
```

**Response:** `202 Accepted`, no body. The connect is asynchronous; its outcome shows up on [`GET /status`](#get-apiv1status)'s `ed2k.state` and on the SSE stream.

**Errors:** `400 bad_request` (unparseable address/ECID), `400 amuled_rejected` (the daemon refused the connect), `404 not_found`, `503 ec_unavailable`.

#### `DELETE /api/v1/servers/{ecid}` / `DELETE /api/v1/servers/by-address/{address}`

**Auth:** `ADMIN`

Removes the server from amuled's list. A permanent server also loses its permanent flag, so it does not come back when amuled restarts.

**Response:** `204 No Content`.

**Errors:** `400 bad_request` (`{ecid}` is not a non-negative integer, or `{address}` is not a dotted quad with a port in 1–65535), `400 amuled_rejected` (amuled is connected to that server; disconnect first), `404 not_found` (well-formed but no such server), `503 ec_unavailable`.

#### `PATCH /api/v1/servers/{ecid}` / `PATCH /api/v1/servers/by-address/{address}`

**Auth:** `ADMIN`

Sets an ed2k server's priority, its static flag, or both — the same operation the desktop server list offers from its context menu.

**Body:** both fields are optional, and only the ones present are applied; a body with neither is a `400`.

```json
{ "priority": "high", "permanent": true }
```

`priority` is one of `"low"` / `"normal"` / `"high"` — the same values `GET /servers` reports. `permanent` marks the server as one amuled keeps across list updates.

```sh
curl -s -X PATCH -H "Authorization: Bearer $TOKEN" \
  -H 'Content-Type: application/json' \
  -d '{"priority":"high","permanent":true}' \
  "http://$HOST/api/v1/servers/1"
```

**Response:** `200 OK` → the full server object as it now stands, the same shape [`GET /servers`](#get-apiv1servers) lists. A `PATCH` answers with the state the caller just produced, so no re-read is needed to see it.

**Errors:** `400 bad_request` (unknown `priority`, non-bool `permanent`, or neither field present), `400 amuled_rejected`, `404 not_found`, `503 ec_unavailable`.

#### `POST /api/v1/servers_update`

**Auth:** `ADMIN`

With no body or `{}`, downloads and merges all configured `servers.update_urls` in order. With `url`, downloads that source once without changing preferences. Failed sources do not stop a configured-list update. Cancellation stops the sequence. An empty configured list or invalid URL is rejected with HTTP 400 and the daemon’s reason. A download already in progress returns HTTP 409 Conflict.

**Body:**

```json
{ "url": "http://example.com/server.met" }
```

`url` is optional. When supplied it must be a nonempty HTTP or HTTPS URL; invalid values produce `400 bad_request`. An empty configured list is a no-op. The daemon reads its list at the start of the operation, so this does not depend on the API preference snapshot.

All three `*/update` endpoints -- servers, Kad nodes and the IP filter -- name this field `url` (R6), rather than repeating a noun the path already carries.

The URL is **not saved**. Edit `servers.update_urls` through `PATCH /preferences` to change the configured sources. The array accepts only HTTP/HTTPS URLs, preserves order and removes duplicates; `[]` disables configured-list downloads. `servers.update_url` remains a read/write compatibility alias for the first entry; writing it replaces the first entry and retains the rest. If both are supplied, `update_urls` takes precedence. Sources are saved atomically in the daemon's `addresses.dat`; a failed save rejects the request.

**Response:** `202 Accepted`, no body. The download runs asynchronously -- its outcome arrives on the log channel.

**Errors:** `400 bad_request`, `400 amuled_rejected`, `503 ec_unavailable`.

---

### Friends

The friends list amuled persists to `emfriends.met`. The daemon ships the whole list inside the update every client already receives, so `GET /friends` costs no roundtrip of its own.

`{ecid}` is the friend's own id, distinct from the client ECIDs on `/clients`. Like every ECID it does **not** survive an `amuled` restart — use `user_hash` as the durable reference where a friend has one. A friend added by address alone has no hash.

#### `GET /api/v1/friends`

**Auth:** `GUEST`

```json
{
  "friends": [
    {
      "ecid": 12,
      "name": "alice",
      "user_hash": "a1b2c3d4e5060e708090a0b0c0d06f00",
      "ip": "203.0.113.42",
      "port": 4662,
      "client_ecid": 4382,
      "connected": true,
      "friend_slot": false
    }
  ],
  "total": 7,
  "offset": 0,
  "limit": 7
}
```

`client_ecid` is the live client this friend is currently linked to, joinable against [`GET /api/v1/clients`](#get-apiv1clients), and `null` when no client object is held for the friend. `connected` is a different question and answers it directly: whether a connection to the peer is up. A friend can have a `client_ecid` and be `false` here, which is the ordinary state for one the daemon is trying, or failing, to reach. `null` means the daemon does not report peer connectivity. `user_hash` is `""` for a friend added by address only; `ip` and `port` are `null` for a zero address, and the `friend_*` events emit the same nulls.

`friend_slot` reads `false` against a daemon predating the tag that carries it, the same way `friend` does on `/clients`. (`credit_ratio` reads `null` there rather than a value, being a number with no safe default.)

**Errors:** `503 ec_unavailable`.

#### `POST /api/v1/friends`

**Auth:** `ADMIN`

Two mutually exclusive body forms.

Promote a connected client:

```json
{ "client_ecid": 4382 }
```

Or add by address, where `ip` and `port` are required and `port` is an integer in `1..65535` (the same contract [`POST /api/v1/kad/bootstrap`](#post-apiv1kadbootstrap) enforces), `user_hash` must be 32 hexadecimal characters when given, and `name` defaults to the address:

```json
{ "ip": "203.0.113.42", "port": 4662, "name": "alice", "user_hash": "a1b2c3d4e5060e708090a0b0c0d06f00" }
```

Sending `client_ecid` together with any address field is a `400`.

**Response:** `202 Accepted`, no body. EC's `FRIEND` op answers success or failure and never returns the record it created, so the only way to name the new friend here was to diff the snapshot against a pre-add copy and hope the inline refresh had already surfaced it. Re-read [`GET /friends`](#get-apiv1friends), keyed on the address or hash the request carried.

**Errors:** `400 bad_request`, `404 not_found` (no connected client with that `client_ecid`), `400 amuled_rejected`, `503 ec_unavailable`.

#### `DELETE /api/v1/friends/{ecid}`

**Auth:** `ADMIN`

**Response:** `204 No Content`.

Removing the friend that currently holds the friend slot clears it.

**Errors:** `400 bad_request` (`{ecid}` is not a non-negative integer), `404 not_found`, `400 amuled_rejected`, `503 ec_unavailable`.

#### `PATCH /api/v1/friends/{ecid}`

**Auth:** `ADMIN`

**Body:** `{ "friend_slot": true }` — the only mutable field.

**Response:** `200 OK` → the updated friend object.

Only one friend can hold the slot at a time, so granting it clears it on whoever held it before. A single call therefore changes two records and emits two `friend_updated` events; the response body describes only the friend named in the URL.

**Errors:** `400 bad_request`, `404 not_found`, `400 amuled_rejected`, `503 ec_unavailable`.

#### `POST /api/v1/friends/{ecid}/shared_files`

**Auth:** `ADMIN`

Browse a friend's shared files. The friend-addressed twin of [`POST /api/v1/clients/{ecid}/shared_files`](#post-apiv1clientsecidshared_files), and more capable: a friend record carries a stored address, so the daemon can browse a friend who is **not currently connected**, which the clients route cannot do.

**Response:** `202 Accepted`, with a `Location` header and the browse row as the body, exactly as on the clients route. Poll [`GET /api/v1/search/{id}/results`](#get-apiv1searchidresults) with the `search_id` it carries. Idempotent while a browse of that client is running, exactly as on the clients route.

**Errors:** `400 bad_request` (`{ecid}` is not a non-negative integer), `403 forbidden`, `404 not_found`, `502 amuled_rejected`, `503 ec_unavailable`.

### Categories

amuled's category system lets users tag downloads with one of N user-defined buckets (separate save directory, separate priority, separate color). Category 0 is the default "Uncategorized" and cannot be deleted.

A category's folder is shared. Creating a category, changing its `save_path` and deleting it therefore change what amuled shares: the files of the new folder are shared, and the files of the old folder stop being shared unless something else still shares that folder (another category, the incoming folder or a shared folder). amuled applies this to those two folders on its next processing tick, so the reply does not wait for it. Some changes read every shared folder again instead, as [`POST /shared_reload`](#post-apiv1shared_reload) does, such as a change to the default category's folder. The files show up in [`GET /shared`](#get-apiv1shared) once they are hashed, as for any new shared file.

#### `GET /api/v1/categories`

**Auth:** `GUEST`

```json
{
  "categories": [
    {
      "index": 0,
      "name": "Default",
      "save_path": "/home/user/aMule/Incoming",
      "comment": "",
      "color": "#1664c0",
      "priority": "low"
    }
  ],
  "total": 1,
  "offset": 0,
  "limit": 1
}
```

A list endpoint like the others: `?limit`, `?offset`, `?sort` and `?order` apply, and the `total` / `offset` / `limit` trio describes the window. See [List pagination and sorting](#list-pagination-and-sorting); the sort keys are `index` and `name`.

Category `0` is always present, so the list is never empty. amuled's EC omits the row entirely until the first custom category exists, so amuleapi synthesises it when missing:

```json
{ "index": 0, "name": "Default", "save_path": "/home/user/aMule/Incoming", "comment": "", "color": "#1664c0", "priority": "low" }
```

`name` and `save_path` are filled in for index `0` whether the row came from the daemon or was synthesised here. amuled holds neither -- its `defaultcat` is built with an empty title and path -- so without this fill-in a category picker would show a blank row and nothing for where an uncategorised download lands. `save_path` is `directories.incoming_path` from [`GET /preferences`](#get-apiv1preferences), which is genuinely where such a file is saved. `priority` is `low`, amuled's own default for the row.

Filling both in unconditionally is deliberate: doing it only for the synthesised row would mean `/categories/0` answered `"Default"` on a daemon with no custom categories and `""` as soon as the operator added one, which is a response shape that depends on unrelated state.

**Errors:** `400 bad_request` (bad list params), `503 ec_unavailable`.

#### `POST /api/v1/categories`

**Auth:** `ADMIN`

**Body:**

```json
{
  "name": "Linux ISOs",
  "save_path": "/home/user/aMule/Incoming/Linux",
  "comment": "Distros only",
  "color": "#1664c0",
  "priority": "high"
}
```

`name` required; others optional. `color` is a `"#rrggbb"` string in both
directions. amuleapi converts it from the raw 24-bit integer amuled stores,
which the core packs as `0x00BBGGRR` with **red in the low byte** -- so a
client never has to unpack that (a naive hex print of the integer comes out
reversed). Anything that is not `#` followed by six hex
digits is a `400 bad_request`. `priority` accepts the same six levels the category read side can return — `"very_low"` / `"low"` / `"normal"` / `"high"` / `"release"` / `"auto"` — so a read-modify-write round-trip always succeeds (R9). It is applied to the category's member files as a download priority.

**`save_path` is resolved on the daemon's filesystem, not yours,** so it is not checked for existence here. Omit it and the category is created on the incoming directory, which is amuled's own default. Give a path that is within the daemon's [allowed roots](#patch-apiv1preferences) but that amuled cannot use — it does not exist and cannot be created — and the category is still created, on the incoming directory again; that is a success, and [`GET /categories/{index}`](#get-apiv1categoriesindex) reports the path that was actually stored (compare it with what you sent — a `save_path` that comes back different is the daemon saying it could not use yours). Give a path **outside** the allowed roots and the category is **not** created: the request is refused with `403 path_not_allowed`.

amuled holds at most 2000 categories, index `0` included. A create past that is refused with `400 amuled_rejected` and nothing is created. aMule 3.2.0 and older keep a category index in a byte: going back to one of them after creating more than 255 categories moves the downloads of category 256 and up to other categories (300 becomes 44).

**Response:** `202 Accepted`, no body. `EC_OP_CREATE_CATEGORY` answers success or failure and never returns the index it assigned, so naming the new category here would mean scanning the snapshot for a matching name and guessing when the scan came up short. Re-read [`GET /categories`](#get-apiv1categories) for the assigned index.

**Errors:** `400 bad_request`, `403 path_not_allowed` (`save_path` outside the daemon's allowed roots; nothing is created), `400 amuled_rejected` (for example, the category limit is reached), `503 ec_unavailable`.

#### `GET /api/v1/categories/{index}`

**Auth:** `GUEST`, matching the collection read.

Returns the single category object, the same shape [`PATCH`](#patch-apiv1categoriesindex) returns. Like every other resource with a member path, it has a member `GET`, so a client that has just created a category can read the stored result here instead of re-fetching the whole collection and searching by index.

`{index}` is a uint32. A non-numeric or out-of-range segment is `400 bad_request`; an index no category holds is `404 not_found`. Index `0` is always present, synthesised when amuled omits it and carrying the same `name` / `save_path` fill-in, exactly as on the collection: the two routes cannot disagree about which categories exist or about what they hold.

**Errors:** `400 bad_request`, `404 not_found`, `503 ec_unavailable`.

#### `PATCH /api/v1/categories/{index}`

**Auth:** `ADMIN`

Any subset of the POST body fields. `index 0` (the default category) can be patched but not deleted.

**Response:** `200 OK` with the category object as stored, the same shape [`GET /categories/{index}`](#get-apiv1categoriesindex) returns, so a client can see what landed without a follow-up read.

`save_path` follows the same rule as on create: amuled resolves it on its own filesystem, and when it cannot use a path that is within the [allowed roots](#patch-apiv1preferences) it keeps the one the category already had. The rest of the request still applies — `name`, `comment`, `color` and `priority` all land — and the echoed object reports the path that was kept. That is the one case where a field you sent is not the field you get back, which is why the response echoes the object rather than answering `204`. Only a *change* of `save_path` is checked against the allowed roots, so re-sending the current path always passes; a change to a path **outside** the allowed roots is refused with `403 path_not_allowed` and the **whole update is dropped** — not even `name`/`comment`/`color`/`priority` land — so the category is left exactly as it was.

**Errors:** `400 bad_request` (non-numeric or out-of-range `{index}`, malformed `color`, unknown `priority`), `404 not_found` (no category at that index), `403 path_not_allowed` (a changed `save_path` outside the daemon's allowed roots; the category is left unchanged), `400 amuled_rejected`, `503 ec_unavailable`.

#### `DELETE /api/v1/categories/{index}`

**Auth:** `ADMIN`

**Response:** `204 No Content`.

**Errors:** `400 bad_request` (non-numeric or out-of-range `{index}`, or index `0`), `404 not_found` (no category at that index), `400 amuled_rejected`, `503 ec_unavailable`.

Deleting `index 0` is refused here, before any EC roundtrip: `400 bad_request` ("cannot delete the default (index=0) category"). amuled is never asked.

---

### Preferences

#### `GET /api/v1/preferences`

**Auth:** `GUEST`

Returns every preference category amuled carries over EC. The `general` and `connection` sub-objects are the original common-case set; the remaining categories map 1:1 to the daemon's own settings and mirror the desktop "Preferences" tabs.

```json
{
  "general": {
    "nickname": "MyNode",
    "user_hash": "abcd...",
    "daemon_host_name": "host.example.com",
    "version_check_enabled": true
  },
  "connection": {
    "max_upload_kibibytes_per_second": 50,
    "max_download_kibibytes_per_second": 0,
    "upload_slot_min_kibibytes_per_second": 3,
    "extra_upload_slots_enabled": false,
    "download_capacity_kibibytes_per_second": 12500,
    "upload_capacity_kibibytes_per_second": 2500,
    "tcp_port": 4662,
    "udp_port": 4672,
    "extended_udp_port_enabled": true,
    "max_sources_per_file_count": 250,
    "max_connection_count": 400,
    "autoconnect": true,
    "reconnect_on_connection_loss": true,
    "ed2k_enabled": true,
    "kad_enabled": true,
    "bind_address": "",
    "bind_interface": "",
    "proxy_enabled": false,
    "proxy_type": "socks5",
    "proxy_host": "",
    "proxy_port": 1080,
    "proxy_auth_enabled": false,
    "proxy_user": "",
    "upnp_supported": true,
    "upnp_enabled": false,
    "upnp_control_point_port": 50000,
    "ipv6_supported": true,
    "ip_versions": "ipv4_and_ipv6",
    "ipv6_advertising": "when_verified",
    "natt_supported": true,
    "natt_utp_supported": true,
    "natt_quic_supported": true,
    "natt_preferred_transport": "quic"
  },
  "directories": {
    "incoming_path":   "/home/me/.aMule/Incoming",
    "temp_path":       "/home/me/.aMule/Temp",
    "shared_paths":    ["/home/me/media"],
    "allowed_remote_roots": ["/home/me/media", "/srv/downloads"],
    "share_hidden":    false,
    "rescan_on_startup": true,
    "follow_symlinks": false,
    "exclude_patterns": "",
    "exclude_patterns_use_regex": false
  },
  "files": {
    "ich_enabled": true, "trust_unverified_aich_hashes": false,
    "add_new_downloads_paused": false, "new_downloads_auto_priority_enabled": false,
    "new_shared_files_auto_priority_enabled": false,
    "prioritize_first_last_chunks": false, "on_finished_start_next_paused": false,
    "on_finished_start_next_in_same_category": false,
    "save_sources_for_rare_files": true, "preallocate_full_file_size": false,
    "mmap_supported": true, "mmap_enabled": false,
    "stop_on_low_disk_space": true, "min_free_space_mebibytes": 1, "create_sparse_files": true,
    "shared_file_reverify_days": 0,
    "on_finished_start_next_alphabetically": false, "endgame_mode_enabled": false,
    "media_metadata_enabled": true, "media_metadata_available": true, "ffprobe_path": ""
  },
  "servers": {
    "remove_dead_servers": true, "dead_server_retry_count": 3, "update_list_at_startup": false,
    "update_list_from_server": true, "update_list_from_client": true,
    "server_priority_system_enabled": true,
    "smart_lowid_check_enabled": true, "safe_server_connect_enabled": false,
    "autoconnect_static_servers_only": false, "manual_servers_high_priority": false,
    "accelerated_publication_enabled": true,
    "update_url": "https://upd.emule-security.org/server.met",
    "update_urls": ["https://upd.emule-security.org/server.met"]
  },
  "security": {
    "shared_files_visibility": "everybody",
    "ipfilter_clients_enabled": true, "ipfilter_servers_enabled": true,
    "ipfilter_auto_update_enabled": false, "ipfilter_update_url": "",
    "ipfilter_min_access_level": 127, "ipfilter_include_lan_ips": true,
    "secure_identification_enabled": true, "kad_node_protection_enabled": true,
    "protocol_obfuscation_enabled": true, "obfuscation_requested": true, "obfuscation_required": false,
    "reject_spoofed_source_ips": true, "system_ipfilter_enabled": false
  },
  "message_filter": {
    "enabled": false, "filter_all_messages": false,
    "accept_from_friends_only": false, "accept_from_known_clients_only": false,
    "filter_by_keyword": false, "keywords": "",
    "log_filtered_messages": true, "filter_comments": false, "comment_keywords": "",
    "advanced_spam_filter_supported": true, "advanced_spam_filter": false, "use_captchas": false
  },
  "remote_controls": {
    "webserver": {
      "enabled": false, "port": 4711, "gzip_enabled": true,
      "refresh_seconds": 120, "template_name": "", "guest_enabled": false
    },
    "amuleapi": { "enabled": true, "port": 4713, "bind_address": "0.0.0.0" },
    "external_connections": {
      "enabled": true, "bind_address": "127.0.0.1", "bind_interface": "", "port": 4712,
      "upnp_enabled": false, "encryption_required": true, "password_set": true
    }
  },
  "online_signature": { "enabled": false, "directory": "/home/me/.aMule", "update_frequency_seconds": 5 },
  "advanced": {
    "max_new_connections_per_5_seconds": 200, "log_level_supported": true,
    "log_level": "info", "verbose_logging": false,
    "verbose_logging_logfile_only": false, "debug_categories_supported": true,
    "debug_categories": ["General", "Hasher", "ED2k Client"],
    "debug_categories_enabled": ["General"],
    "write_buffer_limit_supported": true, "write_buffer_limit_mebibytes": 128,
    "file_buffer_bytes": 240000, "max_upload_queue_client_count": 5000,
    "server_keepalive_timeout_minutes": 0, "kad_max_concurrent_source_search_count": 50,
    "kad_source_reask_minutes": 30, "source_reask_minutes": 15,
    "kad_max_served_buddies_supported": true, "kad_max_served_buddies": 8
  },
  "kad": { "update_url": "http://upd.emule-security.org/nodes.dat", "protocol10_supported": true, "protocol10_enabled": true, "strict_aich_publishers": false },
  "geoip": {
    "supported": true, "enabled": true, "source": "dbip",
    "custom_update_url": "", "maxmind_license": "", "auto_update_enabled": true,
    "loaded_source": "dbip", "db_path": "/home/me/.aMule/GeoIP/dbip.mmdb",
    "db_loaded": true, "download_in_progress": false, "last_update_status": "ok"
  }
}
```

`files.shared_file_reverify_days` is a read/write unsigned 32-bit interval in days
(0–3650), default `0` (off). A valid block request for an overdue completed
shared file queues background verification. Unrequested files and incomplete
downloads are skipped; uploads continue while a check runs.


Booleans are plain JSON `true`/`false` regardless of how amuled encodes them on the wire. **Passwords are never returned** (see PATCH). `general.user_hash` is the node's own identity hash, not a password.

**Admin-only fields.** `connection.proxy_user`, `geoip.maxmind_license`, `geoip.custom_update_url`, `servers.update_url`, `servers.update_urls`, `security.ipfilter_update_url` and `kad.update_url` are returned to admin sessions only, because these values may contain credentials or access tokens. Guest responses omit these keys. Admins read and set them as usual. Download URLs in daemon logs and `geoip.last_update_status` show only the scheme, host and port.

`connection.extended_udp_port_enabled` is positive-sense: `true` means the extended UDP port (Kad / global search) is on. `security.shared_files_visibility` is a 3-state enum string, not a bool: `"everybody"` / `"friends"` / `"nobody"`.

`geoip` is the GeoIP (IP-to-country) config category. `supported` is a capability flag: `false` when the connected daemon is built without GeoIP — the config fields are then present but inert. `source` is one of `"dbip"` / `"maxmind"` / `"custom"` (the next-download database selector). `maxmind_license` is returned plainly to admins (it is a config string the daemon already round-trips, not a masked password) and omitted for guests, like `custom_update_url`. `loaded_source`, `db_path`, `db_loaded`, `download_in_progress`, and `last_update_status` are **read-only** live status (the currently loaded DB and any in-flight refresh); they are ignored if sent on PATCH.

`files.media_metadata_enabled` controls media-metadata extraction using the bundled media metadata helper. The helper advertises length, bitrate, codec, artist, album and title. `files.media_metadata_available` is **read-only**: `true` when the daemon found its helper and confinement has not failed in this session. It is `false` when the helper is missing or OS confinement could not be established; a confinement failure disables extraction until restart and leaves the saved enable preference unchanged. A daemon that predates the field does not report it, and it reads `false` there. `files.ffprobe_path` remains a reserved compatibility field in `/api/v1`: GET always returns `""`, and a PATCH that would change it is rejected with `400 read_only_field`, as for the other daemon-local fields below. Extraction requires `amule-media-probe` beside the daemon executable. `connection.bind_address` (an IPv4 address or a host name, empty = bind to any local IP; an IPv6 address is refused with `400 bad_request`, and a set address keeps the daemon on IPv4), `connection.bind_interface` (a daemon-side interface name such as `eth0` / `en0` / `tun0`; empty = any), and `online_signature.directory` are likewise daemon-side paths/addresses. These, together with `files.on_finished_start_next_alphabetically`, `security.reject_spoofed_source_ips`, `security.system_ipfilter_enabled`, and `online_signature.update_frequency_seconds`, are ordinary daemon settings; a `bind_address` change takes effect on the next amuled restart.

`directories.allowed_remote_roots` is **read-only**: the folders the daemon lets a remote client point `incoming_path`, `temp_path`, `shared_paths` and a category's `save_path` at. It is daemon-local config (`allowed-remote-dirs.dat`), reported here only so a client can show what will be accepted; an **empty array means the daemon refuses every remote folder change**, which is the default. It is ignored if sent on PATCH, and enforced as described under [`PATCH /preferences`](#patch-apiv1preferences).

`directories.follow_symlinks` is **daemon-local**: whether the daemon follows symbolic links while scanning shared folders governs what the shared-files scan traverses on the daemon's own disk, so it is configured only on the daemon (`FollowSymlinksInShares` in `amule.conf`) and is read-only over the API. It is emitted on `GET`; a `PATCH` that would **change** it is rejected with **400 `read_only_field`**, while echoing the current value back is accepted as a no-op.

`files.mmap_supported` is **read-only** — the daemon advertises whether it was built with memory-mapped file I/O (`false` on a core without mmap support, e.g. Windows or a build with `-DENABLE_MMAP=OFF`); it is ignored if sent on PATCH. `files.mmap_enabled` is the runtime toggle for memory-mapped block I/O — download writes to part files, upload reads of both shared (completed) and partial files, and hashing (lower per-process memory use, at some write-path cost; best for upload-heavy or memory-constrained hosts). It is **capability-gated**: a PATCH that sets `files.mmap_enabled` is rejected with **409 `option_not_supported`** when `files.mmap_supported` is `false`, so the option is only writable against a daemon that can actually use it. Safe to toggle with active transfers.

`kad.protocol10_supported` is **read-only**: `true` when the daemon reports its Kad repair-hash options, `kad.protocol10_enabled` and `kad.strict_aich_publishers`. Every daemon amuleapi can log in to reports them. If one does not, `kad.protocol10_supported` is `false`, the two options read `false`, and a `PATCH` that sets either answers `409 option_not_supported` rather than being silently dropped.

`advanced.write_buffer_limit_supported` is **read-only**: `true` when the daemon reports `advanced.write_buffer_limit_mebibytes`. While it is `false`, the limit reads `null` and a `PATCH` that sets it answers `409 option_not_supported`.

`advanced.debug_categories_supported` is **read-only**: `true` when the daemon reports its debug categories. While it is `false`, `advanced.debug_categories` and `advanced.debug_categories_enabled` are `null`, `advanced.verbose_logging_logfile_only` reads `false`, and a `PATCH` that sets either writable field answers `409 option_not_supported`.

`advanced.kad_max_served_buddies` is how many firewalled Kad nodes this node serves as their buddy at once, 4 to 16, default 8. The daemon serves at most a tenth of `connection.max_connection_count`, and at least one, so `/kad` `buddy.served_limit` can be lower than this setting. A third of the slots, rounded down, is kept for nodes that declare a NAT-T transport (uTP or QUIC) in their buddy request, so a node that declares none never fills the limit; NAT-T nodes may take any slot. `advanced.kad_max_served_buddies_supported` is **read-only**: `true` when the daemon reports the setting. While it is `false`, the setting reads `null` and a `PATCH` that sets it answers `409 option_not_supported`.

`advanced.log_level` is the lowest severity the daemon writes: `"debug"`, `"info"`, `"warn"` or `"error"`, default `"info"`. Status-bar lines are written whatever the level. `advanced.log_level_supported` is **read-only**: `true` when the daemon reports the level. While it is `false`, `log_level` reads `null` and a `PATCH` that sets it answers `409 option_not_supported`; use `verbose_logging` there.

`advanced.verbose_logging` is **deprecated**: use `advanced.log_level`. It reads `true` when the level is `"debug"`. Setting it `true` sets the level to `"debug"`; setting it `false` sets `"info"` if the level was `"debug"` and otherwise changes nothing. When one `PATCH` sets both, `log_level` wins.

`advanced.debug_categories` is **read-only** and lists every category name the daemon can log to. `amuled` has no window, so it does not list `GUI`. `advanced.debug_categories_enabled` is the enabled subset, in the same order. Categories produce output only while `advanced.log_level` is `"debug"`. `advanced.verbose_logging_logfile_only` keeps debug messages in the daemon's logfile and out of [`GET /logs/amule`](#get-apiv1logsamule). It has an effect only while `advanced.log_level` is `"debug"`; the WebUI disables it at the other levels. All of these apply immediately, with no daemon restart, and the daemon saves them. Debug logs can contain peer IP addresses, user hashes and file names, and guests can read `GET /logs/amule`, so turn on `verbose_logging_logfile_only` when guests should not see them. It applies to new lines only: lines already in the log stay readable until [`DELETE /logs/amule`](#delete-apiv1logsamule) clears them. That also empties `amuled`'s logfile, logfile-only lines included, so copy the file first if you need them.

`connection.upnp_enabled` toggles UPnP router forwarding of the daemon's P2P ports — the ports themselves are `connection.tcp_port` (ed2k TCP) and `connection.udp_port` (ed2k/Kad UDP). `connection.upnp_control_point_port` is a separate optional knob: the fixed local port the UPnP control point (libupnp) binds to for the router's callbacks, `0` meaning auto-assign — **not** a forwarded port. `connection.upnp_supported` is **read-only** — the daemon advertises whether it was built with UPnP (`false` on a core built `-DENABLE_UPNP=OFF`, where `upnp_enabled` has no effect); it is ignored if sent on PATCH. (EC-port UPnP is reported read-only, as `remote_controls.external_connections.upnp_enabled`.)

`connection.ip_versions` selects the IP versions the daemon uses: `"ipv4_only"` or `"ipv4_and_ipv6"`. The daemon reads it only at startup, so a change takes effect after it restarts. `connection.ipv6_advertising` selects when the daemon gives servers and clients its IPv6 address: `"when_verified"` (only after a server's dial-back probe or an incoming connection shows that the address is reachable, and never after a failed probe), `"always"` or `"never"`. With `"never"`, a Kad rendezvous still names the daemon's IPv6 endpoint, to its own buddy and to the other side. The setting applies at once, and it has no effect while `ip_versions` is `"ipv4_only"`. `connection.ipv6_supported` is **read-only**: `true` when the daemon reports both settings. A daemon built without IPv6 does not report them. There it is `false`, the two settings read `null`, and a `PATCH` that sets either answers `409 option_not_supported`.

`connection.natt_preferred_transport` selects the transport a NAT traversal dial tries first: `"quic"` or `"utp"`. The other one is tried when the first fails, so the setting only orders the two; it applies from the next dial. `connection.natt_supported` is **read-only**: `true` when the daemon reports the setting, which only a daemon built with NAT traversal does. Without it, `natt_preferred_transport` reads `null` and a `PATCH` that sets it answers `409 option_not_supported`. `connection.natt_utp_supported` and `connection.natt_quic_supported` are **read-only**: whether the daemon can dial each transport. A transport it cannot dial is still accepted as the preference, and the dial then uses the other one.

The `connection.proxy_*` fields configure the proxy the **daemon** routes its P2P and HTTP traffic through. `proxy_type` is one of `"socks5"` / `"socks4"` / `"http"` / `"socks4a"` — any other value is a `400`. It is the empty string when the daemon has no proxy type configured at all (the core's `PROXY_NONE`), a state that cannot be set back through this API; use `proxy_enabled: false` to turn the proxy off. `proxy_auth_enabled` toggles username/password authentication. `proxy_password` is **write-only** — accepted on PATCH but never returned on GET; PATCH the other proxy fields without it to leave the stored password unchanged.

`servers.accelerated_publication_enabled` lets the daemon publish its shared files at the pace an eD2k server advertises (OFFERFILES v1); servers that advertise none get the standard pace. It defaults to `true` and takes effect from the next server connection. A daemon that predates the setting does not report it: the key then reads `false`, and a PATCH has no effect.

**Errors:** `503 ec_unavailable`.

#### `PATCH /api/v1/preferences`

**Auth:** `ADMIN`

**Not every field in the `GET` is writable.** The payload mixes five kinds, and the response does not mark them, so this is the list:

| Kind | What `PATCH` does | Examples |
| --- | --- | --- |
| Settable | applied | most of the 158 -- `files.mmap_enabled`, `connection.max_connection_count`, … |
| Read-only status | ignored, request still succeeds | `files.mmap_supported`, `files.media_metadata_available`, `kad.protocol10_supported`, `advanced.debug_categories_supported`, `advanced.log_level_supported`, `advanced.kad_max_served_buddies_supported`, `advanced.debug_categories`, `connection.upnp_supported`, `connection.ipv6_supported`, `connection.natt_supported`, `connection.natt_utp_supported`, `connection.natt_quic_supported`, the six `geoip.*`, the seven `remote_controls.external_connections.*` |
| Write-only | applied, never echoed on `GET` | `connection.proxy_password` |
| Compatibility | ignored, request still succeeds, even when it names nothing else | the eight `remote_controls.webserver.*` |
| Refused | `400 bad_request` | `remote_controls.amuleapi.password`, `.guest_password`, `.guest_enabled` |

Read-only fields are **ignored rather than rejected** when they arrive alongside at least one writable field, so the obvious way to use this endpoint -- `GET` the object, change one value, `PATCH` the whole thing back -- keeps working. A body naming *only* read-only fields is a `400` that says which ones: `no writable fields in the request; files.mmap_supported is read-only`.

While a setting's `_supported` flag is `false`, the value it reads (`null`, or `false` for an on/off setting) is taken back as a no-op, for the same reason. Any other value answers `409 option_not_supported`.

`online_signature.directory` is stricter than an ordinary read-only field because it names a place on the daemon's own filesystem that the daemon writes: it is daemon-local config, so an unchanged value echoed back is accepted (a no-op that returns the current object, even when it is the only field sent), but a value that would **change** it is rejected with `400 read_only_field` and the whole request is refused before anything is applied. Set it in the daemon's `amule.conf` instead (`OSDirectory`). The reserved `files.ffprobe_path` follows the same rule. `directories.follow_symlinks` is daemon-local for a related reason — following symlinks widens what a share exposes on the daemon's own disk — and behaves the same way (an unchanged echo is a no-op, a change is `400 read_only_field`); set it in `amule.conf` (`FollowSymlinksInShares`).

The folder fields a remote client *can* still set -- `directories.incoming_path`, `directories.temp_path`, `directories.shared_paths` and each category's `save_path` -- are confined to a list of **allowed roots** the daemon configures locally (reported read-only as `directories.allowed_remote_roots`; **empty means the daemon refuses every remote folder change**, which is the out-of-the-box default). A `PATCH` that points one of these at a folder outside the allowed roots is answered `403 path_not_allowed` naming the refused folder(s); the refused folder keeps its current value while **every other field in the same request still applies** (the same partial-apply behaviour as the port-rebind rule below). Only an actual *change* is checked, so echoing the current value back always passes. The allowed roots are daemon-local config and cannot be set through the API; configure them on the daemon (`allowed-remote-dirs.dat`, one path per line). An accepted folder is stored in its resolved canonical form — symlinks are followed (on macOS `/tmp/x` is stored as `/private/tmp/x`) — so a later `GET` may report an equivalent path that differs from the one sent.

Body shape mirrors the GET; every sub-object and every field is optional, and fields not present are left unchanged. Subset example:

```json
{ "files": { "add_new_downloads_paused": true }, "servers": { "dead_server_retry_count": 5 } }
```

`remote_controls` nests its fields as `remote_controls.webserver`, `remote_controls.amuleapi` and `remote_controls.external_connections` rather than prefixing every field. It reports amuleapi's `enabled` / `port` / `bind_address`, but **not** whether its admin or guest password is set. Those live in `amuleapi-passwords`, which amuleapi owns and which may sit on a different host from amuled — so the daemon's view of that file can be the wrong one. Ask the API that actually reads it: [`GET /auth/passwords`](#get-apiv1authpasswords), which is admin-only, whereas this endpoint is readable by any authenticated role.

`remote_controls.external_connections` is the EC listener amuleapi itself reaches the core through, and it is **read-only**. `enabled` is whether external connections are accepted, `bind_address` and `bind_interface` are the address and network interface it listens on (empty for any), `port` is its TCP port, `upnp_enabled` is whether UPnP forwards that port (no effect when `connection.upnp_supported` is `false`), and `encryption_required` is always true: EC encryption is mandatory. `password_set` says whether an EC password is configured; the password itself is never returned. These are the saved settings, which the core applies on its next start, so after a change they can differ from the listener serving this connection. Against an amuled that predates them, all seven are `null`.

`remote_controls.webserver` is kept for compatibility, because `/api/v1/` is frozen. It has no function. Its keys always read as the fixed values in the example above: `enabled` and `guest_enabled` are `false`, `port` is `4711`, `gzip_enabled` is `true`, `refresh_seconds` is `120` and `template_name` is `""`. Writes to its keys, including `password` and `guest_password`, are ignored. It will be removed in `/api/v2/`.

amuleapi's own `admin` and `guest` passwords are **not** settable here; `remote_controls.amuleapi.password`, `.guest_password` and `.guest_enabled` are rejected with `400 bad_request`. Use [`PATCH /auth/passwords`](#patch-apiv1authpasswords), which writes the credential file this daemon actually reads, requires the current password, and is rate-limited. A field here would instead travel over EC to whichever aMule this amuleapi is attached to and land in that host's config directory.

`geoip.auto_update_enabled` controls conditional update checks at startup and weekly while the core remains running; `geoip.enabled` must also be enabled. Manual updates bypass this schedule.

`advanced.debug_categories_enabled` replaces the whole set: send every category to keep enabled, or `[]` to disable them all. A name that is not in `advanced.debug_categories` is a `400`, and the request changes nothing. Names are case-sensitive.

**`geoip`** accepts `enabled`, `source` (`"dbip"` / `"maxmind"` / `"custom"` — any other value is a `400`), `custom_update_url`, `maxmind_license`, and `auto_update_enabled`. `supported` and the read-only status fields (`loaded_source`, `db_path`, `db_loaded`, `download_in_progress`, `last_update_status`) are ignored if sent.

Downloading a database **now** is [`POST /geoip/update`](#post-apiv1geoipupdate), not a field here: it is an action, not a setting. Sending `geoip.update_now` in this body is a `400` naming that endpoint.

> **Note:** these are the daemon's live settings — the same ones the desktop GUI edits. Some are self-affecting: changing `remote_controls.amuleapi.port` / `.bind_address`, or `directories.incoming_path` / `temp_path`, alters the daemon you are talking to. When `connection.bind_address` and `connection.bind_interface` are unchanged, changes to `connection.tcp_port` and `connection.udp_port` are applied immediately: amuled rebinds the affected P2P listening sockets, while existing peer TCP connections remain open. Changing a bind address/interface still follows its existing restart path. If a required socket cannot be rebound, the request returns `400 amuled_rejected` and the old TCP/UDP port preferences are restored. A PATCH is not otherwise atomic: any other fields in that same request remain applied.

**Response:** `200 OK` — full preferences object (post-mutation), so a read-modify-write client can confirm what landed without a follow-up GET.

**Numeric fields are bounded to what the daemon can actually hold**, not to the width of their JSON type. A value outside the range is a `400` naming the range; it is never accepted and quietly changed. Several of these bounds are much narrower than they look, because the core stores the setting differently from how the API spells it:

| Field | Range | Step | Why |
|---|---|---|---|
| `connection.tcp_port` | `1`–`65532` | | the server UDP socket is TCP+3, and the core substitutes the default port for anything higher |
| `connection.upload_slot_min_kibibytes_per_second` | `1`–`65535` | | the core clamps anything lower up to `1`, so a `0` would answer `200` and read back as `1` |
| `connection.download_capacity_kibibytes_per_second`, `connection.upload_capacity_kibibytes_per_second` | `3`–`1000000` | | the desktop GUI's range; the line capacity scales the GUI speed graphs and tray speed presets, and limits nothing |
| `advanced.write_buffer_limit_mebibytes` | `1`–`1024` | | received download payload awaiting writes, in MiB; default 128 |
| `advanced.file_buffer_bytes` | `0`–`3825000` | `15000` | stored as a `uint8` count of 15000-byte blocks |
| `advanced.max_upload_queue_client_count` | `0`–`25500` | `100` | stored as a `uint8` count of hundreds |
| `advanced.max_new_connections_per_5_seconds` | `0`–`65535` | | stored as a `uint16` |
| `advanced.kad_max_concurrent_source_search_count` | `5`–`50` | | clamped to this range at daemon start |
| `advanced.kad_source_reask_minutes` | `30`–`60` | | clamped to this range at daemon start |
| `advanced.source_reask_minutes` | `15`–`60` | | clamped to this range at daemon start; below it the UDP reask gets you auto-banned for reask spam |
| `security.ipfilter_min_access_level` | `0`–`255` | | an ipfilter.dat access level, not a percentage: an entry is enforced when its level is **below** this value, so `0` disables the list and `255` enforces every entry |
| `online_signature.update_frequency_seconds` | `0`–`65535` | | stored as a `uint16` |
| `advanced.server_keepalive_timeout_minutes` | `0`–`71582` | | the core stores milliseconds in a `uint32`, and 71582 minutes is where that overflows |

The two fields with a **step** accept only whole multiples of it: `file_buffer_bytes: 20000` is a `400`, not a silent round down to `15000`. The names stay in the unit you think in rather than being renamed to the daemon's internal one, and the price is that the API is strict about the values in between.

The three **clamped at daemon start** rows are the reason this is enforced on the write rather than left to the client to check. Their setters assign the value raw, so a `GET` right after the `PATCH` reports it back faithfully and only the next restart reveals that the daemon never kept it.

**`connection.extra_upload_slots_enabled` opens extra slots while upload is below 95% of the limit.** It does nothing while `max_upload_kibibytes_per_second` is below `10` (or `0` / unlimited).

**`security.kad_node_protection_enabled` refuses a Kad node that changes its Kad ID more than once an hour,** and bans its address from Kad for 4 hours if it keeps doing so. It is on by default. Turning it off accepts every node and lifts the current bans.

**A low `connection.max_upload_kibibytes_per_second` caps `max_download_kibibytes_per_second`,** which is the one place a `PATCH` changes a field the request did not name. Below `4` KiB/s up the download limit is forced to 3× the upload; below `10` it is forced to 4×. So `PATCH {"connection": {"max_upload_kibibytes_per_second": 3}}` also sets `max_download_kibibytes_per_second` to `9`. This is a deliberate anti-leech rule in the core rather than a defect, it applies whichever of the two you write, and the `PATCH` response echoes the whole preferences object so the adjusted value is visible in the reply.

**Errors:** `400 bad_request` (unknown/mis-typed field, or a body with no recognized fields), `400 read_only_field` (a `PATCH` that would change `files.ffprobe_path`, `online_signature.directory` or `directories.follow_symlinks`, which are daemon-local config), `403 path_not_allowed` (a folder field pointed outside the daemon's allowed roots; names the folder, other fields still apply), `409 option_not_supported` (the connected daemon does not support the option being set: it was built without it, or is too old), `400 amuled_rejected`, `503 ec_unavailable`.

---

### Network control

These endpoints drive amuled's connect/disconnect to the ed2k network, the Kad network, or both.

#### `POST /api/v1/networks/connect`

**Auth:** `ADMIN`

**Body:** `{ "network": "ed2k" | "kad" | "both" }` (optional; defaults to `"both"`). Same shape as `/networks/disconnect` — `"ed2k"` fires `EC_OP_SERVER_CONNECT`, `"kad"` fires `EC_OP_KAD_START`, omitted/`"both"` fires `EC_OP_CONNECT`.

**Response:** `202 Accepted`, with amuled's own account of what it did:

```json
{ "message": "Connecting to eD2k...; Connecting to Kad..." }
```

`message` is amuled's status text, verbatim; the two networks' lines are joined with `; ` when both act, and it is absent when the daemon said nothing. `202` rather than `200`: the request is handed to amuled over EC and returns before the effect is observable, which is as true of a disconnect as of a connect -- so both answer the same status.

**Errors:** `400 bad_request` (unknown selector), `400 amuled_rejected` (the daemon refused the operation), `503 ec_unavailable`.

#### `POST /api/v1/networks/disconnect`

**Auth:** `ADMIN`

**Body:** `{ "network": "ed2k" | "kad" | "both" }` (optional; defaults to `"both"`).

**Response:** `202 Accepted`, with amuled's own account of what it did:

```json
{ "message": "Disconnected from eD2k.; Disconnected from Kad." }
```

`message` is amuled's status text, verbatim; the two networks' lines are joined with `; ` when both act, and it is absent when the daemon said nothing. `202` rather than `200`: the request is handed to amuled over EC and returns before the effect is observable, which is as true of a disconnect as of a connect -- so both answer the same status.

**Errors:** `400 bad_request` (unknown selector), `400 amuled_rejected` (the daemon refused the operation), `503 ec_unavailable`.

> Kad connect and disconnect are driven through the `/networks/{connect,disconnect}` body selector — `{"network":"kad"}`. The `/kad/bootstrap` endpoint below is a genuinely distinct operation.

#### `POST /api/v1/kad/bootstrap`

**Auth:** `ADMIN`

Manual Kad bootstrap against a single known-good Kad node. Fires `EC_OP_KAD_BOOTSTRAP_FROM_IP` against amuled. This is the only Kad bootstrap surface the EC protocol exposes — `nodes.dat` is read by amuled at startup from its own data directory and is NOT manageable via REST.

**Body:** `{ "ip": "203.0.113.5", "port": <uint16> }`. `ip` is a dotted-quad string, per the [IP addresses](#ip-addresses) rule; the conversion to the integer EC carries happens inside amuleapi. `port` is the contact's UDP port.

```sh
curl -s -X POST -H "Authorization: Bearer $TOKEN" \
  -H 'Content-Type: application/json' \
  -d '{"ip":"203.0.113.5","port":4672}' \
  "http://$HOST/api/v1/kad/bootstrap"
```

**Response:** `202 Accepted` → `{ "ip": "1.2.3.4", "port": 4672 }`. The Kad probe itself is fire-and-forget UDP; the `202` confirms amuled accepted the request, not that the contact was reachable.

The echo is the documented exception to the no-body rule for actions. It is the address as amuleapi parsed it, in canonical form (`"010.0.0.1"` comes back as `"10.0.0.1"`); it does not confirm where the probe went. `ip` comes back as a dotted quad -- the spelling the request used and the one every other IP on this surface uses, not the host-order integer EC carries internally (a value no other field on this surface produces, and one a client could not post back without converting).

**Errors:** `400 bad_request` (missing `ip`, or an `ip` that is not a string (a numeric one included), missing/non-integer `port`, port outside `1..65535`, malformed dotted-quad, including anything after the fourth octet such as `"1.2.3.4:4672"`), `400 amuled_rejected`, `503 ec_unavailable`.

#### `POST /api/v1/kad/update`

**Auth:** `ADMIN`

Downloads a `nodes.dat` from the supplied URL and rebuilds the Kad node list from it — the Kad counterpart of [`POST /api/v1/servers_update`](#post-apiv1servers_update), and the same operation the desktop GUI's "Update node list from URL" button drives.

**Body:**

```json
{ "url": "https://upd.emule-security.org/nodes.dat" }
```

```sh
curl -s -X POST -H "Authorization: Bearer $TOKEN" \
  -H 'Content-Type: application/json' \
  -d '{"url":"https://upd.emule-security.org/nodes.dat"}' \
  "http://$HOST/api/v1/kad/update"
```

Two side effects are worth planning for. The URL is **persisted** into the `kad.update_url` preference, so a subsequent `GET /preferences` reflects it — there is no need to PATCH it separately. And once the download completes, amuled **stops Kad, swaps in the new `nodes.dat`, and starts Kad again**; expect a brief Kad outage and a `kad_state` transition on the SSE stream. The desktop GUI prompts before doing this; the API does not.

**Response:** `202 Accepted`, no body. The URL came from the request, and the download is asynchronous -- the `202` confirms amuled accepted the request, not that the node list was replaced, and its outcome arrives on the log channel.

**Errors:** `400 bad_request` (missing/non-string/empty `url`, or a scheme other than `http://` / `https://`), `400 amuled_rejected`, `503 ec_unavailable`.

#### `GET /api/v1/kad`

**Auth:** `GUEST`

Standalone view of the Kad subtree from `/status`, plus the detail fields the status rollup omits (`node_id`, `firewalled_udp`, `lan_mode`, your `public_ip`, the `indexed` Kad-store counters, and `buddy` contact info for low-ID clients). Together with `GET /api/v1/preferences` (for the TCP/UDP port numbers the firewalled messages quote) this covers every row of the desktop client's **Networks → Kad Info** panel.

```json
{
  "state": "connected",
  "node_id": "8f3a1c07d94b2e5a6018bb4c7f209d3e",
  "firewalled_tcp": false,
  "firewalled_udp": false,
  "lan_mode": false,
  "connected_since_at": 1751000000,
  "public_ip": "203.0.113.5",
  "network": { "user_count": 5400000, "file_count": 1400000000, "node_count": 2400 },
  "indexed": { "sources": 12000, "keywords": 8500, "notes": 0, "load_percent": 14 },
  "buddy": {
    "state": "connected", "ip": "203.0.113.9", "port": 4672,
    "served_count": 3, "served_limit": 8,
    "serving": {
      "pending_count": 0,
      "served_seconds": 5400,
      "requests": { "received": 40, "offered": 32, "refused_firewalled": 0, "refused_full": 5, "refused_conflict": 2, "refused_same_ip": 1, "rate_limited": 0, "natt": 4, "expired": 1, "superseded": 0, "duplicate": 0, "evicted": 0 },
      "buddies": { "started": 2, "released_extra": 0, "ended": 1, "timed_out": 0 },
      "callbacks": { "relayed": 10, "relayed_bytes": 960, "no_buddy": 0, "mismatched": 1, "rate_limited": 0, "over_budget": 0, "peak_requests_per_minute": 1 },
      "reasks": { "relayed": 300, "relayed_bytes": 27900, "no_buddy": 3, "mismatched": 0, "malformed": 0, "over_budget": 0 },
      "peak_relayed_bytes_per_minute": 4500
    },
    "own": {
      "search_count": 0, "held_search_count": 0, "needed_seconds": 0, "missing_seconds": 0, "connected_seconds": 0,
      "requests": { "sent": 0, "skipped": 0, "offered": 0 },
      "connections": { "attempted": 0, "failed": 0 },
      "buddies": { "started": 0, "ended": 0, "timed_out": 0 },
      "received_callback_count": 0, "received_reask_count": 0,
      "rendezvous": { "received": 0, "malformed": 0, "no_shared_transport": 0, "accepted": 0, "connected": 0 },
      "requested_rendezvous": { "started": 0, "sent": 0, "punched": 0, "fallback_dials": 0, "connected": 0, "timed_out": 0, "no_rendezvous": 0, "failed": 0 }
    }
  },
  "natt": {
    "direct": {
      "served": { "received": 0, "no_shared_transport": 0, "accepted": 0, "connected": 0 },
      "requested": { "started": 0, "sent": 0, "punched": 0, "fallback_dials": 0, "connected": 0, "timed_out": 0, "failed": 0 }
    }
  }
}
```

| Field | Type | Meaning |
|---|---|---|
| `state` | string | `disabled` / `connecting` / `connected`. `disabled` means Kad is not running at all, which is the condition several fields below key their "no measurement" value on. The same value `GET /api/v1/status` reports as `kad.state`. |
| `node_id` | string \| null | This node's own 128-bit Kademlia id, 32 lowercase hex characters (the desktop panel shows the same value uppercase). `null` while Kad is not running, which is exactly when `state` is `disabled`. Persisted by the daemon, so unlike the session-scoped ECIDs and the server-assigned eD2k id it is stable across restarts — the one identifier for the local node a consumer can key on. It is a DHT routing key, not a credential: every Kad contact the daemon talks to learns it. |
| `connected_since_at` | int | Unix seconds of the most recent Kad connect, the same value `GET /api/v1/status` reports as `kad.connected_since_at`. `0` when not connected, so gate on `state` rather than trusting a `0`. |
| `public_ip` | string \| null | This node's externally-visible IPv4, as a remote Kad contact reported it back. Two "not known" cases, both matching what the desktop panel's *IP address* row shows: `null` while Kad is not connected (the daemon sends the field only then), and `0.0.0.0` while connected but not yet told its own address by any contact. **Two distinct "unknown" sentinels, one of them a syntactically valid address**: a consumer that only checks for `null` will treat `0.0.0.0` as a real IP. Distinct from `preferences.connection.bind_address`, which is the local interface the daemon binds to. Named `public_ip` rather than `ip` because `buddy.ip` in the same payload belongs to somebody else. |
| `firewalled_tcp` | bool \| null | Whether this node is firewalled for **TCP**. The verdict is a **vote**: two distinct clients must confirm reachability by opening an incoming TCP connection carrying `OP_KAD_FWTCPCHECK_ACK` before it clears to `false`. With no verdict yet it reads **`true`**, the conservative assumption. During an IP recheck it freezes at its previous value rather than momentarily reporting a false LowID. **`null` unless `state` is `connected`** - the underlying bit outlives a disconnect, so a stale reachability verdict for a network the daemon is not on is never surfaced. Named for the transport because it is one half of a pair, not an overall verdict that `firewalled_udp` refines. |
| `firewalled_udp` | bool \| null | Whether this node is firewalled for **UDP**, measured by an entirely different mechanism: a directed test with its own state, which can also declare firewalled **by timeout** after six minutes. With no verified result yet it reads **`true`**, as the core treats an untested node; on a node open on TCP that lasts until a tester answers, since the timeout applies only while TCP is firewalled. A recheck keeps the last verified value. It reads `true` again when the verification expires: after two rounds with no result, or 2 h 6 min after the last result. **`null` unless `state` is `connected`.** While Kad is down there is no measurement, so this is `null` rather than a `false` that would read as "UDP is open" - matching `firewalled_tcp`'s null, so the pair cannot mislead. |
| `lan_mode` | bool \| null | `true` when the daemon is running Kad in LAN mode. It **forces both firewalled fields to `false`** regardless of any measurement, which is why it belongs beside them: a `false` on either flag is only meaningful once you have checked this one. `null` unless `state` is `connected`. |
| `network.user_count` / `.file_count` | int \| null | Network-wide estimates for the whole Kad network, not counts belonging to this node. The same values `GET /api/v1/status` reports under `kad.network`. **`null` unless `state` is `connected`** - not a stale last estimate that would be indistinguishable from a live reading. |
| `network.node_count` | int \| null | **This node's own routing table size** - how many Kad contacts it currently holds - *not* a network-wide figure like the two above. Saturates at 65535 (the daemon counts it in a `uint16`). **`null` unless `state` is `connected`**: routing contacts outlive the disconnect, so a non-zero count on a fully stopped Kad is not surfaced. |
| `indexed.sources` / `.keywords` / `.notes` | int \| null | Kad-store counters: how many entries this node is holding for the network as a DHT participant. `null` unless `state` is `connected`, and also `null` while the daemon is still loading its saved index after Kad starts - a `0` would be a real count, indistinguishable from an idle but connected node. |
| `indexed.load_percent` | int \| null | **A count, not a percentage**, despite its name: how many keywords have a recorded publish delay, because the nodes that store them reported a high load. A delay that has run out stays counted until that keyword is published again. The desktop panel shows it as *Indexed load*. `null` on the same gate as the three counters above. |
| `buddy.state` | string \| null | LowID-buddy state for NAT-traversal clients: `no_buddy` / `connecting` / `connected` (`unknown` only if the daemon ever ships a value outside its own enum). **`null` unless `state` is `connected`**, along with `buddy.ip` / `buddy.port`; a `no_buddy` there would be a real state rather than the absence of one. While connected with no buddy, `ip` / `port` are `0.0.0.0` / `0`. They describe this node's own buddy, which only a firewalled node has: an open node reports `no_buddy`, and counts the firewalled nodes it serves in `buddy.served_count`. |
| `buddy.served_count` / `.served_limit` | int \| null | How many firewalled nodes this node serves as their buddy now, and the most it serves at once: `advanced.kad_max_served_buddies`, capped at a tenth of the connection limit. A daemon older than 3.3 serves one. A node serves only while it is open on TCP and UDP. It also drops a NAT-T rendezvous (`0xA0`) between a served node and a requester that both declared transports and share none; the drop is logged under Kad buddy but not reported here. `null` unless `state` is `connected`, and from a daemon too old to report them. |
| `buddy.serving` | object \| null | Counts since the daemon started, for this node as the buddy of a firewalled node. `null` from a daemon too old to report them. The fields are below. |
| `buddy.serving.pending_count` | int | Buddy requests this node answered with an offer whose node has not connected yet. |
| `buddy.serving.served_seconds` | int | Total time this node served buddies, summed over them, the current ones included. |
| `buddy.serving.requests` | object | Buddy requests from firewalled nodes. `received` counts the ones the daemon handled, which end as `offered` or as one of the four refusals: `refused_firewalled` (this node is not open), `refused_full` (it serves `served_limit` buddies already), `refused_conflict` (the daemon already knows that client, or it is this node) or `refused_same_ip` (it serves or has offered to another node at that address). `rate_limited` counts requests dropped before handling, by the per-client limit, and is not part of `received`. `natt` counts handled requests that set a NAT-T bit in their connect options: the 35th byte of the request, `0x80` for uTP and `0x40` for QUIC. A buddy request of 34 bytes declares none. `expired`, `superseded`, `duplicate` and `evicted` count offers that did not become a buddy: the node did not connect in time, the free slots filled first, the same node linked through another offer, or a newer offer took its place in the full list of pending offers, which holds at most `served_limit`. |
| `buddy.serving.buddies` | object | `started` counts the nodes that became a served buddy, and `ended` the ones that stopped, for any reason. `timed_out` is the part of `ended` that went silent: it sent nothing within the receive timeout, or its system stopped answering. `released_extra` counts nodes that connected when no slot was free, while another node at the same address was served, or with a HighID in their hello, and were released. A node with a HighID is reached directly, so it needs no buddy. |
| `buddy.serving.callbacks` | object | Callback requests for served buddies. `relayed` and `relayed_bytes` count the callbacks passed on to it, with their size on the wire. Dropped: `no_buddy` (no buddy served), `mismatched` (the request names no served buddy), `rate_limited` (over the per-client limit, or a second request from one client for one buddy within a minute) and `over_budget` (the buddy got 64 KiB of relays in the current minute already). `peak_requests_per_minute` is the most requests one client sent in one minute, dropped ones included. |
| `buddy.serving.reasks` | object | Reasks for served buddies, counted like `callbacks`. `malformed` counts reasks too short to carry the buddy's id, longer than the largest valid reask (8,228 bytes), or a NAT-T rendezvous (`0xA0`) that does not parse. |
| `buddy.serving.peak_relayed_bytes_per_minute` | int | The most bytes relayed to one served buddy in one minute. |
| `buddy.own` | object \| null | Counts since the daemon started, for this node as a firewalled node with a buddy of its own. `null` from a daemon too old to report them. The fields are below. |
| `buddy.own.search_count` | int | Kad searches for a buddy. The first looks up this node's BuddyID; the next ones look up a random target. A failed search is retried after 10 minutes. |
| `buddy.own.held_search_count` | int | Times a due search waited because this node shared no file. It starts once a file is shared. Since 3.3; `0` from an older daemon. |
| `buddy.own.needed_seconds` / `.missing_seconds` / `.connected_seconds` | int | Time Kad was connected and this node needed a buddy; the part of it without one; and the total time with a buddy, the current one included. |
| `buddy.own.requests` | object | `sent` counts buddy requests sent to open nodes, and `skipped` the ones not sent because the connection to that node failed within the last hour. `offered` counts the offers received. |
| `buddy.own.connections` | object | Connections to an offered buddy: `attempted`, and `failed`, which puts that node on the one-hour cooldown. |
| `buddy.own.buddies` | object | `started`, `ended` and `timed_out`, as under `serving.buddies`, for this node's own buddy. |
| `buddy.own.received_callback_count` / `.received_reask_count` | int | Callbacks and reasks this node's buddy relayed to it. |
| `buddy.own.rendezvous` | object | NAT-T rendezvous requests (`0xA0`) this node's buddy forwarded to it; a forwarded rendezvous, including one for an IPv6 requester, is not counted as a reask. `received` ends as `malformed` (not a well-formed `0xA0`, or no usable requester endpoint), `no_shared_transport` (the requester declared no NAT-T transport this build has: `0x80` uTP, `0x40` QUIC), `accepted`, or is ignored without a counter of its own: the requester's address is banned, filtered by the IP filter, or on the LAN while LAN addresses are filtered (the default), or the rendezvous limits hold it back: a repeat to the same endpoint within 20 s joins the attempt in flight, a requester address may start one every 5 s, and all requesters together 20 a minute. On `accepted` this node punches the endpoint its buddy saw and waits for the requester to dial; `connected` counts the ones whose requester then completed a verified hello. Since 3.3; all `0` from an older daemon. |
| `buddy.own.requested_rendezvous` | object | NAT-T rendezvous this node asked a firewalled Kad source's buddy for, when it is firewalled itself and no server path reaches that source. `started` ends as `connected` (the source completed a verified hello), `timed_out` (no hello within 45 s; that source is asked this way again only after 10 minutes), `no_rendezvous` (the source answered `OP_FILENOTFOUND`, so it does not speak the rendezvous; it is kept as a source and never asked this way again), or `failed` (the buddy or the source answered with the `0x04` (`OP_NATT_FRAME_FAILED`) failure frame; that source is asked this way again only after 10 minutes). `sent` counts each request to the buddy, up to three per attempt; `punched` the attempts the source punched back, counted on its first punch even when a fallback dial already went to that endpoint; `fallback_dials` each dial without a punch: after 3 s the hinted endpoint, then the record's, then the ones earlier records named, 5 s apart, each once, so one attempt can count up to five. Since 3.3; all `0` from an older daemon. |
| `natt` | object \| null | NAT-T counts that belong to no buddy. `null` from a daemon too old to report them. |
| `natt.direct.served` | object | `OP_DIRECTCALLBACKREQ` (`0x95`) requests this node served that carried a NAT-T bit, while firewalled. `received` counts the ones that passed the stock limit (one request per IP every 3 minutes) and ends as `no_shared_transport` (none of the declared transports is one this node serves; the request is then answered as before, with a TCP dial-back), `accepted` (this node punches the sender and the sender dials, with no TCP dial-back), or is ignored without a counter of its own: the sender is banned, filtered by the IP filter, or on a filtered LAN, or the limit of 20 a minute for all senders together holds it back; `connected` counts accepted ones whose sender completed a verified hello. A request with no NAT-T bit is not counted. Since 3.3; all `0` from an older daemon. |
| `natt.direct.requested` | object | Direct NAT-T requests this node sent a firewalled Kad type 6 source while firewalled itself, when the source's record declares a NAT-T transport this node serves and no server path reaches it. `started` ends as `connected` (the source completed a verified hello), `timed_out` (no hello within 45 s; that source is asked this way again only after 10 minutes), or `failed` (the source answered with the `0x04` (`OP_NATT_FRAME_FAILED`) failure frame; the same 10 minutes). `sent` counts each `OP_DIRECTCALLBACKREQ` (`0x95`), up to three per attempt 2 s apart; `punched` the attempts the source punched back, counted on its first punch even when a fallback dial already went to that endpoint; `fallback_dials` each dial without a punch: after 1 s the source's Kad endpoint, then the ones earlier records named, 5 s apart. These attempts share the 32 slots and the cooldown of `buddy.own.requested_rendezvous`. Since 3.3; all `0` from an older daemon. |

---

### IP filter

The IP-filter *settings* are ordinary preferences (`security.ipfilter_*` on [`GET`/`PATCH /api/v1/preferences`](#get-apiv1preferences)). The two endpoints here are the standalone operations behind the desktop client's Security page buttons: reloading the filter files amuled already has on disk, and downloading a new one.

Neither reports its outcome in the response — amuled answers both immediately and does the work asynchronously. What actually happened shows up only in the amule log, readable through [`GET /api/v1/logs/amule`](#get-apiv1logsamule) or the `logs` SSE channel. The lines to watch for:

| Line | Meaning |
|---|---|
| `Loading IP filters 'ipfilter.dat' and 'ipfilter_static.dat'.` | a reload started |
| `IP filter is ready` | the new filter is live |
| `Successfully updated ipfilter.dat` | the download landed and a reload follows |
| `Failed to download ipfilter.dat from <url>` | the download failed; the old filter stays live |

Those lines are gettext-translated at the daemon's locale and carry no correlation id, so treat them as human-readable output, not a machine-parseable contract.

#### On-disk IPv6 filter entries

Both `ipfilter.dat` and `ipfilter_static.dat` also accept native IPv6 rules in three forms:

```text
2001:db8::/32,100,Example network
2001:db8::1/128,0,Single address
2001:db8::5 - 2001:db8::1:2 , 0 , Example range
2001:db8:1::/48
```

- `address/prefix,level,description` is a CIDR with a level and a description.
- `first - last , level , description` is an inclusive range, the form eMuleQt saves. The last address must not be below the first.
- A bare `address/prefix` gets level `100`, eMule's level for a line without one, and no description.

In every form an address is an unbracketed IPv6 literal, a prefix length is `0` through `128` and a level is `0` through `255`. Host bits are cleared. Scope suffixes, IPv4-mapped literals and dotted IPv4 tails are not accepted. Descriptions may contain commas and colons. A bare CIDR with anything after it, or a range without its level and description, is a malformed line. PeerGuardian lines keep their syntax. An AntiP2P line is rejected whole when anything other than whitespace follows its end address.

A matching rule blocks only when its level is **below** the configured filter level. When IPv6 rules overlap, the later rule wins, not the longest prefix. `ipfilter_static.dat` loads last, so its rules can exempt addresses with a higher level. A reload replaces IPv4 and IPv6 rules together and keeps the old filter live until loading finishes.

#### `POST /api/v1/ipfilter/reload`

**Auth:** `ADMIN`

Re-reads `ipfilter.dat` and `ipfilter_static.dat` from amuled's configuration directory into the live filter — the desktop client's "Reload List" button. Use it after dropping a filter file into that directory by hand. No body.

amuled keeps the current filter live until the new one has finished loading, so this is accepted, never completed.

```sh
curl -s -X POST -H "Authorization: Bearer $TOKEN" \
  "http://$HOST/api/v1/ipfilter/reload"
```

**Response:** `202 Accepted` with **no body** (not an empty object): amuled returns no status string for this opcode, and the route sends nothing rather than inventing one. A client that parses the body unconditionally has to tolerate a zero-length one -- the same shape [`POST /api/v1/geoip/update`](#post-apiv1geoipupdate) and the other fire-and-forget actions answer with.

**Errors:** `400 amuled_rejected`, `503 ec_unavailable`.

#### `POST /api/v1/ipfilter/update`

**Auth:** `ADMIN`

Downloads an `ipfilter.dat` from a URL, swaps it in and reloads — the desktop client's "Update now" button.

**Body (optional):**

```json
{ "url": "http://upd.emule-security.org/ipfilter.zip" }
```

`url` must start with `http://` or `https://` when given. Omit it and the configured `security.ipfilter_update_url` is used instead; if that is empty too the request is rejected `400 bad_request` rather than accepted and silently dropped. The configured value is read from amuleapi's preferences snapshot, which trails amuled by up to one refresh tick — a `PATCH /preferences` immediately followed by a bodyless update can still send the previous URL, so pass `url` explicitly when it matters which one runs.

```sh
curl -s -X POST -H "Authorization: Bearer $TOKEN" \
  -H 'Content-Type: application/json' \
  -d '{"url":"http://upd.emule-security.org/ipfilter.zip"}' \
  "http://$HOST/api/v1/ipfilter/update"
```

An explicit URL is **persisted** into the `security.ipfilter_update_url` preference, so a subsequent `GET /preferences` reflects it and the next startup auto-update (`security.ipfilter_auto_update_enabled`) uses it — the same side effect [`POST /api/v1/kad/update`](#post-apiv1kadupdate) has.

**Response:** `202 Accepted`, no body. Where the request named a URL it already knows which one ran; where it omitted one, `security.ipfilter_update_url` on [`GET /preferences`](#get-apiv1preferences) is the answer, and the paragraph above is why reading it there is the honest version -- the snapshot this handler resolves from is the same one that endpoint serves.

**Errors:** `400 bad_request` (non-string / empty / non-`http(s)` `url`, or no URL available at all), `400 amuled_rejected`, `503 ec_unavailable`.

---

### GeoIP

#### `POST /api/v1/geoip/update`

**Auth:** `ADMIN`

Downloads a fresh GeoIP database now — the desktop client's "Update database now" button. No body.

Unlike the three sibling fetch endpoints this one takes **no URL**: which database to download is `geoip.source` (`"dbip"` / `"maxmind"` / `"custom"`) and, for `"custom"`, `geoip.custom_update_url`. Both stay ordinary preferences, so set them with [`PATCH /preferences`](#patch-apiv1preferences) first and then call this. Nothing about the request is persisted.

```sh
curl -s -X POST -H "Authorization: Bearer $TOKEN" \
  "http://$HOST/api/v1/geoip/update"
```

**Response:** `202 Accepted` with **no body**. The download runs in the daemon after the reply: watch `geoip.download_in_progress` on [`GET /preferences`](#get-apiv1preferences) while it runs, and `geoip.last_update_status` for the outcome.

`geoip.last_update_status` is a **human-readable message, localised to the daemon's language** (`"Successfully updated dbip"`, `"Failed to download dbip from …"`) — not a status enum. Do not parse it; use `db_loaded` and `loaded_source` for the machine-readable answer to "is a database in use, and which one".

A daemon built without GeoIP (`geoip.supported` is `false`) answers `400 amuled_rejected`.

**Errors:** `400 amuled_rejected` (no GeoIP support, or the daemon refused the trigger), `503 ec_unavailable`.

---

### Logs

#### `GET /api/v1/logs/amule`

**Auth:** `GUEST`

amuled's general log buffer.

**Query parameters:** `tail=N` — return only the last N lines (default: full buffer).

```json
{
  "lines": ["2026-06-19T11:00:00.123+02:00 INFO  line one", "2026-06-19T11:00:00.456+02:00 WARN  [wx] line two"],
  "total_lines": 1024,
  "returned_lines": 2
}
```

`lines` is the array of log lines. Each starts with a local RFC 3339 timestamp and a five-column severity, as described in [LOGGING.md](../LOGGING.md); `total_lines` is how many lines are held in the buffer and `returned_lines` how many this response carried (≤ `tail`).

**Errors:** `400 bad_request` (`tail` is not an integer, or outside `0`-`100000`), `400 amuled_rejected` (the daemon refused the read), `503 ec_unavailable`.

#### `DELETE /api/v1/logs/amule`

**Auth:** `ADMIN`

Clears amuleapi's buffer and empties `amuled`'s logfile. The lines in both are lost, including lines kept in the logfile by `advanced.verbose_logging_logfile_only`. Copy the file first if you need them.

**Response:** `204 No Content`, with no body -- a pure action with nothing to report.

**Errors:** `400 amuled_rejected` (the daemon refused the reset), `503 ec_unavailable`.

#### `GET /api/v1/logs/server_info` / `DELETE /api/v1/logs/server_info`

**Auth:** `GUEST` / `ADMIN`

The ed2k server-info log buffer. Unlike `/logs/amule`, amuled ships this one as a single accumulated text blob, so the GET returns a `text` **string** rather than a `lines` array. `?tail=N` still selects by trailing lines (it walks back N newline boundaries), but the byte counts in the response describe the result.

```json
{
  "text": "Connecting to eMule Server (203.0.113.5:4242)\nConnection established\n",
  "total_bytes": 4096,
  "returned_bytes": 68
}
```

**Errors:** `400 bad_request` (`tail` is not an integer, or outside `0`-`100000`), `400 amuled_rejected` (the daemon refused the read), `503 ec_unavailable`.

`DELETE /api/v1/logs/server_info` clears the buffer and answers `204 No Content` with no body. Its own errors are `400 amuled_rejected` (the daemon refused the reset) and `503 ec_unavailable`.

---

### Statistics

#### `GET /api/v1/stats/tree`

**Auth:** `GUEST`

**Query parameters:** `max_client_versions=N` (`0`–`255`, default `0` = unlimited) — caps how many per-software **version** rows the daemon serializes. Only the version lists are affected; the OS breakdown and the fixed skeleton nodes are always complete. A long-lived node accumulates hundreds of version rows, so a dashboard showing a top-10 should pass this rather than discard the rest client-side.

A tree mirroring amuled's "Statistics" tree (transfers, connections, clients, servers, shared files, diagnostics). Cached with a 1 s TTL. The `diagnostics` node holds counters meant for bug reports, with English-only labels: `kad_buddies` (a summary of the buddy counters in [`GET /kad`](#get-apiv1kad), split into `kad_buddies_serving` and `kad_buddies_own`; in NAT-traversal builds `kad_buddies_own` also holds the rendezvous counters, `kad_buddies_own_rendezvous_*` and `kad_buddies_own_requested_rendezvous_*`), `kad_receiver_keys`, `nat_traversal` in uTP, QUIC and NAT-traversal builds (in NAT-traversal builds it also holds the direct-path counters: `natt_direct_served_*` for the requests we served as source, `natt_direct_requested_*` for our own requests), `ipv6` in IPv6 builds, `source_routes`, which counts how sources were reached when a contact route failed (next route tried, fallbacks used, merges of source copies, sources that turned up on another origin, other hosts on an unproven route), `publishing`, `source_exchange` and `kad_pointer`. `publishing` has a `publishing_kad` and a `publishing_ed2k` node. Each starts with the current state, then counts this session's work. A file counts as published on Kad (`publishing_kad_published`, and its share of the shared files) while a node acknowledged its source entry less than 5 hours ago, the time nodes keep it, and the entry names the buddy that relays for us now. `publishing_kad_published_5_nodes` counts those that 5 or more nodes acknowledged. `publishing_ed2k_offered` counts the files offered to the connected server, 0 without one. `source_exchange` counts the source requests peers sent us this session: answered, or not answered because they asked again too soon, we had no sources to give, the file was unknown, or the request used an unsupported version, and how many sources and extended (ExtSX) answers we sent. `kad_pointer` is the Kad buddy pointer: `kad_pointer_reachable`, and its share of the shared files (`kad_pointer_reachable_share`), counts the files reachable by pointer now, those whose last source entries a node acknowledged with `bpv` less than 5 hours ago, whatever buddy and record type they name, while our pointer names the buddy we have and a node acknowledged it. The other keys count this session's lookups of other sources' pointers: started (`kad_pointer_lookups`), found a buddy (`kad_pointer_lookups_found`), found none (`kad_pointer_lookups_missed`), not started with too many running (`kad_pointer_lookups_busy`), and sources reached through a pointer (`kad_pointer_sources_reached`).

`clients_filtered` counts refusals by the IP filter in this session, not distinct clients: one address can count many times. `clients_banned` is the number of banned addresses, as in `amule_banned_clients`.

The envelope is `{ "nodes": [...] }`. Each node is `{ "key": "<id>", "label_value": "<value>", "label": "<template>", "values": [...], "children": [...] }`. A leaf is a node whose `children` array is empty. `key` is optional; `label_value` is always present, `null` unless the node's `label` is itself data (see below).

`label` is the **untranslated English template** (e.g. `"Total uploaded: %s"`), and `values` are the **typed, raw** values that fill its `%s` placeholders in order — the client formats and localizes them. This keeps the response identical regardless of the amuleapi/amuled `--locale` (see [Response model](#response-model)). A container node (one that only groups children) has an empty `values` array.

`key` is a **stable, machine-readable identifier** for the node (e.g. `"upload_data"`, `"ul_dl_ratio"`, `"servers_working"`). Unlike `label`, it does not change when the label is reworded, and it is never translated — use it to locate a specific field instead of matching on the label string. The `key` is optional: it is present only for nodes the daemon assigns one to, and it is omitted entirely when absent (older daemons that predate this field emit no `key` at all). Keys are unique among the fixed skeleton nodes; the dynamic per-client-software rows share a key by kind (see below).

`label_value` is the **raw, untranslated machine value** for nodes whose `label` is itself data — the per-client-software breakdown rows, where the label is a version or OS string (`"v0.70b: %s"`, `"Linux: %s"`). It carries just that value (`"v0.70b"`, `"Linux"`) so a client reads it directly instead of parsing it out of the `label`. Present as a string on those rows and `null` otherwise, including on daemons that predate the field; the key itself is always emitted. These rows are grouped under the `client_versions` / `client_operating_system` container nodes and each row carries `key: "client_version"` / `key: "client_os"` — so the `key` tells you the kind and `label_value` gives the value.

Each value is `{ "type": "<type>", "value": <raw> }`:

| `type` | `value` JSON | meaning |
| --- | --- | --- |
| `integer` | number | plain count |
| `bytes` | number | raw bytes |
| `speed` | number | raw bytes/second |
| `time` | number | raw seconds |
| `double` | number | raw double |
| `string` | string | opaque English string (e.g. a ratio, or `"Not available"`) |

A `string` value that is a **well-known sentinel** additionally carries a `token` field with a stable, locale-independent token — currently `"never"` (a "Never" timestamp, e.g. max-connection-limit-reached) and `"not_available"` (a ratio with no data yet). The English `value` is left in place unchanged, so this is purely additive: prefer `token` when present and fall back to `value` otherwise. It is `null` on non-sentinel values and on daemons that predate the field; the key itself is always emitted.

A value may carry a nested `extra` value of the same shape — whatever the desktop prints in parentheses. It is **three different quantities** depending on the node, so format it from its own `type` rather than assuming: a **percentage of the parent** on counter nodes that show one, a **packet count** beside a byte total on the packet nodes, and the **all-time total** beside a session figure on the transfer counters.

The UL:DL ratio node (`key: "ul_dl_ratio"`) additionally carries two flat numeric fields, `ratio_session` and `ratio_total`, so clients don't have to parse its composite string value. Both are **download-per-upload** doubles (received ÷ sent bytes): `ratio_session` for the current session, `ratio_total` for all time. Each appears only when the daemon can compute it (both sides greater than zero), so both are absent when neither is available and on daemons that predate the fields. No other node type carries them.

```json
{
  "nodes": [
    {
      "key": "transfer",
      "label": "Transfers",
      "label_value": null,
      "values": [],
      "children": [
        {
          "key": "uploads",
          "label": "Uploads",
          "label_value": null,
          "values": [],
          "children": [
            {
              "key": "upload_data",
              "label": "Total uploaded: %s",
              "label_value": null,
              "values": [ { "type": "bytes", "value": 13314398208, "token": null, "extra": null } ],
              "children": []
            },
            {
              "key": "ul_dl_ratio",
              "label": "Session UL:DL Ratio (Total): %s",
              "label_value": null,
              "values": [ { "type": "string", "value": "1 : 769.34 (1 : 1125.54)", "token": null, "extra": null } ],
              "ratio_session": 769.34,
              "ratio_total": 1125.54,
              "children": []
            }
          ]
        }
      ]
    }
  ]
}
```

A per-client-software version row (note `label_value`, and an `extra` that is a percentage of the parent here), and a sentinel value (note the additive `token`):

```json
{
  "key": "client_version",
  "label_value": "v0.70b",
  "label": "v0.70b: %s",
  "values": [ { "type": "integer", "value": 42, "token": null, "extra": { "type": "double", "value": 12.5 } } ],
  "children": []
}
```

```json
{
  "label": "Max Connection Limit Reached: %s",
  "values": [ { "type": "string", "value": "Never", "token": "never", "extra": null } ],
  "children": []
}
```

**Errors:** `400 bad_request` for a `max_client_versions` outside `0`-`255` or not an integer; `503 ec_unavailable`.

#### `GET /api/v1/stats/graphs/{graph}`

**Auth:** `GUEST`

Time-series points behind the desktop Statistics graphs.

`{graph}` is one of `download_speed`, `upload_speed`, `connections`, `kad_nodes`.

**Query parameters:**

| Parameter | Type | Default | Meaning |
|---|---|---|---|
| `interval_seconds` | int, `1`–`3600` | `1` | Seconds between samples, and the same key the response echoes. Changes what amuled is asked for, so it changes the reach of the window: `interval_seconds=10` covers ten times as long at a tenth the resolution. |
| `width` | int, `0`–`1800` | full window | Tails the response to the last `N` samples. Applied after the fetch, so it does not change what is requested, so it never changes the time span each sample covers. `0` means the full window, same as omitting it. |

```json
{
  "graph": "connections",
  "unit": "count",
  "interval_seconds": 1,
  "max_points": 1800,
  "points": [
    { "at": 1781430000, "value": 42, "active_download_count": 7, "active_upload_count": 4 },
    { "at": 1781430001, "value": 44, "active_download_count": 8, "active_upload_count": 4 }
  ],
  "session": {
    "downloaded_bytes": 12400000000,
    "uploaded_bytes": 980000000,
    "kad_node_seconds": 5400000,
    "duration_seconds": 86400
  }
}
```

Each point has `at` (unix seconds) and `value`, spaced by `interval_seconds`. `unit` is `"bytes_per_second"` for the two speed graphs and `"count"` for the other two.

`max_points` is how many points this daemon can answer with before it starts repeating records; `points` is never longer than it. It is not a constant across daemons, so a client that wants the deepest window available should read it rather than assume 1800.

**`connections` only:** each point also carries `active_download_count` (clients being pulled from) and `active_upload_count` (clients being pushed to), alongside `value`, which stays the total connection count. Against an amuled that does not report them the two keys are **omitted entirely** rather than sent as `0`, so "not reported" is distinguishable from "nothing was transferring". They are all-or-nothing: either every point in a response has them or none does.

**`session`** carries this-session figures so a client doesn't need a separate roundtrip:

| Field | Meaning |
|---|---|
| `download_bytes` / `upload_bytes` | Bytes transferred this session. Granularity is 1 KiB — amuled tracks these in kibibytes and truncates before sending. |
| `kad_node_seconds` | **Not a transfer figure.** The running per-second sum of the Kad node count, i.e. node·seconds. Divide by `duration_seconds` for the session-average node count, which is its only use. |
| `duration_seconds` | Daemon uptime at the newest point. `0` if the daemon does not report it. Divide any of the three figures above by it to get the session average the desktop plots. |

**Errors:** `400 bad_request` (`interval_seconds` or `width` non-numeric or out of range), `404 not_found` (unknown graph name), `503 ec_unavailable`.

---

### Search

The search surface is admin-only because firing a global ed2k search has real network cost.

#### `GET /api/v1/search`

**Auth:** `GUEST`

Lists every search amuled currently holds — including ones started by a **different** client (another amuleapi request, the monolithic GUI, an amulegui session). Each call is a direct round trip to amuled (`EC_OP_SEARCH_LIST`), independent of the Refresher-maintained `m_state` cache, so a search this process never saw a `POST /search` for still shows up here as soon as amuled is holding it. [`GET /search/{id}/results`](#get-apiv1searchidresults) can then fetch that same `search_id` — on a cache miss it does its own one-off `EC_OP_SEARCH_LIST` check before returning `404`, so a search this endpoint just listed is never a dead end there.

```json
{
  "searches": [
    { "search_id": 42, "query": "ubuntu desktop iso", "type": "global", "state": "finished", "client_ecid": null, "started_at": 1751000000, "result_count": 182,
      "file_type": "disc_image", "extension": "iso", "min_size_bytes": 1000000000, "max_size_bytes": 5000000000, "min_source_count": 5,
      "min_bitrate_kilobits_per_second": 0, "min_duration_seconds": 0, "codec": "", "title": "", "album": "", "artist": "" },
    { "search_id": 43, "query": "debian",             "type": "kad",    "state": "running",  "client_ecid": null, "started_at": 1751000042, "result_count": 57,
      "file_type": null, "extension": null, "min_size_bytes": null, "max_size_bytes": null, "min_source_count": null,
      "min_bitrate_kilobits_per_second": null, "min_duration_seconds": null, "codec": null, "title": null, "album": null, "artist": null },
    { "search_id": 44, "query": "SomePeerNick",       "type": "browse", "state": "running",  "client_ecid": 621,  "result_count": 237,
      "file_type": null, "extension": null, "min_size_bytes": null, "max_size_bytes": null, "min_source_count": null,
      "min_bitrate_kilobits_per_second": null, "min_duration_seconds": null, "codec": null, "title": null, "album": null, "artist": null }
  ],
  "total": 3,
  "offset": 0,
  "limit": 3
}
```

This is a list endpoint like the others: it takes `?limit`, `?offset`, `?sort` and `?order`, and carries the same `total` / `offset` / `limit` trio. See [List pagination and sorting](#list-pagination-and-sorting); the sort keys are `search_id`, `query`, `started_at` and `result_count`.

`search_id` is the value that fills `{id}` on every search-scoped path: [`GET /search/{id}/results`](#get-apiv1searchidresults) to read its hits, [`POST /search/{id}/stop`](#post-apiv1searchidstop) to stop it, [`DELETE /search/{id}`](#delete-apiv1searchid) to free it. `type` is `"local"` | `"global"` | `"kad"` | `"all"` | `"browse"`. `"all"` identifies a combined eD2k/Kad search. The first four are the vocabulary `POST /search`'s `type` accepts; `"browse"` is reported only, for a "View Files" listing of one client's share, which is started through the client endpoints rather than by a query. `state` is `"running"` | `"finished"` | `"idle"`, same vocabulary and meaning as `GET /search/{id}/results`'s `progress.state`.

For a `"browse"` entry, `state` and the results endpoint's `progress.percent` come from the browse's own lifecycle rather than from a query's: the request being sent is `"running"`, and the client having answered, denied the request, or disconnected mid-list is `"finished"` — a browse is never reported as `"idle"`. `percent` is the share of the client's directory list received so far, so it climbs while the listing streams in rather than jumping straight from `0` to `100`.

Browsing a client that is **already being browsed** returns the id already in flight rather than starting a second one, so this list holds one entry per browsed client, not one per request.

`query` is the daemon's name for the search. For a `"browse"` that is **the client's nickname**, not a query string — a browse has no query. `client_ecid` is the browsed client's ecid on a `"browse"` entry and `null` on an ordinary search, so a consumer can tell whose share is being listed and cross-reference [`GET /clients`](#get-apiv1clients); it is always present, `null` rather than omitted.

`started_at` is the Unix second amuleapi started the search, and it is the **only recency signal on this list**: entries arrive ordered by `search_id`, and id order is not start order, because Kad search ids carry a high-bit mask and therefore always sort above eD2k ones. Ask for `?sort=started_at&order=desc` when you need "the newest search".

It is **omitted** for any search this `amuleapi` process did not start itself — one begun by another client, by the desktop GUI, or restored from the daemon's on-disk ring after a restart. The daemon ships no timestamp of its own, so there is nothing to report for those; treat a missing `started_at` as *unknown*, not as oldest.

`result_count` is how many results the daemon currently holds for that search. It matches the `total` that [`GET /search/{id}/results`](#get-apiv1searchidresults) reports for the same id once the search has finished; while one is still running the two can differ by a fetch, because this number comes straight off the daemon's live index and `total` counts what amuleapi last pulled into its cache. It counts top-level hits only: grouped alternative filenames ride their parent's `alternate_names[]` and are not counted separately. On a `"browse"` entry it is the files received from the client so far. Like every other field on this listing it is a snapshot at request time, so a running search's count climbs between calls.

It exists so a client that adopts the whole list and fetches each search's results lazily — on first activation of a tab, rather than all at once at load — has a number to label an unopened tab with. It is **omitted**, not zeroed, when the daemon does not report it: a daemon older than this field sends nothing, and "does not report counts" has to stay distinguishable from "this search found nothing". Same rule as `started_at` above.

The start parameters a search was submitted with ride along on its row, in the same vocabulary [`POST /search`](#post-apiv1search) accepts, so a client can reload the form and re-run the search without translating anything: `file_type` (the token form — `"audio"`, `"video"`, `"picture"`, `"text"`, `"program"`, `"archive"`, `"disc_image"` — never the ed2k term the daemon stores), `extension`, `min_size_bytes`, `max_size_bytes`, `min_source_count`, `min_bitrate_kilobits_per_second`, `min_duration_seconds`, `codec`, `title`, `album` and `artist`, with `""` meaning "any" and `0` meaning "no cap" exactly as on the POST side.

They describe the form the search was **actually started from**, as the daemon recorded it, so a search adopted from another client shows that client's filters, not this one's. Only a search the daemon started from a form carries them: a `"browse"` has none, and neither does one restored from search history an older version saved, or reported by an older daemon. For those, all eleven keys read `null`, which keeps "the form had no filter" (`""` or `0`) distinguishable from "there is no form" (`null`). The keys are always present, so a row's shape does not depend on which daemon produced it. Media filter keys also read `null` when the daemon does not support them.

amuled only tracks multiple concurrent searches for clients that advertise multi-search support; `amuleapi` does, so this always reflects the full live set. `searches` is an empty array when amuled holds no searches, never an error.

**Errors:** `503 ec_unavailable`.

#### `POST /api/v1/search`

**Auth:** `ADMIN`

Kicks off a new search. amuleapi supports **several concurrent searches** — a new search does NOT stop or wipe the others. amuled allocates a globally-unique `search_id` for each start and returns it; every subsequent results/stop/more call names that id in the path. There is no implicit "current search": keep the id you are given, or re-discover it through [`GET /search`](#get-apiv1search).

**Body:**

```json
{
  "query":     "ubuntu desktop iso",
  "type":      "global",
  "file_type": "disc_image",
  "extension": "iso",
  "min_size_bytes":  1000000000,
  "max_size_bytes":  5000000000,
  "min_source_count": 5
}
```

Only `query` is required. `type` defaults to `"global"`; valid values are `"local"`, `"global"`, `"kad"`, `"all"`. `"all"` searches eD2k and Kad together, falling back to the available network if the other cannot start. It requires the daemon to advertise `EC_TAG_CAN_SEARCH_ALL`; otherwise the API returns `503 ec_unsupported` before sending a search request. `GET /status` exposes this capability as `search_all_supported` (boolean), which the WebUI uses to offer All. This additive value keeps `/api/v1` compatible. `file_type` filters by category and takes the same tokens the result rows report: `"audio"`, `"video"`, `"picture"`, `"text"`, `"program"`, `"archive"`, `"disc_image"`. Omit it, or send `""`, for any type; anything else is `400 bad_request`, `"unknown"` included, since no ed2k category corresponds to it. `extension` filters by filename extension as the user typed it (e.g. `"iso"`); omit it, or send `""`, for any extension. `min_size_bytes`, `max_size_bytes` and `min_source_count` are inclusive limits and integers: a fractional value is a `400` rather than being truncated, so a client that computed a size cannot half-apply a filter it thinks it set. A `"global"`/`"local"` (ed2k) search and a `"kad"` search run independently and can be in flight at the same time; starting one never disturbs the other.

The following optional fields add media metadata filters:

| Field | Input | Meaning |
|---|---|---|
| `min_bitrate_kilobits_per_second` | Integer, 0–1,000,000 | Inclusive minimum bitrate in kilobits per second. `0` disables it. |
| `min_duration_seconds` | Integer, 0–86,400 | Inclusive minimum duration in seconds. `0` disables it. |
| `codec` | String | Codec metadata term, for example `"FLAC"`. |
| `title` | String | Media title metadata term. |
| `album` | String | Album metadata term. |
| `artist` | String | Artist metadata term. |

Strings default to empty (no filter). Text terms are sent as metadata constraints, separately from the filename query. They do not use the filename query's Boolean expression syntax. Invalid types, fractions, negative or oversized values and strings containing NUL or invalid UTF-8 return `400 bad_request` before starting a search.

For example:

```json
{"query":"concert","type":"kad","min_bitrate_kilobits_per_second":320,"min_duration_seconds":3723,"codec":"FLAC","artist":"Example Artist"}
```

A non-default media filter requires the connected daemon to advertise `EC_TAG_CAN_SEARCH_METADATA`. The API returns `503 ec_unsupported` if that capability is absent, or `503 ec_unavailable` if EC is disconnected. `GET /status` reports the capability as `search_metadata_supported`, so a client can tell before it sends. Recorded filters survive daemon restarts when search history is enabled.

**Network limits:** Kad nodes apply the metadata terms. eD2k servers may ignore them. amuleapi does no local result filtering.

**Response:** `202 Accepted`, with a `Location: /api/v1/search/{search_id}` header and the created search as the body -- the same row [`GET /search`](#get-apiv1search) lists, so it can go straight into a collection the client already keeps:

```json
{
  "search_id":  42,
  "query":       "ubuntu desktop iso",
  "type":        "global",
  "state":       "running",
  "client_ecid": null,
  "started_at":  1750412400,
  "file_type":   "disc_image",
  "extension":   "iso",
  "min_size_bytes":  1000000000,
  "max_size_bytes":  5000000000,
  "min_source_count": 5,
  "min_bitrate_kilobits_per_second": 0,
  "min_duration_seconds": 0,
  "codec": "",
  "title": "",
  "album": "",
  "artist": ""
}
```

Keep the `search_id` to read this search's results/progress or to stop it. This is one of the two creations that answer with the resource, because `EC_OP_SEARCH_START` really does hand one back; the ones whose EC op answers success or failure and nothing more are a bare `202` with no body.

**Errors:** `400 bad_request` for any body validation (missing or non-string `query`, an unknown `type`, an unknown `file_type`, out-of-range size or availability bounds, and the rest of the body rules above); `400 amuled_rejected` when the daemon refuses the search (its own message is passed through); `502 amuled_rejected` when the daemon accepts it but returns no search_id; `503 ec_unavailable`; `503 ec_unsupported` for `"all"` on a daemon without that capability.

#### `GET /api/v1/search/{id}/results`

**Auth:** `GUEST`

**Path:** `{id}` — the `search_id` to read, from [`POST /search`](#post-apiv1search) or [`GET /search`](#get-apiv1search). Required. A non-numeric segment or `0` is `400 bad_request`, never a fallback to some other search. An id that names no live search (never started anywhere, freed, or evicted from amuled's ring — see below) returns `404 not_found`, distinct from a known-but-empty search which returns an idle/empty envelope.

Returns one search's results buffer at the moment of the call PLUS a progress envelope so an empty `results` array isn't ambiguous between "search not started", "search in flight with no hits yet", and "search finished with zero hits".

This endpoint does NOT busy-wait — it returns whatever amuled has in its result buffer right now. A client that wants to wait for completion should poll while `progress.state == "running"`. While a search is **running** the refresher polls amuled (`EC_OP_SEARCH_RESULTS` + `EC_OP_SEARCH_PROGRESS`, addressed by `search_id`) every tick, so this GET reads straight from that snapshot and successive polls see the growing result set with no extra EC roundtrip.

A finished search keeps being refreshed. The daemon is polled for every search it holds in one incremental request per tick, so a search that has completed costs nothing to keep current and is not dropped from the poll set: a hit you download from it starts reading `status: "downloaded"` / `already_downloaded: true` without anyone having to ask.

This endpoint additionally refreshes on read, coalesced by a ~1 s TTL, which covers the sub-tick window: a client that starts a Kad notes lookup and immediately re-reads sees the flag without waiting for the next tick. Repeated polling costs at most one EC roundtrip per second, not one per request.

`POST /search` is one way a search becomes readable; an unknown `search_id` (one this session never started) triggers a one-off `EC_OP_SEARCH_LIST` check before the `404`. Once confirmed, that same request reads the search in full, so the first response already carries its whole result set rather than an empty one that fills in over the following ticks; it is then polled every tick like any other. A search another client (or the monolithic GUI) started is therefore readable here too, not just listable via [`GET /search`](#get-apiv1search).

amuled keeps a bounded ring of recent searches (20). A search evicted from that ring (because 20 newer searches were started) is reported to amuleapi as expired: its slot is retired as `finished` and reads with its `search_id` then return `404`.

```json
{
  "results": [
    {
      "hash":         "8b54a3c2...",
      "name":         "example-distribution-26.04-amd64.iso",
      "size_bytes":   3825205248,
      "sources":      { "total": 217, "complete": 142 },
      "already_downloaded": false,
      "rating":       0,
      "status":       "new",
      "file_type":    "video",
      "directory":    "",
      "media":        { "duration_seconds": 5400, "bitrate_kilobits_per_second": 1500, "codec": "H.264", "artist": "", "album": "", "title": "" },
      "alternate_names": [
        { "ecid": 621, "name": "example-distribution-26.04.iso", "sources": { "total": 40, "complete": 22 }, "directory": "" },
        { "ecid": 622, "name": "example_distro_2604_amd64.iso",  "sources": { "total": 10, "complete":  3 }, "directory": "" }
      ],
      "kad_comment_lookup_running": false,
      "comments": []
    }
  ],
  "search_id":  42,
  "query": "ubuntu desktop iso",
  "progress": {
    "state":    "running",
    "type":     "kad",
    "kad_active": true,
    "percent":  67
  }
}
```

Each result carries `sources` as a nested `{total, complete}` object — `total` is the swarm size amuled reports and `complete` is how many of those hold the file complete. `already_downloaded` is `true` when you are currently downloading the file, or have downloaded or shared it before, even if it has since left the disk; it is `false` for a fresh result and for one you have canceled/removed (a canceled result is re-downloadable, so it does not read as held). `rating` is amuled's aggregated quality rating (`0` when unrated). `status` is this result's download status on your node — `"new"` / `"downloaded"` / `"queued"` / `"canceled"` / `"queued_canceled"`. `file_type` is the file-type token derived from the filename extension (same tokens as the shared-detail [`file_type`](#get-apiv1sharedhash), e.g. `"video"` / `"audio"`; `"unknown"` when the name has no recognised extension). `media` is the audio/video [media metadata](#media-metadata) object (same shape as the file-detail endpoints), and is **`null`** for a hit that carries no metadata (most global/Kad results), matching the blank Length/Bitrate/Codec/Artist/Album/Title columns in the desktop search list. The key is always present. **Unlike `media` on `GET /downloads/{hash}` and `GET /shared/{hash}`, which amuled probed locally, `media` on a search result is whatever the responding server advertised.** It is not verified against the file and can contradict it — a `.pdf` reporting a runtime and a video codec is a real observed result — so treat it as a hint, not as probed metadata. The one exception to "verbatim" is `codec`: it is mapped to the same display label as everywhere else (see [media metadata](#media-metadata)), so an advertised `h264` reads as `"H.264"`; an unmapped codec still passes through unchanged.

`directory` is the folder this file sits in **inside a browsed client's share** — the desktop search list's *Directories* column. It is populated only for results filed from a client's shared-file listing (see [client browse](#post-apiv1clientsecidshared_files)) and is `""` on every ordinary server/Kad hit, which never carries it. It is per-result rather than per-search: two copies of one file in different folders of the same share group under a single parent and each keeps its own folder, exactly as the desktop shows them, which is why `alternate_names[]` entries carry it too.

`search_id` and `query` identify the search these results belong to. `search_id` echoes the path so clients can key a view on the response alone; `query` is what the search was started with, so a client that adopted an id from [`GET /search`](#get-apiv1search) can label it without a second call. For a **browse**, `query` is the client's nickname rather than a query string. `query` is `""` only for a search discovered before amuled reported a name for it.

`alternate_names` is the result-grouping tree: amuled collapses hits that are the **same file** (same ed2k hash **and** size) but advertised under **different filenames** into one parent row, and `alternate_names[]` holds the alternative names. Every entry shares the parent's `hash` by construction — that is what groups them, so the `hash` is not repeated on each entry — and carries its own `name`, `sources`, `directory` and a distinct `ecid`; pass that `ecid` to [`POST /search/results/{hash}/download`](#post-apiv1searchresultshashdownload) to download the file **under that chosen filename**. `alternate_names` is always present and is an empty array for a hit seen under a single name. The top-level `results[]` contains parents only — an alternative never appears as its own top-level entry.

`kad_comment_lookup_running` and `comments` carry the file's community ratings/comments fetched from Kad. Unlike a download — whose comments come from connected sources — a search result has no sources, so `comments` is populated purely by an on-demand Kad notes lookup you start with [`POST /search/results/{hash}/comments`](#post-apiv1searchresultshashcomments). `kad_comment_lookup_running` is `true` while that lookup is in flight and flips back to `false` when it finishes; `comments` is an empty array until notes arrive, each entry shaped like a download comment (`username` / `filename` / `rating` / `comment`, with `username` the responding node's IP or `Kad user`). Both fields are always present.

The `progress` object carries the same `state` / `type` / `percent` fields as the [`search_progress`](EVENTS.md#search_progress) SSE event, so REST pollers and stream consumers interpret progress identically. (The event additionally carries a `results` count, since — unlike this response — it has no `results` array beside it.)

- `state` — `"running"` while the search is in flight, `"finished"` once amuled reports completion, `"idle"` when no search has run this session. This single field is canonical; a client that wants booleans can derive them (`complete = state == "finished"`, `active = state == "running"`).
- `kad_active` — whether this search has a running Kad component; use it to enable **More**, including for `"all"`. Older daemons without the component tag retain the running-only behavior for ordinary `"kad"` searches.
- `type` — the originally-requested search type (`"local"` | `"global"` | `"kad"` | `"all"` | `"browse"`), using the same vocabulary as the `searches[]` row; `"browse"` is reported for searches started through the client endpoints.
- `percent` — `[0, 100]`, computed by amuled for every search kind from its `EC_TAG_SEARCH_LIFECYCLE_PERCENT` tag. For **global** it is the real server-queue progress. For **Kad** — which has no measurable mid-flight progress — it is a cosmetic time-ramp off the fixed 45 s keyword-search lifetime, capped at 99 until amuled authoritatively reports completion (`EC_TAG_SEARCH_LIFECYCLE_STATE` = finished), at which point it snaps to 100. Treat the Kad value as a liveliness indicator, not an accurate estimate. For **All**, progress is the smaller of the eD2k sweep percentage and the Kad ramp while both components run; a finished or unavailable component contributes 100.

A client that wants to wait for completion polls while `state == "running"`. amuled reports the lifecycle state directly (no sentinel decode), so `state == "running"` unambiguously means in-flight even for Kad; check `state` rather than trying to read `percent: 0` as stalled-or-absent. A Kad search that hits its result cap (`SEARCHKEYWORD_TOTAL`, 300) before the 45 s deadline finishes early — `state` flips to `finished` and `percent` jumps to 100 ahead of the ramp.

**Errors:** `400 bad_request` (bad `{id}`), `404 not_found` (no such search). No `503`: this endpoint serves the refresher's cache, and a failed EC roundtrip while adopting an unknown `{id}` surfaces as the `404` rather than as an availability error.

#### `POST /api/v1/search/{id}/stop`

**Auth:** `ADMIN`

Stops one search. No request body. Its cached results stay readable until it is freed or evicted, so a consumer viewing the search keeps seeing the set it was just looking at. Sibling searches are untouched.

**Response:** `204 No Content`. The same status [`DELETE /search/{id}`](#delete-apiv1searchid) answers with: what separates the two is that the results survive this one.

**Errors:** `400 bad_request` (bad `{id}`), `404 not_found` (no such search), `405`, `400 amuled_rejected` (the daemon refused the operation), `503 ec_unavailable`.

#### `DELETE /api/v1/search/{id}`

**Auth:** `ADMIN`

Stops the search **and frees it**: amuled drops it from its result ring and amuleapi drops its slot, so [`GET /search/{id}/results`](#get-apiv1searchidresults) for it then returns `404`. Sibling searches are untouched. Use this when a consumer is done with a search rather than just pausing it; use `POST /search/{id}/stop` to halt the in-flight query but keep the results.

Freeing a search delivers a [`search_closed`](EVENTS.md#search_closed) event to every SSE subscriber, so other clients holding a view on it find out immediately.

**Response:** `204 No Content`.

**Errors:** `400 bad_request` (bad `{id}`), `404 not_found` (no such search), `405`, `400 amuled_rejected` (the daemon refused the operation), `503 ec_unavailable`.

#### `POST /api/v1/search/{id}/more`

**Auth:** `ADMIN`

Widens a running **Kad** search or the active Kad component of an **All** search — the desktop's **"More"** button. It re-asks the Kad clients already queried for a wider result frontier. No body.

Requires an active Kad component, matching the desktop button. An All search may continue on eD2k after Kad ends, or fall back to eD2k alone; neither can be extended. `progress.kad_active` on the results response and `kad_active` in `search_progress` events tell clients when the component is active. The API refreshes activity before handling `more`.

**Response:** `202 Accepted`, no body - the reask was performed, or could not be performed *yet* but may be on a later press. The terminal case is the `409` below, so the status code is the whole answer.

**When it can no longer be widened:** `409 Conflict`, code `kad_more_exhausted`. Kad allows at most **4** reasks per search, and stops accepting them entirely once the search enters its stopping window — which begins 20 s before a keyword search's 45 s life ends, or as soon as it has collected 300 answers. In practice that means `more` only does something during roughly the first half of a search; past that, this is the answer. Disable the control for that search when you see it: nothing about that search will make it widenable again, and re-running the query is the way to get more (a fresh `POST /search` succeeds immediately and returns a new `search_id`).

A `202` does **not** promise a reask went out. A press made while no already-responded client is left un-reasked also answers `202`, because that clears the moment another client answers and retrying is the right next action. The distinction the status carries is *terminal* versus *not terminal*, which is what a UI acts on; the daemon's log line distinguishes all the individual outcomes for anyone debugging.

Note that a successful reask changes neither `progress.percent` nor `progress.state` — the Kad percent is a wall-clock ramp off the search's own start time. The response is the only signal; do not try to infer the outcome from the progress envelope.

**Older daemons.** A daemon predating this reports nothing, and amuleapi keeps answering `202` for every press rather than guessing. Absent is *unknown*, never *exhausted*.

**Errors:** `400 bad_request` (bad `{id}`, a search without an active Kad component, or one that has already finished), `400 amuled_rejected`, `403 forbidden` (guest), `404 not_found` (no such search), `405`, `409 kad_more_exhausted`, `503 ec_unavailable`.

#### Related-files search

There is no endpoint for the desktop's **"Search related files (eD2k, local server)"** action, and none is needed: the GUI simply composes a magic keyword and starts an ordinary local search. Do the same.

```sh
curl -s -X POST -H "Authorization: Bearer $TOKEN" -H 'Content-Type: application/json' \
  -d '{"query":"related::8b54a3c2...::0a1b2c3d...","type":"local"}' \
  "http://$HOST/api/v1/search"
```

The query is the literal prefix `related` followed by one or more `::`-separated 32-char hex MD4 hashes — one per file you want related hits for (the desktop passes every selected result). `type` must be `"local"`: the request is answered by the ed2k server you are connected to, and there is no Kad or global equivalent.

Not every server implements related search. Check the connected server's capability first rather than reading an empty result set as "nothing related": [`GET /api/v1/servers`](#get-apiv1servers) reports `related_search` among each server's flags, and the desktop refuses the action outright when it is absent.

#### `POST /api/v1/search/results/{hash}/download`

**Auth:** `ADMIN`

Promote a search result into the transfer queue. Equivalent to clicking "Download" on a desktop search row.

**Body:** `{ "category_index": 0, "ecid": 621 }` — both optional. `category_index` is the download category (default `0`), spelled like the same field on [`PATCH /downloads/{hash}`](#patch-apiv1downloadshash). `ecid` selects one grouped **alternative** by its `results[].alternate_names[].ecid`, so the file downloads **under that alternative's filename**; omit it to download the parent (the aggregated/highest-source name). Since grouped alternatives share the parent's hash, `{hash}` alone can't disambiguate them — `ecid` is how you pick a specific advertised name.

**Errors:** `400 bad_request` (malformed `{hash}`, or a non-integer `category_index` / `ecid`), `400 amuled_rejected` (no open search holds that result, for example because its search was deleted, or the daemon refused the download), `503 ec_unavailable`.

**Response:** `202 Accepted`, no body. `hash` came from the URL and `category_index` is the value the request supplied; the download itself reports the category it landed in.

#### `GET /api/v1/search/results/{hash}/comments`

**Auth:** `GUEST`

Community ratings/comments for a single search result — the Kad notes retrieved so far plus the running flag. The same data rides each result on [`GET /search/{id}/results`](#get-apiv1searchidresults); this per-hash endpoint mirrors [`GET /downloads/{hash}/comments`](#get-apiv1downloadshashcomments) for polling one result after starting a lookup.

Notes matching the comment filter (`message_filter.filter_comments` with `comment_keywords`) are left out, here and on the results list.

The route is deliberately **not** nested under a search id: amuled runs one Kad notes lookup per hash and fans the notes out to every result carrying it, so the lookup is not scoped to one search. This endpoint refreshes whichever search owns the hit before answering, which is what makes the flag below observable on a search that has already finished.

```json
{
  "total": 2,
  "kad_comment_lookup_running": false,
  "comments": [
    { "username": "203.0.113.7", "filename": "example-distribution-26.04-amd64.iso", "rating": 5, "comment": "Verified good, fast sources." },
    { "username": "Kad user",    "filename": "example-distribution-26.04-amd64.iso", "rating": 4, "comment": "Works." }
  ]
}
```

`kad_comment_lookup_running` is `true` while an on-demand Kad notes lookup (triggered by the `POST` below) is in flight; poll until it returns to `false` to know the lookup finished. `username` is the responding Kad node's IP, or `Kad user` when the note carries no IP.

**Polling is the only mechanism here — there is no event to wait for.** [`comments_updated`](EVENTS.md#comments_updated) is emitted for downloads only and never fires for a search hit, so a client that starts a lookup polls this endpoint (or the results list) while `kad_comment_lookup_running` is `true`.

**Errors:** `400 bad_request` (`{hash}` is not 32 hex characters), `404 not_found` (no live search result with that hash), `503 ec_unavailable`.

#### `POST /api/v1/search/results/{hash}/comments`

**Auth:** `ADMIN`

Trigger an on-demand Kad notes lookup for a search result you have not downloaded. This is the search-side equivalent of [`POST /downloads/{hash}/comments`](#post-apiv1downloadshashcomments): the lookup is asynchronous on amuled (up to ~45 s), and retrieved ratings/comments then appear via the `GET` above and on the result's `comments` in the search list.

**Response:** `202 Accepted`, with no body.

**Errors:** `400 bad_request` (malformed hash), `403 forbidden` (guest token — the lookup makes the daemon do network work, so it is `ADMIN`-only), `404 not_found` (no live search result with that hash), `400 amuled_rejected` (Kad down, or a search is already using this hash — retry shortly), `503 ec_unavailable`.

---

### Assets

#### `GET /flags/{code}.png`

**Auth:** `NONE` — public artwork, no per-installation data. `HEAD` is accepted too; any other method is `405 method_not_allowed`.

The country-flag image for a `country_code`. `/clients`, `/servers` and their SSE diffs carry the ISO 3166-1 alpha-2 code (see [`GET /api/v1/clients`](#get-apiv1clients)); this is where the matching artwork comes from, so a frontend does not have to ship its own flag set.

Note the path is deliberately **outside** `/api/v1/` — it is an image an `<img src>` points at, not a JSON resource, and it is versioned with the binary artwork rather than by the API contract.

The three embedded PNG densities are available at `/flags/{code}.png` (16×12),
`/flags/{code}@2x.png` (32×24), and `/flags/{code}@3x.png` (48×36). All variants
have identical country-code validation, GET/HEAD and caching behavior. SVG flag
routes are not supported. The WebUI uses `srcset` and falls back to the 1x image
when an older API does not provide higher densities.

`{code}` must be exactly two **lowercase** ASCII letters, or the literal `unknown`
for the "??" placeholder the desktop GUI uses for an empty or unrecognised code.
The flag-icons PNGs and legacy `an`/`unknown` artwork are compiled into the binary,
using the same images as the desktop. This route never reads the filesystem and
works independently of `[Server]/StaticRoot`. Missing artwork returns 404;
ETags are derived from the embedded response bytes.

```sh
curl -s http://$HOST/flags/de.png -o de.png
curl -s http://$HOST/flags/de@2x.png -o de@2x.png
curl -s http://$HOST/flags/de@3x.png -o de@3x.png
curl -s http://$HOST/flags/unknown.png -o unknown.png
```

**Response:** `200 OK`, `Content-Type: image/png`, `Cache-Control: public, max-age=86400`.

Responses carry an `ETag` and honour `If-None-Match` with `304 Not Modified` like every other `GET` (see [ETag and conditional GET](#etag-and-conditional-get)). The `max-age` is what keeps a client list full of `<img>` tags from issuing one conditional request per country on every reload; the artwork can only change with a new daemon build, and a day bounds how long an upgraded daemon keeps serving the old image.

The response is never `Content-Encoding: gzip` — a PNG is already entropy-coded, so the server skips compression for it.

**Errors:** `404 not_found` for anything that is neither two lowercase letters nor `unknown` (uppercase, wrong length, digits, another extension), and for a well-formed code the bundled set has no artwork for — a newer GeoIP database can legitimately return a code absent from the artwork. Render the code as text, or fall back to `unknown.png`, in that case. `400 bad_request` for paths carrying traversal tokens, per [Path validation](#path-validation).

Clients whose country could not be resolved — GeoIP disabled, unsupported by the build, or a private/unmatched address — come back with `country_code: null`. There is no per-country image to request in that case; draw nothing, or `unknown.png` for parity with the desktop list.

#### `GET /licenses.txt`

**Auth:** `NONE` — public text. `HEAD` is accepted too; any other method is `405 method_not_allowed`.

aMule's license and the notices of the third-party components, as one UTF-8 text: `LICENSE.md`, then `docs/THIRDPARTY.md`. The text is compiled into the binary, so this route never reads the filesystem and works independently of `[Server]/StaticRoot`. The About page of the WebUI links to it.

```sh
curl -s http://$HOST/licenses.txt
```

**Response:** `200 OK`, `Content-Type: text/plain; charset=utf-8`, `Cache-Control: public, no-cache`. It carries an `ETag` and honours `If-None-Match`, see [ETag and conditional GET](#etag-and-conditional-get).

---

### Chat

Conversations with clients, backed by the chat session store in `amuled`. The store is shared: a message sent from the desktop GUI, from amulegui or through this API lands in the same transcript, and every client sees the same conversation.

`address` remains the current IPv4 route `"<ip>:<port>"` whenever available (for example `203.0.113.42:4662`), including on hash-capable daemons. It is the lowercase MD4 hash when there is no IPv4 route, or when another conversation holds the same route, so `address` is always unique. The separate nullable `hash` is the stable conversation identity: use it for UI tabs and use `address` for API requests. Route changes preserve history and emit `chat_session_closed` for the old address; re-fetch the list to reconcile the identity. Learning a hash at the same route does not close it. Hash URLs remain accepted for known sessions; route URLs resolve only when unambiguous. A malformed hash or IPv4 route is a `400`. Distinct hashes sharing an endpoint remain distinct conversations.

The store is **in memory**: an `amuled` restart empties every conversation, exactly as the desktop's own transcript dies with its notebook tab. Retention is bounded at 200 messages per conversation and 50 conversations, evicting the least recently active first.

Message `id` is monotonic per `amuled` process and never reused, which makes it a safe polling cursor: `since_message_id` never returns a duplicate and never skips a message. It resets when the daemon restarts, which also empties the store.

Every endpoint here answers `503 ec_unsupported` when the connected `amuled` does not serve chat.

#### `GET /api/v1/chats`

**Auth:** `GUEST`

```sh
curl -s -H "Authorization: Bearer $TOKEN" "http://$HOST/api/v1/chats"
```

```json
{
  "chats": [
    {
      "address":            "203.0.113.42:4662",
      "hash":               "0123456789abcdef0123456789abcdef",
      "ip":                 "203.0.113.42",
      "port":               4662,
      "name":            "alice",
      "client_ecid":     4382,
      "friend_ecid":     12,
      "connected":       true,
      "pending_captcha_id": null,
      "pending_captcha_image": null,
      "message_count":   14,
      "last_message_id":     91,
      "last_message_at": 1786652714,
      "last_message":    { "id": 91, "direction": "in", "text": "thanks!", "sent_at": 1786652714 }
    }
  ],
  "total": 1, "offset": 0, "limit": 1
}
```

`name` falls back to the uppercase hash when known, otherwise `"IP: <ip> Port: <port>"`, matching desktop `ChatPeerFallbackName`. The same string appears in the SSE payload. `client_ecid` is `null` when the client is offline and `friend_ecid` is `null` when the client is not a friend — join either against [`GET /clients`](#get-apiv1clients) and [`GET /friends`](#get-apiv1friends). `connected` says whether a connection to the peer is actually up, which is not the same as `client_ecid` being non-null: the daemon holds a client object from the first contact attempt, so a conversation opened against an unreachable address has an ecid and is not online. `null` means the daemon does not report peer connectivity.

`pending_captcha_id` on the chat session is the challenge message id while an
answer is pending, otherwise `null`. `pending_captcha_image` holds its base64 BMP
independently of transcript eviction, otherwise `null`. A disconnect or an answer
from any client clears both fields and emits `chat_session_updated`, even without
a new history row. Capture the id when composing an answer and send `captcha_id`
to reject expiry races.

`last_message` is `null` for a conversation that holds none; the key is always present. The full transcript is deliberately **not** on the list: 50 conversations at 200 messages each would be 10 000 objects per read. Use the messages endpoint below.

Served from the refresher snapshot — no EC roundtrip per request. Standard [list envelope](#list-pagination-and-sorting); sortable on `last_message_at` and `name`.

**Errors:** `503 ec_unsupported`, `503 ec_unavailable`.

#### `GET /api/v1/chats/{address}/messages`

**Auth:** `GUEST`

**Query:** `since_message_id=N` (only messages with `id > N`), `tail=N` (the last N of that window, max `100000`). This selects a tail rather than a page, which is why it is not called `limit`: on the list endpoints `limit` is a window paired with `offset`, and one word meaning two things is a rule a client has to learn twice.

```json
{
  "address": "203.0.113.42:4662",
  "hash": "0123456789abcdef0123456789abcdef",
  "messages": [
    { "id": 90, "direction": "out", "text": "hi",      "sent_at": 1786652700 },
    { "id": 91, "direction": "in",  "text": "thanks!", "sent_at": 1786652714 }
  ],
  "total": 14,
  "last_message_id": 91
}
```

`direction` is `"in"` (from the client) or `"out"` (sent by us — from **any** client: this API, amulegui, or the desktop GUI). `sent_at` is stamped by the core when the message was received or sent, and is `null` only in the reply to a send: `EC_OP_CHAT_SEND` answers with the message id and no timestamp, and the core is the only thing entitled to stamp one. That reply is otherwise the same object shape this endpoint returns, emitted by the same writer, so a client can append it optimistically and reconcile on the next read. `total` counts everything the store holds for this conversation, not the returned window.

**Errors:** `404 not_found` (no such conversation), `400 bad_request` (malformed `{address}` or query), `503 ec_unsupported`, `503 ec_unavailable`.

CAPTCHA entries use the same history cursor and `chat_message` event. A challenge
adds `type: "captcha_challenge"` and `captcha_image` (a base64-encoded BMP) to the
message object. A result adds `type: "captcha_result"` and `captcha_status`: `0`
means accepted, `1` means failed with another attempt allowed, and `2` means no
attempts remain. Ordinary messages omit these fields. The `text` field remains a
readable explanation for clients that do not render CAPTCHA images.

#### `POST /api/v1/chats/{address}/messages`

**Auth:** `ADMIN`

**Body:** `{ "text": "hello" }` — non-empty, at most 1024 bytes.

```sh
curl -s -X POST -H "Authorization: Bearer $TOKEN" -H "Content-Type: application/json" \
  -d '{"text":"hello"}' "http://$HOST/api/v1/chats/203.0.113.42:4662/messages"
```

```json
{ "address": "203.0.113.42:4662", "hash": null,
  "message": { "id": 92, "direction": "out", "text": "hello", "sent_at": null } }
```

To answer a challenge, send its text through this endpoint. A client presenting
a dedicated answer dialog can include `captcha_id`, the challenge message's `id`:

```json
{ "text": "ABCD", "captcha_id": 92 }
```

`captcha_id` must be an integer in `1..4294967295`. If that exact challenge is no
longer pending, the daemon rejects the answer with `409 captcha_expired` without
sending it or reopening a conversation. An unknown hash-addressed conversation
still returns `404 not_found`. After a retryable failure, send another ordinary
message to request a new challenge. Retained challenge images are history, not a
statement that the peer is still awaiting an answer.

The created message stays in the body because the store-assigned `id` is only readable here. It is the same object shape [`GET /chats/{address}/messages`](#get-apiv1chatsaddressmessages) returns, emitted by the same writer, with one difference: `sent_at` is **`null`**, because `EC_OP_CHAT_SEND` answers with the message id and no timestamp. Read the timestamp back from [`GET /chats`](#get-apiv1chats) (as `last_message`), from the per-conversation messages endpoint, or from the `chat_message` SSE event.

A legacy route key can create the conversation if it does not exist, so this doubles as "start a chat with this address". An unknown hash key cannot be dialed without a route and returns `404`; use the route from a chat row or friend record when starting a new legacy conversation.

The hash is the identity used for capable daemons. When a hash row also has an IPv4 route, the API sends that route as a dial hint; it is not used as the conversation key.

Returns `202 Accepted`, not `200`: the core acknowledges that it queued the message on the client connection, not that the client received it. An unreachable client is not an error — the desktop behaves the same, optimistically showing `*** Connecting to Client ***`.

**Errors:** `400 bad_request`, `409 captcha_expired`, `404 not_found` (no client at that address to send to), `503 ec_unsupported`, `503 ec_unavailable`.

#### `DELETE /api/v1/chats/{address}`

**Auth:** `ADMIN`

Closes the conversation: drops it from the core store and resets the client's chat state. A legacy route can be closed immediately after POST, even before the refresher has listed it: unmatched route keys are sent to the daemon directly. Hash keys require a known snapshot session. Hash-addressed mutations require negotiated daemon support; otherwise they answer `503 ec_unsupported`.

**Response:** `204 No Content`.

Closing is **global**, the same way closing a search tab frees the search for every client. A connected amulegui drops its tab on the next poll, and the desktop GUI closes its own; no client is left showing a conversation the core no longer has.

**Errors:** `404 not_found`, `400 bad_request`, `503 ec_unsupported`, `503 ec_unavailable`.

## Error code catalog

Every error code emitted by `/api/v1/*`, sorted by what triggered it. Two codes are emitted with **two different statuses** depending on the cause, so a client that switches on `code` alone must also look at the status for those.

| Code | Status | Meaning |
|------|--------|---------|
| `bad_request` | 400 | Body, query, or path-segment validation failed. Body parse depth-cap rejects also surface here. |
| `amuled_rejected` | 400, 502 | amuled rejected the EC operation and the message carries its reason verbatim (400); or amuled answered but its reply was unusable, e.g. no `search_id` came back from a search or a browse (502). |
| `captcha_expired` | 409 | The challenge identified by `captcha_id` is no longer pending; its answer was not sent. |
| `read_only_field` | 400 | A `PATCH /preferences` tried to **change** a field not settable through the API — currently `files.ffprobe_path` (reserved, always empty), `online_signature.directory` (a daemon-local folder the daemon writes into) and `directories.follow_symlinks` (a daemon-local share-scan policy). Sending the field's current value back unchanged (as a read-modify-write of the whole object does) is accepted, not an error. |
| `request_timeout` | 408 | The request was not completed within the 10 s read timeout. |
| `unauthorized` | 401 | Missing token, bad signature, expired, revoked, or `iat` invariants failed. |
| `invalid_credentials` | 401, 403 | `/auth/login` password didn't match any role (401); or `PATCH /auth/passwords` was given a `current_password` that does not match (403). |
| `forbidden` | 403 | Authenticated as `guest` but the endpoint requires `admin`. |
| `not_found` | 404 | Resource doesn't exist (unknown hash, ECID, graph name, or no such endpoint). |
| `not_readable` | 403 | Per-item code from the [`/share_directories`](#post-apiv1share_directories) bulk envelope: amuled cannot read that path. Only ever appears inside a `results[].error`, never as a whole-response error. |
| `path_not_allowed` | 403 | A folder was pointed outside the roots the daemon lets remote clients use (configured on the daemon; see [`PATCH /preferences`](#patch-apiv1preferences)). Per-item in the [`/share_directories`](#put-apiv1share_directories) envelope; a whole-response error on `PATCH /preferences` (a `directories.*` folder — other fields still apply) and on category create/update (`save_path`). The refused folder's current value is left unchanged. |
| `method_not_allowed` | 405 | Wrong HTTP verb for the route. The response carries an `Allow` header listing the methods this resource does support. |
| `option_not_supported` | 409 | `PATCH /preferences` set an option the connected daemon was built without, or is too old to support. |
| `not_a4af_source` | 409 | The client named on a `POST /downloads/{hash}/a4af` request is not an A4AF source of that download. |
| `partfile_unsupported` | 409 | Verify Local Data, a content download, or shared-file deletion requested on a file that is still an incomplete partfile. |
| `not_shared` | 409 | A comment or rating was posted against a file that is not shared. |
| `not_completed` | 409 | `clear_completed` named a `hash` that is not a completed download. |
| `download_completed` | 409 | DELETE matched a download still completing, or a completed entry without `confirmed_target`; wait for completion and explicitly confirm disk deletion, or clear the completed row to keep its file. |
| `download_hashing` | 409 | DELETE matched a download that is waiting for or in a hash check; retry once the check has finished. |
| `selection_changed` | 409 | The confirmed deletion target changed; refresh and confirm again. |
| `ec_protocol_error` | 502 | The core returned an unexpected deletion acknowledgment; success could not be confirmed. |
| `kad_more_exhausted` | 409 | `POST /search/{id}/more` on a Kad search that can no longer be widened — its 4-reask budget is spent, or it has entered the stopping window Kad begins 20 s before a keyword search ends. Terminal for that search; re-run the query for more. |
| `version_check_unavailable` | 409 | `POST /version/check` cannot run - the daemon has no update-check capability. |
| `payload_too_large` | 413 | Request body exceeds the 1 MiB limit. The connection closes after the response. |
| `range_not_satisfiable` | 416 | A `Range` on [`GET /shared/{hash}/content`](#get-apiv1sharedhashcontent) starts at or past EOF. `Content-Range: bytes */<size>` accompanies the response. |
| `rate_limited` | 429 | The per-IP auth-failure bucket is full, so the address is locked out of every authenticated route. `Retry-After: <seconds>` accompanies it. A client should treat this as the session ending. |
| `version_check_throttled` | 429 | [`POST /version/check`](#post-apiv1versioncheck) arrived inside the daemon's 60 s cooldown. Affects that route only, so a client must not read it as a lost session. |
| `headers_too_large` | 431 | Request headers exceed the 16 KiB limit. The connection closes after the response. |
| `internal_error` | 500 | A server-side failure: a handler failed internally (hash decode, serialization) or threw and was caught by the HTTP layer. The body is generic; details land in the daemon's stderr. |
| `amuled_response_invalid` | 502 | amuled returned an EC payload this endpoint could not decode. |
| `ec_unavailable` | 503 | EC connection not ready yet (cold start, transient amuled restart). |
| `ec_unsupported` | 503 | The connected amuled does not advertise support for this operation, including All search, the chat endpoints and `/known_clients`. |
| `login_disabled` | 503 | `/auth/login` reached but no admin AND no guest password configured. |
| `too_many_streams` | 503 | Too many concurrent SSE streams. `Retry-After` accompanies the response. |
| `file_responses_exhausted` | 503 | Too many concurrent file responses (`[Streaming]/MaxConcurrentFileResponses`, default 6) on [`GET /shared/{hash}/content`](#get-apiv1sharedhashcontent). `Retry-After` accompanies the response. |
| `path_unavailable` | 503 | The shared file's on-disk directory has not yet arrived over EC. Transient; `Retry-After: 5` accompanies the response. |
| `ec_content_unreachable` | 503 | The shared file is not present on the filesystem running amuleapi — a deployment where amuleapi talks to a **remote** amuled. |
| `ec_content_mismatch` | 503 | The file at the resolved path disagrees in size with the shared file the hash names — the same remote-amuled split, resolving to an unrelated local file of the same name. |

`message` is human-readable and may change between releases. Pin on `code`.

## Backward compatibility

**`/api/v1/` is frozen.** The naming rules below hold across the whole surface, the result has been exercised end to end, and from here the additive-only discipline applies: anything that could break a conformant client is deferred to the next version rather than applied in place.

What that means in practice:

- **Fields are not renamed or removed.** A name that later reads wrong stays until the next version.
- **Response shapes do not change** in any way a conformant client can observe. A field keeps its type and its meaning.
- **Enum values are not renamed or removed.** New ones may be added, so a client **MUST** tolerate a token it does not recognise.
- **New endpoints, parameters and fields** may be added at any time. Clients **MUST ignore unknown fields**, and must not depend on field order or on a field's absence.

A client that follows those rules keeps working across every `/api/v1/` release. One that pins on field order, rejects unknown fields or unrecognised enum tokens, or depends on a field being absent, is not conformant and is owed nothing by this document.

Corrections that cannot be made additively wait for `/api/v2/`. There is no alias window and no deprecation period inside a version, which is what makes the guarantee worth having.

`POST /api/v1/auth/login` returns no token in the response body unless `?include_token=true` is given. That is the frozen shape.

## GET /metrics

Optional Prometheus text 0.0.4 exposition, outside the `/api/v1` namespace. `BasePath` applies as for the API. `GET` and `HEAD` are supported; other methods return 405.

Metrics are off by default. To turn them on, set `[Metrics]/Enabled=1` and a dedicated `[Metrics]/Token` of 32-256 characters from the RFC 6750 bearer-token alphabet. While metrics are off, `/metrics` returns 404, also when a static frontend is served. If `Enabled=1` and the token is empty or malformed, amuleapi logs a warning without the token, keeps metrics off and starts normally. This is a setting of amuleapi only, not an EC capability.

Send `Authorization: Bearer <token>`. JWTs and session cookies are not accepted. A missing or wrong token returns 401 with `WWW-Authenticate: Bearer realm="metrics"`. A separate limiter, per socket peer address, locks metrics out after 30 failures in 60 seconds for 300 seconds and returns 429 with `Retry-After`. `[Metrics]/FailureThreshold`, `FailureWindowSeconds` and `LockoutSeconds` change these limits (positive integers). This limiter and the API's JWT limiter do not affect each other. Clients behind one proxy share the same metrics limit.

A successful response has `Content-Type: text/plain; version=0.0.4; charset=utf-8` and `Cache-Control: no-store`, no ETag, and never returns 304.

Each scrape reads a compact snapshot that amuleapi publishes after a successful refresh. A scrape makes **no EC requests**, reads no files and does not walk the file or client lists. Labels are bounded: no file names, hashes, addresses, or client or server identifiers. Samples have no explicit timestamps.

| Metric | Type / labels | Meaning |
|---|---|---|
| `amule_build_info` | gauge, `version`, `daemon_version` | amuleapi binary version and daemon version from the EC handshake (empty before the first successful refresh); value 1 |
| `amule_ec_connected` | gauge | Last EC refresh succeeded (0/1) |
| `amule_snapshot_timestamp_seconds` | gauge | Unix time of last successful refresh; absent before the first |
| `amule_network_connected` | gauge, `network="ed2k\|kad"` | Network connection state (0/1) |
| `amule_ed2k_high_id` | gauge | HighID (0/1), only while connected |
| `amule_kad_firewalled` | gauge, `protocol="tcp\|udp"` | Firewall verdict, only when available |
| `amule_transfer_rate_bytes_per_second` | gauge, `direction="upload\|download"`, `kind="data\|overhead"` | Data and additional overhead rates |
| `amule_speed_limit_bytes_per_second` | gauge, `direction` | Configured limit; zero means unlimited |
| `amule_lifetime_transferred_bytes_total` | counter, `direction` | Persisted lifetime bytes from `statistics.dat` |
| `amule_transferred_bytes_total` | counter, `direction` | Exact session bytes; resets on daemon restart |
| `amule_active_uploads` | gauge | Cached clients whose upload state is uploading |
| `amule_active_connections` | gauge | Active daemon connections; omitted on older daemons |
| `amule_uptime_seconds` | gauge | Daemon uptime; omitted on older daemons |
| `amule_cpu_seconds_total` | counter | CPU time (user plus kernel) of the daemon process, all threads included; resets on daemon restart; omitted on older daemons |
| `amule_resident_memory_bytes` | gauge | Physical memory of the daemon process at the last refresh; omitted on older daemons and on platforms that cannot report it |
| `amule_servers` | gauge | Cached server-list size |
| `amule_connected_server_users` | gauge | Users on the connected eD2k server; omitted while disconnected or absent from the server cache |
| `amule_upload_queue_length` | gauge | Waiting upload clients |
| `amule_sources_found` | gauge | Download sources found |
| `amule_shared_files` | gauge | Daemon's shared-file count |
| `amule_banned_clients` | gauge | Banned addresses, not connected clients; an expired ban can stay in the count for up to 20 minutes |
| `amule_downloads` | gauge, `status` | Download rows per status, including completed rows awaiting removal |
| `amule_disk_free_bytes` | gauge, `dir="temp\|incoming"` | Filesystem free space; unknown values omitted |
| `amule_ed2k_network_users`, `amule_ed2k_network_files` | gauge | Totals across the known server list, only while connected |
| `amule_kad_network_users`, `amule_kad_network_files` | gauge | Network estimates, only while connected |
| `amule_kad_network_nodes` | gauge | Local routing-table size, only while connected |
| `amule_kad_indexed` | gauge, `type="sources\|keywords\|notes"` | Locally indexed item counts |
| `amule_kad_index_load` | gauge | Daemon-reported index load, separate from item counts |
| `amule_kad_buddies_served`, `amule_kad_buddies_served_limit` | gauge | Firewalled nodes this node serves as their buddy, and the most it serves at once; only while Kad is connected |
| `amule_kad_buddy_pending_offers` | gauge | Buddy offers whose node has not connected yet |
| `amule_kad_buddy_requests_total` | counter, `result="offered\|refused_firewalled\|refused_full\|refused_conflict\|refused_same_ip\|rate_limited"` | Buddy requests from firewalled nodes, by result |
| `amule_kad_buddy_natt_requests_total` | counter | Buddy requests that set a NAT-T bit in their connect options |
| `amule_kad_buddy_offers_unused_total` | counter, `reason="expired\|superseded\|duplicate\|evicted"` | Offers whose node did not become a buddy |
| `amule_kad_buddy_served_events_total` | counter, `event="started\|released_extra\|ended\|timed_out"` | Changes to the served buddies; `timed_out` is part of `ended` |
| `amule_kad_buddy_served_seconds_total` | counter | Time spent serving buddies, summed over them |
| `amule_kad_buddy_relays_total`, `amule_kad_buddy_relayed_bytes_total` | counter, `kind="callback\|reask"` | Packets and bytes relayed to served buddies |
| `amule_kad_buddy_relay_drops_total` | counter, `kind`, `reason="no_buddy\|mismatched\|rate_limited\|malformed\|over_budget"` | Packets for a served buddy that were not relayed; callbacks have no `malformed`, reasks no `rate_limited` |
| `amule_kad_buddy_peak_relayed_bytes_per_minute` | gauge | Most bytes relayed to one served buddy in one minute, since start |
| `amule_kad_buddy_peak_callback_requests_per_minute` | gauge | Most callback requests from one client in one minute, since start |
| `amule_kad_buddy_searches_total` | counter | Searches for a buddy of this node's own |
| `amule_kad_buddy_searches_held_total` | counter | Due searches for a buddy of this node's own held because it shared no file |
| `amule_kad_buddy_own_requests_total` | counter, `result="sent\|skipped\|offered"` | Buddy requests sent, skipped for the one-hour cooldown, and offers received |
| `amule_kad_buddy_own_connections_total` | counter, `result="attempted\|failed"` | Connections to an offered buddy |
| `amule_kad_buddy_own_events_total` | counter, `event="started\|ended\|timed_out"` | Changes to this node's own buddy |
| `amule_kad_buddy_own_received_total` | counter, `kind="callback\|reask"` | Packets this node's buddy relayed to it |
| `amule_kad_buddy_own_rendezvous_total` | counter, `result="received\|malformed\|no_shared_transport\|accepted\|connected"` | Rendezvous this node's buddy forwarded to it, as `buddy.own.rendezvous` |
| `amule_kad_buddy_own_requested_rendezvous_total` | counter, `result="started\|sent\|punched\|fallback_dials\|connected\|timed_out\|no_rendezvous\|failed"` | Rendezvous this node asked a Kad source's buddy for, as `buddy.own.requested_rendezvous` |
| `amule_natt_direct_served_total` | counter, `result="received\|no_shared_transport\|accepted\|connected"` | Direct NAT-T requests (`0x95` with a NAT-T bit) this node served, as `natt.direct.served` |
| `amule_natt_direct_requested_total` | counter, `result="started\|punched\|fallback_dials\|connected\|timed_out\|failed"` | Direct NAT-T requests this node sent Kad type 6 sources, as `natt.direct.requested` |
| `amule_natt_direct_requests_sent_total` | counter | `OP_DIRECTCALLBACKREQ` datagrams sent for those attempts, as `natt.direct.requested.sent` |
| `amule_kad_buddy_own_seconds_total` | counter, `state="needed\|missing\|connected"` | Time a buddy was needed, the part of it without one, and the time with one |

The `kad_buddy` counters come from the daemon whatever the Kad state, and reset when it restarts. They describe both roles: an open node serves firewalled nodes, and a firewalled node needs a buddy of its own, so on a given node one side usually stays at zero.

Download status labels are `downloading`, `waiting`, `hashing`, `erroneous`, `insufficient_disk`, `paused`, `allocating`, `stopped`, `completing`, `completed` and `unknown`. Every status appears, also with a zero count; a status amuleapi does not know counts as `unknown`. An older daemon that does not send a value gets no series for it, while a real zero stays zero. Lifetime counters can go down after a statistics reset or a profile change; `rate()` handles such resets.

Before the first successful refresh, the output holds only `amule_build_info` and `amule_ec_connected 0`. After a failed refresh it also keeps the last snapshot timestamp, but leaves out all daemon measurements. A statistics, file-update or preferences request answered with `EC_OP_FAILED` counts as a failed refresh, even if the EC connection stays open. These responses are still HTTP 200: Prometheus `up` shows the health of the scrape, while `amule_ec_connected` and `time() - amule_snapshot_timestamp_seconds` show the health and age of the refresh. A refresh that hangs keeps the last published state, so monitor the age as well as the connection. When the EC connection drops, amuleapi exits as before, and the scrape itself fails.

`amule_cpu_seconds_total` and `amule_resident_memory_bytes` come from the process that amuleapi connects to, so they work when amuleapi runs on another host. With the monolithic `amule` they include the GUI. They exclude the `amule-media-probe` helper, which is a separate process. Use `rate(amule_cpu_seconds_total[5m])` for CPU use, where 1 means one full core. Resident memory is a sample, so it misses a spike between two refreshes. It includes file-backed pages and is measured differently per operating system (Linux and macOS resident size, Windows working set), so compare trends on one platform, not values across platforms.

Per-file labels, OpenMetrics negotiation and OTLP push are not in scope. See the [quickstart](../QUICKSTART-AMULEAPI.md#prometheus-metrics) for Prometheus and OpenTelemetry Collector configuration, and for a [Grafana dashboard](grafana-dashboard.json) built on these metrics.
