cmake_minimum_required(VERSION 3.21)
project(vicerpf_mods CXX C)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")  # no VC++ redist needed
add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)
include(FetchContent)
FetchContent_Declare(minhook GIT_REPOSITORY https://github.com/TsudaKageyu/minhook.git GIT_TAG v1.3.3)
FetchContent_GetProperties(minhook)
if(NOT minhook_POPULATED)
  FetchContent_Populate(minhook)  # v1.3.3 has no CMake build of its own
endif()
add_library(minhook STATIC ${minhook_SOURCE_DIR}/src/buffer.c ${minhook_SOURCE_DIR}/src/hook.c
  ${minhook_SOURCE_DIR}/src/trampoline.c ${minhook_SOURCE_DIR}/src/hde/hde64.c)
target_include_directories(minhook PUBLIC ${minhook_SOURCE_DIR}/include)
add_library(vicerpf_mods SHARED vicerpf_mods.cpp)
target_link_libraries(vicerpf_mods PRIVATE minhook)
if(MSVC)
  target_compile_options(vicerpf_mods PRIVATE /W4 /EHsc)
else()
  target_compile_options(vicerpf_mods PRIVATE -Wall -Wextra)
endif()

# A check without the game: build/Release/harness.exe build/Release (see test/harness.cpp)
if(MSVC)
  # its entry point in the title's shape (test/entry.asm), which the loader must leave as it is
  enable_language(ASM_MASM)
  add_library(fakegame SHARED test/fakegame.cpp test/entry.asm)
  target_link_options(fakegame PRIVATE /ENTRY:fakeStart)
else()
  add_library(fakegame SHARED test/fakegame.cpp)
endif()
set_target_properties(fakegame PROPERTIES OUTPUT_NAME "victory-image-test")
# the same stand-in under the names larp and darner give the title (harness.exe <folder> larp-image-test.dll)
add_custom_command(TARGET fakegame POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:fakegame> $<TARGET_FILE_DIR:fakegame>/larp-image-test.dll
  COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:fakegame> $<TARGET_FILE_DIR:fakegame>/darner-image-test.dll)
# VODKA's stand-in: the title imports CreateFileW from fakevodka.dll, which sends every G:\ path below the game folder
# (harness.exe --vodka <folder>)
add_library(fakevodka SHARED test/fakevodka.cpp test/fakevodka.def)
if(MSVC)
  add_library(fakegame_vodka SHARED test/fakegame.cpp test/entry.asm)
  target_link_options(fakegame_vodka PRIVATE /ENTRY:fakeStart)
else()
  add_library(fakegame_vodka SHARED test/fakegame.cpp)
endif()
set_target_properties(fakegame_vodka PROPERTIES OUTPUT_NAME "larp-image-vodka")
target_link_libraries(fakegame_vodka PRIVATE fakevodka)  # before kernel32.lib, so CreateFileW is fakevodka's
# a layer that maps the title and binds its imports before it loads the mods: the loader knows the image by the name of
# its .pdb alone (harness.exe --mapped <folder> <folder>/game/title.exe). Its CreateFileW is the layer's own, as above.
if(MSVC)
  add_library(fakegame_mapped SHARED test/fakegame.cpp test/entry.asm)
  target_link_options(fakegame_mapped PRIVATE /ENTRY:fakeStart /DEBUG /INCREMENTAL:NO /PDBALTPATH:game_harness_master.pdb)
  set_target_properties(fakegame_mapped PROPERTIES OUTPUT_NAME "mapped-first-test")
  target_link_libraries(fakegame_mapped PRIVATE fakevodka)
endif()
# the title as the process's own executable (harness.exe --own <folder>)
if(MSVC)
  add_executable(own_exe test/ownexe.cpp)
  target_link_options(own_exe PRIVATE /DEBUG /INCREMENTAL:NO /PDBALTPATH:game_harness_master.pdb)
  set_target_properties(own_exe PROPERTIES OUTPUT_NAME "own-exe-test")
  target_link_libraries(own_exe PRIVATE fakevodka)  # before kernel32.lib, so CreateFileW is fakevodka's
endif()
add_executable(harness test/harness.cpp)
