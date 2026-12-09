# SPDX-License-Identifier: GPL-3.0-or-later
# Regles d'acceptation d'une image OTA. C++ pur : ESP-IDF et PC (tests).
set(OTA_POLICY_SRCS src/ota_policy.cpp)
if(COMMAND idf_component_register)
  idf_component_register(SRCS ${OTA_POLICY_SRCS} INCLUDE_DIRS include)
  target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
else()
  add_library(ota_policy STATIC ${OTA_POLICY_SRCS})
  target_include_directories(ota_policy PUBLIC include)
  target_compile_features(ota_policy PUBLIC cxx_std_17)
  target_compile_options(ota_policy PRIVATE -Wall -Wextra -Werror -Wconversion)
endif()
