add_executable(pdforge-tests
    MainWindowTest.cpp
)

target_link_libraries(pdforge-tests PRIVATE pdforge-ui Qt6::Test)
offlinepdf_enable_warnings(pdforge-tests)
add_dependencies(pdforge-tests pdforge-worker worker-test-fixture)

add_test(NAME main-window COMMAND pdforge-tests)
set_tests_properties(main-window PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
)

add_executable(pdforge-protocol-tests
    ProtocolTest.cpp
)

target_link_libraries(pdforge-protocol-tests PRIVATE pdforge-protocol Qt6::Test)
offlinepdf_enable_warnings(pdforge-protocol-tests)

add_test(NAME protocol COMMAND pdforge-protocol-tests)

add_executable(pdforge-worker-tests
    WorkerProcessTest.cpp
)

target_link_libraries(pdforge-worker-tests PRIVATE pdforge-protocol Qt6::Test)
offlinepdf_enable_warnings(pdforge-worker-tests)
add_dependencies(pdforge-worker-tests pdforge-worker)

add_test(NAME worker-process COMMAND pdforge-worker-tests)

add_test(NAME pdfium-smoke COMMAND pdforge-worker --self-test)
set_tests_properties(pdfium-smoke PROPERTIES TIMEOUT 30)

add_executable(worker-test-fixture
    FakeWorker.cpp
)

target_link_libraries(worker-test-fixture PRIVATE pdforge-protocol Qt6::Core)
offlinepdf_enable_warnings(worker-test-fixture)

add_executable(pdforge-worker-client-tests
    WorkerClientTest.cpp
)

target_link_libraries(pdforge-worker-client-tests
    PRIVATE pdforge-worker-client pdforge-protocol Qt6::Test
)
offlinepdf_enable_warnings(pdforge-worker-client-tests)
add_dependencies(pdforge-worker-client-tests pdforge-worker worker-test-fixture)

add_test(NAME worker-client COMMAND pdforge-worker-client-tests)
