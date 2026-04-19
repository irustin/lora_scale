# SPDX-License-Identifier: Apache-2.0

if(CONFIG_NAU7802)
  zephyr_include_directories(include)
  zephyr_library()
  zephyr_library_sources(drivers/nau7802.c)
  zephyr_library_sources_ifdef(CONFIG_NAU7802_SHELL drivers/nau7802_shell.c)
endif()
