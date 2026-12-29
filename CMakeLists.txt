cmake_minimum_required(VERSION 3.20)
project(KBench CXX RC)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "KBench is 64-bit only (vxlapi64.dll)")
endif()
# Static runtime: the executables run on a PC without the VC++ redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/utf-8> $<$<COMPILE_LANGUAGE:CXX>:/W3> $<$<COMPILE_LANGUAGE:CXX>:/permissive-> $<$<COMPILE_LANGUAGE:CXX>:/EHsc>)
add_compile_definitions(_CRT_SECURE_NO_WARNINGS WIN32_LEAN_AND_MEAN)

add_library(core STATIC
  src/core/common.cpp src/core/xl_bus.cpp src/core/sim.cpp src/core/isotp.cpp src/core/uds.cpp
  src/core/net.cpp src/core/dbc.cpp src/core/config.cpp src/core/flash.cpp src/core/report.cpp src/core/traffic.cpp src/core/decode.cpp
  src/capl/compiler.cpp src/capl/vm.cpp src/capl/runtime.cpp src/capl/builtins.cpp)
target_link_libraries(core PUBLIC ws2_32 winmm)

add_executable(kbench-cli src/cli/main.cpp src/gui/app.rc)
target_link_libraries(kbench-cli core)

if(EXISTS ${CMAKE_SOURCE_DIR}/src/gui/main.cpp)
  file(GLOB IMGUI third_party/imgui/*.cpp third_party/imgui/backends/*.cpp)
  add_executable(KBench WIN32 src/gui/main.cpp src/gui/app.rc ${IMGUI})
  target_include_directories(KBench PRIVATE third_party/imgui third_party/imgui/backends)
  target_compile_definitions(KBench PRIVATE IMGUI_DISABLE_OBSOLETE_FUNCTIONS)
  target_link_libraries(KBench core d3d11 dxgi d3dcompiler dwmapi comdlg32 shell32)
endif()

enable_testing()
add_library(mock_vxlapi SHARED tests/mock_vxlapi.cpp)
add_executable(tests tests/tests.cpp)
target_link_libraries(tests core)
add_dependencies(tests mock_vxlapi)
# Groups are independent processes: run with ctest -j
foreach(g language messages decode diag_can diag_canfd doip flash_files flash_abort flash_faults flash_demo reports traffic_log vector speed)
  add_test(NAME ${g} COMMAND tests ${g} ${CMAKE_SOURCE_DIR}/examples $<TARGET_FILE:mock_vxlapi>)
endforeach()
set_tests_properties(speed PROPERTIES RUN_SERIAL TRUE)
add_test(NAME demo_module COMMAND kbench-cli run ${CMAKE_SOURCE_DIR}/examples/testcases/demo_test.can --config ${CMAKE_SOURCE_DIR}/examples/demo.bbcfg --report ${CMAKE_BINARY_DIR}/demo_test.html)
set_tests_properties(demo_module PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/examples)

add_test(NAME demo_fbl COMMAND kbench-cli run ${CMAKE_SOURCE_DIR}/examples/testcases/fbl_test.can --config ${CMAKE_SOURCE_DIR}/examples/demo.bbcfg --report ${CMAKE_BINARY_DIR}/demo_fbl.html)
set_tests_properties(demo_fbl PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/examples)
add_test(NAME demo_flash COMMAND kbench-cli flash ${CMAKE_SOURCE_DIR}/examples/flash/demo.flash --config ${CMAKE_SOURCE_DIR}/examples/demo.bbcfg --report ${CMAKE_BINARY_DIR}/demo_flash.html)
set_tests_properties(demo_flash PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/examples)

# Optional: verify xl_abi.h against Vector's header if the XL Driver Library is available.
file(GLOB XL_HEADERS "${CMAKE_SOURCE_DIR}/dll/XL Driver Library*/bin/vxlapi.h")
if(XL_HEADERS)
  list(SORT XL_HEADERS COMPARE NATURAL)
  list(GET XL_HEADERS -1 XL_HEADER)
  get_filename_component(XL_INCLUDE "${XL_HEADER}" DIRECTORY)
  message(STATUS "Checking the Vector ABI against ${XL_HEADER}")
  add_library(abi_check OBJECT tests/abi_check.cpp)
  target_include_directories(abi_check PRIVATE "${XL_INCLUDE}")
endif()
