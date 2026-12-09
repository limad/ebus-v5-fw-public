# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(SRCS app_main.cpp
                       REQUIRES rescue bus_glue ebus app_update esp_timer
                                freertos log esp_system)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
