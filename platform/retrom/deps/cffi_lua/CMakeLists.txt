cmake_minimum_required(VERSION 3.16)
project(cffi_lua CXX)

if(NOT CFFI_SRC_DIR)
  message(FATAL_ERROR "CFFI_SRC_DIR is required")
endif()
if(NOT RETROM_STAGE_DIR)
  message(FATAL_ERROR "RETROM_STAGE_DIR is required")
endif()

set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CFFI_SOURCES
  "${CFFI_SRC_DIR}/src/util.cc"
  "${CFFI_SRC_DIR}/src/ffilib.cc"
  "${CFFI_SRC_DIR}/src/parser.cc"
  "${CFFI_SRC_DIR}/src/ast.cc"
  "${CFFI_SRC_DIR}/src/lib.cc"
  "${CFFI_SRC_DIR}/src/ffi.cc"
  "${CFFI_SRC_DIR}/src/main.cc"
)

add_library(cffi_lua STATIC ${CFFI_SOURCES})
target_include_directories(cffi_lua PRIVATE
  "${CFFI_SRC_DIR}/src"
  "${RETROM_STAGE_DIR}/include"
)
target_compile_definitions(cffi_lua PRIVATE FFI_LITTLE_ENDIAN)
target_compile_options(cffi_lua PRIVATE -fno-rtti -w)

install(TARGETS cffi_lua ARCHIVE DESTINATION lib)
