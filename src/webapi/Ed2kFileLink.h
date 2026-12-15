// This file is part of the aMule Project.
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
// Licensed under the GNU General Public License, version 2 or later.

#ifndef WEBAPI_ED2KFILELINK_H
#define WEBAPI_ED2KFILELINK_H

#include <cctype>
#include <cstddef>
#include <string>

namespace webapi
{
//! The MD4 hash of an `ed2k://|file|<name>|<size>|<hash>|/` link, as the 32 lowercase hex
//! characters the snapshot keys files by. False for anything else: another kind of link, a
//! magnet, a size that is not a non-zero decimal number (the daemon refuses such a link as
//! malformed), or a hash that is not 32 hex characters. The scheme and the kind are not case
//! sensitive; a name never holds a `|`, because a link escapes it.
inline bool Ed2kFileLinkHash(const std::string &link, std::string &hash)
{
	static const char prefix[] = "ed2k://|file|";
	const std::size_t prefix_length = sizeof(prefix) - 1;
	if (link.size() < prefix_length) {
		return false;
	}
	for (std::size_t i = 0; i < prefix_length; ++i) {
		if (std::tolower(static_cast<unsigned char>(link[i])) != prefix[i]) {
			return false;
		}
	}
	// <name>|<size>|<hash>|
	const std::size_t name_end = link.find('|', prefix_length);
	if (name_end == std::string::npos) {
		return false;
	}
	const std::size_t size_end = link.find('|', name_end + 1);
	if (size_end == std::string::npos) {
		return false;
	}
	bool nonzero = false;
	for (std::size_t i = name_end + 1; i < size_end; ++i) {
		if (!std::isdigit(static_cast<unsigned char>(link[i]))) {
			return false;
		}
		nonzero = nonzero || link[i] != '0';
	}
	if (!nonzero) {
		return false;
	}
	const std::size_t start = size_end + 1;
	const std::size_t end = link.find('|', start);
	if (end == std::string::npos || end - start != 32) {
		return false;
	}
	std::string found;
	for (std::size_t i = start; i < end; ++i) {
		const unsigned char c = static_cast<unsigned char>(link[i]);
		if (!std::isxdigit(c)) {
			return false;
		}
		found.push_back(static_cast<char>(std::tolower(c)));
	}
	hash = found;
	return true;
}
} // namespace webapi

#endif // WEBAPI_ED2KFILELINK_H
