# Warning levels for the targets built by this project. They are PRIVATE on purpose: a CyPSend
# target never imposes flags on the projects that consume it.
function(cypsend_set_warnings target)
    if(MSVC)
        # Covers cl and clang-cl.
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
        if(CYPSEND_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Wshadow
            -Wconversion
            -Wnon-virtual-dtor
            -Woverloaded-virtual)
        if(CYPSEND_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()

# Properties shared by every CyPSend library: static archive, exported as CyPSend::<export_name>.
function(cypsend_configure_library target export_name)
    set_target_properties(${target} PROPERTIES
        EXPORT_NAME ${export_name}
        CXX_EXTENSIONS OFF
        CXX_VISIBILITY_PRESET hidden
        C_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
        POSITION_INDEPENDENT_CODE ON)
    if(WIN32)
        # Keeps <windows.h> from defining min/max and from pulling in winsock 1.
        target_compile_definitions(${target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    cypsend_set_warnings(${target})
endfunction()

# Third-party sources are compiled as they are: no project warning flag, all warnings silenced.
function(cypsend_configure_vendor_objects target)
    set_target_properties(${target} PROPERTIES
        C_VISIBILITY_PRESET hidden
        POSITION_INDEPENDENT_CODE ON)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W0)
    else()
        target_compile_options(${target} PRIVATE -w)
    endif()
endfunction()
