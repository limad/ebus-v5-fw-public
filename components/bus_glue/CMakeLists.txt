# SPDX-License-Identifier: GPL-3.0-or-later
if(COMMAND idf_component_register)
  idf_component_register(SRCS src/observer.cpp INCLUDE_DIRS include
                         REQUIRES ebus rescue)
  target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
else()
  add_library(bus_glue STATIC src/observer.cpp)
  target_include_directories(bus_glue PUBLIC include)
  target_link_libraries(bus_glue PUBLIC rescue ebus)
  target_compile_options(bus_glue PRIVATE -Wall -Wextra -Werror)
endif()
