# SPDX-License-Identifier: Apache-2.0
# Copyright The taildex Authors

# The Qt adapter: a view as a list model, and the tick for views that are in
# the same process. It needs QtCore and nothing else of Qt.
find_package(Qt6 6.2 REQUIRED COMPONENTS Core)

# The headers are listed so that moc sees the classes declared in them.
add_library(taildex_qt STATIC
    include/taildex/qt/local_views.h
    include/taildex/qt/row_window_model.h
    include/taildex/qt/view_list_model.h
    src/local_views.cpp
    src/row_window_model.cpp
    src/view_list_model.cpp)
add_library(taildex::qt ALIAS taildex_qt)

# Installed, it is taildex::qt as it is here.
set_target_properties(taildex_qt PROPERTIES
    AUTOMOC ON
    EXPORT_NAME qt)
target_compile_features(taildex_qt PUBLIC cxx_std_17)

target_include_directories(taildex_qt PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_link_libraries(taildex_qt PUBLIC
    taildex::taildex
    Qt6::Core)
taildex_apply_build_flags(taildex_qt)

if(TAILDEX_INSTALL)
    install(TARGETS taildex_qt
        EXPORT taildexQtTargets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    install(DIRECTORY include/taildex
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
    install(EXPORT taildexQtTargets
        NAMESPACE taildex::
        DESTINATION ${TAILDEX_CMAKE_DIR})
endif()
