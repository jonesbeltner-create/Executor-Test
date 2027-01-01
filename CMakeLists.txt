cmake_minimum_required(VERSION 3.20)
project(unitedone_mobile VERSION 0.1.0 LANGUAGES CXX)

if(APPLE)
  enable_language(OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(UNITEDONE_BUILD_TESTS "Build host tests" ON)
option(UNITEDONE_BUILD_SHARED "Also build the C ABI as a shared library" OFF)

set(UNITEDONE_SOURCES
  src/json.cpp
  src/local_server.cpp
  src/offsets.cpp
  src/platform.cpp
  src/process.cpp
  src/self_process.cpp
  src/android_process.cpp
  src/windows_process.cpp
  src/game.cpp
  src/instance.cpp
  src/taskscheduler.cpp
  src/fflags.cpp
  src/signal.cpp
  src/luau.cpp
  src/luau_compiler.cpp
  src/bytecode.cpp
  src/executor/filesystem.cpp
  src/executor/environment.cpp
  src/executor/script_engine.cpp
  src/executor/luau_env.cpp
  src/executor/luau_crypto.cpp
  src/executor/vm_dispatch.cpp
)

# Vendored Luau compiler (upstream release/751): Ast, Bytecode builder, Compiler
# and Common. Used to compile source text to bytecode inside the process.
set(UNITEDONE_LUAU_SOURCES
  third_party/luau/Common/src/BytecodeWire.cpp
  third_party/luau/Common/src/StringUtils.cpp
  third_party/luau/Common/src/TimeTrace.cpp
  third_party/luau/Ast/src/Allocator.cpp
  third_party/luau/Ast/src/Ast.cpp
  third_party/luau/Ast/src/Confusables.cpp
  third_party/luau/Ast/src/Cst.cpp
  third_party/luau/Ast/src/Lexer.cpp
  third_party/luau/Ast/src/Location.cpp
  third_party/luau/Ast/src/Parser.cpp
  third_party/luau/Ast/src/PrettyPrinter.cpp
  third_party/luau/Bytecode/src/BytecodeBuilder.cpp
  third_party/luau/Bytecode/src/BytecodeDump.cpp
  third_party/luau/Bytecode/src/BytecodeGraph.cpp
  third_party/luau/Bytecode/src/Sccp.cpp
  third_party/luau/Compiler/src/Compiler.cpp
  third_party/luau/Compiler/src/Builtins.cpp
  third_party/luau/Compiler/src/BuiltinFolding.cpp
  third_party/luau/Compiler/src/ConstantFolding.cpp
  third_party/luau/Compiler/src/CostModel.cpp
  third_party/luau/Compiler/src/TableShape.cpp
  third_party/luau/Compiler/src/Types.cpp
  third_party/luau/Compiler/src/ValueTracking.cpp
  third_party/luau/Compiler/src/lcode.cpp
)
add_library(unitedone_luau STATIC ${UNITEDONE_LUAU_SOURCES})
target_include_directories(unitedone_luau PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party/luau/Common/include
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party/luau/Ast/include
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party/luau/Bytecode/include
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party/luau/Compiler/include)
target_compile_features(unitedone_luau PUBLIC cxx_std_17)
if(MSVC)
  target_compile_definitions(unitedone_luau PRIVATE _CRT_SECURE_NO_WARNINGS)
  target_compile_options(unitedone_luau PRIVATE /w)
endif()

add_library(unitedone STATIC ${UNITEDONE_SOURCES} src/c_api.cpp)
add_library(unitedone::unitedone ALIAS unitedone)
target_include_directories(unitedone PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(unitedone PUBLIC cxx_std_20)
target_link_libraries(unitedone PUBLIC unitedone_luau)
if(WIN32)
  target_compile_definitions(unitedone PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(unitedone PUBLIC ws2_32)
endif()
if(APPLE)
  target_link_libraries(unitedone PUBLIC "-framework Foundation")
endif()

if(UNITEDONE_BUILD_SHARED)
  add_library(unitedone_shared SHARED ${UNITEDONE_SOURCES} src/c_api.cpp)
  target_include_directories(unitedone_shared PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_link_libraries(unitedone_shared PRIVATE unitedone_luau)
  target_compile_definitions(unitedone_shared PRIVATE UNITEDONE_BUILD_SHARED _CRT_SECURE_NO_WARNINGS NOMINMAX)
  set_target_properties(unitedone_shared PROPERTIES OUTPUT_NAME unitedone)
  if(WIN32)
    target_compile_definitions(unitedone_shared PRIVATE WIN32_LEAN_AND_MEAN)
    target_link_libraries(unitedone_shared PRIVATE ws2_32)
  endif()
endif()

if(APPLE AND CMAKE_SYSTEM_NAME STREQUAL "iOS")
  set_target_properties(unitedone PROPERTIES POSITION_INDEPENDENT_CODE ON)
  add_library(UnitedOne SHARED ios/UnitedOne.mm ios/UnitedOneBootstrap.mm)
  target_include_directories(UnitedOne PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/ios ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_link_libraries(UnitedOne PRIVATE unitedone "-framework Foundation")
  set_source_files_properties(ios/UnitedOne.mm ios/UnitedOneBootstrap.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
  set_target_properties(UnitedOne PROPERTIES OUTPUT_NAME "UnitedOne" MACOSX_RPATH ON)
endif()

if(ANDROID)
  add_library(unitedone_jni SHARED android/jni_bridge.cpp)
  target_include_directories(unitedone_jni PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_link_libraries(unitedone_jni PRIVATE unitedone log)
endif()

if(UNITEDONE_BUILD_TESTS AND NOT ANDROID AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
  enable_testing()
  add_executable(unitedone_tests tests/test_main.cpp)
  target_link_libraries(unitedone_tests PRIVATE unitedone)
  if(WIN32)
    target_compile_definitions(unitedone_tests PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(unitedone_tests PRIVATE ws2_32)
  endif()
  add_test(NAME unitedone_tests COMMAND unitedone_tests)
endif()

find_program(NODE_EXECUTABLE node)
if(NODE_EXECUTABLE)
  add_custom_target(generate_offsets
    COMMAND ${NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_offsets.mjs
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMENT "Regenerating offsets header and JSON from the reference dump")
endif()
