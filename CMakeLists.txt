cmake_minimum_required(VERSION 3.16)

project(fpga_demod_host LANGUAGES CXX)

option(FPGA_DEMOD_BUILD_SATDUMP_PLUGIN "Build the plugin against an installed SatDump" ON)

if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

if(FPGA_DEMOD_BUILD_SATDUMP_PLUGIN)
    set(FPGA_DEMOD_SATDUMP_ROOT "" CACHE PATH "Prefix of the installed SatDump to use")
    set(FPGA_DEMOD_SATDUMP_COMPILE_DEFINITIONS "BUILD_ZIQ=1;ENABLE_I18N=1;HAVE_ARMADILLO=1;USE_OPENCL=1"
        CACHE STRING "Compile definitions matching the installed SatDump build")

    set(satdump_search_options)
    if(FPGA_DEMOD_SATDUMP_ROOT)
        set(satdump_search_options HINTS "${FPGA_DEMOD_SATDUMP_ROOT}" NO_DEFAULT_PATH)
    endif()

    find_path(SATDUMP_INCLUDE_DIR NAMES core/plugin.h
        PATH_SUFFIXES include/satdump satdump
        ${satdump_search_options}
    )
    find_library(SATDUMP_CORE_LIBRARY NAMES satdump_core
        PATH_SUFFIXES "lib/${CMAKE_LIBRARY_ARCHITECTURE}" lib lib64
        ${satdump_search_options}
    )
    if(NOT SATDUMP_INCLUDE_DIR OR NOT SATDUMP_CORE_LIBRARY)
        message(FATAL_ERROR
            "SatDump development headers and satdump_core are required. "
            "Set FPGA_DEMOD_SATDUMP_ROOT to their prefix or use host/build_satdump.sh."
        )
    endif()

    # Match the installed SatDump resource and plugin paths by default.
    get_filename_component(satdump_include_parent "${SATDUMP_INCLUDE_DIR}" DIRECTORY)
    get_filename_component(satdump_prefix "${satdump_include_parent}" DIRECTORY)
    if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
        set(CMAKE_INSTALL_PREFIX "${satdump_prefix}" CACHE PATH "Install prefix" FORCE)
    endif()
    if(NOT DEFINED CMAKE_INSTALL_LIBDIR)
        get_filename_component(satdump_lib_dir "${SATDUMP_CORE_LIBRARY}" DIRECTORY)
        file(RELATIVE_PATH satdump_relative_lib_dir "${satdump_prefix}" "${satdump_lib_dir}")
        if(satdump_relative_lib_dir AND NOT IS_ABSOLUTE "${satdump_relative_lib_dir}" AND NOT satdump_relative_lib_dir MATCHES "^\\.\\.(/|$)")
            set(CMAKE_INSTALL_LIBDIR "${satdump_relative_lib_dir}" CACHE PATH "Library installation directory")
        endif()
    endif()

    find_package(Volk CONFIG REQUIRED)
    add_library(satdump_core SHARED IMPORTED)
    set_target_properties(satdump_core PROPERTIES
        IMPORTED_LOCATION "${SATDUMP_CORE_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${SATDUMP_INCLUDE_DIR}"
        INTERFACE_LINK_LIBRARIES Volk::volk
        INTERFACE_COMPILE_DEFINITIONS "SOURCE_PATH_SIZE=0;${FPGA_DEMOD_SATDUMP_COMPILE_DEFINITIONS}"
    )
endif()

include(GNUInstallDirs)

# Use the host install manifest, which also includes any enabled plugin and pipelines.
configure_file(
    libfpga_demod/cmake/cmake_uninstall.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/cmake_uninstall.cmake"
    @ONLY
)
add_custom_target(uninstall
    COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_BINARY_DIR}/cmake_uninstall.cmake"
    COMMENT "Uninstalling the FPGA demodulator host files"
    VERBATIM
)

add_subdirectory(libfpga_demod)

if(FPGA_DEMOD_BUILD_SATDUMP_PLUGIN)
    add_subdirectory(satdump-fpga-demod)
endif()
