# TIME-12 as a WCLAP, see circuit-forge/cmake/circuit-forge.cmake for the two configurations. It needs no submodules.
cmake_minimum_required(VERSION 3.25)
project(time12-wclap VERSION 1.2.3 LANGUAGES C CXX ASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CIRCUIT_FORGE "${CMAKE_CURRENT_LIST_DIR}/../../circuit-forge" CACHE PATH "circuit-forge checkout")

# The kit has no MIDI output, so the plugin makes no messages for one
set(CIRCUIT_FORGE_JUCE_DEFINITIONS
    JucePlugin_Name="TIME-12" JucePlugin_Desc="TIME-12" JucePlugin_Manufacturer="Tilr"
    JucePlugin_VersionString="${PROJECT_VERSION}" JucePlugin_IsSynth=0 JucePlugin_WantsMidiInput=1
    JucePlugin_ProducesMidiOutput=0 JucePlugin_IsMidiEffect=0 JucePlugin_EditorRequiresKeyboardFocus=0)
include("${CIRCUIT_FORGE}/cmake/circuit-forge-juce.cmake")

set(ROOT "${CMAKE_CURRENT_LIST_DIR}/..")
set(BUNDLE "${CMAKE_BINARY_DIR}/time12.wclap")
circuit_forge_binary_data(BINARY_DATA BinaryData "${ROOT}/resources/Ubuntu-Medium.ttf")
file(GLOB DSP_SOURCES "${ROOT}/src/dsp/*.cpp")

add_library(time12_processor OBJECT "${ROOT}/src/PluginProcessor.cpp" "${ROOT}/src/ui/Sequencer.cpp"
    "${ROOT}/src/utils/PatternManager.cpp" ${DSP_SOURCES} ${BINARY_DATA})
target_include_directories(time12_processor PUBLIC
    "${CMAKE_CURRENT_LIST_DIR}" "${CMAKE_CURRENT_LIST_DIR}/shim" "${CMAKE_CURRENT_BINARY_DIR}/generated" "${ROOT}/src")
target_compile_definitions(time12_processor PUBLIC
    PROJECT_VERSION="${PROJECT_VERSION}" TIME12_VERSION="${PROJECT_VERSION}" TIME12_VERSION_NUMBER=0x10203
    $<$<NOT:$<STREQUAL:${CIRCUIT_FORGE_VARIANT},editor>>:TIME12_HEADLESS=1>)
target_compile_options(time12_processor PRIVATE -w)
target_link_libraries(time12_processor PUBLIC circuit_forge_juce)

if(CIRCUIT_FORGE_VARIANT STREQUAL "editor")
    file(GLOB UI_SOURCES "${ROOT}/src/ui/*.cpp")
    list(FILTER UI_SOURCES EXCLUDE REGEX "/Sequencer\\.cpp$")
    set(FONTS "${CIRCUIT_FORGE}/.toolchains/fonts/DejaVuSans.ttf" "${CIRCUIT_FORGE}/.toolchains/fonts/DejaVuSans-Bold.ttf")
    circuit_forge_binary_data(WEB_FONTS WebFonts ${FONTS})
    add_executable(time12_editor editor.cpp "${ROOT}/src/PluginEditor.cpp" ${UI_SOURCES} ${WEB_FONTS})
    target_compile_options(time12_editor PRIVATE -w)
    target_link_libraries(time12_editor PRIVATE time12_processor)
    circuit_forge_editor(time12_editor BUNDLE "${BUNDLE}" PAGE "${CMAKE_CURRENT_LIST_DIR}/index.html")
else()
    add_executable(time12_module module.cpp "${CIRCUIT_FORGE}/modules/wclap_juce/plugin.cpp")
    target_link_libraries(time12_module PRIVATE time12_processor)
    circuit_forge_module(time12_module BUNDLE "${BUNDLE}")
    add_custom_command(TARGET time12_module POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy "${ROOT}/LICENSE" "${BUNDLE}/LICENSE" VERBATIM)
endif()
