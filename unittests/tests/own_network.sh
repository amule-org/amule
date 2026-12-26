#!/bin/bash
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
#
# own_network.sh <command...>: runs it in its own network namespace, with one private IPv4, a
# default route, and all of TEST-NET-3 (203.0.113.0/24) as local addresses. aMule takes those for
# public ones, so daemons there meet as Internet peers. No DNS answers there, so the host is called
# localhost: a daemon takes the address of its host's name until it learns its own. Needs
# unprivileged user namespaces, iproute2 and hostname, not root.
exec unshare --map-root-user --net --uts bash -c '
	hostname localhost &&
	ip link set lo up &&
	ip link add private0 type dummy &&
	ip address add 10.9.0.7/16 dev private0 &&
	ip link set private0 up &&
	ip route add default dev private0 &&
	ip route add local 203.0.113.0/24 dev lo &&
	exec "$@"' own_network "$@"
