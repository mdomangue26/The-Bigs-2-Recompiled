# PlayStation 5 homebrew title build (docs/PS5.md), included by CMakeLists.txt when the PS5 payload
# SDK's toolchain (toolchain/prospero.cmake) is used. Adapted from rebluePS5 (BSD-3,
# ps5/LICENSE.rebluePS5). ps5/build.sh runs it with the right settings.
#
#   REXSDK_DIR          the ReXGlue SDK tree with its PS5 changes
#   REXGLUE_HOST_TOOL   rexglue built from that tree for this machine (runs codegen)
#   TB2_PS5_VULKAN_DIR  PS5_Vulkan checkout with its RADV release archive
#   TB2_PS5_TITLE_ID    PPSAxxxxx title id written to sce_sys/param.json

set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
add_compile_options(-march=znver2)  # the console's CPU

get_filename_component(_tb2_ps5_parent "${CMAKE_SOURCE_DIR}/.." ABSOLUTE)
set(TB2_PS5_VULKAN_DIR "${_tb2_ps5_parent}/PS5_Vulkan" CACHE PATH "PS5_Vulkan checkout")
set(TB2_PS5_TITLE_ID "PPSA99262" CACHE STRING "Title id of the PS5 homebrew title")
set(TB2_PS5_DIST_DIR "${CMAKE_BINARY_DIR}/dist" CACHE PATH "Where the title folder is written")
set(TB2_PS5_VERSION "1.7" CACHE STRING "Version of the game this title is built from")

# Every executable is linked and packaged as a title by ps5/link-title.sh.
set(_tb2_ps5_link_config "${CMAKE_BINARY_DIR}/ps5-link.conf")
file(WRITE "${_tb2_ps5_link_config}"
    "vulkan='${TB2_PS5_VULKAN_DIR}'\n"
    "sdk='${PS5_PAYLOAD_SDK}'\n"
    "title_id='${TB2_PS5_TITLE_ID}'\n"
    "title_name='The Bigs 2'\n"
    "app_version='${TB2_PS5_VERSION}'\n"
    "build_number_file='${CMAKE_SOURCE_DIR}/ps5/build-number.txt'\n"
    "dist='${TB2_PS5_DIST_DIR}'\n"
    "param_template='${CMAKE_SOURCE_DIR}/ps5/sce_sys/param.json'\n"
    "icon='${CMAKE_SOURCE_DIR}/ps5/sce_sys/icon0.png'\n"
    "work='${CMAKE_BINARY_DIR}/ps5-link'\n")
set(CMAKE_CXX_LINK_EXECUTABLE
    "bash \"${CMAKE_SOURCE_DIR}/ps5/link-title.sh\" \"${_tb2_ps5_link_config}\" <TARGET> <OBJECTS> <LINK_LIBRARIES>")
set(CMAKE_C_LINK_EXECUTABLE "${CMAKE_CXX_LINK_EXECUTABLE}")
