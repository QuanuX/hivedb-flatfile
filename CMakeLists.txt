# Copyright (c) 2026 QuanuX
# SPDX-License-Identifier: AGPL-3.0-only
cmake_minimum_required(VERSION 3.31)
project(HiveDBFlatfile VERSION 0.2.0 LANGUAGES CXX)
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
option(BUILD_TESTING "Exercise delimited file conversion" OFF)
set(HIVE_CLI "" CACHE FILEPATH "Optional path to a full HiveDB 0.1.0 CLI for tests")

set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
add_library(flatfile STATIC src/flatfile.cpp)
add_library(HiveDB::flatfile ALIAS flatfile)
set_target_properties(flatfile PROPERTIES POSITION_INDEPENDENT_CODE ON OUTPUT_NAME hivedb_flatfile)
target_compile_features(flatfile PUBLIC cxx_std_26)
target_include_directories(flatfile PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
add_executable(hive-flatfile src/main.cpp)
target_link_libraries(hive-flatfile PRIVATE HiveDB::flatfile)

set(package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/HiveDBFlatfile")
install(FILES LICENSE NOTICE DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/HiveDBFlatfile")
install(FILES README.md DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/HiveDBFlatfile")
install(TARGETS flatfile EXPORT HiveDBFlatfileTargets ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
install(TARGETS hive-flatfile RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(FILES include/hivedb/flatfile.hpp DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/hivedb")
install(EXPORT HiveDBFlatfileTargets NAMESPACE HiveDB:: DESTINATION "${package_dir}")
configure_package_config_file(cmake/HiveDBFlatfileConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/HiveDBFlatfileConfig.cmake" INSTALL_DESTINATION "${package_dir}")
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/HiveDBFlatfileConfigVersion.cmake"
    COMPATIBILITY ExactVersion)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/HiveDBFlatfileConfig.cmake"
              "${CMAKE_CURRENT_BINARY_DIR}/HiveDBFlatfileConfigVersion.cmake"
        DESTINATION "${package_dir}")

if(BUILD_TESTING)
    enable_testing()
    add_executable(flatfile_test tests/test.cpp)
    target_link_libraries(flatfile_test PRIVATE HiveDB::flatfile)
    add_test(NAME flatfile_types COMMAND flatfile_test)
    if(UNIX)
        add_test(NAME flatfile_cli COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/tests/cli.sh"
                 "$<TARGET_FILE:hive-flatfile>")
        if(HIVE_CLI)
            add_test(NAME flatfile_ticks COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/tests/cli.sh"
                     "$<TARGET_FILE:hive-flatfile>" "${HIVE_CLI}")
        endif()
    endif()
endif()
