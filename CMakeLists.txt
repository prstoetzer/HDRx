cmake_minimum_required(VERSION 3.16)
project(hdrx VERSION 0.1.2 LANGUAGES C CXX)

# HDRx - an HD Radio (NRSC-5) receiver for Airspy Mini / R2 and Airspy HF+ receivers.
#
#   cmake -S . -B build && cmake --build build -j
#
# Targets: hdrx (command line receiver), hdrx_app (the app HDRx.app or hdrx-app, needs SDL2),
#          hdrx_tests (unit and decode tests).

option(HDRX_NATIVE "Optimize for this machine's CPU (-mcpu/-march=native)" ON)
option(HDRX_BUILD_APP "Build the HDRx app (needs SDL2)" ON)
option(HDRX_SANITIZE "Build with address and undefined-behaviour sanitizers" OFF)
option(HDRX_WITH_AIRSPY "Support Airspy Mini / R2 through libairspy (if found)" ON)
option(HDRX_WITH_AIRSPYHF "Support Airspy HF+ through libairspyhf (if found)" ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

if(APPLE)
    # room in the Mach-O headers for tools/macos/bundle_dylibs.py to rewrite library paths
    add_link_options(-Wl,-headerpad_max_install_names)
endif()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(CheckSymbolExists)
include(CheckCSourceCompiles)
find_package(PkgConfig)
find_package(Threads REQUIRED)

set(IS_ARM64 OFF)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64|ARM64)$" OR CMAKE_OSX_ARCHITECTURES MATCHES "arm64")
    set(IS_ARM64 ON)
endif()
set(IS_X86 OFF)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|i[3-6]86)$" AND NOT CMAKE_OSX_ARCHITECTURES MATCHES "arm64")
    set(IS_X86 ON)
endif()

set(HDRX_ARCH_FLAGS "")
if(HDRX_NATIVE AND NOT CMAKE_CROSSCOMPILING)
    if(IS_ARM64)
        set(HDRX_ARCH_FLAGS -mcpu=native)
    elseif(IS_X86)
        set(HDRX_ARCH_FLAGS -march=native)
    endif()
elseif(IS_ARM64 AND APPLE)
    set(HDRX_ARCH_FLAGS -mcpu=apple-m1)
endif()

if(HDRX_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

# A .pc file can name an include directory that is gone. Homebrew's airspy and
# airspyhf name the one of the libusb they were built with
# (Cellar/libusb/1.0.27/include/libusb-1.0), which disappears when libusb is
# upgraded, and CMake refuses an imported target that names a missing directory.
# Their headers do not include libusb's, so such directories are left out.
function(hdrx_drop_missing_include_dirs target)
    if(NOT TARGET ${target})
        return()
    endif()
    get_target_property(dirs ${target} INTERFACE_INCLUDE_DIRECTORIES)
    if(NOT dirs)
        return()
    endif()
    set(kept "")
    foreach(d IN LISTS dirs)
        if(EXISTS "${d}")
            list(APPEND kept "${d}")
        else()
            message(STATUS "HDRx: ${target} names ${d}, which does not exist; leaving it out")
        endif()
    endforeach()
    set_property(TARGET ${target} PROPERTY INTERFACE_INCLUDE_DIRECTORIES "${kept}")
endfunction()

# ---------------------------------------------------------------- FFTW (for nrsc5)
set(FFTW3F_LIBS "")
set(FFTW3F_INCS "")
set(FFTW3F_LIBDIRS "")
if(PKG_CONFIG_FOUND)
    pkg_check_modules(FFTW3F IMPORTED_TARGET fftw3f)
endif()
if(FFTW3F_FOUND)
    hdrx_drop_missing_include_dirs(PkgConfig::FFTW3F)
    set(FFTW3F_TARGET PkgConfig::FFTW3F)
else()
    find_library(FFTW3F_LIBRARY fftw3f REQUIRED)
    find_path(FFTW3F_INCLUDE fftw3.h REQUIRED)
    add_library(fftw3f_imported UNKNOWN IMPORTED)
    set_target_properties(fftw3f_imported PROPERTIES IMPORTED_LOCATION ${FFTW3F_LIBRARY}
                          INTERFACE_INCLUDE_DIRECTORIES ${FFTW3F_INCLUDE})
    set(FFTW3F_TARGET fftw3f_imported)
endif()

# ---------------------------------------------------------------- FAAD2 with HDC support
file(GLOB FAAD_SOURCES ${CMAKE_SOURCE_DIR}/third_party/faad2/libfaad/*.c)
add_library(faad_hdc STATIC ${FAAD_SOURCES})
target_include_directories(faad_hdc PUBLIC ${CMAKE_SOURCE_DIR}/third_party/faad2/include
                           PRIVATE ${CMAKE_SOURCE_DIR}/third_party/faad2/libfaad)
target_compile_definitions(faad_hdc PRIVATE HDC_SUPPORT APPLY_DRC HAVE_INTTYPES_H=1 HAVE_MEMCPY=1
    HAVE_STRING_H=1 HAVE_STRINGS_H=1 HAVE_SYS_STAT_H=1 HAVE_SYS_TYPES_H=1 HAVE_LRINTF=1
    PACKAGE_VERSION="2.11.2")
target_compile_options(faad_hdc PRIVATE -O2 -w ${HDRX_ARCH_FLAGS})
if(NOT APPLE)
    target_link_libraries(faad_hdc PUBLIC m)
endif()

# ---------------------------------------------------------------- nrsc5 (library part only)
set(NRSC5_DIR ${CMAKE_SOURCE_DIR}/third_party/nrsc5)
set(USE_FAAD2 ON)
set(LIBRARY_DEBUG_LEVEL 5 CACHE STRING "nrsc5 library log level (1=debug .. 5=none)")
set(CMAKE_REQUIRED_FLAGS -std=gnu11)
check_symbol_exists(strndup string.h HAVE_STRNDUP)
check_symbol_exists(CMPLXF complex.h HAVE_CMPLXF)
check_symbol_exists(_Imaginary_I complex.h HAVE_IMAGINARY_I)
check_symbol_exists(_Complex_I complex.h HAVE_COMPLEX_I)
unset(CMAKE_REQUIRED_FLAGS)
configure_file(${NRSC5_DIR}/src/config.h.in ${CMAKE_BINARY_DIR}/nrsc5/config.h)
add_library(nrsc5 STATIC
    ${NRSC5_DIR}/src/acquire.c ${NRSC5_DIR}/src/decode.c ${NRSC5_DIR}/src/frame.c
    ${NRSC5_DIR}/src/here_images.c ${NRSC5_DIR}/src/input.c ${NRSC5_DIR}/src/nrsc5.c
    ${NRSC5_DIR}/src/output.c ${NRSC5_DIR}/src/pids.c ${NRSC5_DIR}/src/rtltcp.c
    ${NRSC5_DIR}/src/sync.c ${NRSC5_DIR}/src/firdecim_cf32.c ${NRSC5_DIR}/src/conv_dec.c
    ${NRSC5_DIR}/src/rs_init.c ${NRSC5_DIR}/src/rs_decode.c ${NRSC5_DIR}/src/unicode.c
    ${NRSC5_DIR}/src/strndup.c
    ${CMAKE_SOURCE_DIR}/third_party/rtlsdr_stub/rtlsdr_stub.c)
target_include_directories(nrsc5 PUBLIC ${NRSC5_DIR}/include
    PRIVATE ${CMAKE_BINARY_DIR}/nrsc5 ${NRSC5_DIR}/src ${CMAKE_SOURCE_DIR}/third_party/rtlsdr_stub)
target_compile_definitions(nrsc5 PRIVATE _GNU_SOURCE HAVE_FAAD2 GIT_COMMIT_HASH="3.2.0+631abc1")
target_compile_options(nrsc5 PRIVATE -std=gnu11 -O3 -w ${HDRX_ARCH_FLAGS})
if(IS_X86)
    target_compile_options(nrsc5 PRIVATE -msse2 -msse3 -mssse3)
    target_compile_definitions(nrsc5 PRIVATE HAVE_SSE2 HAVE_SSE3)
elseif(IS_ARM64)
    target_compile_definitions(nrsc5 PRIVATE HAVE_NEON)
endif()
target_link_libraries(nrsc5 PUBLIC faad_hdc ${FFTW3F_TARGET} Threads::Threads)
if(NOT APPLE)
    target_link_libraries(nrsc5 PUBLIC m)
endif()

# ---------------------------------------------------------------- receivers
set(HDRX_DEVICE_DEFS "")
set(HDRX_DEVICE_LIBS "")
if(HDRX_WITH_AIRSPY AND PKG_CONFIG_FOUND)
    pkg_check_modules(AIRSPY IMPORTED_TARGET libairspy)
    if(AIRSPY_FOUND)
        hdrx_drop_missing_include_dirs(PkgConfig::AIRSPY)
        list(APPEND HDRX_DEVICE_DEFS HDRX_HAVE_AIRSPY=1)
        list(APPEND HDRX_DEVICE_LIBS PkgConfig::AIRSPY)
    endif()
endif()
if(HDRX_WITH_AIRSPYHF AND PKG_CONFIG_FOUND)
    pkg_check_modules(AIRSPYHF IMPORTED_TARGET libairspyhf)
    if(AIRSPYHF_FOUND)
        hdrx_drop_missing_include_dirs(PkgConfig::AIRSPYHF)
        list(APPEND HDRX_DEVICE_DEFS HDRX_HAVE_AIRSPYHF=1)
        list(APPEND HDRX_DEVICE_LIBS PkgConfig::AIRSPYHF)
    endif()
endif()
message(STATUS "HDRx: libairspy ${AIRSPY_FOUND} (${AIRSPY_VERSION}), libairspyhf ${AIRSPYHF_FOUND} (${AIRSPYHF_VERSION})")

# ---------------------------------------------------------------- SDL2 (audio for the CLI, everything for the app)
set(HDRX_HAVE_SDL OFF)
find_package(SDL2 CONFIG QUIET)
if(SDL2_FOUND)
    set(HDRX_HAVE_SDL ON)
    if(TARGET SDL2::SDL2)
        set(SDL_TARGET SDL2::SDL2)
    else()
        set(SDL_TARGET ${SDL2_LIBRARIES})
    endif()
elseif(PKG_CONFIG_FOUND)
    pkg_check_modules(SDL2PC IMPORTED_TARGET sdl2)
    if(SDL2PC_FOUND)
        hdrx_drop_missing_include_dirs(PkgConfig::SDL2PC)
        set(HDRX_HAVE_SDL ON)
        set(SDL_TARGET PkgConfig::SDL2PC)
    endif()
endif()
message(STATUS "HDRx: SDL2 ${HDRX_HAVE_SDL}")

# ---------------------------------------------------------------- core library
set(HDRX_WARN -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-missing-field-initializers)
file(GLOB HDRX_CORE_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_SOURCE_DIR}/src/util/*.cpp ${CMAKE_SOURCE_DIR}/src/dsp/*.cpp
    ${CMAKE_SOURCE_DIR}/src/tuner/*.cpp ${CMAKE_SOURCE_DIR}/src/radio/*.cpp)
add_library(hdrx_core STATIC ${HDRX_CORE_SOURCES})
target_include_directories(hdrx_core PUBLIC ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/third_party/stb)
target_compile_definitions(hdrx_core PUBLIC HDRX_VERSION="${PROJECT_VERSION}" ${HDRX_DEVICE_DEFS})
target_compile_options(hdrx_core PRIVATE ${HDRX_WARN} ${HDRX_ARCH_FLAGS} -fno-math-errno -ffp-contract=fast)
target_link_libraries(hdrx_core PUBLIC nrsc5 ${HDRX_DEVICE_LIBS} Threads::Threads)

if(HDRX_HAVE_SDL)
    add_library(hdrx_sdlaudio STATIC ${CMAKE_SOURCE_DIR}/src/audio/sdl_audio.cpp)
    target_link_libraries(hdrx_sdlaudio PUBLIC hdrx_core ${SDL_TARGET})
    target_compile_options(hdrx_sdlaudio PRIVATE ${HDRX_WARN} ${HDRX_ARCH_FLAGS})
    target_compile_definitions(hdrx_sdlaudio PUBLIC HDRX_HAVE_SDL=1)
endif()

# ---------------------------------------------------------------- command line receiver
add_executable(hdrx ${CMAKE_SOURCE_DIR}/cli/main.cpp)
target_compile_options(hdrx PRIVATE ${HDRX_WARN} ${HDRX_ARCH_FLAGS})
target_link_libraries(hdrx PRIVATE hdrx_core)
if(HDRX_HAVE_SDL)
    target_link_libraries(hdrx PRIVATE hdrx_sdlaudio)
endif()

# ---------------------------------------------------------------- tests
add_executable(hdrx_tests ${CMAKE_SOURCE_DIR}/tests/unit_tests.cpp)
target_compile_options(hdrx_tests PRIVATE ${HDRX_WARN} ${HDRX_ARCH_FLAGS})
target_link_libraries(hdrx_tests PRIVATE hdrx_core)

# ---------------------------------------------------------------- the app
if(HDRX_BUILD_APP AND HDRX_HAVE_SDL)
    set(IMGUI_DIR ${CMAKE_SOURCE_DIR}/third_party/imgui)
    add_library(imgui STATIC
        ${IMGUI_DIR}/imgui.cpp ${IMGUI_DIR}/imgui_draw.cpp ${IMGUI_DIR}/imgui_tables.cpp
        ${IMGUI_DIR}/imgui_widgets.cpp
        ${IMGUI_DIR}/backends/imgui_impl_sdl2.cpp ${IMGUI_DIR}/backends/imgui_impl_sdlrenderer2.cpp)
    target_include_directories(imgui PUBLIC ${IMGUI_DIR} ${IMGUI_DIR}/backends)
    target_link_libraries(imgui PUBLIC ${SDL_TARGET})
    target_compile_options(imgui PRIVATE -O2 ${HDRX_ARCH_FLAGS})

    set(FONT_CPP ${CMAKE_BINARY_DIR}/generated/fonts.cpp)
    add_custom_command(OUTPUT ${FONT_CPP}
        COMMAND ${CMAKE_COMMAND} -DOUT=${FONT_CPP} "-DNAMES=font_roboto_medium\\;font_cousine"
                "-DFILES=${CMAKE_SOURCE_DIR}/third_party/fonts/Roboto-Medium.ttf\\;${CMAKE_SOURCE_DIR}/third_party/fonts/Cousine-Regular.ttf"
                -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
        DEPENDS ${CMAKE_SOURCE_DIR}/cmake/embed.cmake ${CMAKE_SOURCE_DIR}/third_party/fonts/Roboto-Medium.ttf
                ${CMAKE_SOURCE_DIR}/third_party/fonts/Cousine-Regular.ttf
        COMMENT "Embedding fonts")

    file(GLOB HDRX_APP_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/app/*.cpp)
    # not "HDRx": on a case-insensitive disk its build directory would be the CLI's (hdrx)
    set(APP_NAME hdrx_app)
    if(APPLE)
        set(MACOSX_BUNDLE_ICON_FILE HDRx.icns)
        set(ICON_FILE ${CMAKE_SOURCE_DIR}/tools/macos/HDRx.icns)
        set(APP_EXTRA "")
        if(EXISTS ${ICON_FILE})
            set(APP_EXTRA ${ICON_FILE})
            set_source_files_properties(${ICON_FILE} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
        endif()
        add_executable(${APP_NAME} MACOSX_BUNDLE ${HDRX_APP_SOURCES} ${FONT_CPP} ${APP_EXTRA})
        if(CMAKE_OSX_DEPLOYMENT_TARGET)
            set(HDRX_MIN_MACOS ${CMAKE_OSX_DEPLOYMENT_TARGET})
        else()
            set(HDRX_MIN_MACOS 13.0)
        endif()
        set_target_properties(${APP_NAME} PROPERTIES
            MACOSX_BUNDLE_INFO_PLIST ${CMAKE_SOURCE_DIR}/tools/macos/Info.plist.in
            MACOSX_BUNDLE_BUNDLE_NAME "HDRx"
            MACOSX_BUNDLE_GUI_IDENTIFIER "org.n8hm.hdrx"
            MACOSX_BUNDLE_ICON_FILE HDRx.icns
            MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
            MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION}
            MACOSX_BUNDLE_COPYRIGHT "GPL-3.0-or-later. Uses nrsc5, FAAD2, FFTW, SDL, libairspy, libairspyhf, Dear ImGui."
            OUTPUT_NAME "HDRx")
    else()
        add_executable(${APP_NAME} ${HDRX_APP_SOURCES} ${FONT_CPP})
        set_target_properties(${APP_NAME} PROPERTIES OUTPUT_NAME hdrx-app)
    endif()
    target_include_directories(${APP_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/app)
    target_compile_options(${APP_NAME} PRIVATE ${HDRX_WARN} ${HDRX_ARCH_FLAGS})
    target_link_libraries(${APP_NAME} PRIVATE hdrx_core hdrx_sdlaudio imgui)
    message(STATUS "HDRx: building the app")
endif()

install(TARGETS hdrx RUNTIME DESTINATION bin)
if(TARGET hdrx_app AND APPLE)
    install(TARGETS hdrx_app BUNDLE DESTINATION /Applications)
endif()
