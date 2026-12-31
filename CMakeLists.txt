cmake_minimum_required(VERSION 3.22)

set(CMAKE_OSX_DEPLOYMENT_TARGET 10.13 CACHE STRING "Minimum macOS version")
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>" CACHE STRING "Runtime Library")

project(VAPORVISOR VERSION 1.2.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(VAPORVISOR_CLAP "Build the CLAP plugin" ON)
option(VAPORVISOR_COPY_AFTER_BUILD "Install the plugins into the user plugin folders after building" OFF)
set(VAPORVISOR_NAME "VaporVisor")
set(VAPORVISOR_CODE VpVs)
set(VAPORVISOR_ID com.github.chmaha.vaporvisor)

if(UNIX AND NOT APPLE)
    set(VAPORVISOR_JUCE "${CMAKE_CURRENT_SOURCE_DIR}/libs/JUCE")
    set(VAPORVISOR_JUCE_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/patches/juce-linux-normal-cursor.patch")
    execute_process(COMMAND patch --binary -p1 -R -s -f --dry-run -i "${VAPORVISOR_JUCE_PATCH}" WORKING_DIRECTORY "${VAPORVISOR_JUCE}"
                    RESULT_VARIABLE VAPORVISOR_JUCE_DONE OUTPUT_QUIET ERROR_QUIET)
    if(NOT VAPORVISOR_JUCE_DONE EQUAL 0)
        execute_process(COMMAND patch --binary -p1 -N -s -i "${VAPORVISOR_JUCE_PATCH}" WORKING_DIRECTORY "${VAPORVISOR_JUCE}"
                        RESULT_VARIABLE VAPORVISOR_JUCE_OK)
        if(NOT VAPORVISOR_JUCE_OK EQUAL 0)
            message(FATAL_ERROR "Could not apply ${VAPORVISOR_JUCE_PATCH}")
        endif()
    endif()
endif()
add_subdirectory(libs/JUCE)
if(VAPORVISOR_CLAP)
    set(VAPORVISOR_CJE "${CMAKE_CURRENT_SOURCE_DIR}/libs/clap-juce-extensions")
    set(VAPORVISOR_CJE_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/patches/clap-juce-extensions-surround.patch")
    execute_process(COMMAND patch -p1 -R -s -f --dry-run -i "${VAPORVISOR_CJE_PATCH}" WORKING_DIRECTORY "${VAPORVISOR_CJE}"
                    RESULT_VARIABLE VAPORVISOR_CJE_DONE OUTPUT_QUIET ERROR_QUIET)
    if(NOT VAPORVISOR_CJE_DONE EQUAL 0)
        execute_process(COMMAND patch -p1 -N -s -i "${VAPORVISOR_CJE_PATCH}" WORKING_DIRECTORY "${VAPORVISOR_CJE}"
                        RESULT_VARIABLE VAPORVISOR_CJE_OK)
        if(NOT VAPORVISOR_CJE_OK EQUAL 0)
            message(FATAL_ERROR "Could not apply ${VAPORVISOR_CJE_PATCH}")
        endif()
    endif()
    add_subdirectory(libs/clap-juce-extensions EXCLUDE_FROM_ALL)
endif()

file(GLOB CONCERT7_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/concert7/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/concert7/dsp/*.cpp")
file(GLOB VISOR_DSP_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/visor/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/vapor/*.cpp")
file(GLOB PLUGIN_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/plugin/*.cpp")
file(GLOB GUI_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/gui/*.cpp")
file(GLOB FFTCONVOLVER_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/libs/FFTConvolver/*.cpp")

set(VISOR_GEN "${CMAKE_CURRENT_BINARY_DIR}/gen")
set(VISOR_FONTS
    "Regular|liberation/LiberationSans-Regular" "Bold|liberation/LiberationSans-Bold"
    "FiraRegular|fira/FiraSans-Regular" "FiraMedium|fira/FiraSans-Medium" "FiraSemiBold|fira/FiraSans-SemiBold" "Lcd|doto/Doto")
set(VISOR_FONT_INCS "")
foreach(pair ${VISOR_FONTS})
    string(REPLACE "|" ";" pl "${pair}")
    list(GET pl 0 nm)
    list(GET pl 1 src)
    add_custom_command(
        OUTPUT "${VISOR_GEN}/fonts_${nm}.inc"
        COMMAND "${CMAKE_COMMAND}" -DINPUT=${CMAKE_CURRENT_SOURCE_DIR}/resources/fonts/${src}.ttf
                -DOUTPUT=${VISOR_GEN}/fonts_${nm}.inc -DNAME=kFont${nm} -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake
        DEPENDS resources/fonts/${src}.ttf cmake/embed.cmake
        VERBATIM)
    list(APPEND VISOR_FONT_INCS "${VISOR_GEN}/fonts_${nm}.inc")
endforeach()
foreach(nm Vapor7 Vapor480 Vapor960)
    add_custom_command(
        OUTPUT "${VISOR_GEN}/sets_${nm}.inc"
        COMMAND "${CMAKE_COMMAND}" -DINPUT=${CMAKE_CURRENT_SOURCE_DIR}/resources/sets/${nm}.vset
                -DOUTPUT=${VISOR_GEN}/sets_${nm}.inc -DNAME=kSet${nm} -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake
        DEPENDS resources/sets/${nm}.vset cmake/embed.cmake
        VERBATIM)
    list(APPEND VISOR_FONT_INCS "${VISOR_GEN}/sets_${nm}.inc")
endforeach()
add_custom_command(
    OUTPUT "${VISOR_GEN}/sets_list.inc"
    COMMAND "${CMAKE_COMMAND}" -DINPUT=${CMAKE_CURRENT_SOURCE_DIR}/resources/sets/sets.json
            -DOUTPUT=${VISOR_GEN}/sets_list.inc -DNAME=kSetList -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake
    DEPENDS resources/sets/sets.json cmake/embed.cmake
    VERBATIM)
list(APPEND VISOR_FONT_INCS "${VISOR_GEN}/sets_list.inc")
add_custom_target(visor_fonts DEPENDS ${VISOR_FONT_INCS})

set(VISOR_DEFINITIONS
    VAPORVISOR_VERSION="${PROJECT_VERSION}"
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=1
    JUCE_LOAD_CURL_SYMBOLS_LAZILY=1
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0)
if(APPLE)
    list(APPEND VISOR_DEFINITIONS AUDIOFFT_APPLE_ACCELERATE)
endif()
function(visor_configure_target target)
    get_target_property(own ${target} COMPILE_DEFINITIONS)
    list(FILTER own EXCLUDE REGEX "^JUCE_USE_CURL=")
    set_target_properties(${target} PROPERTIES COMPILE_DEFINITIONS "${own}")
    target_sources(${target} PRIVATE ${CONCERT7_SOURCES} ${VISOR_DSP_SOURCES} ${FFTCONVOLVER_SOURCES} ${GUI_SOURCES})
    add_dependencies(${target} visor_fonts)
    target_include_directories(${target} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/concert7"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/gui"
        "${VISOR_GEN}")
    target_include_directories(${target} SYSTEM PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/libs/FFTConvolver" "${CMAKE_CURRENT_SOURCE_DIR}/libs/stb")
    target_compile_definitions(${target} PUBLIC ${VISOR_DEFINITIONS})
    target_link_libraries(${target}
        PRIVATE
            juce::juce_audio_utils
            juce::juce_audio_processors
            juce::juce_audio_formats
            juce::juce_dsp
            juce::juce_cryptography
        PUBLIC
            juce::juce_recommended_config_flags)
    if(APPLE)
        target_link_libraries(${target} PRIVATE "-framework Accelerate")
    endif()
    if(MSVC)
        target_compile_options(${target} PRIVATE /utf-8)
    endif()
    set_source_files_properties(${FFTCONVOLVER_SOURCES} PROPERTIES COMPILE_OPTIONS "-w")
    set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/src/gui/Gfx.cpp" PROPERTIES COMPILE_OPTIONS "-w")
endfunction()

if(CMAKE_CROSSCOMPILING)
    set(VAPORVISOR_VST3_MANIFEST FALSE)
else()
    set(VAPORVISOR_VST3_MANIFEST TRUE)
endif()
set(plugin_formats VST3)
if(APPLE)
    list(APPEND plugin_formats AU)
endif()

juce_add_plugin(VaporVisor
    COMPANY_NAME "chmaha"
    COMPANY_WEBSITE "https://github.com/chmaha"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD ${VAPORVISOR_COPY_AFTER_BUILD}
    PLUGIN_MANUFACTURER_CODE Chmh
    PLUGIN_CODE ${VAPORVISOR_CODE}
    FORMATS ${plugin_formats}
    PRODUCT_NAME "${VAPORVISOR_NAME}"
    BUNDLE_ID "${VAPORVISOR_ID}"
    AU_MAIN_TYPE kAudioUnitType_Effect
    VST3_CATEGORIES Fx Reverb
    VST3_AUTO_MANIFEST ${VAPORVISOR_VST3_MANIFEST})
visor_configure_target(VaporVisor)
target_sources(VaporVisor PRIVATE ${PLUGIN_SOURCES})
if(APPLE AND CMAKE_CROSSCOMPILING)
    target_sources(VaporVisor PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/plugin/MacAvailability.c")
endif()
target_include_directories(VaporVisor PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/plugin")
target_link_libraries(VaporVisor PRIVATE juce::juce_gui_basics juce::juce_gui_extra)
if(NOT CMAKE_CROSSCOMPILING)
    target_link_libraries(VaporVisor PUBLIC juce::juce_recommended_lto_flags)
endif()
if(VAPORVISOR_CLAP)
    clap_juce_extensions_plugin(TARGET VaporVisor
        CLAP_ID "${VAPORVISOR_ID}"
        CLAP_FEATURES audio-effect reverb stereo)
endif()

if(NOT CMAKE_CROSSCOMPILING)
    juce_add_console_app(VaporVisorDev PRODUCT_NAME "vaporvisor-dev")
    visor_configure_target(VaporVisorDev)
    target_sources(VaporVisorDev PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tools/DevMain.cpp" ${PLUGIN_SOURCES})
    target_include_directories(VaporVisorDev PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/plugin")
    target_link_libraries(VaporVisorDev PRIVATE juce::juce_gui_basics juce::juce_gui_extra)
    target_compile_definitions(VaporVisorDev PRIVATE JUCE_MODAL_LOOPS_PERMITTED=1 VAPORVISOR_DEVTOOL=1 JUCE_PLUGINHOST_VST3=1
        JucePlugin_Build_Standalone=0 JucePlugin_VersionString="dev")
endif()
