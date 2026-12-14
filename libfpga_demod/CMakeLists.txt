cmake_minimum_required(VERSION 3.16)

project(fpga_demod_driver VERSION 0.0.1 LANGUAGES CXX)

include(CMakePackageConfigHelpers)
include(GNUInstallDirs)
find_package(Threads REQUIRED)

option(FPGA_DEMOD_BUILD_TOOLS "Build fpga_demod diagnostic tools" ON)

add_library(fpga_demod SHARED
    src/packetized_iq_sink.cpp
    src/packetized_iq_source.cpp
    src/packetized_config_access.cpp
    src/protocol.cpp
    src/registers.cpp
    src/udp_transport.cpp
)

add_library(fpga_demod::fpga_demod ALIAS fpga_demod)

set_target_properties(fpga_demod PROPERTIES
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
    WINDOWS_EXPORT_ALL_SYMBOLS ON
)

target_compile_features(fpga_demod PUBLIC cxx_std_17)
target_link_libraries(fpga_demod PRIVATE Threads::Threads)

target_include_directories(fpga_demod
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

if(WIN32)
    target_link_libraries(fpga_demod PRIVATE ws2_32)
endif()

if(FPGA_DEMOD_BUILD_TOOLS)
    add_executable(fpga_demod_udp_send_benchmark
        tools/udp_send_benchmark.cpp
    )

    add_executable(fpga_demod_iqpk_send_benchmark
        tools/iqpk_send_benchmark.cpp
    )

    target_link_libraries(fpga_demod_udp_send_benchmark
        PRIVATE
            fpga_demod::fpga_demod
    )

    target_link_libraries(fpga_demod_iqpk_send_benchmark
        PRIVATE
            fpga_demod::fpga_demod
    )
endif()

install(TARGETS fpga_demod
    EXPORT fpga_demodTargets
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

install(DIRECTORY include/fpga_demod
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    FILES_MATCHING PATTERN "*.hpp"
)

set(fpga_demod_cmake_install_dir "${CMAKE_INSTALL_LIBDIR}/cmake/fpga_demod")

configure_package_config_file(
    cmake/fpga_demodConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/fpga_demodConfig.cmake"
    INSTALL_DESTINATION "${fpga_demod_cmake_install_dir}"
)

write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/fpga_demodConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

install(EXPORT fpga_demodTargets
    FILE fpga_demodTargets.cmake
    NAMESPACE fpga_demod::
    DESTINATION "${fpga_demod_cmake_install_dir}"
)

install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/fpga_demodConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/fpga_demodConfigVersion.cmake"
    DESTINATION "${fpga_demod_cmake_install_dir}"
)

configure_file(
    cmake/cmake_uninstall.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/cmake_uninstall.cmake"
    @ONLY
)

if(NOT TARGET uninstall)
    add_custom_target(uninstall
        COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_BINARY_DIR}/cmake_uninstall.cmake"
        COMMENT "Uninstalling fpga_demod"
    )
endif()
