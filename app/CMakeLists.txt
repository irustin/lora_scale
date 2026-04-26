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
	src/sleep.c
)

# main.c needs LoRaMac.h to query MIB_NETWORK_ACTIVATION after lorawan_start()
# restores the NVM context. Zephyr's lorawan subsys pulls loramac-node in as a
# vendored module but does not export it as a CMake target, so we just add the
# include dir by path.
target_include_directories(app PRIVATE
	${ZEPHYR_BASE}/../modules/lib/loramac-node/src/mac
	${ZEPHYR_BASE}/../modules/lib/loramac-node/src/mac/region
	${ZEPHYR_BASE}/../modules/lib/loramac-node/src/radio
	${ZEPHYR_BASE}/../modules/lib/loramac-node/src/system
	${ZEPHYR_BASE}/../modules/lib/loramac-node/src/boards
)
