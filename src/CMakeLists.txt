add_library(pdforge-protocol STATIC
    pdf/Protocol.cpp
    pdf/Protocol.h
)

target_include_directories(pdforge-protocol PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(pdforge-protocol PUBLIC Qt6::Core)
offlinepdf_enable_warnings(pdforge-protocol)

add_library(pdforge-worker-client STATIC
    pdf/WorkerClient.cpp
    pdf/WorkerClient.h
)

target_link_libraries(pdforge-worker-client PUBLIC pdforge-protocol Qt6::Core)
target_compile_definitions(pdforge-worker-client PRIVATE OFFLINE_PDF_VERSION="${PROJECT_VERSION}")
offlinepdf_enable_warnings(pdforge-worker-client)

add_library(pdforge-ui STATIC
    ui/MainWindow.cpp
    ui/MainWindow.h
    ui/PageView.cpp
    ui/PageView.h
    ui/TileCache.cpp
    ui/TileCache.h
)

target_include_directories(pdforge-ui PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(pdforge-ui PUBLIC pdforge-worker-client Qt6::Widgets)
offlinepdf_enable_warnings(pdforge-ui)

add_executable(pdforge-worker
    worker/main.cpp
    worker/PdfiumDocument.cpp
    worker/PdfiumDocument.h
    worker/PdfiumLibrary.cpp
    worker/PdfiumLibrary.h
    worker/PdfiumSelfTest.cpp
    worker/PdfiumSelfTest.h
)

target_link_libraries(pdforge-worker
    PRIVATE pdforge-protocol pdforge-pdfium Qt6::Core)
target_compile_definitions(pdforge-worker PRIVATE OFFLINE_PDF_VERSION="${PROJECT_VERSION}")
offlinepdf_enable_warnings(pdforge-worker)

qt_add_executable(pdforge
    app/main.cpp
)

target_link_libraries(pdforge PRIVATE pdforge-ui)
target_compile_definitions(pdforge PRIVATE OFFLINE_PDF_VERSION="${PROJECT_VERSION}")
offlinepdf_enable_warnings(pdforge)
