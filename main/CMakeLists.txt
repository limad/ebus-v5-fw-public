# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(SRCS app_main.cpp net.cpp http_api.cpp ota.cpp applog.cpp defs_store.cpp push.cpp traffic.cpp access.cpp tx.cpp
                       REQUIRES rescue bus_glue observe ota_policy defs codec esp_partition esp_http_client ebus app_update
                                esp_timer esp_driver_gpio esp_rom bootloader_support
                                freertos log esp_system esp_wifi esp_netif
                                esp_event nvs_flash esp_http_server console lwip
                                esp_hw_support esp_app_format)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)

# IHM : un seul fichier HTML (CSS et JS inclus), gzipe a la compilation et
# embarque dans l'image signee.
set(WWW_SRC "${CMAKE_CURRENT_SOURCE_DIR}/www/index.html")
set(WWW_GZ "${CMAKE_CURRENT_BINARY_DIR}/index.html.gz")
add_custom_command(OUTPUT "${WWW_GZ}"
  COMMAND ${python} -c "import gzip,sys; d=open(sys.argv[1],'rb').read(); open(sys.argv[2],'wb').write(gzip.compress(d,9,mtime=0))" "${WWW_SRC}" "${WWW_GZ}"
  DEPENDS "${WWW_SRC}" VERBATIM)
add_custom_target(www_gz DEPENDS "${WWW_GZ}")
target_add_binary_data(${COMPONENT_LIB} "${WWW_GZ}" BINARY DEPENDS www_gz)
