cmake_minimum_required(VERSION 3.16)

# Try to use Homebrew LLVM if available (has better C++23 support)
# Must set BEFORE project() call for CMake to use it
if(EXISTS /opt/homebrew/opt/llvm/bin/clang++)
    set(CMAKE_C_COMPILER /opt/homebrew/opt/llvm/bin/clang)
    set(CMAKE_CXX_COMPILER /opt/homebrew/opt/llvm/bin/clang++)
    set(LLVM_PREFIX /opt/homebrew/opt/llvm)
elseif(EXISTS /usr/local/opt/llvm/bin/clang++)
    set(CMAKE_C_COMPILER /usr/local/opt/llvm/bin/clang)
    set(CMAKE_CXX_COMPILER /usr/local/opt/llvm/bin/clang++)
    set(LLVM_PREFIX /usr/local/opt/llvm)
endif()

project(cs2620-pset4 CXX)

if(LLVM_PREFIX)
    message(STATUS "Using Homebrew LLVM compiler: ${CMAKE_CXX_COMPILER}")
endif()

option(SAN "Enable AddressSanitizer+UBSanitizer" OFF)
option(ASAN "Enable AddressSanitizer" OFF)
option(UBSAN "Enable UBSanitizer" OFF)
option(TSAN "Enable ThreadSanitizer" OFF)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Layout:
#   server/paxos/     — Multi-Paxos core + pt-paxos harness
#   server/networking/ — (future) WebSocket, sessions
#   server/document/  — (future) blobs, snapshots, replay
#   server/legacy/    — pset3 KV + simulation + small runners
#   frontend/         — browser + Yjs
#   tests/e2e/        — Playwright full-app tests (see tests/README.md)
include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/server
    ${CMAKE_CURRENT_SOURCE_DIR}/server/paxos
    ${CMAKE_CURRENT_SOURCE_DIR}/server/legacy/pancy_kv
    ${CMAKE_CURRENT_SOURCE_DIR}/server/legacy/simulation
    ${CMAKE_CURRENT_SOURCE_DIR}/..
)

add_compile_options(-g -O3 -W -Wall)
add_link_options(-g -O3 -W -Wall)

# If using Homebrew LLVM, use its libc++ and add include/lib paths
if(LLVM_PREFIX)
    add_compile_options(-isystem ${LLVM_PREFIX}/include/c++/v1)
    add_compile_options(-I${LLVM_PREFIX}/include)
    add_link_options(-L${LLVM_PREFIX}/lib/c++)
    add_link_options(-Wl,-rpath,${LLVM_PREFIX}/lib/c++)
    add_link_options(-lc++ -lc++abi)
    message(STATUS "Configured to use LLVM libc++ from ${LLVM_PREFIX}/lib/c++")
endif()

if((SAN AND NOT TSAN) OR UBSAN)
    add_compile_options(-fsanitize=undefined)
    add_link_options(-fsanitize=undefined)
endif()
if((SAN AND NOT TSAN) OR ASAN)
    add_compile_options(-fsanitize=address)
    add_link_options(-fsanitize=address)
endif()
if(TSAN)
    add_compile_options(-fsanitize=thread)
    add_link_options(-fsanitize=thread)
endif()

# Find xxhash
find_path(XXHASH_INCLUDE_DIR xxhash.h HINTS /opt/homebrew/include)
find_library(XXHASH_LIBRARY xxhash HINTS /opt/homebrew/lib)

if(NOT XXHASH_INCLUDE_DIR OR NOT XXHASH_LIBRARY)
    message(FATAL_ERROR "xxhash not found. Install with: brew install xxhash")
endif()

add_library(Cotamer OBJECT
    ../cotamer/cotamer.cc
    ../cotamer/io.cc
)

add_library(Pancy OBJECT
    server/legacy/pancy_kv/pancydb.cc
    server/legacy/pancy_kv/client_model.cc
    server/legacy/pancy_kv/lockseq_model.cc
    server/legacy/simulation/utils.cc
)

add_executable(pt-single
    server/legacy/runners/pt-single.cc
    $<TARGET_OBJECTS:Cotamer>
    $<TARGET_OBJECTS:Pancy>
)

add_executable(pt-backup
    server/legacy/runners/pt-backup.cc
    $<TARGET_OBJECTS:Cotamer>
    $<TARGET_OBJECTS:Pancy>
)

add_executable(pt-paxos
    server/paxos/pt-paxos.cc
    server/no_consensus/fcfs_relay.cc
    server/networking/websocket_server.cc
    server/networking/ws_sha1.cc
    $<TARGET_OBJECTS:Cotamer>
    $<TARGET_OBJECTS:Pancy>
)
