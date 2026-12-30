# One file for three users: ESP-IDF, a project that adds this repository to its own CMake build, and
# this repository's own tests.
set(DEVICE_KIT_SOURCES
  src/duty_cycle.cpp
  src/hash_log.cpp
  src/lora.cpp
  src/radio_keys.cpp
  src/sealed_message.cpp)

if(ESP_PLATFORM)
  idf_component_register(
    SRCS ${DEVICE_KIT_SOURCES} src/psa_aes_gcm.cpp
    INCLUDE_DIRS include
    PRIV_REQUIRES mbedtls)
  target_compile_options(${COMPONENT_LIB} PRIVATE -std=c++17 -Wall -Wextra -Wconversion -Wshadow)
  return()
endif()

cmake_minimum_required(VERSION 3.24)
project(device_kit LANGUAGES C CXX)
set(DEVICE_KIT_WARNINGS
  -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow -Wold-style-cast -Werror)

if(PROJECT_IS_TOP_LEVEL)
  set(CMAKE_CXX_STANDARD 17)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  set(CMAKE_CXX_EXTENSIONS OFF)
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all)
  add_link_options(-fsanitize=address,undefined)
endif()

add_library(device_kit STATIC ${DEVICE_KIT_SOURCES})
target_compile_features(device_kit PUBLIC cxx_std_17)
target_compile_options(device_kit PRIVATE ${DEVICE_KIT_WARNINGS})
target_include_directories(device_kit PUBLIC include)

# AES through the PSA Crypto interface. TF-PSA-Crypto is the library that ESP-IDF has too. 1.1 is its
# branch with long-term support. Leave it out with DEVICE_KIT_PSA=OFF.
option(DEVICE_KIT_PSA "Build the encryption for a laptop" ON)
if(DEVICE_KIT_PSA)
  include(FetchContent)
  FetchContent_Declare(psa_crypto
    URL https://github.com/Mbed-TLS/TF-PSA-Crypto/releases/download/tf-psa-crypto-1.1.2/tf-psa-crypto-1.1.2.tar.bz2
    URL_HASH SHA256=799764c15cebd0d8cc161c71f9601009b2992f471828739fb4d72573b87f8298
    SYSTEM EXCLUDE_FROM_ALL)
  # It uses an old way to declare options, which only looks at the cache.
  foreach(PART ENABLE_TESTING ENABLE_PROGRAMS GEN_FILES)
    set(${PART} OFF CACHE BOOL "In TF-PSA-Crypto" FORCE)
  endforeach()
  FetchContent_MakeAvailable(psa_crypto)
  add_library(device_kit_psa STATIC src/psa_aes_gcm.cpp)
  target_compile_options(device_kit_psa PRIVATE ${DEVICE_KIT_WARNINGS})
  target_link_libraries(device_kit_psa PUBLIC device_kit PRIVATE tfpsacrypto)
endif()

# Simulated flash and radio, and SHA-256 from the operating system, for tests and demos on a laptop.
add_library(device_kit_testing STATIC
  testing/sha256_host.cpp
  testing/simulated_flash.cpp
  testing/simulated_radio.cpp)
target_compile_options(device_kit_testing PRIVATE ${DEVICE_KIT_WARNINGS})
target_include_directories(device_kit_testing PUBLIC testing)
target_link_libraries(device_kit_testing PUBLIC device_kit)
if(NOT APPLE)
  find_package(OpenSSL REQUIRED)
  target_link_libraries(device_kit_testing PRIVATE OpenSSL::Crypto)
endif()

if(PROJECT_IS_TOP_LEVEL)
  FetchContent_Declare(googletest
    URL https://github.com/google/googletest/releases/download/v1.18.0/googletest-1.18.0.tar.gz
    URL_HASH SHA256=6e3191c1455468b3fc35a417fb565c1c5071aee1b7e7f85e30cf48a98d37d8b5
    SYSTEM)
  set(INSTALL_GTEST OFF)
  FetchContent_MakeAvailable(googletest)
  add_executable(device_kit_tests
    tests/duty_cycle_test.cpp
    tests/hash_log_test.cpp
    tests/lora_test.cpp
    tests/radio_keys_test.cpp
    tests/sealed_message_test.cpp
    tests/simulated_flash_test.cpp)
  target_compile_options(device_kit_tests PRIVATE ${DEVICE_KIT_WARNINGS})
  target_link_libraries(device_kit_tests PRIVATE device_kit_testing device_kit_psa GTest::gtest_main)
  enable_testing()
  include(GoogleTest)
  gtest_discover_tests(device_kit_tests)
endif()
