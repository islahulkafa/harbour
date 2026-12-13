option(ENABLE_ASAN "Enable AddressSanitizer" OFF)
option(ENABLE_UBSAN "Enable UndefinedBehaviorSanitizer" OFF)
option(ENABLE_TSAN "Enable ThreadSanitizer" OFF)

if(ENABLE_ASAN AND ENABLE_TSAN)
    message(FATAL_ERROR "ASan and TSan are mutually exclusive. Use separate build directories.")
endif()

add_library(harbour_sanitizers INTERFACE)

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU" AND NOT MSVC)
    if(ENABLE_ASAN)
        add_compile_options(
            -fsanitize=address
            -fno-omit-frame-pointer
            -g
        )
        add_link_options(-fsanitize=address)
    endif()

    if(ENABLE_FUZZERS)
        add_compile_options(-fsanitize=fuzzer-no-link)
        if(ENABLE_ASAN)
            add_compile_definitions(_DISABLE_STRING_ANNOTATION _DISABLE_VECTOR_ANNOTATION)
        endif()
    endif()

    if(ENABLE_UBSAN)
        target_compile_options(harbour_sanitizers INTERFACE
            -fsanitize=undefined
            -fno-omit-frame-pointer
            -g
        )
        target_link_options(harbour_sanitizers INTERFACE -fsanitize=undefined)
    endif()

    if(ENABLE_TSAN)
        target_compile_options(harbour_sanitizers INTERFACE
            -fsanitize=thread
            -fno-omit-frame-pointer
            -g
        )
        target_link_options(harbour_sanitizers INTERFACE -fsanitize=thread)
    endif()
elseif(MSVC)
    if(ENABLE_ASAN)
        target_compile_options(harbour_sanitizers INTERFACE
            /fsanitize=address
            /Zi
            /Oy-
        )
    endif()
endif()
