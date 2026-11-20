cmake_minimum_required(VERSION 3.21)
project(strum LANGUAGES C CXX VERSION 0.0.1)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)

set(TP ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
set(CLAP_SDK_ROOT  ${TP}/clap    CACHE PATH "" FORCE)
set(VST3_SDK_ROOT  ${TP}/vst3sdk CACHE PATH "" FORCE)
set(CLAP_WRAPPER_DOWNLOAD_DEPENDENCIES FALSE CACHE BOOL "" FORCE)
set(CLAP_WRAPPER_DONT_ADD_TARGETS TRUE)
set(CLAP_WRAPPER_OUTPUT_NAME "STRUM Probe")
add_subdirectory(${TP}/clap-wrapper clap-wrapper EXCLUDE_FROM_ALL)
# clap-wrapper включает -Werror для MinGW, а VST3 SDK 3.8.0 даёт deprecated-предупреждения
target_compile_options(clap-wrapper-compile-options INTERFACE -Wno-error -Wno-deprecated-declarations)

# Без зависимостей от DLL рантайма MinGW (libgcc, libstdc++, winpthread)
set(STRUM_STATIC_LINK -static -static-libgcc -static-libstdc++)

# ---------- STRUM Probe ----------
set(PROBE_SRC src/probe/probe.c)

add_library(strum_probe_clap MODULE ${PROBE_SRC})
target_link_libraries(strum_probe_clap PRIVATE clap)
target_link_options(strum_probe_clap PRIVATE ${STRUM_STATIC_LINK})
set_target_properties(strum_probe_clap PROPERTIES OUTPUT_NAME "STRUM Probe" PREFIX "" SUFFIX ".clap")

add_library(strum_probe_vst3 MODULE ${PROBE_SRC})
target_link_libraries(strum_probe_vst3 PRIVATE clap)
target_add_vst3_wrapper(TARGET strum_probe_vst3 OUTPUT_NAME "STRUM Probe")
target_link_options(strum_probe_vst3 PRIVATE ${STRUM_STATIC_LINK})
set_target_properties(strum_probe_vst3 PROPERTIES PREFIX "")
