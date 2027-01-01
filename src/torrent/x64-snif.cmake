# Everything in one file that runs on any 64-bit processor: static libraries, without debug copies.
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE static)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_BUILD_TYPE release)
set(VCPKG_PLATFORM_TOOLSET v143)
# The compiler option scripts/torrent.py sets; vcpkg hides other variables.
set(VCPKG_ENV_PASSTHROUGH_UNTRACKED _CL_)
