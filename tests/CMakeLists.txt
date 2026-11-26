# Unit tests of CyPSend::Core: no transport, no third-party library. They reach into src/Core to
# test the wire format, the manifest codec and the resume state directly.
add_executable(CyPSendUnitTests UnitTests.cpp TestMain.cpp TestSupport.hpp)
target_link_libraries(CyPSendUnitTests PRIVATE CyPSend::Core)
target_include_directories(CyPSendUnitTests PRIVATE "${PROJECT_SOURCE_DIR}/src/Core")
cypsend_set_warnings(CyPSendUnitTests)
add_test(NAME CyPSend.Unit COMMAND CyPSendUnitTests)
set_tests_properties(CyPSend.Unit PROPERTIES TIMEOUT 120)

# Every public header must compile on its own. CMake generates one translation unit per header of
# the file sets; building the tests builds them too.
foreach(_target IN ITEMS CyPSendCore CyPSendBlake3 CyPSendZstd CyPSendLanDiscovery)
    if(TARGET ${_target})
        set_target_properties(${_target} PROPERTIES VERIFY_INTERFACE_HEADER_SETS ON)
        add_dependencies(CyPSendUnitTests ${_target}_verify_interface_header_sets)
    endif()
endforeach()

# Integration tests: whole transfers between two managers over CyTransport::Loopback, with BLAKE3.
# CyPSend::Zstd adds the compression tests when it is built.
if(TARGET CyTransport::Loopback AND TARGET CyPSendBlake3)
    add_executable(CyPSendTransferTests TransferTests.cpp TestMain.cpp TestSupport.hpp)
    target_link_libraries(CyPSendTransferTests PRIVATE CyPSend::CyPSend CyTransport::Loopback)
    target_include_directories(CyPSendTransferTests PRIVATE "${PROJECT_SOURCE_DIR}/src/Core")
    cypsend_set_warnings(CyPSendTransferTests)
    add_test(NAME CyPSend.Transfer COMMAND CyPSendTransferTests)
    set_tests_properties(CyPSend.Transfer PROPERTIES TIMEOUT 300)
else()
    message(STATUS "CyPSend: transfer tests skipped, they need CyTransport::Loopback and CYPSEND_WITH_BLAKE3")
endif()

# mDNS discovery. The record helpers are always tested; the live test needs a network interface
# that carries multicast and a firewall that lets UDP 5353 in, so it has its own label.
if(TARGET CyPSendLanDiscovery)
    add_executable(CyPSendDiscoveryTests DiscoveryTests.cpp TestMain.cpp TestSupport.hpp)
    target_link_libraries(CyPSendDiscoveryTests PRIVATE CyPSend::LanDiscovery)
    cypsend_set_warnings(CyPSendDiscoveryTests)
    add_test(NAME CyPSend.Discovery COMMAND CyPSendDiscoveryTests Mdns_records)
    add_test(NAME CyPSend.DiscoveryLive COMMAND CyPSendDiscoveryTests Mdns_live)
    set_tests_properties(CyPSend.Discovery CyPSend.DiscoveryLive PROPERTIES TIMEOUT 60)
    set_tests_properties(CyPSend.DiscoveryLive PROPERTIES LABELS "network")
endif()
