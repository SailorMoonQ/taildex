# SPDX-License-Identifier: Apache-2.0
# Copyright The taildex Authors

# The least log page: a Qt Quick window that shows log files. A project of its
# own: this directory can be copied out and built against an installed
# taildex that was built with its Qt adapter.
cmake_minimum_required(VERSION 3.22)

project(taildex_page_example LANGUAGES CXX)

find_package(Qt6 6.2 REQUIRED COMPONENTS Quick)
find_package(taildex REQUIRED COMPONENTS qt)

# page.h declares a QObject, so moc has to see it.
set(CMAKE_AUTOMOC ON)

add_executable(log_page
    main.cpp
    page.cpp
    page.h)
qt_add_resources(log_page "page" PREFIX "/" FILES Main.qml)
target_link_libraries(log_page PRIVATE
    taildex::qt
    Qt6::Quick)
