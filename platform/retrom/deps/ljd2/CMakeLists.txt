cmake_minimum_required(VERSION 3.16)
project(ljd2 CXX)

if(NOT LJD2_SRC_DIR)
  message(FATAL_ERROR "LJD2_SRC_DIR is required")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(LJD2_SOURCES
  "${LJD2_SRC_DIR}/bytecode/bytecode.cpp"
  "${LJD2_SRC_DIR}/bytecode/prototype.cpp"
  "${LJD2_SRC_DIR}/ast/ast.cpp"
  "${LJD2_SRC_DIR}/lua/lua.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/retrom_ljd2.cpp"
)

add_library(ljd2 STATIC ${LJD2_SOURCES})
target_include_directories(ljd2 PRIVATE
  "${LJD2_SRC_DIR}"
  "${CMAKE_CURRENT_LIST_DIR}"
)
target_compile_options(ljd2 PRIVATE -funsigned-char -fexceptions -w)

install(TARGETS ljd2 ARCHIVE DESTINATION lib)
install(FILES "${CMAKE_CURRENT_LIST_DIR}/retrom_ljd2.h" DESTINATION include)
