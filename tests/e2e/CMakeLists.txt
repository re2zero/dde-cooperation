# SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
# SPDX-License-Identifier: GPL-3.0-or-later

# IP direct end-to-end helper and local CTest entry. The same helper is used
# by run-ipdirect-e2e.sh in --remote mode to exercise two real endpoints.

find_package(Qt6 REQUIRED COMPONENTS Core Network)

set(CMAKE_AUTOMOC ON)

add_executable(ipdirect_e2e ipdirect_e2e.cpp)
target_link_libraries(ipdirect_e2e PRIVATE
    Qt6::Core Qt6::Network
    sessionmanager session httpweb sslconf logging)
target_include_directories(ipdirect_e2e PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/lib/common
    ${CMAKE_SOURCE_DIR}/src/lib/common/manager
    ${CMAKE_SOURCE_DIR}/src/lib/common/session
    ${CMAKE_SOURCE_DIR}/src/lib/common/httpweb
    ${CMAKE_SOURCE_DIR}/src/infrastructure/sslconf/include
    ${CMAKE_SOURCE_DIR}/src/infrastructure/json)

add_test(NAME ipdirect_e2e_local
    COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/run-ipdirect-e2e.sh
            --local
            --helper $<TARGET_FILE:ipdirect_e2e>)
