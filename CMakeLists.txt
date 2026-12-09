# SPDX-License-Identifier: GPL-3.0-or-later
# Projet ESP-IDF (cible esp32c3). Tests sur PC : voir host/.
cmake_minimum_required(VERSION 3.16)
# Version de l'image : commit git, suffixe « -lo » pour la variante
# LISTEN_ONLY. Le suffixe est lu par la mise a jour reseau : une image
# LISTEN_ONLY n'en accepte qu'une autre (components/ota_policy).
# « -dirty » : fichiers suivis modifies, hors sous-module (il porte nos
# correctifs, appliques a chaque compilation). Reconfiguration a chaque
# commit (.git/index) pour que la version suive.
execute_process(COMMAND git describe --always --abbrev=7
                WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
                OUTPUT_VARIABLE FW_GIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
execute_process(COMMAND git status --porcelain --ignore-submodules=all --untracked-files=no
                WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
                OUTPUT_VARIABLE FW_DIRTY OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT FW_GIT)
  set(FW_GIT "inconnu")
elseif(FW_DIRTY)
  set(FW_GIT "${FW_GIT}-dirty")
endif()
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/.git/index")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
               "${CMAKE_CURRENT_LIST_DIR}/.git/index")
endif()
if("${SDKCONFIG_DEFAULTS}" MATCHES "listen_only")
  set(PROJECT_VER "${FW_GIT}-lo")
else()
  set(PROJECT_VER "${FW_GIT}")
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(ebus-v5-fw)
