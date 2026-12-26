cmake_minimum_required(VERSION 3.21)

project(VoiceChat VERSION 2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network Multimedia TextToSpeech WebSockets)

qt_standard_project_setup()

qt_add_executable(VoiceChat WIN32
    src/main.cpp
    src/MainWindow.h
    src/MainWindow.cpp
    src/HudWindow.h
    src/HudWindow.cpp
    src/OpenAIChatClient.h
    src/OpenAIChatClient.cpp
    src/BaiduAsrClient.h
    src/BaiduAsrClient.cpp
    src/AudioRecorder.h
    src/AudioRecorder.cpp
    src/VoiceActivityDetector.h
    src/VoiceActivityDetector.cpp
    src/TtsClient.h
    src/TtsClient.cpp
    # computer-use：屏幕捕获 / Win32 注入 / 透明批注层 / 动作 DSL / loop / 自检
    src/ScreenCapture.h
    src/ScreenCapture.cpp
    src/WindowsInput.h
    src/WindowsInput.cpp
    src/ScreenOverlay.h
    src/ScreenOverlay.cpp
    src/ActionDsl.h
    src/ActionDsl.cpp
    src/ComputerUseLoop.h
    src/ComputerUseLoop.cpp
    src/CuSelfTest.h
    src/CuSelfTest.cpp
)

target_link_libraries(VoiceChat PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Network
    Qt6::Multimedia
    Qt6::TextToSpeech
    Qt6::WebSockets
)

if(WIN32)
    target_link_libraries(VoiceChat PRIVATE user32 gdi32 advapi32 shell32)
    target_compile_definitions(VoiceChat PRIVATE NOMINMAX)
endif()

# 可执行文件输出到 build 根目录，方便 windeployqt
set_target_properties(VoiceChat PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)

# 配置模板随可执行文件一起部署
add_custom_command(TARGET VoiceChat POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/config.ini.example" "$<TARGET_FILE_DIR:VoiceChat>/config.ini.example"
)
