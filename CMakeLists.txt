cmake_minimum_required(VERSION 3.22)

file(STRINGS VERSION RAISERI_VERSION LIMIT_COUNT 1)

# Both have to be set before project().
set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "Oldest supported macOS")
set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "Apple silicon only")

project(Raiseri VERSION ${RAISERI_VERSION} LANGUAGES C CXX)
if(APPLE)
  enable_language(OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Set JUCE_DIR to use a local copy.
if(JUCE_DIR)
  add_subdirectory(${JUCE_DIR} juce)
else()
  include(FetchContent)
  FetchContent_Declare(juce
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.15
    GIT_SHALLOW TRUE
  )
  FetchContent_MakeAvailable(juce)
endif()

file(GLOB RAISERI_ICONS CONFIGURE_DEPENDS resources/icons/*.svg)
juce_add_binary_data(RaiseriResources SOURCES
  resources/fonts/Geist-Medium.ttf
  resources/fonts/Geist-Bold.ttf
  resources/fonts/GeistMono-Medium.ttf
  resources/fonts/GeistMono-SemiBold.ttf
  ${RAISERI_ICONS}
)
set_target_properties(RaiseriResources PROPERTIES POSITION_INDEPENDENT_CODE TRUE)

# ---- Plugin ----
# On Linux this builds only the shared code, which is enough for the tests.
juce_add_plugin(Raiseri
  PRODUCT_NAME "Raiseri"
  COMPANY_NAME "Raiseri"
  BUNDLE_ID "com.raiseri.plugin"
  PLUGIN_MANUFACTURER_CODE Rais
  PLUGIN_CODE Risr
  FORMATS AU
  AU_MAIN_TYPE kAudioUnitType_Effect
  IS_SYNTH FALSE
  NEEDS_MIDI_INPUT FALSE
  NEEDS_MIDI_OUTPUT FALSE
  IS_MIDI_EFFECT FALSE
  EDITOR_WANTS_KEYBOARD_FOCUS FALSE
  COPY_PLUGIN_AFTER_BUILD FALSE
)

juce_generate_juce_header(Raiseri)

target_sources(Raiseri PRIVATE
  src/Look.cpp
  src/PluginEditor.cpp
  src/PluginProcessor.cpp
  src/Riser.cpp
  src/Timeline.cpp
)

target_compile_definitions(Raiseri PUBLIC
  RAISERI_VERSION="${RAISERI_VERSION}"
  JUCE_WEB_BROWSER=0
  JUCE_USE_CURL=0
)

target_link_libraries(Raiseri
  PRIVATE
    RaiseriResources
    juce::juce_audio_formats
    juce::juce_audio_processors
    juce::juce_dsp
    juce::juce_gui_basics
  PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags
)

# ---- Tests ----
# A tiny DAW that loads the plugin and takes it through a session.
option(RAISERI_BUILD_TESTS "Build the test host" ON)
if(RAISERI_BUILD_TESTS)
  add_executable(RaiseriTestHost tests/TestHost.cpp)
  set_target_properties(RaiseriTestHost PROPERTIES OUTPUT_NAME raiseri-test-host)
  target_link_libraries(RaiseriTestHost PRIVATE Raiseri)
  # The plugin links JUCE privately; the test sees exactly the same setup.
  target_include_directories(RaiseriTestHost PRIVATE $<TARGET_PROPERTY:Raiseri,INCLUDE_DIRECTORIES>)
  target_compile_definitions(RaiseriTestHost PRIVATE $<TARGET_PROPERTY:Raiseri,COMPILE_DEFINITIONS>)

  # Loads the installed Audio Unit, without any of the plugin's own code.
  if(APPLE)
    juce_add_console_app(RaiseriAuHost PRODUCT_NAME "raiseri-au-host" PLUGINHOST_AU TRUE)
    juce_generate_juce_header(RaiseriAuHost)
    target_sources(RaiseriAuHost PRIVATE tests/AuHost.mm)
    target_compile_definitions(RaiseriAuHost PRIVATE JUCE_MODAL_LOOPS_PERMITTED=1 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(RaiseriAuHost PRIVATE juce::juce_audio_processors juce::juce_recommended_config_flags)
  endif()
endif()
