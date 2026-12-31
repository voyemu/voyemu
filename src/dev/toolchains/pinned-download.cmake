cmake_minimum_required(VERSION 3.19)
# One pinned download for shell and PowerShell steps, through pinned_download of download.cmake.
# Usage: cmake -DURL=<https URL> -DSHA256=<sha256> -DFILE=<path> [-DHEADER=<HTTP header>]
#        -P src/dev/toolchains/pinned-download.cmake
# A relative FILE is resolved from the working directory. An empty SHA256 leaves the check to the
# caller, as pinned_download describes.
# Only the installer test passes a file:// URL.
if(NOT URL MATCHES "^(https|file)://" OR NOT FILE OR NOT DEFINED SHA256 OR
   (NOT SHA256 STREQUAL "" AND NOT SHA256 MATCHES "^[0-9a-fA-F]+$"))
    message(FATAL_ERROR "Expected -DURL=<https URL> -DSHA256=<sha256> -DFILE=<path>")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/download.cmake")
string(TOLOWER "${SHA256}" sha256)
get_filename_component(file "${FILE}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
if(VERIFY_ONLY)
    pinned_download("" "${sha256}" "${file}")
elseif(HEADER)
    pinned_download("${URL}" "${sha256}" "${file}" "${HEADER}")
else()
    pinned_download("${URL}" "${sha256}" "${file}")
endif()
