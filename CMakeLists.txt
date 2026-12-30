cmake_minimum_required(VERSION 3.17)

project(Afterimage
    VERSION 0.1.0
    LANGUAGES C CXX
)

# Check the compiler target, not the build host. A 64-bit pointer alone
# does not distinguish an x64 target from an ARM64 target.
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Afterimage requires an x64 target. Version 0.1.0-alpha.1 was the last 32-bit Windows release.")
endif()
include(CheckCXXSourceCompiles)
check_cxx_source_compiles([=[
    #if (!defined(_M_X64) && !defined(__x86_64__)) || defined(_M_ARM64EC)
    #error Expected an x64 compiler target
    #endif
    int main() { return 0; }
]=] AFTERIMAGE_TARGET_X64)
if(NOT AFTERIMAGE_TARGET_X64)
    message(FATAL_ERROR "Afterimage requires an x64 compiler target (AMD64 or Intel 64).")
endif()

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" AFTERIMAGE_DISPLAY_VERSION LIMIT_COUNT 1)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
if(NOT AFTERIMAGE_DISPLAY_VERSION MATCHES "^${PROJECT_VERSION}(-[A-Za-z0-9.-]+)?$")
    message(FATAL_ERROR "VERSION must match the numeric project version")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(AFTERIMAGE_BUILD_TESTS "Build Afterimage tests" ON)
option(AFTERIMAGE_BUILD_DESKTOP "Build the Qt desktop application" ON)

include(FetchContent)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

# SHA-256 implementation. Pin the exact revision for reproducible builds.
FetchContent_Declare(
    hash_library
    GIT_REPOSITORY https://github.com/stbrumme/hash-library.git
    GIT_TAG d389d18112bcf7e4786ec5e8723f3658a7f433d7
)

FetchContent_GetProperties(hash_library)

if(NOT hash_library_POPULATED)
    FetchContent_Populate(hash_library)
endif()

# ---------------------------------------------------------
# SQLite
# ---------------------------------------------------------

# Official amalgamation SHA3-256 published by sqlite.org.
FetchContent_Declare(
    sqlite
    URL https://www.sqlite.org/2026/sqlite-amalgamation-3540100.zip
    URL_HASH
        SHA3_256=92281c86e2957f9b9305890f9ac04204caa7b677cc868dc326d942689df28e30
)

FetchContent_GetProperties(sqlite)

if(NOT sqlite_POPULATED)
    FetchContent_Populate(sqlite)
endif()

add_library(afterimage-sqlite STATIC
    ${sqlite_SOURCE_DIR}/sqlite3.c
)
target_compile_definitions(afterimage-sqlite PRIVATE SQLITE_ENABLE_FTS5)

target_include_directories(afterimage-sqlite
    PUBLIC
        ${sqlite_SOURCE_DIR}
)

add_library(afterimage-sha256 STATIC
    ${hash_library_SOURCE_DIR}/sha256.cpp
)

target_include_directories(afterimage-sha256
    PUBLIC
        ${hash_library_SOURCE_DIR}
)

# ---------------------------------------------------------
# Core
# ---------------------------------------------------------

FetchContent_Declare(utf8proc
    URL https://codeload.github.com/JuliaStrings/utf8proc/tar.gz/refs/tags/v2.12.0
    URL_HASH SHA256=f564011d38b2888d583d510b08e69ffa15aa117155db1b9b49ef1dfe1fa25111)
FetchContent_GetProperties(utf8proc)
if(NOT utf8proc_POPULATED)
    FetchContent_Populate(utf8proc)
endif()
add_library(afterimage-utf8proc STATIC "${utf8proc_SOURCE_DIR}/utf8proc.c")
target_include_directories(afterimage-utf8proc SYSTEM PUBLIC "${utf8proc_SOURCE_DIR}")
target_compile_definitions(afterimage-utf8proc PUBLIC UTF8PROC_STATIC)
configure_file("${utf8proc_SOURCE_DIR}/LICENSE.md" "metadata-notices/utf8proc.txt" COPYONLY)

add_library(afterimage-core
    src/core/crop.cpp
    src/core/film_negative.cpp
    src/core/uuid.cpp
    src/core/file_hash.cpp
    src/core/file_hasher.cpp
    src/core/file_inspector.cpp
    src/core/master_tone_curve.cpp
    src/core/file_publication.cpp
    src/core/photo_file_type.cpp
    src/core/xmp_association.cpp
    src/core/metadata_filter.cpp
    src/core/collection.cpp
    src/core/metadata_normalization.cpp
    src/core/asset.cpp
    src/core/photo.cpp

    src/application/import_file_placer.cpp
    src/application/move_source_cleanup.cpp
    src/application/import_service.cpp
    src/application/import_batch_planner.cpp
    src/application/batch_import_service.cpp
    src/application/library_session.cpp
    src/application/edit_history.cpp
    src/bootstrap/sqlite_library.cpp

    src/persistence/sqlite_database.cpp
    src/persistence/catalog_schema.cpp
    src/persistence/sqlite_catalog_repository.cpp
)

target_include_directories(afterimage-core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(afterimage-core
    PRIVATE
        afterimage-sha256
        afterimage-sqlite
        afterimage-utf8proc
)

if(WIN32)
    target_link_libraries(afterimage-core
        PRIVATE
            ole32
    )
elseif(UNIX)
    target_link_libraries(afterimage-core
        PRIVATE
            uuid
    )
endif()

if(MSVC)
    target_compile_options(
        afterimage-core
        PRIVATE
            /W4
            /permissive-
    )
else()
    target_compile_options(
        afterimage-core
        PRIVATE
            -Wall
            -Wextra
            -Wpedantic
    )
endif()

# ---------------------------------------------------------
# Qt desktop application
# ---------------------------------------------------------

add_library(afterimage-render STATIC
    src/imaging/linear_rgb.cpp
    src/imaging/master_tone_curve_evaluator.cpp
    src/imaging/rgb_histogram.cpp
    src/imaging/romm_rgb.cpp
)
target_include_directories(afterimage-render PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")

# LittleCMS core only. Static linking makes the qualified CMM part of the executable.
set(LCMS2_BUILD_SHARED OFF)
set(LCMS2_BUILD_STATIC ON)
set(LCMS2_BUILD_TOOLS OFF)
set(LCMS2_BUILD_TESTS OFF)
set(LCMS2_WITH_THREADS ON)
set(LCMS2_WITH_FASTFLOAT OFF)
set(LCMS2_WITH_THREADED_PLUGIN OFF)
FetchContent_Declare(lcms
    URL https://github.com/mm2/Little-CMS/releases/download/lcms2.19/lcms2-2.19.tar.gz
    URL_HASH SHA256=49e7e134e4299733dd0eda434fa468997a28ab3d33fa397c642b03644f552216)
FetchContent_MakeAvailable(lcms)
target_include_directories(lcms2 SYSTEM INTERFACE "$<BUILD_INTERFACE:${lcms_SOURCE_DIR}/include>")
if(WIN32)
    target_compile_definitions(lcms2 PRIVATE WINVER=0x0601 _WIN32_WINNT=0x0601)
endif()

set(afterimage_srgb_profile "${CMAKE_CURRENT_SOURCE_DIR}/src/imaging/profiles/sRGB2014.icc")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${afterimage_srgb_profile}")
file(SHA256 "${afterimage_srgb_profile}" afterimage_srgb_sha256)
if(NOT afterimage_srgb_sha256 STREQUAL "384b832de3412066743b52a75ee906b6fb9fb8d9e09e936fc2c43223815c6e0a")
    message(FATAL_ERROR "The pinned sRGB output profile has changed")
endif()
file(READ "${afterimage_srgb_profile}" afterimage_srgb_hex HEX)
string(REGEX REPLACE "(..)" "0x\\1," afterimage_srgb_array "${afterimage_srgb_hex}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/embedded_srgb.inc" CONTENT "${afterimage_srgb_array}\n")
configure_file("${lcms_SOURCE_DIR}/LICENSE" "lcms-notices/LICENSE" COPYONLY)

add_library(afterimage-color STATIC src/imaging/color_management.cpp src/imaging/jpeg_icc.cpp)
target_include_directories(afterimage-color PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src"
    PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(afterimage-color PRIVATE afterimage-core lcms2)

include(cmake/MetadataDependencies.cmake)
add_library(afterimage-metadata STATIC
    src/application/asset_metadata_discovery.cpp
    src/application/metadata_discovery_batch.cpp
    src/application/xmp_sidecar_discovery.cpp
    src/application/jpeg_metadata_reader.cpp)
target_include_directories(afterimage-metadata PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_include_directories(afterimage-metadata SYSTEM PRIVATE
    "${adobe_xmp_SOURCE_DIR}" "${adobe_xmp_SOURCE_DIR}/public/include")
target_compile_definitions(afterimage-metadata PRIVATE XMP_StaticBuild=1
    $<$<PLATFORM_ID:Windows>:WIN_ENV=1> $<$<PLATFORM_ID:Linux>:UNIX_ENV=1>)
target_link_libraries(afterimage-metadata PRIVATE afterimage-core XMPFilesStatic XMPCoreStatic expat zlibstatic)
if(UNIX)
    find_package(Threads REQUIRED)
    target_link_libraries(afterimage-metadata PRIVATE Threads::Threads "${CMAKE_DL_LIBS}")
endif()

if(AFTERIMAGE_BUILD_DESKTOP)
    find_package(Qt5 5.15.19 EXACT CONFIG REQUIRED COMPONENTS Widgets)

    FetchContent_Declare(
        libraw
        URL https://www.libraw.org/data/LibRaw-0.22.3.tar.gz
        URL_HASH SHA256=789f3c33466210a1a0907f747a97c715d21bbf4af712f257fcbbd90111b227e4
    )

    FetchContent_GetProperties(libraw)
    if(NOT libraw_POPULATED)
        FetchContent_Populate(libraw)
    endif()

    # Use the qualified upstream source list and built-in decoders. Keep the
    # replaceable runtime separate from Afterimage and retain upstream notices.
    file(READ "${libraw_SOURCE_DIR}/Makefile.am" libraw_makefile)
    string(REGEX MATCH "lib_libraw_a_SOURCES = [^=]*lib_libraw_r_a_CXXFLAGS"
        libraw_source_block "${libraw_makefile}")
    string(REGEX MATCHALL "src/[a-zA-Z0-9_/]+[.]cpp" libraw_sources "${libraw_source_block}")
    list(TRANSFORM libraw_sources PREPEND "${libraw_SOURCE_DIR}/")

    # Apply the small 0.22.3 fixes in the build tree, including when the source
    # tree is provided by a cache. Resolve quoted includes from the original file.
    function(libraw_build_copy path before after)
        set(original "${libraw_SOURCE_DIR}/${path}")
        set(generated "${CMAKE_CURRENT_BINARY_DIR}/libraw-compat/${path}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${original}")
        file(READ "${original}" contents)
        string(FIND "${contents}" "${before}" replacement_offset)
        if(replacement_offset EQUAL -1)
            message(FATAL_ERROR "The LibRaw 0.22.3 compatibility fix no longer matches ${path}")
        endif()
        string(REPLACE "${before}" "${after}" contents "${contents}")
        file(GENERATE OUTPUT "${generated}" CONTENT
            "// Modified by the Afterimage project. See THIRD_PARTY_NOTICES.md.\n${contents}")
        get_filename_component(original_dir "${original}" DIRECTORY)
        set_source_files_properties("${generated}" PROPERTIES INCLUDE_DIRECTORIES "${original_dir}")
        list(REMOVE_ITEM libraw_sources "${original}")
        list(APPEND libraw_sources "${generated}")
        set(libraw_sources "${libraw_sources}" PARENT_SCOPE)
    endfunction()

    libraw_build_copy(src/decompressors/losslessjpeg.cpp
        "#define ZERO(a)" "#undef ZERO\n#define ZERO(a)")
    # Keep the literal indentation to match the pinned source.
    libraw_build_copy(src/write/file_write.cpp [=[
  sprintf(th->date, "%04d:%02d:%02d %02d:%02d:%02d", t->tm_year + 1900,
          t->tm_mon + 1, t->tm_mday, t->tm_hour, t->tm_min, t->tm_sec);
]=] [=[
  if (!t || !strftime(th->date, sizeof(th->date), "%Y:%m:%d %H:%M:%S", t))
    th->date[0] = '\0';
]=])

    add_library(afterimage-libraw SHARED ${libraw_sources})
    target_include_directories(afterimage-libraw SYSTEM PUBLIC "${libraw_SOURCE_DIR}")
    target_compile_definitions(afterimage-libraw PRIVATE LIBRAW_BUILDLIB LIBRAW_CALLOC_RAWSTORE)
    if(MSVC)
        target_compile_definitions(afterimage-libraw
            PRIVATE WIN32 WINVER=0x0601 _WIN32_WINNT=0x0601 NOMINMAX _CRT_SECURE_NO_WARNINGS)
        target_compile_options(afterimage-libraw PRIVATE /utf-8)
    elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        # Fuji serial strings deliberately use bounded snprintf and can be clipped.
        set_source_files_properties("${libraw_SOURCE_DIR}/src/metadata/fuji.cpp"
            PROPERTIES COMPILE_OPTIONS -Wno-format-truncation)
    endif()
    foreach(notice IN ITEMS COPYRIGHT LICENSE.LGPL LICENSE.CDDL)
        configure_file("${libraw_SOURCE_DIR}/${notice}" "libraw-notices/${notice}" COPYONLY)
    endforeach()

    add_library(afterimage-imaging STATIC src/imaging/raw_preview.cpp src/imaging/raw_source.cpp)
    target_include_directories(afterimage-imaging PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(afterimage-imaging PRIVATE afterimage-libraw afterimage-core afterimage-render)
    target_sources(afterimage-imaging PRIVATE src/imaging/raw_asset_metadata.cpp)
    target_link_libraries(afterimage-metadata PRIVATE afterimage-imaging)
    target_compile_definitions(afterimage-metadata PUBLIC AFTERIMAGE_NATIVE_METADATA=1)
    if(MSVC)
        target_compile_options(afterimage-imaging PRIVATE /W4 /permissive-)
    else()
        target_compile_options(afterimage-imaging PRIVATE -Wall -Wextra -Wpedantic)
    endif()

    add_library(afterimage-qt-shell STATIC
        src/frontend/catalog_photo_model.cpp
        src/frontend/asset_metadata_view.cpp
        src/frontend/export_file.cpp
        src/frontend/import_preview_dialog.cpp
        src/frontend/import_recovery_dialog.cpp
        src/frontend/import_worker.cpp
        src/frontend/main_window.cpp
        src/frontend/film_negative_dialog.cpp
        src/frontend/managed_render.cpp
        src/frontend/monitor_profile_provider.cpp
        src/frontend/photo_edit.cpp
        src/frontend/batch_export.cpp
        src/frontend/photo_histogram_view.cpp
        src/frontend/photo_preview.cpp
        src/frontend/thumbnail_cache.cpp
        src/frontend/edited_thumbnail.cpp
        src/frontend/thumbnail_delegate.cpp
    )
    target_link_libraries(afterimage-qt-shell PUBLIC afterimage-core Qt5::Widgets
        PRIVATE afterimage-imaging afterimage-render afterimage-color afterimage-metadata)
    if(WIN32)
        target_link_libraries(afterimage-qt-shell PRIVATE mscms gdi32 bcrypt)
    elseif(UNIX)
        find_package(X11 QUIET)
        if(TARGET X11::X11)
            target_compile_definitions(afterimage-qt-shell PRIVATE AFTERIMAGE_X11_PROFILE)
            target_link_libraries(afterimage-qt-shell PRIVATE X11::X11)
            if(TARGET X11::Xrandr)
                target_compile_definitions(afterimage-qt-shell PRIVATE AFTERIMAGE_XRANDR_PROFILE)
                target_link_libraries(afterimage-qt-shell PRIVATE X11::Xrandr)
            endif()
        endif()
    endif()

    add_executable(afterimage WIN32 src/frontend/main.cpp)
    target_link_libraries(afterimage PRIVATE afterimage-qt-shell)
    target_compile_definitions(afterimage PRIVATE AFTERIMAGE_DISPLAY_VERSION="${AFTERIMAGE_DISPLAY_VERSION}")
endif()

# ---------------------------------------------------------
# Tests
# ---------------------------------------------------------

if(AFTERIMAGE_BUILD_TESTS)

    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)

    FetchContent_Declare(
        googletest
        GIT_REPOSITORY https://github.com/google/googletest.git
        GIT_TAG v1.14.0
    )

    FetchContent_MakeAvailable(googletest)

    enable_testing()

    add_executable(afterimage-tests
        tests/core/strong_id_tests.cpp
        tests/core/file_hash_tests.cpp
        tests/core/file_hasher_tests.cpp
        tests/core/file_inspector_tests.cpp
        tests/core/asset_tests.cpp
        tests/core/photo_tests.cpp
        tests/core/photo_file_type_tests.cpp
        tests/imaging/linear_rgb_tests.cpp
        tests/imaging/straightening_tests.cpp
        tests/imaging/highlights_shadows_tests.cpp
        tests/imaging/saturation_vibrance_tests.cpp
        tests/imaging/sharpening_tests.cpp
        tests/imaging/noise_tests.cpp
        tests/imaging/film_negative_tests.cpp
        tests/imaging/color_management_tests.cpp
        tests/imaging/master_tone_curve_tests.cpp
        tests/imaging/rgb_histogram_tests.cpp

        tests/application/managed_copy_import_tests.cpp
        tests/application/managed_move_import_tests.cpp
        tests/application/import_service_tests.cpp
        tests/application/import_batch_planner_tests.cpp
        tests/application/batch_import_service_tests.cpp
        tests/application/library_session_tests.cpp
        tests/application/asset_metadata_tests.cpp
        tests/application/metadata_discovery_batch_tests.cpp

        tests/persistence/sqlite_database_tests.cpp
        tests/persistence/catalog_schema_tests.cpp

        tests/catalog/sqlite_catalog_repository_tests.cpp
    )

    if(MSVC)
        target_compile_options(afterimage-tests PRIVATE /W4 /permissive-)
    else()
        target_compile_options(afterimage-tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()

    target_link_libraries(afterimage-tests
        PRIVATE
            afterimage-core
            afterimage-render
            afterimage-color
            afterimage-metadata
            lcms2
            GTest::gtest_main
    )

    # Only the test executables can observe or admit experimental cache memory.
    add_library(afterimage-memory-study STATIC
        tests/qualification/memory_observation.cpp
        tests/qualification/adaptive_admission.cpp)
    if(WIN32)
        target_link_libraries(afterimage-memory-study PRIVATE Psapi)
    endif()
    target_sources(afterimage-tests PRIVATE
        tests/qualification/memory_budget_tests.cpp
        tests/qualification/adaptive_admission_tests.cpp)
    target_link_libraries(afterimage-tests PRIVATE afterimage-memory-study)

    include(GoogleTest)
    gtest_discover_tests(afterimage-tests)

    if(AFTERIMAGE_BUILD_DESKTOP)
        add_executable(afterimage-qt-probe tests/frontend/qt_compatibility_probe.cpp)
        target_link_libraries(afterimage-qt-probe PRIVATE afterimage-core Qt5::Widgets)

        add_executable(afterimage-qt-shell-test tests/frontend/catalog_lifecycle_test.cpp tests/frontend/sharpening_study.cpp)
        target_link_libraries(afterimage-qt-shell-test PRIVATE afterimage-qt-shell afterimage-memory-study)
        add_executable(afterimage-mvp-qualification tests/frontend/mvp_qualification.cpp)
        target_link_libraries(afterimage-mvp-qualification PRIVATE afterimage-qt-shell)
        if(WIN32)
            target_link_libraries(afterimage-qt-shell-test PRIVATE Psapi)
        endif()

        set(qt_test_runner "${CMAKE_CURRENT_SOURCE_DIR}/tests/frontend/run_offscreen_test.cmake")
        add_test(NAME AfterimageQt.OffscreenSmoke COMMAND "${CMAKE_COMMAND}"
            "-Dtest_executable=$<TARGET_FILE:afterimage-qt-probe>"
            "-Dqt_runtime_dir=$<TARGET_FILE_DIR:Qt5::Core>"
            -Dtest_timeout=20
            -P "${qt_test_runner}")
        # The whole-process watchdog covers the same offscreen lifecycle on
        # both platforms. Readiness deadlines inside the test are independent.
        set(lifecycle_timeout "$<IF:$<CONFIG:Debug>,450,220>")
        set(lifecycle_ctest_timeout "$<IF:$<CONFIG:Debug>,485,255>")
        add_test(NAME AfterimageQt.CatalogLifecycle COMMAND "${CMAKE_COMMAND}"
            "-Dtest_executable=$<TARGET_FILE:afterimage-qt-shell-test>"
            "-Dqt_runtime_dir=$<TARGET_FILE_DIR:Qt5::Core>"
            "-Dtest_timeout=${lifecycle_timeout}"
            -P "${qt_test_runner}")
        # Let the runner stop its child and report the error before CTest stops the runner.
        set_tests_properties(AfterimageQt.OffscreenSmoke PROPERTIES TIMEOUT 30)
        set_tests_properties(AfterimageQt.CatalogLifecycle PROPERTIES TIMEOUT "${lifecycle_ctest_timeout}")
    endif()
endif()
