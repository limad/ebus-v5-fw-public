# SPDX-License-Identifier: GPL-3.0-or-later
# Composant ESP-IDF qui compile yuhu-/ebus (sous-module fixe, voir README) avec
# nos correctifs (patches/, appliques par tools/apply_patches.sh).
set(EBUS_LIB "${CMAKE_CURRENT_LIST_DIR}/ebus")
set(EBUS_BUS_ESP "${EBUS_LIB}/src/ebus/platform/esp/bus_esp.cpp")

if(NOT EXISTS "${EBUS_BUS_ESP}")
  message(FATAL_ERROR "Sous-module yuhu-/ebus absent : lancer tools/apply_patches.sh")
endif()

# Les sources de plateforme POSIX/simulation sont gardees par #if dans la
# bibliotheque ; on ne compile que celles du coeur et de l'ESP.
file(GLOB EBUS_SRCS
  "${EBUS_LIB}/src/ebus/app/*.cpp"
  "${EBUS_LIB}/src/ebus/core/*.cpp"
  "${EBUS_LIB}/src/ebus/models/*.cpp"
  "${EBUS_LIB}/src/ebus/utils/*.cpp"
  "${EBUS_LIB}/src/ebus/platform/esp/*.cpp")

idf_component_register(
  SRCS ${EBUS_SRCS}
  INCLUDE_DIRS "ebus/include"
  PRIV_INCLUDE_DIRS "ebus/src/ebus"
  REQUIRES esp_driver_uart esp_driver_gpio esp_driver_gptimer esp_timer
           esp_hw_support freertos log lwip vfs esp_system)

target_compile_definitions(${COMPONENT_LIB} PUBLIC EBUS_SIMULATION=0)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-unused-parameter)

# Variante LISTEN_ONLY : le correctif RX seul doit etre applique, sinon on
# refuse de compiler (un sous-module non corrige pourrait emettre).
if(CONFIG_EBUS_V5_LISTEN_ONLY)
  file(STRINGS "${EBUS_BUS_ESP}" RX_ONLY_MARK REGEX "EBUS_ESP_RX_ONLY")
  if(NOT RX_ONLY_MARK)
    message(FATAL_ERROR
      "LISTEN_ONLY : patches/0001-esp-rx-only.patch n'est pas applique a "
      "yuhu-/ebus. Lancer tools/apply_patches.sh avant de compiler.")
  endif()
  target_compile_definitions(${COMPONENT_LIB} PUBLIC EBUS_ESP_RX_ONLY=1)
endif()
