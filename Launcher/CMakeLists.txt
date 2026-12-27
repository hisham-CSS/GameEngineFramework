# Cat Splat Hub (Launcher): general-purpose project and engine-install manager.
# Zero game-title dependencies; links only GLFW, GLAD, ImGui, and nlohmann_json.

find_package(glfw3 CONFIG REQUIRED)
find_package(glad CONFIG REQUIRED)
find_package(imgui CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)

# Pure UI-free Hub model, shared with unit tests (tests/test_hub_launcher.cpp, tests/test_hub_updater.cpp).
add_library(LauncherModel STATIC
    src/HubModel.h
    src/HubModel.cpp
    src/HubUpdater.h
    src/HubUpdater.cpp
)
target_include_directories(LauncherModel PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_include_directories(LauncherModel PRIVATE "${CMAKE_SOURCE_DIR}/Engine/src/script")
target_link_libraries(LauncherModel PUBLIC nlohmann_json::nlohmann_json)

add_executable(Launcher
    src/LauncherMain.cpp
    src/LauncherOs.h
    src/LauncherOs.cpp
)

cse_add_app_icon(Launcher)

target_link_libraries(Launcher PRIVATE
    LauncherModel
    glfw
    glad::glad
    imgui::imgui
)

if (WIN32)
    target_link_libraries(Launcher PRIVATE ole32 uuid shell32 winhttp)
endif()

target_compile_definitions(Launcher PRIVATE
    CSE_ENGINE_VERSION="${CSE_EFFECTIVE_ENGINE_VERSION}"
)
if (NOT CSE_REDISTRIBUTABLE)
    target_compile_definitions(Launcher PRIVATE
        CSE_BUILD_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    )
endif()

set_target_properties(Launcher PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_BINARY_DIR}/build/bin/Debug
    RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR}/build/bin/Release
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO ${CMAKE_BINARY_DIR}/build/bin/RelWithDebInfo
)

add_dependencies(Launcher runtime_assets)
