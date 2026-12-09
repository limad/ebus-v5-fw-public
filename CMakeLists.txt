# SPDX-License-Identifier: GPL-3.0-or-later
# Projet ESP-IDF (cible esp32c3). Tests sur PC : voir host/.
cmake_minimum_required(VERSION 3.16)
# Version de l'image : commit git, suffixe « -lo » pour la variante
# LISTEN_ONLY. Le suffixe est lu par la mise a jour reseau : une image
# LISTEN_ONLY n'en accepte qu'une autre (components/ota_policy).
execute_process(COMMAND git describe --always --dirty --abbrev=7
                WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
                OUTPUT_VARIABLE FW_GIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT FW_GIT)
  set(FW_GIT "inconnu")
endif()
if("${SDKCONFIG_DEFAULTS}" MATCHES "listen_only")
  set(PROJECT_VER "${FW_GIT}-lo")
else()
  set(PROJECT_VER "${FW_GIT}")
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(ebus-v5-fw)
