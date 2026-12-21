#!/bin/bash
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
#
# own_network.sh <command...>: runs it in its own network namespace, with one private IPv4 and a
# default route. Needs unprivileged user namespaces and iproute2, not root.
exec unshare --map-root-user --net bash -c '
	ip link set lo up &&
	ip link add private0 type dummy &&
	ip address add 10.9.0.7/16 dev private0 &&
	ip link set private0 up &&
	ip route add default dev private0 &&
	exec "$@"' own_network "$@"
