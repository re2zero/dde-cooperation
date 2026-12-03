# cooperation-core 直接编译测试 (参考 deepin-system-monitor 模式)
# 把 cooperation-core 源码直接编进测试 exe, 绕过隐藏可见性;
# -fno-access-control 允许测试访问私有成员。
# 照搬 cooperation-core 的精确 glob + 定义 + 依赖。
set(CD ${CMAKE_SOURCE_DIR}/src/lib/cooperation/core)
set(COOP_WAYLAND_ENABLED FALSE)
set(COOP_WAYLAND_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/wayland-generated")
set(COOP_WAYLAND_GENERATED_SOURCES)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(COOP_WAYLAND_CLIENT QUIET IMPORTED_TARGET wayland-client)
        pkg_check_modules(COOP_XKBCOMMON QUIET IMPORTED_TARGET xkbcommon)
    endif()
    find_program(COOP_WAYLAND_SCANNER NAMES wayland-scanner)
    if(COOP_WAYLAND_CLIENT_FOUND AND COOP_XKBCOMMON_FOUND AND COOP_WAYLAND_SCANNER)
        file(MAKE_DIRECTORY "${COOP_WAYLAND_GENERATED_DIR}")
        set(COOP_WAYLAND_PROTOCOL_DIR "${CD}/net/control/wayland/protocols")
        set(COOP_WAYLAND_PROTOCOLS
            wlr-screencopy-unstable-v1
            wlr-virtual-pointer-unstable-v1
            virtual-keyboard-unstable-v1
            ext-image-copy-capture-v1
            ext-image-capture-source-v1
            ext-foreign-toplevel-list-v1)
        set(COOP_WAYLAND_NAMES
            screencopy
            virtual-pointer
            virtual-keyboard
            ext-image-copy-capture
            ext-image-capture-source
            ext-foreign-toplevel-list)
        list(LENGTH COOP_WAYLAND_PROTOCOLS COOP_WAYLAND_COUNT)
        math(EXPR COOP_WAYLAND_LAST "${COOP_WAYLAND_COUNT} - 1")
        foreach(index RANGE ${COOP_WAYLAND_LAST})
            list(GET COOP_WAYLAND_PROTOCOLS ${index} xml_name)
            list(GET COOP_WAYLAND_NAMES ${index} output_name)
            set(xml_path "${COOP_WAYLAND_PROTOCOL_DIR}/${xml_name}.xml")
            set(c_path "${COOP_WAYLAND_GENERATED_DIR}/${output_name}-protocol.c")
            set(h_path "${COOP_WAYLAND_GENERATED_DIR}/${output_name}-client-protocol.h")
            add_custom_command(
                OUTPUT "${c_path}" "${h_path}"
                COMMAND ${COOP_WAYLAND_SCANNER} private-code "${xml_path}" "${c_path}"
                COMMAND ${COOP_WAYLAND_SCANNER} client-header "${xml_path}" "${h_path}"
                DEPENDS "${xml_path}"
                VERBATIM)
            list(APPEND COOP_WAYLAND_GENERATED_SOURCES "${c_path}" "${h_path}")
        endforeach()
        set(COOP_WAYLAND_ENABLED TRUE)
    endif()
endif()

# === 完全复制 cooperation-core 的源码 glob (PLUGIN + COMPAT + Linux BUSS) ===
file(GLOB COOP_SRC
    "${CMAKE_SOURCE_DIR}/src/base/baseutils.cpp"
    "${CMAKE_SOURCE_DIR}/src/singleton/*.cpp"
    "${CMAKE_SOURCE_DIR}/src/configs/settings/*.cpp"
    "${CMAKE_SOURCE_DIR}/src/common/logger.cpp"
    "${CMAKE_SOURCE_DIR}/src/common/commonutils.cpp"
    "${CD}/cooperationcoreplugin.cpp"
    "${CD}/gui/*.cpp"
    "${CD}/transfer/*.cpp"
    "${CD}/cooperation/*.cpp"
    "${CD}/gui/dialogs/*.cpp"
    "${CD}/gui/widgets/*.cpp"
    "${CD}/gui/utils/*.cpp"
    "${CD}/utils/*.cpp"
    "${CD}/discover/*.cpp"
    "${CD}/share/*.cpp"
    "${CD}/net/networkutil*.cpp"
    "${CD}/net/helper/sharehelper*.cpp"
    "${CD}/net/helper/transferhelper*.cpp"
    "${CD}/net/helper/dialogs/*.cpp"
    "${CD}/net/compatwrapper*.cpp"
    "${CD}/net/transferwrapper*.cpp"
    # Linux BUSS_FILES:
    "${CMAKE_SOURCE_DIR}/src/base/reportlog/*.cpp"
    "${CMAKE_SOURCE_DIR}/src/base/reportlog/*/*.cpp"
    "${CMAKE_SOURCE_DIR}/src/configs/dconfig/*.cpp"
    "${CD}/gui/linux/*.cpp"
    "${CD}/gui/phone/*.cpp"
    "${CD}/net/linux/*.cpp"
    "${CD}/net/helper/phonehelper*.cpp"
    "${CD}/net/control/*.cpp"
    "${CD}/net/control/wayland/*.cpp"
    "${CD}/net/*.h" "${CD}/net/*_p.h" "${CD}/net/helper/*_p.h"
    "${CD}/discover/*.h" "${CD}/discover/*_p.h"
    "${CD}/gui/*.h" "${CD}/gui/*_p.h" "${CD}/gui/*/*.h" "${CD}/*_p.h")

if(COOP_WAYLAND_ENABLED)
    enable_language(C)
    list(APPEND COOP_SRC ${COOP_WAYLAND_GENERATED_SOURCES})
endif()

find_package(GTest REQUIRED)
find_package(Qt6 COMPONENTS Core Widgets Gui Network Concurrent DBus Test REQUIRED)
find_package(Dtk6 COMPONENTS Core Gui Widget REQUIRED)
find_library(QRENCODE_LIBRARY qrencode)
find_library(VNCCLIENT_LIBRARY vncclient)

set(CMAKE_AUTOMOC ON)
add_executable(coop_tests ${COOP_SRC}
    ${CMAKE_CURRENT_SOURCE_DIR}/main.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/discover_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/helper_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/coop_searchedit_stub.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/cooconfig_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/historymanager_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/cooperationutil_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/sharehelper_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/transferhelper_core_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/noticeutil_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/compatwrapper_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/transferwrapper_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/sharecooperationservice_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/dfmconfig_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/reportlog_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/compatstruct_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/phonehelper_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/controlprotocol_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/phonecontrolmanager_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/freerdpshadowserver_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/waylandinput_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/networkutil_stub_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/taskdialog_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/commandparser_test.cpp
    ${CMAKE_SOURCE_DIR}/tests/session_core/protoendpoint_test.cpp
    ${CMAKE_SOURCE_DIR}/tests/session_core/protoclient_server_test.cpp
    ${CMAKE_SOURCE_DIR}/tests/session_core/cooperationcore_test.cpp
    ${CMAKE_SOURCE_DIR}/tests/session_core/discover_extra_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/settings_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/configmanager_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/commonutils_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/filesystem_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/cooperation_extra_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/phone_smoke_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/discover_safe_test.cpp
    ${CMAKE_SOURCE_DIR}/tests/session_core/session_integration_test.cpp)
target_compile_options(coop_tests PRIVATE -fno-access-control -fprofile-arcs -ftest-coverage)
target_compile_definitions(coop_tests PRIVATE EXECUTABLE_PROG_DIR="${CMAKE_BINARY_DIR}" ENABLE_PHONE=1)
if(COOP_WAYLAND_ENABLED)
    target_compile_definitions(coop_tests PRIVATE ENABLE_WAYLAND_SHADOW=1)
endif()
target_include_directories(coop_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/src ${CD}
    ${COOP_WAYLAND_GENERATED_DIR}
    ${CMAKE_SOURCE_DIR}/src/lib/common
    ${CMAKE_SOURCE_DIR}/src/lib/common/session
    ${CMAKE_SOURCE_DIR}/tests/common
    ${CMAKE_SOURCE_DIR}/3rdparty/QtZeroConf
    ${CD}/gui/win)
target_link_libraries(coop_tests PRIVATE
    GTest::GTest
    Qt6::Core Qt6::Widgets Qt6::Gui Qt6::Network Qt6::Concurrent Qt6::DBus Qt6::Test
    Dtk6::Core Dtk6::Gui Dtk6::Widget
    QtZeroConf slotipc
    logging sessionmanager sslconf basekit fmt proto httpweb session)
if(COOP_WAYLAND_ENABLED)
    target_link_libraries(coop_tests PRIVATE
        PkgConfig::COOP_WAYLAND_CLIENT PkgConfig::COOP_XKBCOMMON)
endif()
if(QRENCODE_LIBRARY)
    target_link_libraries(coop_tests PRIVATE ${QRENCODE_LIBRARY})
endif()
if(VNCCLIENT_LIBRARY)
    target_link_libraries(coop_tests PRIVATE ${VNCCLIENT_LIBRARY})
endif()
find_package(FreeRDP-Shadow QUIET)
if(NOT TARGET freerdp-shadow)
    find_package(FreeRDP-Shadow3 QUIET)
endif()
find_package(FreeRDP QUIET)
find_package(WinPR QUIET)
if(TARGET freerdp-shadow AND TARGET freerdp-shadow-subsystem)
    target_compile_definitions(coop_tests PRIVATE ENABLE_PHONE_CONTROL=1)
    target_link_libraries(coop_tests PRIVATE freerdp-shadow freerdp-shadow-subsystem)
    if(TARGET freerdp)
        target_link_libraries(coop_tests PRIVATE freerdp)
    endif()
    if(TARGET winpr)
        target_link_libraries(coop_tests PRIVATE winpr)
    endif()
    if(FreeRDP_INCLUDE_DIR)
        target_include_directories(coop_tests PRIVATE ${FreeRDP_INCLUDE_DIR})
    endif()
    if(WinPR_INCLUDE_DIR)
        target_include_directories(coop_tests PRIVATE ${WinPR_INCLUDE_DIR})
    endif()
    # freerdpshadowserver.cpp injects X11 unicode text through XTest.
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        find_package(X11 REQUIRED)
        if(NOT X11_XTest_LIB)
            message(FATAL_ERROR "Phone control tests need libXtst")
        endif()
        target_include_directories(coop_tests PRIVATE ${X11_INCLUDE_DIR})
        target_link_libraries(coop_tests PRIVATE ${X11_LIBRARIES} ${X11_XTest_LIB})
    endif()
endif()
target_link_options(coop_tests PRIVATE -fprofile-arcs -ftest-coverage -Wl,--allow-multiple-definition)
add_test(NAME coop_tests COMMAND coop_tests)
