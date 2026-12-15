# SPDX-License-Identifier: Apache-2.0
# Copyright The taildex Authors

# A log page made with the Qt adapter: the only thing here that uses Qt Quick.
# It is an example to read and copy from, not a product.
find_package(Qt6 6.2 REQUIRED COMPONENTS Core Gui Qml Quick)

add_executable(taildex-example-logview
    log_page.cpp
    log_page.h
    logview.qrc
    main.cpp
    regex_matcher.h)

set_target_properties(taildex-example-logview PROPERTIES
    AUTOMOC ON
    AUTORCC ON)
target_link_libraries(taildex-example-logview PRIVATE
    taildex::qt
    Qt6::Core
    Qt6::Gui
    Qt6::Qml
    Qt6::Quick)
taildex_apply_build_flags(taildex-example-logview)

# The example run without a screen over a log of known length.
if(TAILDEX_BUILD_TESTS AND TAILDEX_BUILD_TOOLS)
    add_test(NAME example_logview
        COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/smoke_test.sh
            $<TARGET_FILE:taildex-example-logview>
            $<TARGET_FILE:taildex-loggen>)
endif()
