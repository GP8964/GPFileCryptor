cmake_minimum_required(VERSION 3.16)

project(GPFileCryptor VERSION 0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 REQUIRED COMPONENTS Quick Concurrent)

# The Windows OpenSSL installer places its x64 VC import library below
# lib/VC/x64/MD. CMake's MinGW finder does not search that vendor-specific path.
if(WIN32 AND MINGW AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(_gpfc_default_openssl_root "$ENV{ProgramFiles}/OpenSSL-Win64")
    if(NOT OPENSSL_ROOT_DIR
       AND EXISTS "${_gpfc_default_openssl_root}/include/openssl/crypto.h")
        set(OPENSSL_ROOT_DIR "${_gpfc_default_openssl_root}" CACHE PATH
            "Root directory of OpenSSL")
    endif()
    if(OPENSSL_ROOT_DIR AND NOT LIB_EAY)
        find_library(_gpfc_openssl_crypto_import
            NAMES libcrypto
            PATHS "${OPENSSL_ROOT_DIR}/lib/VC/x64/MD"
            NO_DEFAULT_PATH
        )
        if(_gpfc_openssl_crypto_import)
            set(LIB_EAY "${_gpfc_openssl_crypto_import}" CACHE FILEPATH
                "OpenSSL Crypto import library")
        endif()
    endif()
endif()

find_package(OpenSSL 3.0 REQUIRED COMPONENTS Crypto)

include(GNUInstallDirs)

qt_standard_project_setup(REQUIRES 6.10)

# Content of downloaded design from Figma to Qt or similar
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/importedcontent/CMakeLists.txt")
    add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/importedcontent)
endif()

qt_add_executable(appGPFileCryptor
    main.cpp
)

qt_add_qml_module(appGPFileCryptor
    URI GPFileCryptor
    QML_FILES
    Main.qml
    SOURCES cryptocontroller.cpp cryptocontroller.h
)

# Qt for iOS sets MACOSX_BUNDLE_GUI_IDENTIFIER automatically since Qt 6.1.
# If you are developing for iOS or macOS you should consider setting an
# explicit, fixed bundle identifier manually though.
set_target_properties(appGPFileCryptor PROPERTIES
    #    MACOSX_BUNDLE_GUI_IDENTIFIER com.example.appGPFileCryptor
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
    MACOSX_BUNDLE TRUE
    WIN32_EXECUTABLE TRUE
)

target_link_libraries(appGPFileCryptor
    PRIVATE Qt6::Quick Qt6::Concurrent OpenSSL::Crypto
)

# The supplied Windows runtime DLLs must sit beside the executable. These are
# runtime files only; OpenSSL development headers and a link library are still
# required by find_package(OpenSSL) above to compile and link the app.
if(WIN32)
    if(OPENSSL_VERSION VERSION_GREATER_EQUAL "4.0")
        set(_gpfc_openssl_dlls libcrypto-4-x64.dll libssl-4-x64.dll)
    else()
        set(_gpfc_openssl_dlls libcrypto-3-x64.dll libssl-3-x64.dll)
    endif()
    foreach(openssl_dll IN LISTS _gpfc_openssl_dlls)
        set(_gpfc_openssl_dll "${CMAKE_CURRENT_LIST_DIR}/${openssl_dll}")
        if(NOT EXISTS "${_gpfc_openssl_dll}" AND OPENSSL_ROOT_DIR
           AND EXISTS "${OPENSSL_ROOT_DIR}/bin/${openssl_dll}")
            set(_gpfc_openssl_dll "${OPENSSL_ROOT_DIR}/bin/${openssl_dll}")
        endif()
        if(NOT EXISTS "${_gpfc_openssl_dll}" AND OPENSSL_ROOT_DIR
           AND EXISTS "${OPENSSL_ROOT_DIR}/${openssl_dll}")
            set(_gpfc_openssl_dll "${OPENSSL_ROOT_DIR}/${openssl_dll}")
        endif()
        if(EXISTS "${_gpfc_openssl_dll}")
            add_custom_command(TARGET appGPFileCryptor POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${_gpfc_openssl_dll}"
                    "$<TARGET_FILE_DIR:appGPFileCryptor>"
                VERBATIM
            )
            install(FILES "${_gpfc_openssl_dll}"
                DESTINATION ${CMAKE_INSTALL_BINDIR}
            )
        endif()
    endforeach()
endif()

install(TARGETS appGPFileCryptor
    BUNDLE DESTINATION .
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
