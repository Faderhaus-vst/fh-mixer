cmake_minimum_required(VERSION 3.22)

# Statische MSVC-Runtime: das Plugin braucht kein extra VC++-Redistributable
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Versionsnummer kommt aus der Datei VERSION (wird beim Release hochgezählt)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" APP_VERSION LIMIT_COUNT 1)
string(STRIP "${APP_VERSION}" APP_VERSION)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")

project(PbMixer VERSION ${APP_VERSION})

add_subdirectory(libs/JUCE)
include(design/DesignSystem.cmake)
include(kit/PbKit.cmake)

# Kern ohne Editor und ohne Plugin-Formate: das prüft der Messtest direkt
set(MIXER_CORE
    Source/Interp.cpp
    Source/SoundSource.cpp
    Source/Sampler.cpp
    Source/FxChains.cpp
    Source/Linker.cpp
    Source/Spectral.cpp
    Source/BakeStore.cpp
    Source/PluginCatalog.cpp
    Source/MixerProcessor.cpp)

pb_add_plugin(PbMixer
    NAME        "FH Mixer"
    CODE        Pmix
    SYNTH
    PRO
    CATEGORIES  Instrument Sampler
    SOURCES     ${MIXER_CORE} Source/PluginEntry.cpp Source/MixerEditor.cpp Source/MixerUi.cpp Source/PluginBrowser.cpp
    DSP_SOURCES ${MIXER_CORE}
    TEST        Tests/MixerTest.cpp
    STRINGS     Source/Strings.cpp)

target_link_libraries(PbMixer PRIVATE juce::juce_audio_processors juce::juce_audio_formats)

#------------------------------------------------------------------------------
# Plugins hosten: VST3 immer, VST2 über FST (libs/FST, GPLv3, wie PB Split und Vocal Chain).
# Drei Korrekturen an FST als Kopie im Build-Ordner (Submodul bleibt unverändert) - dieselben wie in PB Split,
# sonst stürzen echte VST2-Plugins beim Laden ab.
option(PB_MIXER_VST2 "VST2-Plugins (.dll) hosten (braucht libs/FST)" ON)

set(FST_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/libs/FST/fst")
if(PB_MIXER_VST2 AND NOT EXISTS "${FST_SOURCE_DIR}/fst.h")
    message(WARNING "libs/FST fehlt ('git submodule update --init') - PB Mixer hostet nur VST3.")
    set(PB_MIXER_VST2 OFF)
endif()

# Modal-Loops nur, damit HostCheck auf das Backen warten kann (waitForIdle); das Plugin selbst nutzt sie nie
target_compile_definitions(PbMixer PUBLIC JUCE_PLUGINHOST_VST3=1 JUCE_MODAL_LOOPS_PERMITTED=1)

if(PB_MIXER_VST2)
    set(FST_PATCHED_DIR "${CMAKE_CURRENT_BINARY_DIR}/fst-patched/fst")
    file(READ "${FST_SOURCE_DIR}/fst.h" FST_HEADER)

    function(fst_patch search replace)
        string(FIND "${FST_HEADER}" "${search}" pos)
        if(pos EQUAL -1)
            message(FATAL_ERROR "FST hat sich geändert: '${search}' nicht gefunden - Patch in CMakeLists.txt prüfen.")
        endif()
        string(REPLACE "${search}" "${replace}" patched "${FST_HEADER}")
        set(FST_HEADER "${patched}" PARENT_SCOPE)
    endfunction()

    fst_patch("char keyName[];" "char keyName[64];")
    fst_patch("char shortLabel[8];" "char shortLabel[8]; char pbMixerReserved[48];")
    fst_patch("t_fstSpeakerProperties speakers[];" "t_fstSpeakerProperties speakers[8];")
    file(WRITE "${FST_PATCHED_DIR}/fst.h" "${FST_HEADER}")
    configure_file("${FST_SOURCE_DIR}/aeffect.h"  "${FST_PATCHED_DIR}/aeffect.h"  COPYONLY)
    configure_file("${FST_SOURCE_DIR}/aeffectx.h" "${FST_PATCHED_DIR}/aeffectx.h" COPYONLY)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${FST_SOURCE_DIR}/fst.h")

    target_compile_definitions(PbMixer PUBLIC JUCE_PLUGINHOST_VST=1)
    target_include_directories(PbMixer PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/Source/vst2"
        "${CMAKE_CURRENT_BINARY_DIR}/fst-patched")
endif()

# Messtest: hostet eigene Test-Instrumente und -Effekte, braucht Plugin-Klassen, Formate (FLAC) und Modal-Loops
if(TARGET PbMixerTest)
    target_link_libraries(PbMixerTest PRIVATE juce::juce_audio_processors juce::juce_audio_formats juce::juce_gui_basics)
    # Der Kern übersetzt Fehlertexte und Parameternamen (pb::tr): Wörterbuch und Kit-Teil dazu
    target_sources(PbMixerTest PRIVATE Source/Strings.cpp kit/PbI18n.cpp)
    if(MSVC)
        target_compile_options(PbMixerTest PRIVATE /utf-8)
    endif()
    target_compile_definitions(PbMixerTest PRIVATE JUCE_MODAL_LOOPS_PERMITTED=1 JUCE_PLUGINHOST_VST3=0)
    target_compile_features(PbMixerTest PRIVATE cxx_std_17)
endif()

design_system_add_test()

# Prüfung mit echten, installierten Plugins (nicht im CI): PbMixerHostCheck.exe ["Instrument.vst3"]
add_executable(PbMixerHostCheck Tests/HostCheck.cpp)
target_link_libraries(PbMixerHostCheck PRIVATE PbMixer)
target_compile_definitions(PbMixerHostCheck PRIVATE $<TARGET_PROPERTY:PbMixer,COMPILE_DEFINITIONS>)
target_include_directories(PbMixerHostCheck PRIVATE $<TARGET_PROPERTY:PbMixer,INCLUDE_DIRECTORIES> ${CMAKE_CURRENT_SOURCE_DIR}/kit)
target_compile_features(PbMixerHostCheck PRIVATE cxx_std_17)
if(MSVC)
    target_compile_options(PbMixerHostCheck PRIVATE /utf-8)
endif()

# Kopf-Tasten bei allen Fenstergrößen und Windows-Skalierungen vollständig im Kopf (ctest) und Bilder bei Faktor x
add_executable(PbMixerScaleCheck Tests/ScaleCheck.cpp)
target_link_libraries(PbMixerScaleCheck PRIVATE PbMixer)
target_compile_definitions(PbMixerScaleCheck PRIVATE $<TARGET_PROPERTY:PbMixer,COMPILE_DEFINITIONS>)
target_include_directories(PbMixerScaleCheck PRIVATE $<TARGET_PROPERTY:PbMixer,INCLUDE_DIRECTORIES> ${CMAKE_CURRENT_SOURCE_DIR}/kit ${CMAKE_CURRENT_SOURCE_DIR}/Source)
target_compile_features(PbMixerScaleCheck PRIVATE cxx_std_17)
if(MSVC)
    target_compile_options(PbMixerScaleCheck PRIVATE /utf-8)
endif()
add_test(NAME PbMixerScaleCheck COMMAND PbMixerScaleCheck)
