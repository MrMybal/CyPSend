add_executable(cypsend_demo cypsend_demo.cpp)
target_link_libraries(cypsend_demo PRIVATE CyPSend::CyPSend CyTransport::Loopback)
cypsend_set_warnings(cypsend_demo)
