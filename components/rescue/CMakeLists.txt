# SPDX-License-Identifier: GPL-3.0-or-later
# Niveau 0 : C++ pur, compile tel quel par ESP-IDF et sur PC (host/).
set(RESCUE_SRCS src/setmode.cpp src/detector.cpp src/automaton.cpp)

if(COMMAND idf_component_register)
  idf_component_register(SRCS ${RESCUE_SRCS} INCLUDE_DIRS include)
  target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
else()
  add_library(rescue STATIC ${RESCUE_SRCS})
  target_include_directories(rescue PUBLIC include)
  target_compile_options(rescue PRIVATE -Wall -Wextra -Werror -Wconversion)
endif()
