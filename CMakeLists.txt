cmake_minimum_required(VERSION 3.14)
project(ct_containers CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  set(CT_IS_TOP_LEVEL ON)
else()
  set(CT_IS_TOP_LEVEL OFF)
endif()
option(CT_BUILD_TESTS "Build the ct test suite (fetches GoogleTest)" ${CT_IS_TOP_LEVEL})
option(CT_BUILD_BENCH "Build the ct benchmarks" ${CT_IS_TOP_LEVEL})
option(CT_BUILD_COMPARE "Build bench/compare: ct against std and other libraries (includes the C++ standard library, see docs/COMPARACAO.md)" OFF)
set(CT_COMPARE_INCLUDES "" CACHE STRING "bench/compare: extra include directories (abseil, boost, ankerl, fmt, re2, valgrind)")
set(CT_COMPARE_LIBS "" CACHE STRING "bench/compare: extra libraries to link (abseil, re2, fmt)")
set(CT_COMPARE_SOURCES "" CACHE STRING "bench/compare: extra source files compiled into the support library (the EASTL sources)")
option(CT_TLS_MBEDTLS "Add the mbedTLS backend to ct::TlsSocket (downloads mbedTLS at configure time)" OFF)
option(CT_TLS_DEFAULT_MBEDTLS "Use the mbedTLS backend by default instead of the system OpenSSL (needs CT_TLS_MBEDTLS)" OFF)
set(CT_PHYS_DIR "" CACHE PATH "Optional phys project root; enables the BlockAllocator comparison in ct_bench_pool")

set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(CT_DEBUG_ITERATORS "HashMap/HashSet abort when an iterator is used after the table changed (explicit, never implied by NDEBUG: every target that links ct gets CT_DEBUG_ITERATORS=1)" OFF)

add_library(ct INTERFACE)
add_library(ct::ct ALIAS ct)
target_include_directories(ct INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
if(CT_DEBUG_ITERATORS)
  target_compile_definitions(ct INTERFACE CT_DEBUG_ITERATORS=1)
endif()

find_package(Threads REQUIRED)
add_library(ct_threads INTERFACE)
add_library(ct::threads ALIAS ct_threads)
target_link_libraries(ct_threads INTERFACE ct Threads::Threads)

add_library(ct_sockets INTERFACE)
add_library(ct::sockets ALIAS ct_sockets)
target_link_libraries(ct_sockets INTERFACE ct_threads ${CMAKE_DL_LIBS})
if(WIN32)
  target_link_libraries(ct_sockets INTERFACE ws2_32 crypt32)
endif()

add_library(ct_tls_mbedtls INTERFACE)
add_library(ct::tls_mbedtls ALIAS ct_tls_mbedtls)
if(CT_TLS_MBEDTLS)
  if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
  endif()
  include(FetchContent)
  set(CT_MBEDTLS_TAG "3.6.7")
  file(WRITE "${CMAKE_BINARY_DIR}/ct_mbedtls_user_config.h"
    "#define MBEDTLS_THREADING_C\n#define MBEDTLS_THREADING_PTHREAD\n")
  set(MBEDTLS_USER_CONFIG_FILE "${CMAKE_BINARY_DIR}/ct_mbedtls_user_config.h" CACHE FILEPATH "" FORCE)
  set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
  set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
  set(USE_SHARED_MBEDTLS_LIBRARY OFF CACHE BOOL "" FORCE)
  set(USE_STATIC_MBEDTLS_LIBRARY ON CACHE BOOL "" FORCE)
  set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
  set(DISABLE_PACKAGE_CONFIG_AND_INSTALL ON CACHE BOOL "" FORCE)
  FetchContent_Declare(mbedtls
    URL https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-${CT_MBEDTLS_TAG}/mbedtls-${CT_MBEDTLS_TAG}.tar.bz2
    URL_HASH SHA256=a7e8bcbec0e6f761b4af24f25677626b35f762f68eef79c08677a363212d11f6)
  FetchContent_MakeAvailable(mbedtls)
  target_link_libraries(ct_tls_mbedtls INTERFACE mbedtls mbedx509 mbedcrypto)
  target_compile_definitions(ct_tls_mbedtls INTERFACE CT_TLS_MBEDTLS=1)
  if(CT_TLS_DEFAULT_MBEDTLS)
    target_compile_definitions(ct_tls_mbedtls INTERFACE CT_TLS_DEFAULT_MBEDTLS=1)
  endif()
  target_link_libraries(ct_sockets INTERFACE ct_tls_mbedtls)
endif()

if(NOT CT_BUILD_TESTS AND NOT CT_BUILD_BENCH AND NOT CT_BUILD_COMPARE)
  return()
endif()

if(MSVC)
  set(CT_BENCH_OPTIONS /O2)
else()
  set(CT_BENCH_OPTIONS -O3 -march=native)
endif()

if(CT_BUILD_TESTS)
if(POLICY CMP0135)
  cmake_policy(SET CMP0135 NEW)
endif()

include(FetchContent)
FetchContent_Declare(googletest
  URL https://github.com/google/googletest/archive/refs/tags/v1.14.0.zip)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

enable_testing()

add_executable(ct_tests
  tests/test_vector.cpp
  tests/test_arena.cpp
  tests/test_pool.cpp
  tests/test_string.cpp
  tests/test_maps.cpp
  tests/test_array_sort.cpp
  tests/test_deque.cpp
  tests/test_stack.cpp
  tests/test_queue.cpp
  tests/test_json.cpp
  tests/test_span.cpp
  tests/test_slotmap.cpp
  tests/test_slotmap32.cpp
  tests/test_ptr.cpp
  tests/test_xml.cpp
  tests/test_xml_reader.cpp
  tests/test_function.cpp
  tests/test_variant.cpp
  tests/test_limits.cpp
  tests/test_rectpacker.cpp
  tests/test_regex.cpp
  tests/test_jsregex.cpp
  tests/test_unicode.cpp
  tests/test_thread.cpp
  tests/test_stream.cpp
  tests/test_binary.cpp
  tests/test_text.cpp
  tests/test_http.cpp
  tests/test_socket.cpp
  tests/test_tls.cpp
  tests/test_dtls.cpp
  tests/test_ini.cpp
  tests/test_soup.cpp
  tests/test_fuzz.cpp
  tests/test_fuzz2.cpp
  tests/test_coverage.cpp
  tests/test_hardening.cpp
  tests/test_edge.cpp
  tests/test_numconv.cpp
  tests/test_vector_overwrite.cpp
  tests/test_string_ops.cpp
  tests/test_pq_hole.cpp
  tests/test_hash_iter.cpp
  tests/test_hash_layout.cpp
  tests/test_const_access.cpp
  tests/test_btree.cpp
  tests/test_sort_blocks.cpp
  tests/test_parser_numbers.cpp)
target_link_libraries(ct_tests PRIVATE ct_sockets gtest_main)
target_compile_definitions(ct_tests PRIVATE CT_UCD_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/ucd")
include(GoogleTest)
gtest_discover_tests(ct_tests)

if(NOT MSVC)
  # ABI: uma unidade com NDEBUG e outra com -UNDEBUG vem com os mesmos tipos (e, nos tres executaveis de baixo, tambem com a verificacao de
  # depuracao dos iteradores ligada); duas unidades que discordam do CT_DEBUG_ITERATORS tem de falhar na ligacao.
  add_executable(ct_abi_tests tests/abi_a.cpp tests/abi_b.cpp tests/abi_main.cpp)
  target_link_libraries(ct_abi_tests PRIVATE ct)
  add_test(NAME ct_abi_tests COMMAND ct_abi_tests)
  add_executable(ct_abi_tests_dbgiter tests/abi_a.cpp tests/abi_b.cpp tests/abi_main.cpp)
  target_link_libraries(ct_abi_tests_dbgiter PRIVATE ct)
  target_compile_definitions(ct_abi_tests_dbgiter PRIVATE CT_DEBUG_ITERATORS=1)
  set_source_files_properties(tests/abi_a.cpp PROPERTIES COMPILE_OPTIONS "-DNDEBUG")
  set_source_files_properties(tests/abi_b.cpp PROPERTIES COMPILE_OPTIONS "-UNDEBUG")
  if(NOT CT_DEBUG_ITERATORS)
    add_executable(ct_abi_mixed_link_fail EXCLUDE_FROM_ALL tests/abi_mixed_a.cpp tests/abi_mixed_b.cpp)
    target_link_libraries(ct_abi_mixed_link_fail PRIVATE ct)
    set_source_files_properties(tests/abi_mixed_b.cpp PROPERTIES COMPILE_OPTIONS "-DCT_DEBUG_ITERATORS=1")
    add_test(NAME ct_abi_mixed_debug_iterators_fails_to_link
             COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target ct_abi_mixed_link_fail)
    set_tests_properties(ct_abi_mixed_debug_iterators_fails_to_link PROPERTIES WILL_FAIL TRUE)
  endif()

  # Escrever por um caminho const num mapa (ou alterar uma chave por um iterador) tem de FALHAR a compilacao: cada caso de
  # tests/const_fail.cpp e um executavel que nao compila (WILL_FAIL); o controlo (CT_CASE=0, so o que e valido) compila e corre,
  # por isso uma falha de um caso e da escrita. Os numeros dos casos sao os do cabecalho do ficheiro.
  add_executable(ct_const_fail_control tests/const_fail.cpp)
  target_link_libraries(ct_const_fail_control PRIVATE ct)
  target_compile_definitions(ct_const_fail_control PRIVATE CT_CASE=0)
  add_test(NAME ct_const_fail_control COMMAND ct_const_fail_control)
  foreach(n RANGE 1 11)
    add_executable(ct_const_fail_${n} EXCLUDE_FROM_ALL tests/const_fail.cpp)
    target_link_libraries(ct_const_fail_${n} PRIVATE ct)
    target_compile_definitions(ct_const_fail_${n} PRIVATE CT_CASE=${n})
    add_test(NAME ct_const_fail_${n}_does_not_compile
             COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target ct_const_fail_${n})
    set_tests_properties(ct_const_fail_${n}_does_not_compile PROPERTIES WILL_FAIL TRUE RESOURCE_LOCK ct_const_fail_build)
  endforeach()
endif()

set(CT_PUBLIC_HEADERS
  ct/arena.hpp
  ct/array.hpp
  ct/binary.hpp
  ct/btreemap.hpp
  ct/btreeset.hpp
  ct/deque.hpp
  ct/flatmap.hpp
  ct/function.hpp
  ct/hashmap.hpp
  ct/hashset.hpp
  ct/http.hpp
  ct/http_client.hpp
  ct/http_server.hpp
  ct/ini.hpp
  ct/json.hpp
  ct/json_stream.hpp
  ct/json_writer.hpp
  ct/numconv.hpp
  ct/pool.hpp
  ct/priority_queue.hpp
  ct/ptr.hpp
  ct/queue.hpp
  ct/rectpacker.hpp
  ct/jsregex.hpp
  ct/regex.hpp
  ct/secret.hpp
  ct/socket.hpp
  ct/socket_stream.hpp
  ct/soup.hpp
  ct/stream.hpp
  ct/text.hpp
  ct/unicode.hpp
  ct/slotmap.hpp
  ct/slotmap32.hpp
  ct/sort.hpp
  ct/span.hpp
  ct/stack.hpp
  ct/string.hpp
  ct/thread.hpp
  ct/threadpool.hpp
  ct/tls.hpp
  ct/tls_backend.hpp
  ct/treemap.hpp
  ct/udp_peer.hpp
  ct/variant.hpp
  ct/vector.hpp
  ct/xml.hpp
  ct/xml_reader.hpp
  ct/xml_stream.hpp)

set(CT_HEADER_TARGETS)
foreach(header IN LISTS CT_PUBLIC_HEADERS)
  string(MAKE_C_IDENTIFIER "${header}" target_suffix)
  set(target "ct_header_${target_suffix}")
  add_library(${target} OBJECT tests/header_standalone.cpp)
  target_link_libraries(${target} PRIVATE ct)
  target_compile_definitions(${target} PRIVATE CT_HEADER="${header}")
  list(APPEND CT_HEADER_TARGETS ${target})
endforeach()
if(CT_TLS_MBEDTLS)
  add_library(ct_header_ct_tls_mbedtls_hpp OBJECT tests/header_standalone.cpp)
  target_link_libraries(ct_header_ct_tls_mbedtls_hpp PRIVATE ct ct_tls_mbedtls)
  target_compile_definitions(ct_header_ct_tls_mbedtls_hpp PRIVATE CT_HEADER="ct/tls_mbedtls.hpp")
  list(APPEND CT_HEADER_TARGETS ct_header_ct_tls_mbedtls_hpp)
  add_library(ct_header_ct_dtls_hpp OBJECT tests/header_standalone.cpp)
  target_link_libraries(ct_header_ct_dtls_hpp PRIVATE ct ct_tls_mbedtls)
  target_compile_definitions(ct_header_ct_dtls_hpp PRIVATE CT_HEADER="ct/dtls.hpp")
  list(APPEND CT_HEADER_TARGETS ct_header_ct_dtls_hpp)
endif()
add_custom_target(ct_headers DEPENDS ${CT_HEADER_TARGETS})

add_executable(ct_torture
  tests/torture.cpp)
target_link_libraries(ct_torture PRIVATE ct)

add_executable(ct_numconv_diff tests/numconv_diff.cpp)
target_include_directories(ct_numconv_diff PRIVATE tests)
target_link_libraries(ct_numconv_diff PRIVATE ct)

add_executable(ct_jsregex_cli
  tests/ct_jsregex_cli.cpp)
target_link_libraries(ct_jsregex_cli PRIVATE ct)

if(NOT WIN32)
  add_executable(ct_parsefuzz
    tests/parsefuzz.cpp)
  target_link_libraries(ct_parsefuzz PRIVATE ct)
  add_test(NAME ct_parsefuzz COMMAND ct_parsefuzz all 1500 1)
endif()
endif()

if(CT_BUILD_COMPARE)
  add_library(ct_compare_alloc STATIC bench/compare/alloc_count.cpp bench/compare/eastl_glue.cpp ${CT_COMPARE_SOURCES})
  set_target_properties(ct_compare_alloc PROPERTIES CXX_STANDARD 17)
  target_link_libraries(ct_compare_alloc PUBLIC ct)
  target_include_directories(ct_compare_alloc PRIVATE ${CT_COMPARE_INCLUDES})
  foreach(cmp_name vector map string sort misc extra regex)
    add_executable(cmp_${cmp_name} bench/compare/cmp_${cmp_name}.cpp)
    target_link_libraries(cmp_${cmp_name} PRIVATE ct ct_compare_alloc ${CT_COMPARE_LIBS})
    target_include_directories(cmp_${cmp_name} PRIVATE ${CT_COMPARE_INCLUDES})
    set_target_properties(cmp_${cmp_name} PROPERTIES CXX_STANDARD 17)
  endforeach()
endif()

if(NOT CT_BUILD_BENCH)
  return()
endif()

add_executable(ct_bench
  bench/bench_vector.cpp)
target_link_libraries(ct_bench PRIVATE ct)
target_compile_options(ct_bench PRIVATE ${CT_BENCH_OPTIONS})

add_executable(ct_bench_arena
  bench/bench_arena.cpp)
target_link_libraries(ct_bench_arena PRIVATE ct)
target_compile_options(ct_bench_arena PRIVATE ${CT_BENCH_OPTIONS})

add_executable(ct_bench_pool
  bench/bench_pool.cpp)
target_link_libraries(ct_bench_pool PRIVATE ct)
target_compile_options(ct_bench_pool PRIVATE ${CT_BENCH_OPTIONS})

add_executable(ct_bench_string
  bench/bench_string.cpp)
target_link_libraries(ct_bench_string PRIVATE ct)
target_compile_options(ct_bench_string PRIVATE ${CT_BENCH_OPTIONS})

add_executable(ct_bench_map
  bench/bench_map.cpp)
target_link_libraries(ct_bench_map PRIVATE ct)
target_compile_options(ct_bench_map PRIVATE ${CT_BENCH_OPTIONS})

add_executable(ct_bench_slotmap
  bench/bench_slotmap.cpp)
target_link_libraries(ct_bench_slotmap PRIVATE ct)
target_compile_options(ct_bench_slotmap PRIVATE ${CT_BENCH_OPTIONS})

add_executable(ct_bench_sort
  bench/bench_sort.cpp)
target_link_libraries(ct_bench_sort PRIVATE ct)
target_compile_options(ct_bench_sort PRIVATE ${CT_BENCH_OPTIONS})

add_executable(ct_bench_hot
  bench/bench_hot.cpp)
target_link_libraries(ct_bench_hot PRIVATE ct_threads)
target_compile_options(ct_bench_hot PRIVATE ${CT_BENCH_OPTIONS})

add_executable(ct_bench_more
  bench/bench_more.cpp)
target_link_libraries(ct_bench_more PRIVATE ct_threads)
target_compile_options(ct_bench_more PRIVATE ${CT_BENCH_OPTIONS})

add_executable(ct_bench_regex
  bench/bench_regex.cpp)
target_link_libraries(ct_bench_regex PRIVATE ct)
target_compile_options(ct_bench_regex PRIVATE ${CT_BENCH_OPTIONS})

add_executable(ct_bench_jsregex
  bench/bench_jsregex.cpp)
target_link_libraries(ct_bench_jsregex PRIVATE ct)
target_compile_options(ct_bench_jsregex PRIVATE ${CT_BENCH_OPTIONS})

add_executable(ct_bench_unicode
  bench/bench_unicode.cpp)
target_link_libraries(ct_bench_unicode PRIVATE ct)
target_compile_options(ct_bench_unicode PRIVATE ${CT_BENCH_OPTIONS})

add_executable(ct_bench_deque
  bench/bench_deque.cpp)
target_link_libraries(ct_bench_deque PRIVATE ct)
target_compile_options(ct_bench_deque PRIVATE ${CT_BENCH_OPTIONS})

add_executable(ct_bench_stack
  bench/bench_stack.cpp)
target_link_libraries(ct_bench_stack PRIVATE ct)
target_compile_options(ct_bench_stack PRIVATE ${CT_BENCH_OPTIONS})

add_executable(ct_bench_queue
  bench/bench_queue.cpp)
target_link_libraries(ct_bench_queue PRIVATE ct)
target_compile_options(ct_bench_queue PRIVATE ${CT_BENCH_OPTIONS})

if(CT_PHYS_DIR AND EXISTS "${CT_PHYS_DIR}/src/block_allocator.cpp")
  target_sources(ct_bench_pool PRIVATE "${CT_PHYS_DIR}/src/block_allocator.cpp")
  target_include_directories(ct_bench_pool PRIVATE "${CT_PHYS_DIR}/include")
  target_compile_definitions(ct_bench_pool PRIVATE CT_BENCH_HAVE_PHYS)
endif()
