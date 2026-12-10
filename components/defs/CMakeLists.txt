# SPDX-License-Identifier: GPL-3.0-or-later
# Niveau 1 : paquet de definitions EBB1 (lu en place), cache des messages.
# C++ pur : compile sous ESP-IDF et sur PC (tests).
set(DEFS_SRCS src/bundle.cpp src/cache.cpp src/sha256.cpp)
if(COMMAND idf_component_register)
  idf_component_register(SRCS ${DEFS_SRCS} INCLUDE_DIRS include REQUIRES codec)
  target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
else()
  add_library(defs STATIC ${DEFS_SRCS})
  target_include_directories(defs PUBLIC include)
  target_link_libraries(defs PUBLIC codec)
  target_compile_features(defs PUBLIC cxx_std_17)
  target_compile_options(defs PRIVATE -Wall -Wextra -Werror -Wconversion)
endif()
