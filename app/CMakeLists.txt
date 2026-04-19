# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

set(ZEPHYR_EXTRA_MODULES ${CMAKE_CURRENT_SOURCE_DIR}/../modules/nau7802)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(lora_scale_node)

target_sources(app PRIVATE
	src/main.c
	src/node_id.c
	src/nvs_store.c
	src/cal.c
	src/lw_keys.c
	src/battery.c
	src/ui.c
	src/heartbeat_led.c
)
