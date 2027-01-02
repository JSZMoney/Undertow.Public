cmake_minimum_required(VERSION 3.22)

# Undertow Rack: a Console-style mixer for the Mac's own audio (apps + inputs) with AU/VST3 inserts.
# Mac: universal binary, and 14.2 is the first macOS with Core Audio process taps.
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "")
set(CMAKE_OSX_DEPLOYMENT_TARGET "14.2" CACHE STRING "")
project(UndertowRack VERSION 2.10.0 LANGUAGES C CXX)

if(APPLE)
    enable_language(OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Use a local JUCE checkout if present (console/JUCE or a path in JUCE_DIR), otherwise download it.
if(DEFINED JUCE_DIR AND EXISTS "${JUCE_DIR}/CMakeLists.txt")
    add_subdirectory("${JUCE_DIR}" JUCE)
elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/JUCE/CMakeLists.txt")
    add_subdirectory(JUCE)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.4
        GIT_SHALLOW ON)
    FetchContent_MakeAvailable(JUCE)
endif()

juce_add_gui_app(UndertowRack
    PRODUCT_NAME "Undertow Rack"
    COMPANY_NAME "Undertow Audio"
    BUNDLE_ID com.undertowaudio.rack
    VERSION ${PROJECT_VERSION}
    ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/Resources/icon.png"
    # Shown by macOS the first time the app asks to hear system audio / use the mic.
    PLIST_TO_MERGE [[
<plist>
  <dict>
    <key>NSAudioCaptureUsageDescription</key>
    <string>Undertow Rack runs your Mac's audio through your chosen plug-ins.</string>
    <key>NSMicrophoneUsageDescription</key>
    <string>Undertow Rack puts your microphone and audio inputs on mixer channels.</string>
    <key>NSDocumentsFolderUsageDescription</key>
    <string>Undertow Rack saves cassette recordings in your Documents folder.</string>
    <key>NSLocalNetworkUsageDescription</key>
    <string>Undertow Rack finds TVs and Sonos speakers on your network and streams the mix to them.</string>
    <key>LSMinimumSystemVersion</key>
    <string>14.2</string>
  </dict>
</plist>
]])

target_sources(UndertowRack PRIVATE
    Source/CastPanel.cpp
    Source/CastTarget.cpp
    Source/DelayMeter.cpp
    Source/LiveStems.cpp
    Source/Main.cpp
    Source/MainComponent.cpp
    Source/Mixer.cpp
    Source/PluginChain.cpp
    Source/PluginScanner.cpp
    Source/SonosStream.cpp
    Source/StemsPanel.cpp
    Source/Strips.cpp
    Source/TapeDeck.cpp
    Source/TapePanel.cpp
    Source/TvStream.cpp
    Source/Upnp.cpp
    Source/stems/StemSeparator.cpp)

# ONNX Runtime (MIT) runs the stem-separation model. The prebuilt library is downloaded at
# configure time and, on the Mac, copied into the app bundle's Frameworks folder.
set(ORT_VERSION 1.20.1)
if(APPLE)
    set(ORT_PKG onnxruntime-osx-universal2-${ORT_VERSION})
else()
    set(ORT_PKG onnxruntime-linux-x64-${ORT_VERSION})
endif()
set(ORT_DIR "${CMAKE_BINARY_DIR}/${ORT_PKG}")
if(NOT EXISTS "${ORT_DIR}/include/onnxruntime_cxx_api.h")
    file(DOWNLOAD "https://github.com/microsoft/onnxruntime/releases/download/v${ORT_VERSION}/${ORT_PKG}.tgz"
         "${CMAKE_BINARY_DIR}/${ORT_PKG}.tgz" STATUS ORT_STATUS)
    list(GET ORT_STATUS 0 ORT_CODE)
    if(NOT ORT_CODE EQUAL 0)
        message(FATAL_ERROR "Couldn't download ONNX Runtime: ${ORT_STATUS}")
    endif()
    file(ARCHIVE_EXTRACT INPUT "${CMAKE_BINARY_DIR}/${ORT_PKG}.tgz" DESTINATION "${CMAKE_BINARY_DIR}")
endif()
target_include_directories(UndertowRack PRIVATE "${ORT_DIR}/include")

if(APPLE)
    set(ORT_LIB_NAME libonnxruntime.${ORT_VERSION}.dylib)
    target_link_libraries(UndertowRack PRIVATE "${ORT_DIR}/lib/${ORT_LIB_NAME}")
    set_target_properties(UndertowRack PROPERTIES
        BUILD_WITH_INSTALL_RPATH ON
        INSTALL_RPATH "@executable_path/../Frameworks")
    # Bundle the library and make sure the app finds it through @rpath
    add_custom_command(TARGET UndertowRack POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:UndertowRack>/Frameworks"
        COMMAND ${CMAKE_COMMAND} -E copy "${ORT_DIR}/lib/${ORT_LIB_NAME}" "$<TARGET_BUNDLE_CONTENT_DIR:UndertowRack>/Frameworks/"
        COMMAND sh -c "id=$(otool -D \"$1\" | tail -1); [ \"$id\" = \"@rpath/$2\" ] || install_name_tool -change \"$id\" \"@rpath/$2\" \"$0\"" "$<TARGET_FILE:UndertowRack>" "${ORT_DIR}/lib/${ORT_LIB_NAME}" "${ORT_LIB_NAME}"
        VERBATIM)
else()
    target_link_libraries(UndertowRack PRIVATE "${ORT_DIR}/lib/libonnxruntime.so")
    set_target_properties(UndertowRack PROPERTIES BUILD_RPATH "${ORT_DIR}/lib")
endif()

if(APPLE)
    target_sources(UndertowRack PRIVATE Source/SystemAudio_mac.mm)
    set_source_files_properties(Source/SystemAudio_mac.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    target_link_libraries(UndertowRack PRIVATE
        "-framework CoreAudio" "-framework Foundation" "-framework AppKit")
else()
    target_sources(UndertowRack PRIVATE Source/SystemAudio_stub.cpp)
endif()

target_include_directories(UndertowRack PRIVATE Source)

target_compile_definitions(UndertowRack PRIVATE
    JUCE_PLUGINHOST_AU=1
    JUCE_PLUGINHOST_VST3=1
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:UndertowRack,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:UndertowRack,JUCE_VERSION>")

target_link_libraries(UndertowRack
    PRIVATE
        juce::juce_audio_utils
        juce::juce_cryptography
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags)

if(NOT MSVC)
    target_compile_options(UndertowRack PRIVATE -Wall -Wextra)
endif()

juce_generate_juce_header(UndertowRack)
