# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(SRCS app_main.cpp net.cpp http_api.cpp
                       REQUIRES rescue bus_glue observe ebus app_update esp_timer
                                freertos log esp_system esp_wifi esp_netif
                                esp_event nvs_flash esp_http_server console
                                esp_hw_support esp_app_format)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
