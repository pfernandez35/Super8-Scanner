cmake_minimum_required(VERSION 3.21)

project(Super8Scanner VERSION 0.1 LANGUAGES CXX OBJCXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# ---------------------------------------------------------------------------
# Qt 6 (brew install qt)
# ---------------------------------------------------------------------------
find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets SerialPort Multimedia MultimediaWidgets)

# ---------------------------------------------------------------------------
# Sony Camera Remote SDK
# Expected layout (copied from RemoteCli.zip of the SDK package):
#   third_party/SonyCrSDK/include/CRSDK/   <- app/CRSDK/*.h
#   third_party/SonyCrSDK/lib/             <- external/crsdk/* (with CrAdapter/)
# Without it, the app still builds with the simulated camera only.
# ---------------------------------------------------------------------------
set(CRSDK_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/SonyCrSDK" CACHE PATH "Sony CrSDK root")
find_library(CRSDK_CORE_LIB NAMES Cr_Core PATHS "${CRSDK_ROOT}/lib" NO_DEFAULT_PATH)

set(SOURCES
    src/main.cpp
    src/MainWindow.cpp
    src/ArduinoController.cpp
    src/Camera.cpp
    src/SimulatedCamera.cpp
    src/ScanManager.cpp
    src/MotionDetector.cpp
    src/VideoEncoder.cpp
    src/ColorLut.cpp
    src/VideoPlayer.cpp
    src/KeepAwake.mm
)

if(CRSDK_CORE_LIB AND EXISTS "${CRSDK_ROOT}/include/CRSDK/CameraRemote_SDK.h")
    message(STATUS "Sony CrSDK found: ${CRSDK_CORE_LIB}")
    set(HAVE_CRSDK ON)
    list(APPEND SOURCES src/SonyCamera.cpp)
else()
    message(WARNING "Sony CrSDK not found in ${CRSDK_ROOT} - building with the simulated camera only.")
    set(HAVE_CRSDK OFF)
endif()

# macOS application bundle: build/Super8Scanner.app
add_executable(Super8Scanner MACOSX_BUNDLE ${SOURCES})
set_target_properties(Super8Scanner PROPERTIES
    MACOSX_BUNDLE_BUNDLE_NAME "Super8 Scanner"
    MACOSX_BUNDLE_GUI_IDENTIFIER "org.super8scanner.app"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
)

set_source_files_properties(src/KeepAwake.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
target_link_libraries(Super8Scanner PRIVATE "-framework Foundation")
target_include_directories(Super8Scanner PRIVATE src)
target_link_libraries(Super8Scanner PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::SerialPort
    Qt6::Multimedia Qt6::MultimediaWidgets)

if(HAVE_CRSDK)
    target_compile_definitions(Super8Scanner PRIVATE HAVE_CRSDK)
    target_include_directories(Super8Scanner PRIVATE "${CRSDK_ROOT}/include")
    target_link_libraries(Super8Scanner PRIVATE "${CRSDK_CORE_LIB}")

    # The SDK libraries go in Super8Scanner.app/Contents/Frameworks. The SDK loads its
    # USB/IP adapters from <executable dir>/Contents/Frameworks/CrAdapter (RemoteCli layout),
    # i.e. Contents/MacOS/Contents/Frameworks/CrAdapter here: a symlink points it to the real one.
    set_target_properties(Super8Scanner PROPERTIES BUILD_RPATH "@executable_path/../Frameworks")
    set(BUNDLE_CONTENTS "$<TARGET_BUNDLE_CONTENT_DIR:Super8Scanner>")
    add_custom_command(TARGET Super8Scanner POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CRSDK_ROOT}/lib" "${BUNDLE_CONTENTS}/Frameworks"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${BUNDLE_CONTENTS}/MacOS/Contents/Frameworks"
        COMMAND ${CMAKE_COMMAND} -E rm -f "${BUNDLE_CONTENTS}/MacOS/Contents/Frameworks/CrAdapter"
        COMMAND ${CMAKE_COMMAND} -E create_symlink "../../../Frameworks/CrAdapter" "${BUNDLE_CONTENTS}/MacOS/Contents/Frameworks/CrAdapter"
        COMMENT "Copying Sony CrSDK libraries into the app bundle"
    )
endif()
