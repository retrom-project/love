cmake_minimum_required(VERSION 3.16)

if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.24.0")
  cmake_policy(SET CMP0135 NEW)
endif()

project(love-retrom-deps)

include(ExternalProject)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(LOVE_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/../../.." CACHE PATH "love root")
get_filename_component(LOVE_SOURCE_DIR "${LOVE_SOURCE_DIR}" ABSOLUTE)
set(LOVE_DOWNLOAD_DIR "${CMAKE_CURRENT_BINARY_DIR}/downloads" CACHE PATH "dependency download cache")
set(LOVE_STAGE_DIR "${CMAKE_CURRENT_BINARY_DIR}/stage" CACHE PATH "staged static deps prefix")
set(LOVE_INSTALL_DIR "${CMAKE_CURRENT_BINARY_DIR}/install" CACHE PATH "love wasm output dir")

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(COMMON_PREFIX_FLAGS "-ffile-prefix-map=${LOVE_SOURCE_DIR}=. -ffile-prefix-map=${CMAKE_CURRENT_BINARY_DIR}=/build")
set(COMMON_C_FLAGS "-O2 -pthread ${COMMON_PREFIX_FLAGS}")
set(COMMON_CXX_FLAGS "-O2 -pthread ${COMMON_PREFIX_FLAGS}")

set(COMMON_CMAKE_ARGS
  -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
  -DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}
  -DCMAKE_FIND_ROOT_PATH=${LOVE_STAGE_DIR}
  -DCMAKE_STAGING_PREFIX:PATH=${LOVE_STAGE_DIR}
  -DCMAKE_INSTALL_PREFIX:PATH=${LOVE_STAGE_DIR}
  -DCMAKE_C_FLAGS=${COMMON_C_FLAGS}
  -DCMAKE_CXX_FLAGS=${COMMON_CXX_FLAGS}
)

ExternalProject_Add(
  lua51
  DOWNLOAD_DIR "${LOVE_DOWNLOAD_DIR}"
  URL https://www.lua.org/ftp/lua-5.1.5.tar.gz
  URL_HASH SHA256=2640fc56a795f29d28ef15e13c34a47e223960b0240e8cb0a82d9b0738695333
  PATCH_COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/patch_lua51.py" <SOURCE_DIR>
  CONFIGURE_COMMAND ${CMAKE_COMMAND}
    -S "${CMAKE_CURRENT_LIST_DIR}/lua51"
    -B <BINARY_DIR>
    ${COMMON_CMAKE_ARGS}
    -DLUA_SRC_DIR=<SOURCE_DIR>
  BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --parallel 4
  INSTALL_COMMAND ${CMAKE_COMMAND} --install <BINARY_DIR>
)

ExternalProject_Add(
  libffi
  DOWNLOAD_DIR "${LOVE_DOWNLOAD_DIR}"
  URL https://github.com/libffi/libffi/releases/download/v3.4.7/libffi-3.4.7.tar.gz
  URL_HASH SHA256=138607dee268bdecf374adf9144c00e839e38541f75f24a1fcf18b78fda48b2d
  CONFIGURE_COMMAND emconfigure <SOURCE_DIR>/configure
    --host=wasm32-unknown-emscripten
    --prefix=${LOVE_STAGE_DIR}
    --disable-shared
    "CFLAGS=${COMMON_C_FLAGS}"
  BUILD_COMMAND emmake make -j4
  INSTALL_COMMAND emmake make install
)

ExternalProject_Add(
  cffi_lua
  DOWNLOAD_DIR "${LOVE_DOWNLOAD_DIR}"
  URL https://github.com/q66/cffi-lua/archive/refs/tags/v0.2.4.tar.gz
  URL_HASH SHA256=89e418e734c3628d4169fe5d237dff3f7769d0c42de5ed8b484a404f42cdc061
  DOWNLOAD_NAME cffi-lua-0.2.4.tar.gz
  PATCH_COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/patch_cffi_lua.py" <SOURCE_DIR>
  CONFIGURE_COMMAND ${CMAKE_COMMAND}
    -S "${CMAKE_CURRENT_LIST_DIR}/cffi_lua"
    -B <BINARY_DIR>
    ${COMMON_CMAKE_ARGS}
    -DCFFI_SRC_DIR=<SOURCE_DIR>
    -DRETROM_STAGE_DIR=${LOVE_STAGE_DIR}
  BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --parallel 4
  INSTALL_COMMAND ${CMAKE_COMMAND} --install <BINARY_DIR>
)
ExternalProject_Add_StepDependencies(cffi_lua configure lua51 libffi)

ExternalProject_Add(
  libtheora
  DOWNLOAD_DIR "${LOVE_DOWNLOAD_DIR}"
  URL https://downloads.xiph.org/releases/theora/libtheora-1.1.1.tar.gz
  URL_HASH SHA256=40952956c47811928d1e7922cda3bc1f427eb75680c3c37249c91e949054916b
  CONFIGURE_COMMAND ${CMAKE_COMMAND}
    -S "${CMAKE_CURRENT_LIST_DIR}/theoradec"
    -B <BINARY_DIR>
    ${COMMON_CMAKE_ARGS}
    -DTHEORA_SRC_DIR=<SOURCE_DIR>
  BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --parallel 4
  INSTALL_COMMAND ${CMAKE_COMMAND} --install <BINARY_DIR>
)

ExternalProject_Add(
  ljd2
  DOWNLOAD_DIR "${LOVE_DOWNLOAD_DIR}"
  URL https://github.com/marsinator358/luajit-decompiler-v2/archive/6a8a0cec48fdf175dddaca5d3fbfe3aa59b5550a.tar.gz
  URL_HASH SHA256=41eda764f11fe540abe08a180c9720f1619011e1672c8c4d54d40c014aa5d2bb
  DOWNLOAD_NAME luajit-decompiler-v2-6a8a0cec.tar.gz
  PATCH_COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/patch_ljd2.py" <SOURCE_DIR>
  CONFIGURE_COMMAND ${CMAKE_COMMAND}
    -S "${CMAKE_CURRENT_LIST_DIR}/ljd2"
    -B <BINARY_DIR>
    ${COMMON_CMAKE_ARGS}
    -DLJD2_SRC_DIR=<SOURCE_DIR>
  BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --parallel 4
  INSTALL_COMMAND ${CMAKE_COMMAND} --install <BINARY_DIR>
)

ExternalProject_Add(
  sdl3
  DOWNLOAD_DIR "${LOVE_DOWNLOAD_DIR}"
  URL https://github.com/libsdl-org/SDL/archive/release-3.4.2.zip
  URL_HASH SHA256=0af8409d8ccde8c46382b78c2a5a11658362f3b4def7532e9d0658af4d7c6a7e
  DOWNLOAD_NAME SDL-release-3.4.2.zip
  PATCH_COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/patch_sdl3.py" <SOURCE_DIR>
  CMAKE_ARGS
    ${COMMON_CMAKE_ARGS}
    -DSDL_SHARED=OFF
    -DSDL_STATIC=ON
    -DSDL_TEST_LIBRARY=OFF
    -DSDL_TESTS=OFF
    -DSDL_EXAMPLES=OFF
    -DSDL_PTHREADS=ON
    -DSDL_OPENGLES=ON
    -DSDL_VULKAN=OFF
    -DSDL_HAPTIC=OFF
    -DSDL_CAMERA=OFF
    -DSDL_DIALOG=OFF
    -DSDL_TRAY=OFF
    -DSDL_GPU=OFF
    -DSDL_RENDER=OFF
    -DSDL_AUDIO=OFF
  BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --parallel 4
  INSTALL_COMMAND ${CMAKE_COMMAND} --install <BINARY_DIR>
)

ExternalProject_Add(
  love
  SOURCE_DIR "${LOVE_SOURCE_DIR}"
  CMAKE_ARGS
    ${COMMON_CMAKE_ARGS}
    -DRETROM_DEPS_PREFIX=${LOVE_STAGE_DIR}
    -DLOVE_INSTALL_DIR=${LOVE_INSTALL_DIR}
  BUILD_ALWAYS YES
)
ExternalProject_Add_StepDependencies(love configure sdl3 lua51 libffi cffi_lua libtheora ljd2)
