# SPDX-License-Identifier: GPL-3.0-or-later
# Niveau 1 : observation du bus (table /seen) et ecriture JSON bornee.
# C++ pur : compile sous ESP-IDF et sur PC (tests).
set(OBSERVE_SRCS src/seen.cpp src/json_out.cpp src/log_ring.cpp src/traffic.cpp src/ipallow.cpp src/txguard.cpp)
if(COMMAND idf_component_register)
  idf_component_register(SRCS ${OBSERVE_SRCS} INCLUDE_DIRS include)
  target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
else()
  add_library(observe STATIC ${OBSERVE_SRCS})
  target_include_directories(observe PUBLIC include)
  target_compile_features(observe PUBLIC cxx_std_17)
  target_compile_options(observe PRIVATE -Wall -Wextra -Werror -Wconversion)
endif()
