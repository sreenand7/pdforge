add_library(offline-pdf-protocol STATIC
    pdf/Protocol.cpp
    pdf/Protocol.h
)

target_include_directories(offline-pdf-protocol PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(offline-pdf-protocol PUBLIC Qt6::Core)
offlinepdf_enable_warnings(offline-pdf-protocol)

add_library(offline-pdf-worker-client STATIC
    pdf/WorkerClient.cpp
    pdf/WorkerClient.h
)

target_link_libraries(offline-pdf-worker-client PUBLIC offline-pdf-protocol Qt6::Core)
target_compile_definitions(offline-pdf-worker-client PRIVATE OFFLINE_PDF_VERSION="${PROJECT_VERSION}")
offlinepdf_enable_warnings(offline-pdf-worker-client)

add_library(offline-pdf-ui STATIC
    ui/MainWindow.cpp
    ui/MainWindow.h
)

target_include_directories(offline-pdf-ui PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(offline-pdf-ui PUBLIC Qt6::Widgets)
offlinepdf_enable_warnings(offline-pdf-ui)

add_executable(offline-pdf-worker
    worker/main.cpp
    worker/PdfiumLibrary.cpp
    worker/PdfiumLibrary.h
    worker/PdfiumSelfTest.cpp
    worker/PdfiumSelfTest.h
)

target_link_libraries(offline-pdf-worker
    PRIVATE offline-pdf-protocol offline-pdf-pdfium Qt6::Core)
target_compile_definitions(offline-pdf-worker PRIVATE OFFLINE_PDF_VERSION="${PROJECT_VERSION}")
offlinepdf_enable_warnings(offline-pdf-worker)

qt_add_executable(offline-pdf
    app/main.cpp
)

target_link_libraries(offline-pdf PRIVATE offline-pdf-ui)
target_compile_definitions(offline-pdf PRIVATE OFFLINE_PDF_VERSION="${PROJECT_VERSION}")
offlinepdf_enable_warnings(offline-pdf)
