set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

set(CMAKE_C_COMPILER x86_64-w64-mingw32-gcc-posix)
set(CMAKE_CXX_COMPILER x86_64-w64-mingw32-g++-posix)
set(CMAKE_RC_COMPILER x86_64-w64-mingw32-windres)

set(CMAKE_FIND_ROOT_PATH /usr/x86_64-w64-mingw32)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(ENV{PKG_CONFIG_DIR} "")
set(ENV{PKG_CONFIG_LIBDIR} "/usr/x86_64-w64-mingw32/lib/pkgconfig:/usr/x86_64-w64-mingw32/lib64/pkgconfig")
set(ENV{PKG_CONFIG_SYSROOT_DIR} "/usr/x86_64-w64-mingw32")

set(OPENSSL_ROOT_DIR "/usr/x86_64-w64-mingw32" CACHE PATH "MinGW OpenSSL root")
set(OPENSSL_INCLUDE_DIR "/usr/x86_64-w64-mingw32/include" CACHE PATH "MinGW OpenSSL headers")
set(OPENSSL_CRYPTO_LIBRARY "/usr/x86_64-w64-mingw32/lib64/libcrypto.dll.a" CACHE FILEPATH "MinGW libcrypto")
set(OPENSSL_SSL_LIBRARY "/usr/x86_64-w64-mingw32/lib64/libssl.dll.a" CACHE FILEPATH "MinGW libssl")
