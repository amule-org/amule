# amuleapi — quick start

amuleapi gives aMule a Web UI and an HTTP interface: a JSON REST API and a
live event stream, so other programs can drive a running `amuled`. It connects
to amuled the same way `amulecmd` does and listens on its own port.

Endpoint details are in [`docs/api/REFERENCE.md`](api/REFERENCE.md), and the
event stream in [`docs/api/EVENTS.md`](api/EVENTS.md).

## Contents

- [Getting started](#getting-started)
  - [Let aMule start it](#let-amule-start-it)
  - [Running it yourself](#running-it-yourself)
  - [Open the Web UI](#open-the-web-ui)
  - [Checking it works](#checking-it-works)
- [Passwords](#passwords)
- [Reaching it from another machine](#reaching-it-from-another-machine)
  - [On your home network](#on-your-home-network)
  - [Through an SSH tunnel](#through-an-ssh-tunnel)
  - [Through a reverse proxy](#through-a-reverse-proxy)
  - [Sharing a hostname with other apps](#sharing-a-hostname-with-other-apps)
- [Other ways to sign in](#other-ways-to-sign-in)
  - [Passwordless access from trusted addresses](#passwordless-access-from-trusted-addresses)
    - [Signing in on the same machine](#signing-in-on-the-same-machine)
  - [Signing in at the proxy](#signing-in-at-the-proxy)
- [Settings and files](#settings-and-files)
  - [Files](#files)
  - [`amuleapi.conf`](#amuleapiconf)
  - [Web frontend](#web-frontend)
  - [Changing download folders](#changing-download-folders)
- [Using the API](#using-the-api)
  - [What you get](#what-you-get)
  - [CORS](#cors)
- [Prometheus metrics](#prometheus-metrics)
  - [Grafana dashboard](#grafana-dashboard)

## Getting started

### Let aMule start it

The simplest setup, and the safest: aMule launches amuleapi for you and
hands it a one-off login token, so amuleapi never needs a copy of your EC
password.

In the GUI, open *Preferences → Remote Controls*:

1. Tick **Accept external connections** and set its password, if you have not
   done so yet. amuleapi needs it to talk to aMule.
2. Tick **Run amuleapi (REST API) on startup** and set the listening interface,
   HTTP port and admin password.
3. Restart aMule.

amuleapi now starts and stops with aMule. A remote amulegui can change the same
settings over EC.

Headless, with no GUI: stop amuled (it rewrites `amule.conf` when it exits),
add this to `amule.conf`, and set a password:

```ini
[AmuleApi]
Enabled=1
BindAddress=127.0.0.1
HttpPort=4713
```

```sh
amuleapi --set-admin-pass-stdin
```

The password command writes its file and exits. It needs no path, because
amuleapi looks in the same place amuled does. Start amuled and amuleapi
comes up with it.

When aMule starts amuleapi, the listening address and port come from these
settings, not from `amuleapi.conf`.

### Running it yourself

If you start amuleapi by hand, give it amuled's EC password once:

```sh
amuleapi --set-ec-pass-stdin
```

It asks for the password without echoing it, stores its MD5 digest as
`[EC]/PasswordMD5` in `amuleapi.conf`, and exits. Then just run `amuleapi`.
You can also copy `[EC]/PasswordMD5` from `remote.conf`, the file amulecmd and
amulegui use: the key means the same in both files. The digest logs in to
amuled just like the password, so keep the file private.

An older `amuleapi.conf` with a plaintext `[EC]/Password` is changed to
`[EC]/PasswordMD5` when amuleapi loads it. If it can't be saved, for example
in a read-only directory, the digest is used for that run only. amuleapi refuses
to start if both keys are nonempty; `--set-ec-pass-stdin` repairs that.

There is no `--password` option. A password on the command line stays visible
through `ps` for as long as amuleapi runs, and ends up in shell history, unit
files and wrapper scripts. amuleapi uses the token when aMule starts it, and
`amuleapi.conf` when you start it yourself.

`--host` and `--port` point at amuled (default `127.0.0.1:4712`). amuleapi's
own HTTP port is separate — `4713` by default, and that is the one REST
clients use.

aMule ships no systemd or launchd units. Wrap the command in your own if you
want one.

### Open the Web UI

On the same machine, open `http://127.0.0.1:4713/` and log in with the admin
password. To use it from another device, see
[Reaching it from another machine](#reaching-it-from-another-machine).

If the page answers 404, amuleapi did not find the Web UI files: see
[Web frontend](#web-frontend).

### Checking it works

To test the API from a terminal:

```sh
# Is it up? /health is the probe: no login, and it answers from amuleapi's own
# state without waiting on amuled, so it stays fast even when the daemon is
# busy. The body also tells you whether the link to amuled is up.
curl -s http://127.0.0.1:4713/api/v1/health

# Log in, then use the token.
TOKEN=$(curl -s -X POST "http://127.0.0.1:4713/api/v1/auth/login?include_token=true" \
    -H 'Content-Type: application/json' \
    -d '{"password":"mySecret123"}' | jq -r .token)

curl -s -H "Authorization: Bearer $TOKEN" http://127.0.0.1:4713/api/v1/status

# Which versions are these? /version answers without a login too, but it only
# reports the daemon's update-availability to a caller that has one.
curl -s -H "Authorization: Bearer $TOKEN" http://127.0.0.1:4713/api/v1/version
```

Browsers should call `/auth/login` *without* `?include_token=true` — they get a
cookie instead, which keeps the token out of reach of page scripts.

## Passwords

Two roles: **admin** (full control) and **guest** (read-only, off unless you
give it a password). Set them from the preferences panel, or:

```sh
amuleapi --set-admin-pass-stdin
amuleapi --set-guest-pass-stdin
```

Each command asks for the new password twice without echoing it. A script can
pipe it in instead, with no confirmation:

```sh
printf '%s\n' "$PW" | amuleapi --set-admin-pass-stdin
```

An empty guest password turns guest access off; EOF or failed input leaves it
unchanged. Passwords are stored so they cannot be read back, only replaced.
That is why the preference fields open blank, and why leaving one empty keeps
the current password. Changes apply at the next login, with no restart.

**An admin can do anything aMule can**, including asking amuled to fetch a server
list from a URL. Treat the admin password like the password to the machine.

**Guest is read-only, not a sandbox.** A guest can see the daemon's incoming,
temp and shared folder paths, this node's user hash, and the raw amuled log
with the peer addresses and filenames in it. Give a guest password only to
someone you would give read access to the machine.

If amuleapi runs on a different machine from aMule, set its password there:
the preferences panel only writes the file on aMule's own host.

## Reaching it from another machine

By default amuleapi listens on `127.0.0.1`, so only the same machine can reach
it. Keep it that way unless you need more. To connect from elsewhere, choose one
of these:

| You want to connect from          | Use                                                    |
| --------------------------------- | ------------------------------------------------------ |
| Devices on your home network      | [A LAN address](#on-your-home-network)                 |
| A computer that has SSH access    | [An SSH tunnel](#through-an-ssh-tunnel)                |
| Anywhere on the Internet          | [A reverse proxy with HTTPS](#through-a-reverse-proxy) |

### On your home network

Set an admin password, then set the listening interface to the machine's LAN
address, such as `192.168.1.10`, or to `0.0.0.0` for all interfaces, which also
keeps `127.0.0.1` working. amuleapi refuses to start on a non-loopback address
until a password is set.

- If aMule starts amuleapi, use *Preferences → Remote Controls*, or
  `BindAddress` under `[AmuleApi]` in `amule.conf`, and restart aMule.
- If you start it yourself, use `BindAddress` under `[Server]` in
  `amuleapi.conf`, and restart amuleapi.

Then open `http://192.168.1.10:4713/` on the other device. If it does not load,
check that the machine's firewall allows TCP port 4713.

**Do this only on a network you trust, and never forward this port on your
router.** The connection is not encrypted, and amuleapi starts a thread for each
event stream listener, so it is not built to face the Internet directly.

### Through an SSH tunnel

If you can log in to the machine over SSH, a tunnel encrypts the connection with
no domain name and no certificate. Keep the listening interface on `127.0.0.1`
and run this on your own computer:

```sh
ssh -N -L 4713:127.0.0.1:4713 you@your-amule-box
```

Then open `http://127.0.0.1:4713/` on your own computer.

### Through a reverse proxy

Keep the listening interface on `127.0.0.1` and put a reverse proxy in front.
The proxy holds the certificate and speaks HTTPS to the outside world; amuleapi
stays on loopback, where nothing else can reach it.

You need a domain name that points at the machine, with ports 80 and 443
reachable. That is how the certificate authority checks you own the name.

With [Caddy](https://caddyserver.com) that is the entire config file, and the
certificate is obtained and renewed for you:

```caddy
api.example.com {
    reverse_proxy 127.0.0.1:4713
}
```

nginx needs a little more, and `proxy_http_version 1.1` is not optional — the
default breaks the event stream:

```nginx
server {
    listen 443 ssl;
    server_name api.example.com;

    ssl_certificate     /etc/letsencrypt/live/api.example.com/fullchain.pem;
    ssl_certificate_key /etc/letsencrypt/live/api.example.com/privkey.pem;

    location / {
        proxy_pass http://127.0.0.1:4713;
        proxy_http_version 1.1;
        proxy_set_header X-Forwarded-Host $http_host;
        proxy_set_header X-Real-IP $remote_addr;
    }
}
```

nginx sends amuleapi its own address as `Host`, so `X-Forwarded-Host` passes the
name the browser used. amuleapi needs it to recognise a browser's own writes
when the browser does not send `Sec-Fetch-Site`.

`certbot --nginx` will get you those two certificate files.

Event streams need no extra buffering or timeout settings: amuleapi already
sends the header that turns nginx buffering off, and its 15-second heartbeat
keeps idle connections from being dropped. File downloads from
`/shared/{hash}/content` send the same header, so nginx streams them straight
through instead of spooling a gigabyte to its own disk first. A proxy that
ignores `X-Accel-Buffering` wants `proxy_buffering off;` in that location.

### Sharing a hostname with other apps

To serve amuleapi under a path, such as `https://home.example.com/amule/`, set
the path in `amuleapi.conf`:

```ini
[Server]
BasePath=/amule
```

Then forward that path to amuleapi. With Caddy:

```caddy
home.example.com {
    redir /amule /amule/
    reverse_proxy /amule/* 127.0.0.1:4713
}
```

With nginx, inside your existing `server` block:

```nginx
location /amule/ {
    proxy_pass http://127.0.0.1:4713;
    proxy_http_version 1.1;
    proxy_set_header X-Forwarded-Host $http_host;
    proxy_set_header X-Real-IP $remote_addr;
}
```

amuleapi accepts requests with the prefix and without it, so a proxy that
strips the prefix (Caddy's `handle_path`, or nginx's `proxy_pass` with a
trailing `/`) works too. No cookie or header rewriting is needed.

## Other ways to sign in

amuleapi can skip its password form in two cases: for devices you list by
address, and for users a reverse proxy has already signed in. Both are off by
default, and password login keeps working.

### Passwordless access from trusted addresses

Suppose amuleapi listens on `192.168.1.10:4713` and you want to sign in
automatically from a trusted computer at `192.168.1.20`. Add the client's
address to `amuleapi.conf` and restart amuleapi.

```ini
[Auth]
AuthBypassAllowlist=192.168.1.20
```

**Anyone connecting from a listed address can read shared files and delete
completed files.** This includes other users of the listed computer.

`AuthBypassAllowlist` takes IPv4 and IPv6 addresses and networks, separated by
commas, e.g. `192.0.2.15,2001:db8:42::/64`. Use `192.0.2.0/24` for the network
and `192.0.2.15` for one machine. An empty list, the default, turns the feature
off. amuleapi refuses to start if an entry is invalid, a network has host bits
set or the prefix is `/0`.

List individual devices where possible. **Do not list a proxy, router or
container gateway, even as part of a subnet.** In Docker, amuleapi may see
the same gateway address (such as `172.17.0.1`) for several clients.
Listing that address can give all of them admin access.

Open the UI by IP address or `localhost`. To use a hostname, set
`AuthBypassHost=amule.example.com` to match the browser's `Host` header,
including any non-default port. The comparison ignores case. The client
still has to be on the list each time it uses the session.
The listener, EC login and password requirement for non-loopback binds
stay the same.

The Web UI gets a session cookie automatically. For address sessions it hides
the sign-out button because a listed client can immediately start another session.
If the session ends, the UI tries to sign in again once. To revoke access,
remove the address or clear `AuthBypassAllowlist` and restart amuleapi.

A valid guest session stays guest, but a listed client can start an admin
session simply by omitting the guest cookie.

With a nonempty list, amuleapi logs a warning at startup and sends
`frame-ancestors 'self'`. Dashboards on other origins cannot embed the Web UI.

Scripts can request a token without sending a password. Use it on subsequent
requests, including the event stream.

```sh
API=http://192.168.1.10:4713/api/v1
TOKEN=$(curl -fsS "$API/auth/session?include_token=true" | jq -er .token)
curl -fsS -H "Authorization: Bearer $TOKEN" "$API/status"
```

#### Signing in on the same machine

For direct access through `localhost`, list the loopback addresses you use
and explicitly allow local connections.

```ini
[Auth]
AuthBypassAllowlist=127.0.0.1,::1
AuthBypassAllowLoopback=1
```

**Do not enable this switch if a reverse proxy runs on the same machine.**
Anyone connecting through a local proxy or SSH tunnel can appear local and
get admin access. SSH tunnels and TCP proxies send no forwarding headers, so the
[header check](api/REFERENCE.md#address-based-authentication-bypass) cannot
detect them. Use [proxy sign-in](#signing-in-at-the-proxy) for a reverse
proxy. amuleapi refuses to start with `AuthBypassAllowLoopback=1` if
`ProxyAuthTrustedAddresses` contains any loopback address.

The switch alone grants no access. By default, amuleapi refuses to start
if the list includes any part of `127.0.0.0/8` or `::1`, even within a wider
network. A connection from the server's own LAN address to that same
address also requires the switch and a matching entry.

### Signing in at the proxy

If the proxy already asks users to sign in (nginx basic auth, or a single
sign-on service such as Authelia, Authentik or oauth2-proxy), amuleapi can take
the user name from a header the proxy sets and skip its own login form:

```ini
[Auth]
ProxyAuthHeader=Remote-User
ProxyAuthTrustedAddresses=127.0.0.1,::1
ProxyAuthRole=admin
ProxyAuthLogoutUrl=https://auth.example.com/logout
```

amuleapi reads the header only on connections from an address in
`ProxyAuthTrustedAddresses`, so list the proxy and nothing else. If the proxy
runs on another host or in another container, list that address. amuleapi
refuses to start when the header is set and the list is empty. Every user the
proxy lets in gets `ProxyAuthRole`. `ProxyAuthLogoutUrl` is optional: when it is
set, the Web UI sign-out goes there. Without it, sign-out ends the amuleapi
session, and the next page load starts a new one from the header. When a
session ends on its own, for example after 24 hours, the Web UI asks for a new
one before it shows the password form.

**The proxy must replace the header on every request.** If it passes on a
header the browser sent, anyone can sign in as anyone. nginx's
`proxy_set_header` replaces it, as in the examples below. Password login keeps
working, and a session started from the header ends as soon as a request
arrives without the same user name.

nginx basic auth:

```nginx
location / {
    auth_basic           "aMule";
    auth_basic_user_file /etc/nginx/amule.htpasswd;

    proxy_pass http://127.0.0.1:4713;
    proxy_http_version 1.1;
    proxy_set_header X-Forwarded-Host $http_host;
    proxy_set_header X-Real-IP $remote_addr;
    proxy_set_header Remote-User $remote_user;
}
```

nginx with a forward-auth service (`auth_request`), shown for Authelia on port
9091. Other services differ in the URL and the name of the header they return:

```nginx
location / {
    auth_request /internal/auth;
    auth_request_set $auth_user $upstream_http_remote_user;
    error_page 401 =302 https://auth.example.com/?rd=$scheme://$http_host$request_uri;

    proxy_pass http://127.0.0.1:4713;
    proxy_http_version 1.1;
    proxy_set_header X-Forwarded-Host $http_host;
    proxy_set_header X-Real-IP $remote_addr;
    proxy_set_header Remote-User $auth_user;
}

location = /internal/auth {
    internal;
    proxy_pass http://127.0.0.1:9091/api/authz/auth-request;
    proxy_pass_request_body off;
    proxy_set_header Content-Length "";
    proxy_set_header X-Original-Method $request_method;
    proxy_set_header X-Original-URL $scheme://$http_host$request_uri;
}
```

amuleapi has no TLS listener of its own. If the proxy runs on another machine
and you want the link between the two authenticated with client certificates,
put a TLS sidecar such as ghostunnel or stunnel in front of amuleapi and trust
the sidecar's address.

**With `AuthBypassAllowlist` in use:** amuleapi sees the proxy's address,
regardless of `X-Forwarded-For`, and a request with a recognized forwarding
header cannot start or use an address session. Password and proxy sign-in still
work. An address cannot appear in both `AuthBypassAllowlist` and
`ProxyAuthTrustedAddresses` while both features are active.

## Settings and files

### Files

amuleapi keeps its files beside amuled's, in the same folder:

| Platform | Folder                                 |
| -------- | -------------------------------------- |
| Linux    | `~/.aMule/`                            |
| macOS    | `~/Library/Application Support/aMule/` |
| Windows  | `%APPDATA%\aMule\`                     |

Use `--config-dir` to point somewhere else.

| File                  | What it is                                                          |
| --------------------- | ------------------------------------------------------------------- |
| `amuleapi.conf`       | Settings — see [below](#amuleapiconf).                              |
| `amuleapi-passwords`  | The admin and guest passwords.                                      |
| `amuleapi-jwt-secret` | Signs login tokens. Delete it to sign everyone out.                 |
| `amuleapi-ec-token`   | The one-off login token, when aMule starts amuleapi. Lasts seconds. |
| `amuleapi.log`        | A copy of the console output. `--no-log-file` turns it off.         |

All are readable only by you.

### `amuleapi.conf`

Created with sensible defaults on first run. Your edits and comments survive
restarts. Restart amuleapi to apply a change.

```ini
[Server]
BindAddress=127.0.0.1     ; who can reach the API
Port=4713                 ; amuleapi's own HTTP port
AllowCORS=0               ; see CORS below
CorsOriginAllowlist=      ; origins allowed to log in cross-origin
StaticRoot=               ; folder to serve a web frontend from
BasePath=                 ; path prefix behind a proxy, e.g. /amule

[EC]
Host=127.0.0.1            ; where amuled is
Port=4712
PasswordMD5=              ; EC digest; set with --set-ec-pass-stdin

[Auth]
LoginFailureWindowSeconds=60
LoginFailureThreshold=5   ; this many bad logins...
LoginLockoutSeconds=300   ; ...locks that address out for this long
TokenFailureWindowSeconds=60
TokenFailureThreshold=30  ; same, for rejected tokens on any other endpoint
TokenLockoutSeconds=300
AuthBypassAllowlist=      ; comma-separated IPs or CIDRs, empty to disable
AuthBypassAllowLoopback=0 ; permit listed addresses on the same machine
AuthBypassHost=           ; optional named Host, including non-default port
ProxyAuthHeader=          ; user header from a signed-in proxy, e.g. Remote-User
ProxyAuthTrustedAddresses= ; the proxy's addresses, e.g. 127.0.0.1,::1
ProxyAuthRole=admin       ; role for every user the proxy lets in
ProxyAuthLogoutUrl=       ; where the Web UI sign-out goes

[Streaming]
EventBusRingCapacity=16384     ; recent events kept for clients that reconnect
MaxConcurrentFileResponses=6   ; simultaneous downloads from /shared/{hash}/content

[Metrics]                 ; see Prometheus metrics below
Enabled=0
Token=
FailureWindowSeconds=60
FailureThreshold=30
LockoutSeconds=300
```

`--bind`, `--http-port`, `--host`, `--port` and `--config-dir` override the
matching settings for one run. aMule uses them when it starts amuleapi, so
`BindAddress`, both `Port` keys and `Host` only count when you start it yourself.

`MaxConcurrentFileResponses` limits how many clients can download file content
at once. Over the limit, a request gets a `503` that tells the client to retry.
It accepts `1` to `256` and falls back to `6` for anything else. Six suits one
mechanical disk that aMule is already hashing and uploading from. Raise it on an
SSD with several devices in the house; lower it on a Pi that downloads to the
same USB disk it serves from. The limit is for the whole machine, not per
client, because behind a reverse proxy every request comes from one address.

### Web frontend

The Web UI is a folder of static files, `amuleapi-static`, that amuleapi serves
at `/`. Leave `StaticRoot` empty and amuleapi looks for the folder inside the
macOS `.app` bundle, next to its own executable, at the path set at build time,
and in the platform's shared-data directory. Packages and the Linux static
tarball need no configuration. If amuleapi finds no folder, `/` answers 404 and
the REST API still works.

In the static tarball, keep the three binaries and `amuleapi-static/` together
and do not rename them. amuleapi looks in the directory that holds its binary,
not the one you run it from.

To serve the Web UI from a location of your own, or to keep a modified copy
separate from the installed one, copy the folder somewhere readable and point
`StaticRoot` at it:

```ini
[Server]
StaticRoot=/opt/amule/amuleapi-static
```

Copy the whole folder and keep its layout. The page loads its stylesheet,
modules, translations and images by relative path, so it breaks if you move or
rename a file.

### Changing download folders

The API can only point the incoming, temporary and shared folders, and a
category's `save_path`, at folders under a list that the daemon keeps in
`allowed-remote-dirs.dat`. The file is in the [config folder](#files), with one
absolute path per line.

The list is **empty by default**, so every such change is refused with
`403 path_not_allowed`. In the aMule GUI, edit the list under *Preferences →
Remote Controls*, **Folders remote clients may use**. On a daemon-only install,
such as a container or the Android port, add the folders to the file and restart
amuled. `GET /preferences` reports the current list as
the read-only `directories.allowed_remote_roots`.

The online-signature folder can only be changed on the daemon: a `PATCH` that
would change it answers `400 read_only_field` (sending the current value back is
accepted). The reserved `files.ffprobe_path` behaves the same way.

## Using the API

### What you get

Everything under `/api/v1/`, with full details in
[`docs/api/REFERENCE.md`](api/REFERENCE.md):

- **Downloads** — the queue: add, pause, cancel, clear completed, plus
  comments, filenames and alternate sources.
- **Shared files** — list, verify, and the shared folders.
- **Clients** — who you are connected to, and browsing their shared files.
- **Servers** — the ed2k server list, connecting, and refreshing it.
- **Network** — connect and disconnect ed2k and Kad.
- **Search** — start a search, read results, download one.
- **Categories**, **preferences**, **logs** and **statistics**.

Lists take `limit`, `offset`, `sort`, `order` and `after` (a keyset anchor for
paging). `limit` defaults to 100, so a list request returns the first page
unless it asks for more — see [`docs/api/REFERENCE.md`](api/REFERENCE.md). Bulk
actions report each item's outcome separately rather than one overall result.

`GET /api/v1/events` streams changes as they happen and can resume where it
left off after a dropped connection — see
[`docs/api/EVENTS.md`](api/EVENTS.md).

### CORS

Off by default, so only pages served from the same origin can call the API.
To allow others:

```ini
[Server]
AllowCORS=1
CorsOriginAllowlist=https://your-app.example.com, http://localhost:5173
```

The allowlist is comma-separated and matched exactly against the browser's
`Origin`: scheme, host and port, no path and no wildcards. So
`https://example.com` does not cover `https://www.example.com`, and two ports
on one host are two entries.

**List the origins you actually use.** Leaving the allowlist empty still
accepts any origin, but only for anonymous requests: a cross-origin page
cannot then send the session cookie or a bearer token, because amuleapi
withholds `Access-Control-Allow-Credentials` on that path. Otherwise any site
your browser visits could call the API as you. A web frontend that logs in
needs its origin listed.

## Prometheus metrics

Metrics default to disabled in amuleapi. Configure the dedicated read-only endpoint
by generating a random token (for example, `openssl rand -hex 32`), adding it to
`amuleapi.conf`, and restarting amuleapi:

```ini
[Metrics]
Enabled=1
Token=REPLACE_WITH_YOUR_RANDOM_64_CHARACTER_HEX_TOKEN
```

Without a token, amuleapi starts normally and `/metrics` returns 404; no metrics
aggregation runs. Set `Enabled=1` with a valid token to opt in; `Enabled=0` disables
metrics even with a token. With `Enabled=1`, an empty or malformed token logs a
warning and leaves metrics off while the API starts normally.
This setting is local to amuleapi: other EC clients do not request or enable metrics.

An active endpoint requires a 32–256 character bearer token. Keep the config and
the scraper's token file private. This credential only grants access to metrics;
API session cookies and JWTs cannot authenticate a scrape. Rotation requires
changing the configuration and restarting amuleapi. The independent authentication
limiter defaults to 30 failures per 60 seconds and a 300 second lockout; configure
`FailureThreshold`, `FailureWindowSeconds`, and `LockoutSeconds` under `[Metrics]`
with positive integer values to change these limits. Remote scrapes should use the
same TLS reverse proxy as the API.

Prometheus configuration (the credentials file contains just the token):

```yaml
scrape_configs:
  - job_name: amule
    scrape_interval: 15s
    metrics_path: /metrics
    authorization:
      type: Bearer
      credentials_file: /etc/prometheus/secrets/amule-metrics-token
    static_configs:
      - targets: ['127.0.0.1:4713']
```

For an OpenTelemetry Collector distribution with the Prometheus receiver:

```yaml
receivers:
  prometheus:
    config:
      scrape_configs:
        - job_name: amule
          scrape_interval: 15s
          authorization:
            credentials_file: /etc/otelcol/secrets/amule-metrics-token
          static_configs:
            - targets: ['127.0.0.1:4713']
```

Add this receiver to the Collector's existing metrics pipeline. When using
`[Server]/BasePath=/amule`, set `metrics_path: /amule/metrics` in either scraper.
The endpoint emits Prometheus text 0.0.4; native OpenMetrics negotiation and OTLP
push are outside this endpoint's scope. See the [metrics contract](api/REFERENCE.md#get-metrics)
for the available measurements and failure behavior.

### Grafana dashboard

[`api/grafana-dashboard.json`](api/grafana-dashboard.json) is a ready-made Grafana
dashboard for these metrics. To use it:

1. In Grafana, open **Dashboards > New > Import** and upload the file.
2. Pick your Prometheus data source in the **Data source** list at the top.
3. **Job** lists the scrape jobs that collect amuleapi metrics; pick yours if you
   have more than one. **Instance** defaults to all.

The dashboard shows connection status, CPU and memory use, transfer rates and totals, downloads by
status, clients and queues, free disk space, and eD2k and Kad network figures.
Values the daemon does not report show as "No data", not as 0.
