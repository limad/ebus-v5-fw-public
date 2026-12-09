# SPDX-License-Identifier: GPL-3.0-or-later
# Niveau 1 : codec des champs eBUS (semantique ebusd 26.1), C++ pur,
# compile tel quel par ESP-IDF et sur PC (host/).
set(CODEC_SRCS src/spec.cpp src/number.cpp src/datetime.cpp src/fields.cpp)

if(COMMAND idf_component_register)
  idf_component_register(SRCS ${CODEC_SRCS} INCLUDE_DIRS include)
  target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
else()
  add_library(codec STATIC ${CODEC_SRCS})
  target_include_directories(codec PUBLIC include)
  target_compile_features(codec PUBLIC cxx_std_17)
  target_compile_options(codec PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
endif()
