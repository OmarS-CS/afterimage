# Adobe's release uses separate third-party source archives. Build the current
# releases with their own CMake configuration and link the static targets.
set(EXPAT_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(EXPAT_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(EXPAT_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(EXPAT_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(EXPAT_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(EXPAT_DTD OFF CACHE BOOL "" FORCE)
set(EXPAT_GE OFF CACHE BOOL "" FORCE)
set(ZLIB_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(ZLIB_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(ZLIB_BUILD_STATIC ON CACHE BOOL "" FORCE)
FetchContent_Declare(expat
    URL https://github.com/libexpat/libexpat/releases/download/R_2_11_0/expat-2.11.0.tar.bz2
    URL_HASH SHA256=e4fad0deffe151dbb4ba23226211a4c607765bebfbe02772db3644a928482777)
FetchContent_Declare(metadata_zlib
    URL https://zlib.net/zlib-1.4.tar.gz
    URL_HASH SHA256=02dd159783677a749c04adbdd02b55b8a2bcc7e054f51b76b549199a916ad584)
FetchContent_MakeAvailable(expat metadata_zlib)

# Extract only the open-source build inputs. The release archive also contains
# macOS frameworks, symlinks and prebuilt plug-ins unused by Afterimage.
set(adobe_release XMP-Toolkit-SDK-2025.03)
set(adobe_archive_hash 17d641cb1d8b9aba810b229024ec3b181f551f301200264aa1a5c35e4eac9d6e)
set(adobe_workspace "${CMAKE_CURRENT_BINARY_DIR}/_deps/xmp")
set(adobe_xmp_SOURCE_DIR "${adobe_workspace}/${adobe_release}")
set(adobe_xmp_BINARY_DIR "${CMAKE_CURRENT_BINARY_DIR}/_deps/adobe-xmp-build")
if(NOT EXISTS "${adobe_workspace}/${adobe_archive_hash}.extracted")
    file(MAKE_DIRECTORY "${adobe_workspace}")
    set(adobe_archive "${adobe_workspace}/release.tar.gz")
    file(DOWNLOAD https://codeload.github.com/adobe/XMP-Toolkit-SDK/tar.gz/refs/tags/v2025.03
        "${adobe_archive}" EXPECTED_HASH "SHA256=${adobe_archive_hash}" TLS_VERIFY ON)
    set(adobe_inputs LICENSE build XMPCore XMPFiles XMPCommon source public third-party XMPFilesPlugins/api)
    list(TRANSFORM adobe_inputs PREPEND "${adobe_release}/")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E tar xf "${adobe_archive}" -- ${adobe_inputs}
        WORKING_DIRECTORY "${adobe_workspace}" RESULT_VARIABLE adobe_extract_result)
    if(NOT adobe_extract_result EQUAL 0)
        message(FATAL_ERROR "Could not extract the pinned Adobe XMP build inputs")
    endif()
    file(TOUCH "${adobe_workspace}/${adobe_archive_hash}.extracted")
endif()

file(MAKE_DIRECTORY "${adobe_xmp_SOURCE_DIR}/third-party/expat/lib")
foreach(header expat.h expat_external.h)
    configure_file("${expat_SOURCE_DIR}/lib/${header}"
        "${adobe_xmp_SOURCE_DIR}/third-party/expat/lib/${header}" COPYONLY)
endforeach()
configure_file("${metadata_zlib_SOURCE_DIR}/zlib.h"
    "${adobe_xmp_SOURCE_DIR}/third-party/zlib/zlib.h" COPYONLY)
configure_file("${metadata_zlib_BINARY_DIR}/zconf.h"
    "${adobe_xmp_SOURCE_DIR}/third-party/zlib/zconf.h" COPYONLY)

# Keep Adobe’s C++ source intact. Suppress duplicate bundled C objects and the
# UNIX post-build archive rename so CMake can link regular static targets.
foreach(component XMPCore XMPFiles)
    set(script "${adobe_xmp_SOURCE_DIR}/${component}/build/CMakeListsCommon.txt")
    file(READ "${script}" original)
    string(REGEX REPLACE "[ \t]*\\$[{]TP_EXPAT_PATH[}]/xml(parse|role|tok)[.]c[\r\n]+" "" updated "${original}")
    string(REGEX REPLACE "[ \t]*\\$[{]XMPROOT_DIR[}]/third-party/zlib/[a-z0-9]+[.]c[\r\n]+" "" updated "${updated}")
    string(REGEX REPLACE "COMMAND  mv [^\r\n]+" "COMMAND \${CMAKE_COMMAND} -E true" updated "${updated}")
    if(NOT updated STREQUAL original)
        file(WRITE "${script}" "${updated}")
    endif()
endforeach()
set(script "${adobe_xmp_SOURCE_DIR}/XMPFiles/build/CMakeLists.txt")
file(READ "${script}" original)
string(REPLACE "set(LIB_ADOBEXMP XMPCore)" "set(LIB_ADOBEXMP XMPCoreStatic)" updated "${original}")
if(NOT updated STREQUAL original)
    file(WRITE "${script}" "${updated}")
endif()
set(XMP_BUILD_STATIC ON)
set(INCLUDE_CPP_DOM_SOURCE OFF)
set(XMP_CMAKEFOLDER_NAME afterimage)
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(CMAKE_CL_64 ON)
else()
    set(CMAKE_CL_64 OFF)
endif()
add_subdirectory("${adobe_xmp_SOURCE_DIR}/build" "${adobe_xmp_BINARY_DIR}")
configure_file("${adobe_xmp_SOURCE_DIR}/LICENSE" "metadata-notices/Adobe-XMP.txt" COPYONLY)
configure_file("${adobe_xmp_SOURCE_DIR}/third-party/zuid/interfaces/MD5.h"
    "metadata-notices/RSA-MD5.txt" COPYONLY)
configure_file("${expat_SOURCE_DIR}/COPYING" "metadata-notices/Expat.txt" COPYONLY)
configure_file("${metadata_zlib_SOURCE_DIR}/LICENSE" "metadata-notices/zlib.txt" COPYONLY)
if(WIN32)
    foreach(target XMPCoreStatic XMPFilesStatic expat zlibstatic)
        target_compile_definitions(${target} PRIVATE WINVER=0x0601 _WIN32_WINNT=0x0601)
    endforeach()
endif()
