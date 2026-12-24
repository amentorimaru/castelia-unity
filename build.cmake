cmake_minimum_required(VERSION 3.21)
if(NOT EXISTS "${UNITY_EDITOR_DIR}/Data/PluginAPI/IUnityGraphicsD3D12.h")
    message(FATAL_ERROR "Set UNITY_EDITOR_DIR to the directory containing Unity.exe")
endif()
set(root "${CMAKE_CURRENT_LIST_DIR}")
set(sdk "${root}/external/castelia-geometry")
set(native "${root}/build/native")
if(NOT EXISTS "${sdk}/CMakeLists.txt")
    message(FATAL_ERROR "Run git submodule update --init --recursive")
endif()

function(build_step directory)
    execute_process(COMMAND ${ARGN} WORKING_DIRECTORY "${directory}" COMMAND_ERROR_IS_FATAL ANY)
endfunction()

build_step("${sdk}" "${CMAKE_COMMAND}" --preset sdk)
build_step("${sdk}" "${CMAKE_COMMAND}" --build --preset sdk-release)
build_step("${sdk}" "${CMAKE_COMMAND}" --install build/sdk --config Release)
build_step("${root}" "${CMAKE_COMMAND}" -S NativePlugin -B "${native}" -A x64
    "-DUNITY_EDITOR_DIR=${UNITY_EDITOR_DIR}" "-DCMAKE_PREFIX_PATH=${sdk}/build/install-sdk" -DBUILD_TESTING=ON)
build_step("${root}" "${CMAKE_COMMAND}" --build "${native}" --config Release)
build_step("${root}" "${CMAKE_CTEST_COMMAND}" --test-dir "${native}" -C Release --output-on-failure)
build_step("${root}" "${CMAKE_COMMAND}" --install "${native}" --config Release
    --prefix "${root}/UnityProject/Assets/Plugins/x86_64")
