add_executable(offline-pdf-tests
    MainWindowTest.cpp
)

target_link_libraries(offline-pdf-tests PRIVATE offline-pdf-ui Qt6::Test)
offlinepdf_enable_warnings(offline-pdf-tests)

add_test(NAME main-window COMMAND offline-pdf-tests)
set_tests_properties(main-window PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
)

add_executable(offline-pdf-protocol-tests
    ProtocolTest.cpp
)

target_link_libraries(offline-pdf-protocol-tests PRIVATE offline-pdf-protocol Qt6::Test)
offlinepdf_enable_warnings(offline-pdf-protocol-tests)

add_test(NAME protocol COMMAND offline-pdf-protocol-tests)

add_executable(offline-pdf-worker-tests
    WorkerProcessTest.cpp
)

target_link_libraries(offline-pdf-worker-tests PRIVATE offline-pdf-protocol Qt6::Test)
offlinepdf_enable_warnings(offline-pdf-worker-tests)
add_dependencies(offline-pdf-worker-tests offline-pdf-worker)

add_test(NAME worker-process COMMAND offline-pdf-worker-tests)

add_test(NAME pdfium-smoke COMMAND offline-pdf-worker --self-test)
set_tests_properties(pdfium-smoke PROPERTIES TIMEOUT 30)

add_executable(worker-test-fixture
    FakeWorker.cpp
)

target_link_libraries(worker-test-fixture PRIVATE offline-pdf-protocol Qt6::Core)
offlinepdf_enable_warnings(worker-test-fixture)

add_executable(offline-pdf-worker-client-tests
    WorkerClientTest.cpp
)

target_link_libraries(offline-pdf-worker-client-tests
    PRIVATE offline-pdf-worker-client offline-pdf-protocol Qt6::Test
)
offlinepdf_enable_warnings(offline-pdf-worker-client-tests)
add_dependencies(offline-pdf-worker-client-tests offline-pdf-worker worker-test-fixture)

add_test(NAME worker-client COMMAND offline-pdf-worker-client-tests)
