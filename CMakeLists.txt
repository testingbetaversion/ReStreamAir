cmake_minimum_required(VERSION 3.16)
project(restreamair LANGUAGES C CXX)

# This is the whole build: the C core, the self-test, and the panel executable,
# on macOS, Linux and Windows alike. There is no second build system and no
# other language in the tree. Sources are listed explicitly (never globbed), so
# adding a file is a visible change rather than something a wildcard picks up.

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(MSVC)
    set(RS_WARNINGS /W4)
    # _CRT_SECURE_NO_WARNINGS silences the "use snprintf_s" advice; the NONSTDC
    # one silences the same advice for the POSIX spellings (strdup, _access and
    # friends) that the tree uses deliberately for portability.
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE)
else()
    set(RS_WARNINGS -Wall -Wextra -Wconversion -Wno-sign-conversion)
endif()

# -DRS_SANITIZE=ON builds the server with AddressSanitizer + UndefinedBehavior-
# Sanitizer. It is the tool for a crash that only shows up after hours of real
# traffic: instead of dying somewhere unrelated later, the process aborts at the
# instruction that corrupted memory and prints the allocation and the stack.
# Roughly 2x slower and ~3x the RSS, so it is a diagnostic build, not a
# production one. Run it with:
#   ASAN_OPTIONS=abort_on_error=1:disable_coredump=0 ./restreamair-server ...
option(RS_SANITIZE "Build with AddressSanitizer + UBSan (diagnostic builds)" OFF)
if(RS_SANITIZE AND NOT MSVC)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=address,undefined)
    message(STATUS "restreamair: sanitizers enabled — diagnostic build, do not ship")
endif()

# ---- restream_base: portable logic, no sockets and no third-party code -------
# Everything here is pure C11 and platform-independent, which is what lets the
# self-test binary link it without dragging in mongoose or Winsock. Where a
# platform genuinely differs — threads, child processes, system stats — the
# difference is confined to rs_thread.h, proc.c and sysstats.c rather than
# spread through the callers.
add_library(restream_base STATIC
    core/src/common.c
    core/src/crypto.c
    core/src/aes.c
    core/src/url.c
    core/src/netmatch.c
    core/src/m3u8.c
    core/src/ffargs.c
    core/src/json.c
    core/src/random.c
    core/src/state.c
    core/src/auth.c
    core/src/panel.c
    core/src/provider_options.c
    core/src/sysstats.c
    core/src/cenc.c
    core/src/mpegts.c
    core/src/tsout.c
    core/src/ttml.c
    core/src/hls_decrypt.c
    core/src/audio_delay.c
    core/src/live_window.c
    core/src/live_backoff.c
    core/src/proc.c
    core/src/script.c
    core/src/cdm.c
    core/src/metrics.c
    core/src/logo.c
    core/src/nm3u8dlre.c
    core/deps/cJSON.c
)
target_include_directories(restream_base PUBLIC core/include)
target_compile_options(restream_base PRIVATE ${RS_WARNINGS})
if(WIN32)
    # bcrypt: BCryptGenRandom, for rs_random_bytes.
    # advapi32: the token and ACL calls state.c uses to create state.json with an
    #           owner-only DACL, since Windows has no 0600.
    # ws2_32: UDP/SRT output sockets in tsout.c.
    target_link_libraries(restream_base PUBLIC bcrypt advapi32 ws2_32)
endif()

# Native SRT output is optional: UDP and program-pipe outputs need no extra
# library, and the FFmpeg pipeline still handles SRT when libsrt is absent.
# When libsrt's development files are found, tsout.c compiles caller/listener
# support in and links the library it was discovered with.
option(RS_WITH_SRT "Enable native SRT output when libsrt is available" ON)
if(RS_WITH_SRT AND NOT MSVC AND NOT CMAKE_CROSSCOMPILING)
    find_package(PkgConfig QUIET)
    if(PKG_CONFIG_FOUND)
        pkg_check_modules(RS_SRT QUIET IMPORTED_TARGET srt)
        if(RS_SRT_FOUND)
            target_compile_definitions(restream_base PRIVATE RS_HAVE_SRT=1)
            target_link_libraries(restream_base PUBLIC PkgConfig::RS_SRT)
            message(STATUS "restreamair: native SRT output enabled (libsrt ${RS_SRT_VERSION})")
        else()
            message(STATUS "restreamair: libsrt not found — native SRT output disabled; UDP and pipe outputs available")
        endif()
    endif()
endif()

# ---- restream_core: the HTTP server, built on mongoose ----------------------
add_library(restream_core STATIC
    core/src/server.c
    core/src/live.c
    core/src/file_gate.c
    core/deps/mongoose.c
)
target_include_directories(restream_core PUBLIC core/include PRIVATE core/deps)
target_link_libraries(restream_core PUBLIC restream_base)
# The live DASH engine runs a director plus one worker per representation, and
# fans segment downloads out across several more threads; glibc needs -pthread
# spelled out.
find_package(Threads REQUIRED)
target_link_libraries(restream_core PUBLIC Threads::Threads)
# Warnings apply to our source only; mongoose is vendored and compiles as-is.
set_source_files_properties(core/src/server.c core/src/live.c core/src/file_gate.c PROPERTIES COMPILE_OPTIONS "${RS_WARNINGS}")
if(WIN32)
    # 0x0601 (Windows 7) is the floor for the APIs the tree uses: SRWLOCK and
    # CONDITION_VARIABLE in rs_thread.h, and the PROC_THREAD_ATTRIBUTE_HANDLE_LIST
    # that proc.c uses to keep one child from inheriting another's pipes.
    target_compile_definitions(restream_base PUBLIC _WIN32_WINNT=0x0601)
    target_link_libraries(restream_core PUBLIC ws2_32)
endif()

# ---- restream_selftest: known-answer vectors for the core modules ----------
add_executable(restream_selftest core/tests/selftest_main.c)
# The selftest spins up threads itself; glibc before 2.34 keeps them in libpthread.
target_link_libraries(restream_selftest PRIVATE restream_base Threads::Threads)
target_compile_options(restream_selftest PRIVATE ${RS_WARNINGS})
# The tests call floor() and friends; glibc keeps them in libm.
if(NOT WIN32 AND NOT APPLE)
    target_link_libraries(restream_selftest PRIVATE m)
endif()

enable_testing()
add_test(NAME selftest COMMAND restream_selftest)

# ---- restreamair-server: the panel executable ------------------------------
# Source auto-detect (/api/probe) needs outbound HTTPS (libcurl) and MPD parsing
# (libxml2). These are linked into the server executable ONLY — the core never
# sees them, since the probe handler is registered at runtime through a function
# pointer (see restream_server_set_probe_handler). That is what lets the core
# and the self-test build on a platform where those two dev packages are
# awkward to get.
#
# On macOS and Linux both come from the system. On Windows they come from the
# vcpkg manifest at the root of the tree, built into a static triplet so the
# release is one exe with no DLLs beside it; see vcpkg.json.
#
# -DRS_BUILD_SERVER=OFF builds the libraries and the self-test without either,
# which is how a machine with neither available can still compile and verify the
# core.
option(RS_BUILD_SERVER "Build restreamair-server (needs libcurl + libxml2)" ON)
if(NOT RS_BUILD_SERVER)
    message(STATUS "restreamair: RS_BUILD_SERVER=OFF — libraries and self-test only")
    return()
endif()

# -DRS_STATIC=ON links everything — libcurl, libxml2, OpenSSL and libc itself —
# into the executable, so the Linux download is one file that needs nothing
# installed beside it. Build it against musl (Alpine), not glibc: a glibc
# binary records the *build* machine's symbol versions
# (`version GLIBC_2.38 not found` on anything older), and glibc's static NSS
# still dlopen()s at runtime, so static there buys neither portability nor
# self-containment. musl has no symbol versioning and resolves DNS in-process.
#
# CMake's FindCURL/FindLibXml2 hand back the shared libraries and nothing about
# their private dependencies, which is exactly what a static link needs, so the
# static path asks pkg-config for the full transitive set instead.
option(RS_STATIC "Link everything, libc included, into one executable (musl only)" OFF)

if(RS_STATIC)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(PC_CURL REQUIRED libcurl)
    pkg_check_modules(PC_XML2 REQUIRED libxml-2.0)
    set(RS_CURL_LIBS ${PC_CURL_STATIC_LDFLAGS} ${PC_XML2_STATIC_LDFLAGS})
    set(RS_XML_LIBS  ${PC_XML2_STATIC_LDFLAGS})
    set(RS_HTTP_INCLUDES ${PC_CURL_STATIC_INCLUDE_DIRS} ${PC_XML2_STATIC_INCLUDE_DIRS})
else()
    find_package(CURL REQUIRED)
    find_package(LibXml2 REQUIRED)
    set(RS_CURL_LIBS CURL::libcurl LibXml2::LibXml2)
    set(RS_XML_LIBS  LibXml2::LibXml2)
    set(RS_HTTP_INCLUDES "")
endif()
# zlib is optional: with it the server gzips the panel's files and API replies,
# without it they go out as they always have. A static build takes it from
# pkg-config like its other libraries; a cross build skips it rather than risk
# picking up the host's copy.
if(RS_STATIC)
    pkg_check_modules(PC_ZLIB zlib)
    if(PC_ZLIB_FOUND)
        target_compile_definitions(restream_core PRIVATE RS_HAVE_ZLIB=1)
        target_include_directories(restream_core PRIVATE ${PC_ZLIB_STATIC_INCLUDE_DIRS})
        list(APPEND RS_CURL_LIBS ${PC_ZLIB_STATIC_LDFLAGS})
    endif()
elseif(NOT CMAKE_CROSSCOMPILING)
    find_package(ZLIB)
    if(ZLIB_FOUND)
        target_compile_definitions(restream_core PRIVATE RS_HAVE_ZLIB=1)
        target_link_libraries(restream_core PUBLIC ZLIB::ZLIB)
    endif()
endif()
add_executable(restreamair-server
    apps/server/main.cpp
    apps/server/webroot.cpp
    apps/server/net.c
    apps/server/probe.c
    apps/server/epg.c
    apps/server/rs_dash.c
    apps/server/ffrun.c
    apps/server/service.c
)
target_link_libraries(restreamair-server PRIVATE restream_core ${RS_CURL_LIBS})
target_include_directories(restreamair-server PRIVATE apps/server ${RS_HTTP_INCLUDES})
if(RS_STATIC)
    target_link_options(restreamair-server PRIVATE -static)
    # net.c reads this: a statically linked TLS stack carries Alpine's CA path,
    # which does not exist on the machine the download lands on.
    target_compile_definitions(restreamair-server PRIVATE RS_STATIC_BUILD=1)
endif()
target_compile_options(restreamair-server PRIVATE ${RS_WARNINGS})
set_source_files_properties(apps/server/webroot.cpp apps/server/probe.c apps/server/net.c apps/server/rs_dash.c apps/server/ffrun.c apps/server/service.c PROPERTIES COMPILE_OPTIONS "${RS_WARNINGS}")

add_executable(restream_provider_runtime_test
    core/tests/provider_runtime_main.c apps/server/ffrun.c apps/server/epg.c)
target_link_libraries(restream_provider_runtime_test PRIVATE restream_base ${RS_XML_LIBS} Threads::Threads)
target_include_directories(restream_provider_runtime_test PRIVATE apps/server ${RS_HTTP_INCLUDES})
if(RS_STATIC)
    target_link_options(restream_provider_runtime_test PRIVATE -static)
endif()
target_compile_options(restream_provider_runtime_test PRIVATE ${RS_WARNINGS})
add_test(NAME provider_runtime COMMAND restream_provider_runtime_test)
