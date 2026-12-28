cmake_minimum_required(VERSION 3.20)
cmake_policy(SET CMP0091 NEW)
project(PowerConfigurator VERSION 1.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Static MSVC runtime (/MT) so the single .exe runs on ANY Windows 10/11 PC
# with zero Visual C++ Redistributable DLL dependencies!
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# MSVC-specific settings
if(MSVC)
    foreach(flag_var
        CMAKE_CXX_FLAGS CMAKE_CXX_FLAGS_DEBUG CMAKE_CXX_FLAGS_RELEASE
        CMAKE_CXX_FLAGS_MINSIZEREL CMAKE_CXX_FLAGS_RELWITHDEBINFO)
        if(${flag_var} MATCHES "/MD")
            string(REGEX REPLACE "/MD" "/MT" ${flag_var} "${${flag_var}}")
        endif()
    endforeach()
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /W4 /WX- /MP /EHsc /O2 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /utf-8")
    add_compile_options(/permissive-)
else()
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wall -Wextra -Wpedantic -O2 -s -static")
endif()

# Windows SDK system libraries (present on every Windows 10/11 installation)
set(POWRPROF powrprof)
set(USER32 user32)
set(GDI32 gdi32)
set(SHELL32 shell32)
set(OLE32 ole32)
set(OLEAUT32 oleaut32)
set(PDH pdh)
set(WBEMUUID wbemuuid)
set(HID hid)
set(SETUPAPI setupapi)
set(COMDLG32 comdlg32)
set(DWMAPI dwmapi)
set(UXTHEME uxtheme)

# NVML is loaded dynamically at runtime via LoadLibraryW("nvml.dll") so systems
# without NVIDIA drivers still launch cleanly, and builders don't need CUDA SDK installed.
set(NVML_INCLUDE_DIR "C:/Program Files/NVIDIA GPU Computing Toolkit/CUDA/v12.8/include" CACHE PATH "Optional NVML include directory")
if(EXISTS "${NVML_INCLUDE_DIR}/nvml.h")
    message(STATUS "NVML SDK header found: ${NVML_INCLUDE_DIR}")
    include_directories(${NVML_INCLUDE_DIR})
    set(HAS_EXTERNAL_NVML_H 1)
else()
    message(STATUS "Using built-in self-contained NVML ABI declarations (runtime dynamic nvml.dll)")
    set(HAS_EXTERNAL_NVML_H 0)
endif()
set(HAVE_NVML 1)

include_directories(${CMAKE_CURRENT_SOURCE_DIR}/include)

add_executable(PowerConfigurator
    src/main.cpp
    src/Common.cpp
    src/Theme.cpp
    src/ModernTheme.cpp
    src/UI.cpp
    src/PowerManager.cpp
    src/GpuManager.cpp
    src/CpuManager.cpp
    src/DisplayManager.cpp
    src/WindowsPowerManager.cpp
    src/OptimusManager.cpp
    src/LedManager.cpp
    src/FanManager.cpp
    src/Monitor.cpp
    src/AudioVisualizer.cpp
    src/ScreenAmbient.cpp
    src/Resource.rc
)

target_link_libraries(PowerConfigurator
    ${POWRPROF}
    ${USER32}
    ${GDI32}
    ${SHELL32}
    ${OLE32}
    ${OLEAUT32}
    ${PDH}
    ${WBEMUUID}
    ${HID}
    ${SETUPAPI}
    ${COMDLG32}
    ${DWMAPI}
    ${UXTHEME}
    gdiplus
    winmm
)

if(HAVE_NVML)
    target_compile_definitions(PowerConfigurator PRIVATE HAVE_NVML)
    if(HAS_EXTERNAL_NVML_H)
        target_compile_definitions(PowerConfigurator PRIVATE HAS_EXTERNAL_NVML_H)
    endif()
endif()

# Manifest configuration
if(MSVC)
    target_link_options(PowerConfigurator PRIVATE
        "/MANIFESTUAC:level='requireAdministrator' uiAccess='false'"
        "/MANIFESTINPUT:${CMAKE_CURRENT_SOURCE_DIR}/src/manifest.xml"
    )
endif()

# Resources
target_compile_definitions(PowerConfigurator PRIVATE UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)

# Output
set_target_properties(PowerConfigurator PROPERTIES
    OUTPUT_NAME "PowerConfigurator"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    WIN32_EXECUTABLE TRUE
)

# Post-build: strip if possible
if(NOT MSVC)
    add_custom_command(TARGET PowerConfigurator POST_BUILD
        COMMAND strip ${CMAKE_BINARY_DIR}/bin/PowerConfigurator
    )
endif()