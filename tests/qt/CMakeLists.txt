# SPDX-License-Identifier: Apache-2.0
# Copyright The taildex Authors

# What a view says of itself, held to a Qt list model. Nothing in the library
# uses Qt; this is a test that a model driven by view states alone satisfies
# Qt's own checker of item models. It needs QtCore and QtTest and is off
# unless asked for.
find_package(Qt6 6.2 REQUIRED COMPONENTS Core Test)

add_executable(taildex_qt_tests
    view_list_model_test.cpp)

target_link_libraries(taildex_qt_tests PRIVATE
    taildex::taildex
    taildex_test_support
    Catch2::Catch2WithMain
    Qt6::Core
    Qt6::Test)
taildex_apply_build_flags(taildex_qt_tests)

catch_discover_tests(taildex_qt_tests)
