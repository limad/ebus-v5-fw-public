# SPDX-License-Identifier: GPL-3.0-or-later
# Tests sur PC : cmake -S host -B build-host && cmake --build build-host && ctest --test-dir build-host
cmake_minimum_required(VERSION 3.16)
project(ebus_v5_fw_host LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Debug)
endif()

set(ROOT "${CMAKE_CURRENT_LIST_DIR}/..")

# Catch2, la meme version que yuhu-/ebus (systeme si present, sinon telechargee).
find_package(Catch2 3 QUIET)
if(NOT Catch2_FOUND)
  include(FetchContent)
  FetchContent_Declare(Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG v3.4.0)
  FetchContent_MakeAvailable(Catch2)
endif()
include(CTest)
include(Catch)

add_subdirectory("${ROOT}/components/rescue" rescue)

# yuhu-/ebus en mode simulation (bus virtuel), sans ses outils ni ses tests.
add_compile_definitions(POSIX)
set(POSIX ON)
set(EBUS_SIMULATION ON)
add_subdirectory("${ROOT}/components/ebus/ebus/src/ebus" ebus)
target_compile_definitions(ebus PUBLIC EBUS_SIMULATION=1)
find_package(Threads REQUIRED)
target_link_libraries(ebus PUBLIC Threads::Threads)

add_executable(test_rescue
  "${ROOT}/test/test_setmode.cpp"
  "${ROOT}/test/test_detector.cpp"
  "${ROOT}/test/test_automaton.cpp")
target_link_libraries(test_rescue PRIVATE rescue ebus Catch2::Catch2WithMain)
target_compile_options(test_rescue PRIVATE -Wall -Wextra -Werror)
catch_discover_tests(test_rescue)

add_subdirectory("${ROOT}/components/bus_glue" bus_glue)

add_executable(test_hostile "${ROOT}/test/test_hostile.cpp")
target_link_libraries(test_hostile PRIVATE bus_glue Catch2::Catch2WithMain)
target_include_directories(test_hostile PRIVATE "${ROOT}/components/ebus/ebus/src/ebus")
target_compile_options(test_hostile PRIVATE -Wall -Wextra -Werror)
catch_discover_tests(test_hostile PROPERTIES TIMEOUT 30)

# Verrou LISTEN_ONLY : un fichier qui appelle enqueue() ne doit pas compiler,
# un fichier qui ne fait qu'ecouter doit compiler.
add_executable(listen_only_positive "${ROOT}/test/listen_only_positive.cpp")
target_link_libraries(listen_only_positive PRIVATE bus_glue)
add_executable(listen_only_negative EXCLUDE_FROM_ALL
               "${ROOT}/test/listen_only_negative.cpp")
target_link_libraries(listen_only_negative PRIVATE bus_glue)
add_test(NAME listen_only_refuse_enqueue
         COMMAND "${CMAKE_COMMAND}" --build "${CMAKE_BINARY_DIR}"
                 --target listen_only_negative)
set_tests_properties(listen_only_refuse_enqueue PROPERTIES WILL_FAIL TRUE)
add_executable(listen_only_control "${ROOT}/test/listen_only_negative.cpp")
target_compile_definitions(listen_only_control PRIVATE NO_GUARD)
target_link_libraries(listen_only_control PRIVATE bus_glue)

# Niveau 1 : codec des champs eBUS, verifie contre les vecteurs d'ebusd 26.1.
add_subdirectory("${ROOT}/components/codec" codec)
add_executable(test_codec "${ROOT}/test/test_codec.cpp")
target_link_libraries(test_codec PRIVATE codec Catch2::Catch2WithMain)
target_compile_options(test_codec PRIVATE -Wall -Wextra -Werror)
target_compile_definitions(test_codec PRIVATE VECTORS_DIR="${ROOT}/test/vectors")
catch_discover_tests(test_codec)

# Outil de la box : compilation des definitions ebusd en paquet.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME ebusd2bundle
           COMMAND "${Python3_EXECUTABLE}" -I "${ROOT}/tools/test_ebusd2bundle.py")
endif()

# Niveau 1 : observation (table /seen) et JSON borne.
add_subdirectory("${ROOT}/components/observe" observe)
add_executable(test_observe "${ROOT}/test/test_observe.cpp" "${ROOT}/test/test_log_ring.cpp" "${ROOT}/test/test_traffic.cpp" "${ROOT}/test/test_ipallow.cpp" "${ROOT}/test/test_txguard.cpp")
target_link_libraries(test_observe PRIVATE observe Catch2::Catch2WithMain)
target_compile_options(test_observe PRIVATE -Wall -Wextra -Werror)
catch_discover_tests(test_observe)

add_subdirectory("${ROOT}/components/ota_policy" ota_policy)
add_executable(test_ota_policy "${ROOT}/test/test_ota_policy.cpp")
target_link_libraries(test_ota_policy PRIVATE ota_policy Catch2::Catch2WithMain)
target_compile_options(test_ota_policy PRIVATE -Wall -Wextra -Werror)
catch_discover_tests(test_ota_policy)
if(Python3_FOUND)
  add_test(NAME compare_e1
           COMMAND "${Python3_EXECUTABLE}" -I "${ROOT}/tools/test_compare_e1.py")
endif()

# Niveau 1 : paquet de definitions EBB1 et cache des messages.
add_subdirectory("${ROOT}/components/defs" defs)
add_executable(test_defs "${ROOT}/test/test_defs.cpp")
target_link_libraries(test_defs PRIVATE defs Catch2::Catch2WithMain)
target_compile_options(test_defs PRIVATE -Wall -Wextra -Werror -fsanitize=address,undefined)
target_link_options(test_defs PRIVATE -fsanitize=address,undefined)
target_compile_definitions(test_defs PRIVATE DATA_DIR="${ROOT}/test/data")
catch_discover_tests(test_defs)
