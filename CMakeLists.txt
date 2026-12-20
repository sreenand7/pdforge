cmake_minimum_required(VERSION 3.25)

project(OfflinePdf VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

include(CTest)

find_package(Qt6 REQUIRED COMPONENTS Core Test Widgets)
qt_standard_project_setup()

set(OFFLINE_PDF_PDFIUM_ROOT "${CMAKE_SOURCE_DIR}/build/pdfium" CACHE PATH
    "Staged PDFium prefix produced by scripts/build-pdfium.sh")
set(OFFLINE_PDF_PDFIUM_LIBRARY "${OFFLINE_PDF_PDFIUM_ROOT}/lib/libpdfium.a" CACHE FILEPATH
    "Path to the pinned static PDFium library")
set(OFFLINE_PDF_PDFIUM_INCLUDE_DIR "${OFFLINE_PDF_PDFIUM_ROOT}/include" CACHE PATH
    "Directory containing the pinned PDFium public headers")

if(NOT EXISTS "${OFFLINE_PDF_PDFIUM_LIBRARY}")
    message(FATAL_ERROR
        "Pinned PDFium library not found at ${OFFLINE_PDF_PDFIUM_LIBRARY}. "
        "Run scripts/build-pdfium.sh first, or set OFFLINE_PDF_PDFIUM_ROOT.")
endif()
if(NOT EXISTS "${OFFLINE_PDF_PDFIUM_INCLUDE_DIR}/fpdfview.h")
    message(FATAL_ERROR
        "Pinned PDFium headers not found in ${OFFLINE_PDF_PDFIUM_INCLUDE_DIR}. "
        "Run scripts/build-pdfium.sh first, or set OFFLINE_PDF_PDFIUM_ROOT.")
endif()

add_library(offline-pdf-pdfium STATIC IMPORTED GLOBAL)
set_target_properties(offline-pdf-pdfium PROPERTIES
    IMPORTED_LOCATION "${OFFLINE_PDF_PDFIUM_LIBRARY}"
    INTERFACE_INCLUDE_DIRECTORIES "${OFFLINE_PDF_PDFIUM_INCLUDE_DIR}"
)

function(offlinepdf_enable_warnings target)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endfunction()

add_subdirectory(src)

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
