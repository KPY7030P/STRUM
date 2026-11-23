cmake_minimum_required(VERSION 3.21)
project(strum LANGUAGES C CXX VERSION 0.12.0)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)

set(TP ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
set(CLAP_SDK_ROOT  ${TP}/clap    CACHE PATH "" FORCE)
set(VST3_SDK_ROOT  ${TP}/vst3sdk CACHE PATH "" FORCE)
set(CLAP_WRAPPER_DOWNLOAD_DEPENDENCIES FALSE CACHE BOOL "" FORCE)
set(CLAP_WRAPPER_DONT_ADD_TARGETS TRUE)
# Имя .vst3 у каждой цели своё (OUTPUT_NAME в target_add_vst3_wrapper); это — только значение по умолчанию
set(CLAP_WRAPPER_OUTPUT_NAME "STRUM")
add_subdirectory(${TP}/clap-wrapper clap-wrapper EXCLUDE_FROM_ALL)
# clap-wrapper включает -Werror для MinGW, а VST3 SDK 3.8.0 даёт deprecated-предупреждения
target_compile_options(clap-wrapper-compile-options INTERFACE -Wno-error -Wno-deprecated-declarations)

# Без зависимостей от DLL рантайма MinGW (libgcc, libstdc++, winpthread)
set(STRUM_STATIC_LINK -static -static-libgcc -static-libstdc++)

# ---------- STRUM ----------
set(STRUM_CORE_SRC src/params.c src/curve.c src/bank.c src/chord.c src/chordgen.c src/voices.c src/strum.c src/clock.c src/state.c src/bankfile.c src/hitring.c)
set(STRUM_SRC ${STRUM_CORE_SRC} src/bankfile_win.c src/plugin.c src/hostlog.c src/gui.c)

add_library(strum_clap MODULE ${STRUM_SRC})
target_link_libraries(strum_clap PRIVATE clap user32 gdi32 comdlg32)
target_compile_definitions(strum_clap PRIVATE STRUM_VERSION="${PROJECT_VERSION}")
target_link_options(strum_clap PRIVATE ${STRUM_STATIC_LINK})
set_target_properties(strum_clap PROPERTIES OUTPUT_NAME "STRUM" PREFIX "" SUFFIX ".clap")

add_library(strum_vst3 MODULE ${STRUM_SRC})
target_link_libraries(strum_vst3 PRIVATE clap user32 gdi32 comdlg32)
# VST3: на входе только CLAP-диалект нот, иначе wrapper создаёт ~2096 скрытых MIDI-параметров (docs/DECISIONS.md)
target_compile_definitions(strum_vst3 PRIVATE STRUM_VERSION="${PROJECT_VERSION}" STRUM_VST3=1)
target_add_vst3_wrapper(TARGET strum_vst3 OUTPUT_NAME "STRUM")
target_link_options(strum_vst3 PRIVATE ${STRUM_STATIC_LINK})
set_target_properties(strum_vst3 PROPERTIES PREFIX "")

# ---------- тесты (Windows exe, запускаются на машине разработчика) ----------
# Тестовая сборка плагина для gui_test (этап 18): крючки STRUM_TEST_HOOKS (подмена окна выбора файла). Рабочие
# STRUM.clap / STRUM.vst3 их не содержат.
add_library(strum_clap_test MODULE ${STRUM_SRC})
target_link_libraries(strum_clap_test PRIVATE clap user32 gdi32 comdlg32)
target_compile_definitions(strum_clap_test PRIVATE STRUM_VERSION="${PROJECT_VERSION}" STRUM_TEST_HOOKS=1)
target_link_options(strum_clap_test PRIVATE ${STRUM_STATIC_LINK})
set_target_properties(strum_clap_test PROPERTIES OUTPUT_NAME "STRUM_test" PREFIX "" SUFFIX ".clap")

add_executable(core_test tools/test/core_test.c ${STRUM_CORE_SRC})
target_compile_definitions(core_test PRIVATE STRUM_TEST_HOOKS=1)
target_link_options(core_test PRIVATE ${STRUM_STATIC_LINK})

add_executable(clap_host tools/test/clap_host.c)
target_link_libraries(clap_host PRIVATE clap)
target_link_options(clap_host PRIVATE ${STRUM_STATIC_LINK})
# окно без хоста: грузит STRUM.clap, кадры в BMP, мышь сообщениями (docs/design/gui-tech.md, 8.1)
add_executable(gui_test tools/test/gui_test.c ${STRUM_CORE_SRC})
target_link_libraries(gui_test PRIVATE clap user32 gdi32 comdlg32)
target_link_options(gui_test PRIVATE ${STRUM_STATIC_LINK})
foreach(t strum_clap strum_clap_test core_test clap_host gui_test)
  target_compile_options(${t} PRIVATE -Wall -Wextra)
endforeach()
