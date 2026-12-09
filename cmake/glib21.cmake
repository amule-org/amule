include (CheckFunctionExists)
include (CheckIncludeFile)
include (CheckIncludeFileCXX)

if (BUILD_MONOLITHIC OR BUILD_DAEMON)
	check_function_exists (fallocate HAVE_FALLOCATE)
	check_function_exists (getrlimit HAVE_GETRLIMIT)
	check_function_exists (setrlimit HAVE_SETRLIMIT)
	check_include_file (fcntl.h HAVE_FCNTL_H)
	check_include_file (sys/resource.h HAVE_SYS_RESOURCE_H)
	check_include_file (sys/statvfs.h HAVE_SYS_STATVFS_H)
	check_function_exists (posix_fallocate HAVE_POSIX_FALLOCATE)
endif()

if (BUILD_DAEMON)
	check_include_file (sys/select.h HAVE_SYS_SELECT_H)
	check_include_file (sys/time.h HAVE_SYS_TIME_H)
	check_include_file (sys/wait.h HAVE_SYS_WAIT_H)
	check_include_file (unistd.h HAVE_UNISTD_H)
endif()

if (BUILD_DAEMON)
	check_include_file (sys/types.h HAVE_SYS_TYPES_H)
endif()

if (BUILD_DAEMON OR NEED_LIB_MULECOMMON)
	include (CheckTypeSize) #Sets also HAVE_SYS_TYPES_H, HAVE_STDINT_H, and HAVE_STDDEF_H
	check_type_size (int INTSIZE)
endif()

if (NEED_LIB_MULEAPPCORE)
	check_include_file (errno.h HAVE_ERRNO_H)
	check_include_file (float.h HAVE_FLOAT_H)
	check_include_file (signal.h HAVE_SIGNAL_H)
	check_include_file (stdarg.h HAVE_STDARG_H)
	check_include_file (stdlib.h HAVE_STDLIB_H)
	check_include_file (string.h HAVE_STRING_H)

	if (HAVE_STDLIB_H)
		set (CMAKE_REQUIRED_INCLUDES stdlib.h)
		check_function_exists (free HAVE_FREE)
		unset (CMAKE_REQUIRED_INCLUDES)
	endif()

	if (HAVE_FREE AND HAVE_FLOAT_H AND HAVE_STDARG_H AND HAVE_STRING_H)
		set (STDC_HEADERS TRUE)
	endif()

	# mmap is a *platform capability*, not an external dependency: everything
	# it needs (sys/mman.h, mmap/munmap, sysconf/_SC_PAGESIZE, sigaction/
	# SA_SIGINFO) lives in libc.  We therefore probe unconditionally and let
	# MMAP_SUPPORTED reflect what the platform can actually do; the runtime
	# MMapEnabled preference (default OFF) decides whether to use it.  The
	# ENABLE_MMAP build switch (default ON) is only an opt-out escape hatch for
	# builds that want no mmap code at all (e.g. sanitizer/embedded).
	if (ENABLE_MMAP)
		check_include_file (sys/mman.h HAVE_SYS_MMAN_H)

		if (HAVE_SYS_MMAN_H)
			check_function_exists (mmap HAVE_MMAP)
			check_function_exists (munmap HAVE_MUNMAP)
			check_function_exists (sigaction HAVE_SIGACTION)

			if (HAVE_MMAP AND HAVE_MUNMAP)
				check_function_exists (sysconf HAVE_SYSCONF)

				if (HAVE_SYSCONF AND STDC_HEADERS)
					if (CMAKE_CROSSCOMPILING)
						# try_run() cannot execute a host binary, so check that the
						# constant exists rather than that sysconf() answers for it.
						include (CheckSymbolExists)
						check_symbol_exists (_SC_PAGESIZE unistd.h HAVE__SC_PAGESIZE_DEFINED)
						if (HAVE__SC_PAGESIZE_DEFINED)
							set (PS_RUN_RESULT 0)
						else()
							set (PS_RUN_RESULT 1)
						endif()
					else()
						try_run (PS_RUN_RESULT PS_COMPILE_RESULT
							${CMAKE_BINARY_DIR}
							${amule_SOURCE_DIR}/cmake/mmap-test.cpp
							RUN_OUTPUT_VARIABLE PS_OUTPUT
							# Not WORKING_DIRECTORY, which needs CMake 3.20.
							ARGS ${CMAKE_BINARY_DIR}
						)
					endif()

					if (PS_RUN_RESULT EQUAL 0)
						message (STATUS "_SC_PAGESIZE found")
						set (HAVE__SC_PAGESIZE TRUE)
					else()
						message (STATUS "_SC_PAGESIZE not defined, mmap support is disabled")
					endif()
				else()
					message (STATUS "sysconf function not found, mmap support is disabled")
				endif()
			else()
				message (STATUS "mmap/munmap not found, mmap support is disabled")
			endif()
		else()
			message (STATUS "sys/mman.h wasn't found, mmap support is disabled")
		endif()

		# Single source of truth for "mmap can be compiled in on this build".
		# Gates the FileArea code path, the preferences checkbox, and the EC
		# advertisement.  The SIGSEGV/SIGBUS recovery handler needs sigaction +
		# SA_SIGINFO, so require it here too.
		if (HAVE_MMAP AND HAVE_MUNMAP AND HAVE_SYSCONF AND HAVE__SC_PAGESIZE AND HAVE_SIGACTION)
			set (MMAP_SUPPORTED TRUE)
			message (STATUS "mmap support available (runtime-toggleable via MMapEnabled)")
		endif()
	endif()
endif()

if (NEED_LIB_MULECOMMON)
	check_include_file_cxx (cxxabi.h HAVE_CXXABI)
	check_include_file (execinfo.h HAVE_EXECINFO)

	# glibc has backtrace() in libc, FreeBSD in libexecinfo.
	if (HAVE_EXECINFO)
		check_function_exists (backtrace HAVE_BACKTRACE_IN_LIBC)

		if (NOT HAVE_BACKTRACE_IN_LIBC)
			find_library (EXECINFO_LIBRARY execinfo)

			if (NOT EXECINFO_LIBRARY)
				message (STATUS "execinfo.h found without backtrace(), backtraces are disabled")
				set (HAVE_EXECINFO FALSE)
			endif()
		endif()
	endif()
	check_include_file (inttypes.h HAVE_INTTYPES_H)

	if (HAVE_INTTYPES_H AND HAVE_SYS_TYPES_H)
		set (TEST_APP "#include <sys/types.h>
			#include <inttypes.h>"
		)

		EXECUTE_PROCESS (COMMAND echo ${TEST_APP}
			COMMAND ${CMAKE_C_COMPILER} -c -xc -
			ERROR_VARIABLE INTTYPES_SYSTYPES_TEST_ERRORS
			WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
		)

		if (INTTYPES_SYSTYPES_TEST_ERRORS)
			set (HAVE_INTTYPES_H FALSE)
		else()
			set (TEST_APP "#include <sys/types.h>
				#include <inttypes.h>
				uintmax_t i = (uintmax_t) -1\;"
			)

			EXECUTE_PROCESS (COMMAND echo ${TEST_APP}
				COMMAND ${CMAKE_C_COMPILER} -c -xc -
				ERROR_VARIABLE INTTYPES_SYSTYPES_UINTMAX_TEST_ERRORS
				WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
			)

			if (NOT INTTYPES_SYSTYPES_UINTMAX_TEST_ERRORS)
				set (HAVE_INTTYPES_H_WITH_UINTMAX TRUE)
			endif()
		endif()
	endif()

	if (HAVE_INTTYPES_H)
		set (TEST_APP "#include <inttypes.h>
			#ifdef PRId32
			char *p = PRId32\;
			#endif"
		)

		EXECUTE_PROCESS (COMMAND echo ${TEST_APP}
			COMMAND ${CMAKE_C_COMPILER} -c -xc -
			ERROR_VARIABLE INTTYPES_BROKEN_PRI_TEST_ERRORS
			WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
		)

		if (INTTYPES_BROKEN_PRI_TEST_ERRORS)
			set (PRI_MACROS_BROKEN TRUE)
		endif()
	endif()

	check_function_exists (strerror_r HAVE_STRERROR_R)

	if (HAVE_STRERROR_R)
		set (TEST_APP "int main ()
			{
				char buf[100]\;
				char x = *strerror_r (0, buf, sizeof buf)\;
			}"
		)

		EXECUTE_PROCESS (COMMAND echo ${TEST_APP}
			COMMAND ${CMAKE_C_COMPILER} -E -xc -
			OUTPUT_VARIABLE STR_ERROR_CHAR_P_OUTPUT
			ERROR_VARIABLE STR_ERROR_CHAR_P_TEST
		)

		if (STR_ERROR_CHAR_P_TEST)
			set (STRERROR_R_CHAR_P TRUE)
			message (STATUS "strerror_r returns char*")
		endif()
	endif()
endif()
