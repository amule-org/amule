// Copyright (c) 2026 aMule Team
// SPDX-License-Identifier: GPL-2.0-or-later
// Linux integration fixture: while the file in AMULE_TEST_APPLY_GATE exists, hold the next thread
// that write-locks a shared mutex. It takes the file as "<gate>.held" and waits for its removal.
#include <cstdio>
#include <cstdlib>
#include <dlfcn.h>
#include <pthread.h>
#include <string>
#include <unistd.h>

extern "C" int pthread_rwlock_wrlock(pthread_rwlock_t *lock)
{
	using Lock = int (*)(pthread_rwlock_t *);
	static auto realLock = reinterpret_cast<Lock>(dlsym(RTLD_NEXT, "pthread_rwlock_wrlock"));
	if (const char *gate = std::getenv("AMULE_TEST_APPLY_GATE")) {
		const std::string held = std::string(gate) + ".held";
		if (std::rename(gate, held.c_str()) == 0) {
			// The bound also permits cleanup if the parent test crashes.
			for (unsigned tick = 0; tick < 3000 && access(held.c_str(), F_OK) == 0; ++tick) {
				usleep(10000);
			}
		}
	}
	return realLock(lock);
}
