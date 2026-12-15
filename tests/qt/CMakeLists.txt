# SPDX-License-Identifier: Apache-2.0
# Copyright The taildex Authors

# The Qt adapter held to Qt's own checker of item models, with the view in
# the same process and across a wire that misbehaves. Needs QtCore and QtTest
# and is off unless asked for.
find_package(Qt6 6.2 REQUIRED COMPONENTS Core Test)

add_executable(taildex_qt_tests
    rigs.h
    row_window_model_test.cpp
    view_list_model_test.cpp)

target_link_libraries(taildex_qt_tests PRIVATE
    taildex::qt
    taildex_test_support
    Catch2::Catch2WithMain
    Qt6::Core
    Qt6::Test)
taildex_apply_build_flags(taildex_qt_tests)

catch_discover_tests(taildex_qt_tests)
