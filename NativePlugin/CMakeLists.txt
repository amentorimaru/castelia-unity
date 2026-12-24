cmake_minimum_required(VERSION 3.21)
project(CasteliaUnity LANGUAGES CXX)

if(MSVC)
    add_compile_options(/utf-8 /W4)
endif()
set(UNITY_EDITOR_DIR "" CACHE PATH "Unity Editor directory containing Unity.exe")
set(api "${UNITY_EDITOR_DIR}/Data/PluginAPI")
if(NOT EXISTS "${api}/IUnityGraphicsD3D12.h")
    message(FATAL_ERROR "Set UNITY_EDITOR_DIR to the folder containing Unity.exe")
endif()
find_package(castelia 0.1.0 EXACT CONFIG REQUIRED)
find_program(DXC dxc HINTS "C:/Program Files (x86)/Windows Kits/10/bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64" REQUIRED)

foreach(stage vs ps)
    set(header "${CMAKE_CURRENT_BINARY_DIR}/preview_${stage}.h")
    add_custom_command(OUTPUT "${header}"
        COMMAND "${DXC}" -nologo -WX -O3 -T ${stage}_6_0 -E ${stage}_main
            -Vn preview_${stage} -Fh "${header}" -I "${castelia_HLSL_INCLUDE_DIR}"
            "${CMAKE_CURRENT_SOURCE_DIR}/preview.hlsl"
        DEPENDS preview.hlsl "${castelia_SURFACE_HLSL}" VERBATIM)
    list(APPEND shaders "${header}")
endforeach()

add_library(preview STATIC preview.cpp ${shaders})
target_compile_features(preview PUBLIC cxx_std_23)
target_include_directories(preview PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(preview PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(preview PUBLIC castelia::renderer d3d12 dxgi)
add_library(CasteliaUnity SHARED plugin.cpp)
target_include_directories(CasteliaUnity PRIVATE "${api}")
target_link_libraries(CasteliaUnity PRIVATE preview)
install(TARGETS CasteliaUnity RUNTIME DESTINATION .)
include(CTest)
if(BUILD_TESTING)
    add_executable(preview_test test.cpp)
    target_link_libraries(preview_test PRIVATE preview)
    add_test(NAME d3d12_preview COMMAND preview_test)
endif()
