cmake_minimum_required(VERSION 3.16)
project(theoradec C)

if(NOT THEORA_SRC_DIR)
  message(FATAL_ERROR "THEORA_SRC_DIR is required")
endif()

set(THEORADEC_SOURCES
  "${THEORA_SRC_DIR}/lib/apiwrapper.c"
  "${THEORA_SRC_DIR}/lib/bitpack.c"
  "${THEORA_SRC_DIR}/lib/decapiwrapper.c"
  "${THEORA_SRC_DIR}/lib/decinfo.c"
  "${THEORA_SRC_DIR}/lib/decode.c"
  "${THEORA_SRC_DIR}/lib/dequant.c"
  "${THEORA_SRC_DIR}/lib/fragment.c"
  "${THEORA_SRC_DIR}/lib/huffdec.c"
  "${THEORA_SRC_DIR}/lib/idct.c"
  "${THEORA_SRC_DIR}/lib/info.c"
  "${THEORA_SRC_DIR}/lib/internal.c"
  "${THEORA_SRC_DIR}/lib/quant.c"
  "${THEORA_SRC_DIR}/lib/state.c"
)

add_library(theoradec STATIC ${THEORADEC_SOURCES})
target_include_directories(theoradec PUBLIC "${THEORA_SRC_DIR}/include" PRIVATE "${THEORA_SRC_DIR}/lib")
target_compile_options(theoradec PRIVATE --use-port=ogg -w)

install(TARGETS theoradec ARCHIVE DESTINATION lib)
install(FILES
  "${THEORA_SRC_DIR}/include/theora/codec.h"
  "${THEORA_SRC_DIR}/include/theora/theoradec.h"
  "${THEORA_SRC_DIR}/include/theora/theora.h"
  DESTINATION include/theora
)
