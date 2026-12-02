cmake_minimum_required(VERSION 3.13)

# enable qt build support
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

# set build as share library
set(BUILD_SHARED_LIBS ON)

project(cooperation-core VERSION 1.0.0)

set(CMAKE_INCLUDE_CURRENT_DIR ON)

# 插件相关的固定内容，或者公共头文件源文件，添加到这里。
FILE(GLOB PLUGIN_FILES
    "${CMAKE_SOURCE_DIR}/src/base/baseutils.h"
    "${CMAKE_SOURCE_DIR}/src/base/baseutils.cpp"
    "${CMAKE_SOURCE_DIR}/src/singleton/*.h"
    "${CMAKE_SOURCE_DIR}/src/singleton/*.cpp"
    "${CMAKE_SOURCE_DIR}/src/configs/settings/*.h"
    "${CMAKE_SOURCE_DIR}/src/configs/settings/*.cpp"
    "${CMAKE_SOURCE_DIR}/src/common/log.h"
    "${CMAKE_SOURCE_DIR}/src/common/logger.h"
    "${CMAKE_SOURCE_DIR}/src/common/logger.cpp"
    "${CMAKE_SOURCE_DIR}/src/common/qtcompat.h"
    "${CMAKE_SOURCE_DIR}/src/common/commonutils.h"
    "${CMAKE_SOURCE_DIR}/src/common/commonutils.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/cooperationcoreplugin.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/cooperationcoreplugin.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/global_defines.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/gui/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/gui/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/transfer/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/transfer/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/cooperation/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/cooperation/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/gui/dialogs/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/gui/dialogs/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/gui/widgets/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/gui/widgets/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/utils/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/utils/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/gui/utils/*"
    "${CMAKE_CURRENT_SOURCE_DIR}/discover/*"
    "${CMAKE_CURRENT_SOURCE_DIR}/share/*"
    "${CMAKE_CURRENT_SOURCE_DIR}/net/cooconstrants.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/net/networkutil*"
    "${CMAKE_CURRENT_SOURCE_DIR}/net/helper/sharehelper*"
    "${CMAKE_CURRENT_SOURCE_DIR}/net/helper/transferhelper*"
    "${CMAKE_CURRENT_SOURCE_DIR}/net/helper/dialogs/*"
    "${CMAKE_CURRENT_SOURCE_DIR}/net/control/*"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.json"
    )

if(ENABLE_SLOTIPC)
    #include SlotIPC using wrapper files
    FILE(GLOB COMPAT_FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/net/compatstruct.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/net/compatwrapper*"
        "${CMAKE_CURRENT_SOURCE_DIR}/net/transferwrapper.*"
    )
endif()

# 在这里添加业务代码
if (CMAKE_SYSTEM MATCHES "Windows")
    FILE(GLOB BUSS_FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/gui/win/*.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/gui/win/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/net/win/*.cpp"
    )

   # 从定位输出目录
   set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${DEPLOY_OUTPUT_DIRECTORY}/dde-cooperation)
elseif (CMAKE_SYSTEM MATCHES "Linux")
    FILE(GLOB BUSS_FILES
        "${CMAKE_SOURCE_DIR}/src/base/reportlog/*.h"
        "${CMAKE_SOURCE_DIR}/src/base/reportlog/*.cpp"
        "${CMAKE_SOURCE_DIR}/src/base/reportlog/*/*.h"
        "${CMAKE_SOURCE_DIR}/src/base/reportlog/*/*.cpp"
        "${CMAKE_SOURCE_DIR}/src/configs/dconfig/*.h"
        "${CMAKE_SOURCE_DIR}/src/configs/dconfig/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/gui/linux/*.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/gui/linux/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/gui/phone/*.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/gui/phone/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/net/linux/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/net/helper/phonehelper*"
    )
    find_package(Dtk${DTK_VERSION_MAJOR} COMPONENTS Widget REQUIRED)
else()
    message (FATAL_ERROR "not support on ${CMAKE_SYSTEM} yet.")
endif()

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Core Gui Network DBus Concurrent)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Gui Widgets Network DBus Concurrent)

# 根据Qt版本选择合适的命令
if (QT_VERSION VERSION_GREATER_EQUAL "6.0")
    qt_add_resources(RESOURCE_FILES ${CMAKE_CURRENT_SOURCE_DIR}/gui/resources/resources.qrc)
else()
    qt5_add_resources(RESOURCE_FILES ${CMAKE_CURRENT_SOURCE_DIR}/gui/resources/resources.qrc)
endif()

list(APPEND LINKLIBS logging)
list(APPEND LINKLIBS sessionmanager)
list(APPEND LINKLIBS sslconf)

if (NOT WIN32)
    find_library(QRENCODE_LIBRARY qrencode)
    if(NOT QRENCODE_LIBRARY)
        message(FATAL_ERROR "libqrencode not found. Please install it.")
    endif()
    add_definitions(-DENABLE_PHONE=1)
    # build from libvnc.cmake
    # list(APPEND LINKLIBS vncclient)
    find_library(VNCCCLIENT_LIBRARY vncclient)
    if(NOT VNCCCLIENT_LIBRARY)
        message(FATAL_ERROR "libvncclient not found. Please install it.")
    endif()
    list(APPEND LINKLIBS ${VNCCCLIENT_LIBRARY})
endif()

add_library(${PROJECT_NAME}
    ${PLUGIN_FILES}
    ${BUSS_FILES}
    ${RESOURCE_FILES}
    ${COMPAT_FILES}
)

include(GNUInstallDirs)

# 使用定义的辅助程序执行目录
target_compile_definitions(${PROJECT_NAME} PRIVATE EXECUTABLE_PROG_DIR="${EXECUTABLE_INSTALL_DIR}")

if(BUILD_SHARED_LIBS)
    target_compile_definitions(${PROJECT_NAME} PRIVATE QT_BUILD_SHARED)
    set_target_properties(${PROJECT_NAME} PROPERTIES VERSION ${PROJECT_VERSION} SOVERSION 0)
    set_target_properties(${PROJECT_NAME} PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
endif()

if(FPIC)
    set_target_properties(${PROJECT_NAME} PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()

target_include_directories(${PROJECT_NAME}
    PUBLIC
    ${CMAKE_SOURCE_DIR}/src/
)

# 公共依赖库，添加到这里
target_link_libraries(${PROJECT_NAME}
    PRIVATE
    Qt${QT_VERSION_MAJOR}::Gui
    Qt${QT_VERSION_MAJOR}::Core
    Qt${QT_VERSION_MAJOR}::Widgets
    Qt${QT_VERSION_MAJOR}::Network
    Qt${QT_VERSION_MAJOR}::Concurrent
    QtZeroConf
)

if(ENABLE_SLOTIPC)
    target_link_libraries(${PROJECT_NAME}
        PRIVATE
        slotipc
    )
endif()

if (NOT WIN32)
    target_link_libraries(${PROJECT_NAME}
        PRIVATE
        qrencode
    )
endif()

target_link_libraries(${PROJECT_NAME}
    PUBLIC
    ${LINKLIBS}
)

# Optional RDP shadow backend. Without it, 205 is rejected as UNSUPPORTED and
# the rest of the cooperation feature set is unchanged.
find_package(FreeRDP-Shadow QUIET)
if(NOT TARGET freerdp-shadow)
    find_package(FreeRDP-Shadow3 QUIET)
endif()
find_package(FreeRDP QUIET)
find_package(WinPR QUIET)
if(TARGET freerdp-shadow AND TARGET freerdp-shadow-subsystem)
    message(STATUS "Phone control: FreeRDP shadow backend enabled")
    target_compile_definitions(${PROJECT_NAME} PRIVATE ENABLE_PHONE_CONTROL=1)
    target_link_libraries(${PROJECT_NAME} PRIVATE
        freerdp-shadow
        freerdp-shadow-subsystem
    )
    # The X11 shadow backend leaves unicode keyboard events unimplemented, so
    # IME text from the phone is injected through XTest on the server side.
    if (CMAKE_SYSTEM MATCHES "Linux")
        find_package(X11 REQUIRED)
        if(NOT X11_XTest_LIB)
            message(FATAL_ERROR "Phone control: XTest library not found")
        endif()
        target_include_directories(${PROJECT_NAME} PRIVATE ${X11_INCLUDE_DIR})
        target_link_libraries(${PROJECT_NAME} PRIVATE ${X11_LIBRARIES} ${X11_XTest_LIB})
    endif()
    if(TARGET freerdp)
        target_link_libraries(${PROJECT_NAME} PRIVATE freerdp)
    endif()
    if(TARGET winpr)
        target_link_libraries(${PROJECT_NAME} PRIVATE winpr)
    endif()
    # Debian's shadow package exports /usr/include while the headers live in
    # freerdp3/ and winpr3/; use the top-level package hints when available.
    if(FreeRDP_INCLUDE_DIR)
        target_include_directories(${PROJECT_NAME} PRIVATE ${FreeRDP_INCLUDE_DIR})
    endif()
    if(WinPR_INCLUDE_DIR)
        target_include_directories(${PROJECT_NAME} PRIVATE ${WinPR_INCLUDE_DIR})
    endif()

    # Native Wayland shadow backend. The X11 path above stays untouched; this
    # path is selected at runtime when the compositor exposes the treeland
    # capture and virtual input protocols.
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(WAYLAND_CLIENT QUIET IMPORTED_TARGET wayland-client)
            pkg_check_modules(XKBCOMMON QUIET IMPORTED_TARGET xkbcommon)
        endif()
        find_program(WAYLAND_SCANNER NAMES wayland-scanner)

        if(WAYLAND_CLIENT_FOUND AND XKBCOMMON_FOUND AND WAYLAND_SCANNER)
            set(WAYLAND_PROTOCOL_DIR
                "${CMAKE_CURRENT_SOURCE_DIR}/net/control/wayland/protocols")
            set(WAYLAND_GENERATED_DIR
                "${CMAKE_CURRENT_BINARY_DIR}/wayland-generated")
            file(MAKE_DIRECTORY "${WAYLAND_GENERATED_DIR}")

            set(WAYLAND_PROTOCOL_XMLS
                wlr-screencopy-unstable-v1
                wlr-virtual-pointer-unstable-v1
                virtual-keyboard-unstable-v1
                ext-image-copy-capture-v1
                ext-image-capture-source-v1
                ext-foreign-toplevel-list-v1)
            set(WAYLAND_PROTOCOL_NAMES
                screencopy
                virtual-pointer
                virtual-keyboard
                ext-image-copy-capture
                ext-image-capture-source
                ext-foreign-toplevel-list)

            set(WAYLAND_GENERATED_SOURCES)
            list(LENGTH WAYLAND_PROTOCOL_XMLS WAYLAND_PROTOCOL_COUNT)
            math(EXPR WAYLAND_PROTOCOL_LAST "${WAYLAND_PROTOCOL_COUNT} - 1")
            foreach(index RANGE ${WAYLAND_PROTOCOL_LAST})
                list(GET WAYLAND_PROTOCOL_XMLS ${index} xml_name)
                list(GET WAYLAND_PROTOCOL_NAMES ${index} output_name)
                set(xml_path "${WAYLAND_PROTOCOL_DIR}/${xml_name}.xml")
                set(c_path "${WAYLAND_GENERATED_DIR}/${output_name}-protocol.c")
                set(h_path
                    "${WAYLAND_GENERATED_DIR}/${output_name}-client-protocol.h")
                add_custom_command(
                    OUTPUT "${c_path}" "${h_path}"
                    COMMAND ${WAYLAND_SCANNER} private-code "${xml_path}" "${c_path}"
                    COMMAND ${WAYLAND_SCANNER} client-header "${xml_path}" "${h_path}"
                    DEPENDS "${xml_path}"
                    VERBATIM)
                list(APPEND WAYLAND_GENERATED_SOURCES "${c_path}" "${h_path}")
            endforeach()

            target_sources(${PROJECT_NAME} PRIVATE
                net/control/wayland/waylandconnection.cpp
                net/control/wayland/waylandcapture.cpp
                net/control/wayland/waylandinput.cpp
                net/control/wayland/waylandshadowsubsystem.cpp
                ${WAYLAND_GENERATED_SOURCES})
            target_include_directories(${PROJECT_NAME} PRIVATE
                "${WAYLAND_GENERATED_DIR}")
            target_compile_definitions(${PROJECT_NAME} PRIVATE ENABLE_WAYLAND_SHADOW=1)
            target_link_libraries(${PROJECT_NAME} PRIVATE
                PkgConfig::WAYLAND_CLIENT
                PkgConfig::XKBCOMMON)
            message(STATUS "Phone control: Wayland shadow backend enabled")
        else()
            message(STATUS
                "Phone control: Wayland shadow backend disabled "
                "(wayland-client/xkbcommon/wayland-scanner missing)")
        endif()
    endif()
else()
    message(STATUS "Phone control: FreeRDP shadow backend not found, control disabled")
endif()

# 平台相关的库，添加到这里
if (CMAKE_SYSTEM MATCHES "Linux")
    target_link_libraries(${PROJECT_NAME}
        PRIVATE
        Dtk${DTK_VERSION_MAJOR}::Widget
    )
endif()

#install library file
install(TARGETS ${PROJECT_NAME}
        LIBRARY DESTINATION ${LIB_INSTALL_DIR})
