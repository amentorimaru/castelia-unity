cmake_minimum_required(VERSION 3.21)
project(CasteliaUnity LANGUAGES CXX)

if(MSVC)
    add_compile_options(/utf-8 /W4)
endif()
# OFF builds only the renderer and surface_test, without the Unity Editor.
option(CASTELIA_UNITY_PLUGIN "Build CasteliaUnity.dll and its test (needs UNITY_EDITOR_DIR)" ON)
set(UNITY_EDITOR_DIR "" CACHE PATH "Unity Editor directory containing Unity.exe")
set(api "${UNITY_EDITOR_DIR}/Data/PluginAPI")
if(CASTELIA_UNITY_PLUGIN AND NOT EXISTS "${api}/IUnityGraphicsD3D12.h")
    message(FATAL_ERROR "Set UNITY_EDITOR_DIR to the folder containing Unity.exe")
endif()
find_package(castelia 0.1.0 EXACT CONFIG REQUIRED)
find_program(DXC dxc HINTS "C:/Program Files (x86)/Windows Kits/10/bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64" REQUIRED)

foreach(stage vs rational_vs ps pixel_ps rational_pixel_ps)
    string(REGEX REPLACE "^.*_" "" profile "${stage}")
    set(header "${CMAKE_CURRENT_BINARY_DIR}/surface_${stage}.h")
    add_custom_command(OUTPUT "${header}"
        COMMAND "${DXC}" -nologo -WX -O3 -T ${profile}_6_0 -E ${stage}_main
            -Vn surface_${stage} -Fh "${header}" -I "${castelia_HLSL_INCLUDE_DIR}"
            "${CMAKE_CURRENT_SOURCE_DIR}/surface.hlsl"
        DEPENDS surface.hlsl "${castelia_SURFACE_HLSL}" VERBATIM)
    list(APPEND shaders "${header}")
endforeach()

set(measure_header "${CMAKE_CURRENT_BINARY_DIR}/measure_cs.h")
add_custom_command(OUTPUT "${measure_header}"
    COMMAND "${DXC}" -nologo -WX -O3 -T cs_6_0 -E measure_main -Vn measure_cs -Fh "${measure_header}" -I "${castelia_HLSL_INCLUDE_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/measure.hlsl"
    DEPENDS measure.hlsl "${castelia_SURFACE_HLSL}" VERBATIM)

add_library(surface STATIC surface.cpp measure.cpp ${shaders} "${measure_header}")
target_compile_features(surface PUBLIC cxx_std_23)
target_include_directories(surface PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(surface PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(surface PUBLIC castelia::renderer castelia::conversion d3d12 dxgi)
if(CASTELIA_UNITY_PLUGIN)
    add_library(CasteliaUnity SHARED plugin.cpp)
    target_include_directories(CasteliaUnity PRIVATE "${api}")
    target_link_libraries(CasteliaUnity PRIVATE surface)
    # Recorded with measurements, so that results of different SDK versions are not mixed up.
    # Asked where the linked SDK is installed, which is inside its own repository (build.cmake).
    execute_process(COMMAND git rev-parse --show-toplevel HEAD WORKING_DIRECTORY "${castelia_DIR}"
        OUTPUT_VARIABLE sdk_commit OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    string(REPLACE "\n" ";" sdk_commit "${sdk_commit}")
    list(LENGTH sdk_commit parts)
    set(sdk_root "")
    if(parts EQUAL 2)
        list(GET sdk_commit 0 sdk_root)
        list(GET sdk_commit 1 sdk_commit)
    endif()
    if(NOT EXISTS "${sdk_root}/src/renderer/include/castelia")
        set(sdk_commit "")
    endif()
    message(STATUS "Castelia SDK commit: ${sdk_commit}")
    target_compile_definitions(CasteliaUnity PRIVATE "CASTELIA_SDK_COMMIT=\"${sdk_commit}\"")
    install(TARGETS CasteliaUnity RUNTIME DESTINATION .)
endif()
include(CTest)
if(BUILD_TESTING)
    set(wave "${CMAKE_CURRENT_SOURCE_DIR}/../UnityProject/Assets/Samples/GpuWave/GpuWave.compute")
    set(wave_header "${CMAKE_CURRENT_BINARY_DIR}/gpu_wave_cs.h")
    add_custom_command(OUTPUT "${wave_header}"
        COMMAND "${DXC}" -nologo -WX -O3 -T cs_6_0 -E Wave -Vn gpu_wave_cs -Fh "${wave_header}" "${wave}"
        DEPENDS "${wave}" VERBATIM)
    set(probe_header "${CMAKE_CURRENT_BINARY_DIR}/seam_probe_cs.h")
    add_custom_command(OUTPUT "${probe_header}"
        COMMAND "${DXC}" -nologo -WX -O3 -T cs_6_0 -E Probe -Vn seam_probe_cs -Fh "${probe_header}" -I "${castelia_HLSL_INCLUDE_DIR}"
            "${CMAKE_CURRENT_SOURCE_DIR}/seam_probe.hlsl"
        DEPENDS seam_probe.hlsl "${castelia_SURFACE_HLSL}" VERBATIM)
    set(grid_header "${CMAKE_CURRENT_BINARY_DIR}/grid_probe_cs.h")
    add_custom_command(OUTPUT "${grid_header}"
        COMMAND "${DXC}" -nologo -WX -O3 -T cs_6_0 -E Grid -Vn grid_probe_cs -Fh "${grid_header}" -I "${castelia_HLSL_INCLUDE_DIR}"
            "${CMAKE_CURRENT_SOURCE_DIR}/seam_probe.hlsl"
        DEPENDS seam_probe.hlsl "${castelia_SURFACE_HLSL}" VERBATIM)
    add_executable(surface_test test.cpp test_host.hpp "${wave_header}" "${probe_header}" "${grid_header}")
    target_include_directories(surface_test PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_link_libraries(surface_test PRIVATE surface)
    add_test(NAME d3d12_surface COMMAND surface_test)
    # The inputs of the shading, compared with an independent evaluation in double precision. Also takes the GPU times.
    foreach(stage ps pixel_ps rational_pixel_ps)
        set(header "${CMAKE_CURRENT_BINARY_DIR}/probe_${stage}.h")
        add_custom_command(OUTPUT "${header}"
            COMMAND "${DXC}" -nologo -WX -O3 -T ps_6_0 -E probe_${stage}_main -Vn probe_${stage} -Fh "${header}" -I "${castelia_HLSL_INCLUDE_DIR}"
                "${CMAKE_CURRENT_SOURCE_DIR}/normal_probe.hlsl"
            DEPENDS normal_probe.hlsl surface.hlsl "${castelia_SURFACE_HLSL}" VERBATIM)
        list(APPEND probes "${header}")
    endforeach()
    add_executable(normal_test normal_test.cpp test_host.hpp ${probes} "${wave_header}")
    target_include_directories(normal_test PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_link_libraries(normal_test PRIVATE surface)
    add_test(NAME pixel_normals COMMAND normal_test)
    if(CASTELIA_UNITY_PLUGIN)
        # Runs plugin.cpp against a stand-in for Unity's plugin interfaces.
        add_executable(plugin_test plugin_test.cpp test_host.hpp)
        target_include_directories(plugin_test PRIVATE "${api}")
        target_link_libraries(plugin_test PRIVATE surface CasteliaUnity)
        add_test(NAME plugin_host COMMAND plugin_test)
    endif()
endif()
