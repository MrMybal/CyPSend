# Provides CyTransport::CyTransport, and CyTransport::Loopback when tests or examples need it.
#
# Resolution order:
#   1. a CyTransport::CyTransport target the parent project already defined;
#   2. the source checkout named by CYPSEND_CYTRANSPORT_SOURCE_DIR, when it exists;
#   3. an installed package, through find_package(CyTransport CONFIG REQUIRED).

set(_cypsend_wants_loopback OFF)
if(CYPSEND_BUILD_TESTS OR CYPSEND_BUILD_EXAMPLES)
    set(_cypsend_wants_loopback ON)
endif()

if(TARGET CyTransport::CyTransport)
    message(STATUS "CyPSend: using the CyTransport target of the parent project")
elseif(CYPSEND_CYTRANSPORT_SOURCE_DIR AND EXISTS "${CYPSEND_CYTRANSPORT_SOURCE_DIR}/CMakeLists.txt")
    message(STATUS "CyPSend: using the CyTransport sources in ${CYPSEND_CYTRANSPORT_SOURCE_DIR}")
    # Plain variables take precedence over the option() defaults of the subproject (CMP0077).
    set(CYTRANSPORT_BUILD_LOOPBACK ${_cypsend_wants_loopback})
    set(CYTRANSPORT_BUILD_TESTS OFF)
    set(CYTRANSPORT_BUILD_EXAMPLES OFF)
    # CyPSend's exported targets refer to CyTransport::CyTransport: when CyPSend is installed,
    # CyTransport is installed with it, into the same prefix and with its own package files.
    set(CYTRANSPORT_INSTALL ${CYPSEND_INSTALL})
    add_subdirectory("${CYPSEND_CYTRANSPORT_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/_deps/cytransport")
else()
    if(CYPSEND_CYTRANSPORT_SOURCE_DIR)
        message(STATUS "CyPSend: no CyTransport sources in ${CYPSEND_CYTRANSPORT_SOURCE_DIR}, "
                       "looking for an installed package")
    endif()
    find_package(CyTransport 0.1 CONFIG REQUIRED)
endif()

if(_cypsend_wants_loopback AND NOT TARGET CyTransport::Loopback)
    message(WARNING "CyPSend: CyTransport::Loopback is not available; the tests and examples that "
                    "need it are skipped")
endif()
