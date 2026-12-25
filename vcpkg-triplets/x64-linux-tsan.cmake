# x64-linux with every library built with ThreadSanitizer, for finding data races in Themisto
# (site/pages/development.md). Without it, what ZeroMQ and ixwebsocket synchronise is invisible to the checker,
# and it reports races that aren't there. For testing only: nothing that ships uses it.
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_CMAKE_SYSTEM_NAME Linux)

set(VCPKG_BUILD_TYPE release)
set(VCPKG_C_FLAGS "-fsanitize=thread -fno-omit-frame-pointer -g1")
set(VCPKG_CXX_FLAGS "-fsanitize=thread -fno-omit-frame-pointer -g1")
set(VCPKG_LINKER_FLAGS "-fsanitize=thread")

# getaddrinfo_a() works on a thread that glibc starts by itself: ThreadSanitizer doesn't know it, and crashes there.
if (PORT STREQUAL "cpp-httplib")
    set(VCPKG_CMAKE_CONFIGURE_OPTIONS "-DHTTPLIB_USE_NON_BLOCKING_GETADDRINFO=OFF")
endif ()
