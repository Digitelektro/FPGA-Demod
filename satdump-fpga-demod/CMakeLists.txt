cmake_minimum_required(VERSION 3.16)

project(fpga_demod_support LANGUAGES CXX)

if(NOT TARGET fpga_demod::fpga_demod)
    find_package(fpga_demod CONFIG REQUIRED)
endif()
option(FPGA_DEMOD_BUILD_TANG_MEGA_60K "Build the Tang Mega 60K UDP demodulator and install its pipelines" OFF)
option(FPGA_DEMOD_ENABLE_BLADERF "Build the bladeRF FPGA Recorder source" ON)
option(FPGA_DEMOD_ENABLE_USRP "Build the USRP FPGA Recorder source when UHD is available" ON)

set(satdump_pipeline_install_dir "share/satdump/resources/pipelines")

add_library(fpga_demod_support SHARED
    main.cpp
    fpga_demod_controls.cpp
    fpga_demod_settings.cpp
    fpga_symbol_queue.cpp
    m2m4_snr_estimator.cpp
    fpga_decoders/module_fpga_ccsds_conv_concat_decoder.cpp
    fpga_decoders/module_fpga_fengyun_ahrpt_decoder.cpp
    fpga_decoders/diff.cpp
)

target_compile_features(fpga_demod_support PRIVATE cxx_std_17)

target_include_directories(fpga_demod_support
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(fpga_demod_support
    PRIVATE
        satdump_core
        fpga_demod::fpga_demod
)

if(FPGA_DEMOD_BUILD_TANG_MEGA_60K)
    target_sources(fpga_demod_support PRIVATE
        fpga_psk_demod/module_fpga_psk_demod.cpp
        fpga_psk_demod/fpga_demod_block.cpp
        fpga_psk_demod/fpga_queued_config_writer.cpp
    )
    target_compile_definitions(fpga_demod_support PRIVATE FPGA_DEMOD_HAS_ETHERNET=1)
    install(DIRECTORY resources/pipelines/
        DESTINATION "${satdump_pipeline_install_dir}"
        FILES_MATCHING PATTERN "*_fpga.json"
    )
endif()

if(FPGA_DEMOD_ENABLE_BLADERF)
    find_path(BLADERF_INCLUDE_DIR libbladeRF.h)
    find_library(BLADERF_LIBRARY NAMES bladeRF bladerf)

    if(BLADERF_INCLUDE_DIR AND BLADERF_LIBRARY)
        include(CheckCXXSourceCompiles)
        include(CMakePushCheckState)
        cmake_push_check_state(RESET)
        set(CMAKE_REQUIRED_INCLUDES "${BLADERF_INCLUDE_DIR}")
        set(CMAKE_REQUIRED_LIBRARIES "${BLADERF_LIBRARY}")
        check_cxx_source_compiles("
            #include <libbladeRF.h>
            int main() {
                return bladerf_sync_config(nullptr, BLADERF_RX_X2, BLADERF_FORMAT_SC8_Q7, 16, 8192, 8, 100);
            }" FPGA_DEMOD_BLADERF_HAS_SC8)
        if(FPGA_DEMOD_BLADERF_HAS_SC8)
            check_cxx_source_compiles("
                #include <libbladeRF.h>
                int main() {
                    uint32_t word = 0;
                    return bladerf_wishbone_master_read(nullptr, 0, &word)
                         | bladerf_wishbone_master_write(nullptr, 0, word);
                }" FPGA_DEMOD_BLADERF_HAS_WISHBONE)
        endif()
        cmake_pop_check_state()
    endif()

    if(BLADERF_INCLUDE_DIR AND BLADERF_LIBRARY AND FPGA_DEMOD_BLADERF_HAS_SC8)
        target_sources(fpga_demod_support PRIVATE
            bladerf/bladerf_fpga_source.cpp
        )
        target_compile_definitions(fpga_demod_support PRIVATE FPGA_DEMOD_HAS_BLADERF=1)
        target_include_directories(fpga_demod_support PRIVATE "${BLADERF_INCLUDE_DIR}")
        target_link_libraries(fpga_demod_support PRIVATE "${BLADERF_LIBRARY}")
        if(FPGA_DEMOD_BLADERF_HAS_WISHBONE)
            target_sources(fpga_demod_support PRIVATE
                bladerf/bladerf_wishbone.cpp
                bladerf/module_bladerf_symbols.cpp
            )
            target_compile_definitions(fpga_demod_support PRIVATE FPGA_DEMOD_HAS_BLADERF_WISHBONE=1)
            install(DIRECTORY resources/pipelines/
                DESTINATION "${satdump_pipeline_install_dir}"
                FILES_MATCHING PATTERN "*_bladerf.json"
            )
        else()
            message(STATUS "bladeRF FPGA symbols module disabled (requires libbladeRF Wishbone access)")
        endif()
    else()
        message(STATUS "bladeRF FPGA source disabled (requires libbladeRF with SC8_Q7)")
    endif()
endif()

if(FPGA_DEMOD_ENABLE_USRP)
    find_package(UHD QUIET)
    if(UHD_FOUND)
        target_sources(fpga_demod_support PRIVATE
            usrp/module_usrp_symbols.cpp
            usrp/usrp_fpga_source.cpp
            usrp/usrp_session.cpp
            usrp/usrp_config_access.cpp
        )
        target_compile_definitions(fpga_demod_support PRIVATE FPGA_DEMOD_HAS_USRP=1)
        target_include_directories(fpga_demod_support PRIVATE ${UHD_INCLUDE_DIRS})
        target_link_libraries(fpga_demod_support PRIVATE ${UHD_LIBRARIES})
        install(DIRECTORY resources/pipelines/
            DESTINATION "${satdump_pipeline_install_dir}"
            FILES_MATCHING PATTERN "*_usrp.json"
        )
    else()
        message(STATUS "USRP FPGA source disabled (requires UHD development files)")
    endif()
endif()

# The host driver is installed two directories above the plugin.
if(APPLE)
    set_property(TARGET fpga_demod_support APPEND PROPERTY INSTALL_RPATH "@loader_path/../..")
elseif(UNIX)
    set_property(TARGET fpga_demod_support APPEND PROPERTY INSTALL_RPATH "$ORIGIN/../..")
endif()

if(MSVC AND NOT FPGA_DEMOD_BUILD_SATDUMP_PLUGIN)
    install(TARGETS fpga_demod_support
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/satdump/plugins"
        RUNTIME_DEPENDENCY_SET satdump_deps
    )
else()
    install(TARGETS fpga_demod_support
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/satdump/plugins"
    )
endif()
