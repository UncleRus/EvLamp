set(EMBED ../files)

# The magic stored next to the settings blob is a hash of the layout of
# system_settings_t: a blob written by a build with different structures is
# discarded instead of being reinterpreted. The header is regenerated on every
# configure, so changing settings.h is enough.
set(SETTINGS_MAGIC_HEADER "${CMAKE_CURRENT_BINARY_DIR}/settings_magic.h")
find_program(SETTINGS_PYTHON NAMES python3 python)
if(NOT SETTINGS_PYTHON)
	message(FATAL_ERROR "Python is required to generate ${SETTINGS_MAGIC_HEADER}")
endif()
execute_process(
	COMMAND "${SETTINGS_PYTHON}" "${CMAKE_CURRENT_LIST_DIR}/../scripts/gen_settings_magic.py" "${SETTINGS_MAGIC_HEADER}"
	WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/.."
	RESULT_VARIABLE magic_res
)
if(NOT magic_res EQUAL 0)
	message(FATAL_ERROR "Could not generate ${SETTINGS_MAGIC_HEADER}")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/settings.h")

idf_component_register(
	INCLUDE_DIRS . ${CMAKE_CURRENT_BINARY_DIR}
	REQUIRED_IDF_TARGETS
		esp32
		esp32s3
	SRCS
		common.c
		main.c
		settings.c
		storage.c
		wifi.c
		bus.c
		effect.c
		surface.c
		input.c
		webserver.c
		api.c
		ota.c
		warning_image.c
		palettes.c
		utils.c
		
		effects/crazybees.c
		effects/dna.c
		effects/fire.c
		effects/lamp.c
		effects/lava.c
		effects/matrix.c
		effects/plasma_waves.c
		effects/rain.c
		effects/rainbow.c
		effects/rays.c
		effects/sparkles.c
		effects/waterfall.c
		effects/metaballs.c
		effects/water.c
		effects/holiday.c
		effects/hoop.c
		effects/twister.c
		effects/flower.c
		effects/polar_lights.c
		effects/gif.c
		effects/relax.c
		effects/wheel.c
		effects/peacock.c
		effects/diagonals.c
		effects/whirls.c
		effects/sun.c
		effects/spaceships.c
		effects/fireflies.c
		effects/tunnel.c
		effects/dunes.c
		effects/octopus.c
		effects/nuclear.c
		effects/tor3d.c
		effects/tvstatic.c
		effects/warp.c
		effects/radar.c

	EMBED_FILES
		${EMBED}/web/jquery.js
		${EMBED}/web/styles.css
		${EMBED}/web/index.html
		${EMBED}/web/favicon.svg
		${EMBED}/web/favicon.ico

		${EMBED}/gifs/coin.gif
		${EMBED}/gifs/disk.gif
		${EMBED}/gifs/hero.gif
		${EMBED}/gifs/torch.gif
)

# Warn when the configured LED geometry cannot be refreshed at the configured
# FPS. The numbers mirror max_fps_for_leds() in main/config.h: 36 us per LED
# (worst-case bit timing of espressif/led_strip) plus a 280 us reset.
set(_el_width ${CONFIG_EL_MATRIX_WIDTH})
set(_el_height ${CONFIG_EL_MATRIX_HEIGHT})
set(_el_horizontal_blocks_count ${CONFIG_EL_MATRIX_HORIZONTAL_BLOCKS})
set(_el_vertical_blocks_count ${CONFIG_EL_MATRIX_VERTICAL_BLOCKS})
set(_el_fps ${CONFIG_EL_FPS_DEFAULT})

math(EXPR _el_block_width "${_el_width} / ${_el_horizontal_blocks_count}")
math(EXPR _el_block_height "${_el_height} / ${_el_vertical_blocks_count}")
math(EXPR _el_block_leds "${_el_block_width} * ${_el_block_height}")

if(_el_block_leds GREATER 1024)
	message(WARNING "EvLamp: ${_el_block_leds} LEDs per block exceeds MAX_BLOCK_LEDS (1024), LED settings will be corrected at runtime")
else()
	math(EXPR _el_fps_limit "950000 / (${_el_block_leds} * 36 + 280)")
	if(_el_fps_limit GREATER 120)
		set(_el_fps_limit 120)
	endif()
	if(_el_fps GREATER _el_fps_limit)
		message(WARNING "EvLamp: ${_el_block_leds} LEDs per block support at most ${_el_fps_limit} FPS, CONFIG_EL_FPS_DEFAULT=${_el_fps} will be limited")
	endif()
endif()

#spiffs_create_partition_image(storage ../spiffs_image FLASH_IN_PROJECT)
