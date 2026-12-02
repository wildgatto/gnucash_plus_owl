set(MODULEPATH ${CMAKE_SOURCE_DIR}/gnucash/gnome/)

set(GNOME_TEST_INCLUDE_DIRS
  ${CMAKE_BINARY_DIR}/common # for config.h
  ${CMAKE_SOURCE_DIR}/common/test-core
  ${CMAKE_SOURCE_DIR}/gnucash/gnome/
  ${CMAKE_SOURCE_DIR}/gnucash/gnome-utils/
  ${CMAKE_SOURCE_DIR}/libgnucash/engine
  ${GUILE_INCLUDE_DIRS}
)

set(GNOME_TEST_LIBS
        gnc-gnome
        gnc-test-engine
        test-core
        ${GUILE_LDFLAGS})

macro(add_gnome_test _TARGET _SOURCE_FILES)
  gnc_add_test(${_TARGET} "${_SOURCE_FILES}" GNOME_TEST_INCLUDE_DIRS GNOME_TEST_LIBS)
endmacro()

gnc_add_test_with_guile(test-invoice-report-builtin-default test-invoice-report-builtin-default.cpp
  GNOME_TEST_INCLUDE_DIRS GNOME_TEST_LIBS
)

set(GUILE_DEPENDS
  scm-core-utils
  test-core
  gnc-test-engine
  gnc-app-utils
  gnc-core-utils
  gnc-engine
)

set (test_assistant-stock-transaction_SOURCES
  gtest-assistant-stock-transaction.cpp
)

set (test_assistant-stock-transaction_INCLUDE_DIRS
  ${CMAKE_BINARY_DIR}/common
  ${CMAKE_SOURCE_DIR}/libgnucash/engine
  ${GNOME_UTILS_GUI_TEST_INCLUDE_DIRS}
  ${CMAKE_SOURCE_DIR}/gnucash/register/ledger-core
  ${CMAKE_SOURCE_DIR}/gnucash/register/register-core
  ${CMAKE_SOURCE_DIR}/gnucash/register/register-gnome
  ${GNOME_UTILS_GUI_TEST_LIBS}
  ${GLIB2_INCLUDE_DIRS}
)

set (test_assistant-stock-transaction_LIBS
  gnc-engine
  gnc-gnome
  gnc-gnome-utils
  gtest
)

gnc_add_test (test-assistant-stock-transaction
  "${test_assistant-stock-transaction_SOURCES}"
  test_assistant-stock-transaction_INCLUDE_DIRS
  test_assistant-stock-transaction_LIBS
)

set (test_retirement_engine_SOURCES
  gtest-retirement-engine.cpp
  ${CMAKE_SOURCE_DIR}/gnucash/gnome/gnc-retirement-engine.cpp
)

set (test_retirement_engine_INCLUDE_DIRS
  ${CMAKE_SOURCE_DIR}/gnucash/gnome
)

set (test_retirement_engine_LIBS
  gtest
  gtest_main
)

gnc_add_test (test-retirement-engine
    "${test_retirement_engine_SOURCES}"
    test_retirement_engine_INCLUDE_DIRS
    test_retirement_engine_LIBS
)

set (test_smart_rules_engine_SOURCES
    gtest-smart-rules-engine.cpp
    ${CMAKE_SOURCE_DIR}/gnucash/gnome/gnc-smart-rules-engine.cpp
)

set (test_smart_rules_engine_INCLUDE_DIRS
    ${CMAKE_SOURCE_DIR}/gnucash/gnome
)

set (test_smart_rules_engine_LIBS
    gtest
    gtest_main
)

gnc_add_test (test-smart-rules-engine
    "${test_smart_rules_engine_SOURCES}"
    test_smart_rules_engine_INCLUDE_DIRS
    test_smart_rules_engine_LIBS
)


set (test_dashboard_engine_SOURCES
    gtest-dashboard-engine.cpp
  gtest-investment-engine.cpp
  gtest-flex-budget-engine.cpp
  gtest-forecast-engine.cpp
    ${CMAKE_SOURCE_DIR}/gnucash/gnome/gnc-dashboard-engine.cpp
)

set (test_dashboard_engine_INCLUDE_DIRS
    ${CMAKE_SOURCE_DIR}/gnucash/gnome
)

set (test_dashboard_engine_LIBS
    gtest
    gtest_main
)

gnc_add_test (test-dashboard-engine
    "${test_dashboard_engine_SOURCES}"
    test_dashboard_engine_INCLUDE_DIRS
    test_dashboard_engine_LIBS
)

set (test_investment_engine_SOURCES
    gtest-investment-engine.cpp
  gtest-flex-budget-engine.cpp
  gtest-forecast-engine.cpp
    ${CMAKE_SOURCE_DIR}/gnucash/gnome/gnc-investment-engine.cpp
)

set (test_investment_engine_INCLUDE_DIRS
    ${CMAKE_SOURCE_DIR}/gnucash/gnome
)

set (test_investment_engine_LIBS
    gtest
    gtest_main
)

gnc_add_test (test-investment-engine
    "${test_investment_engine_SOURCES}"
    test_investment_engine_INCLUDE_DIRS
    test_investment_engine_LIBS
)

set (test_flex_budget_engine_SOURCES
    gtest-flex-budget-engine.cpp
  gtest-forecast-engine.cpp
    ${CMAKE_SOURCE_DIR}/gnucash/gnome/gnc-flex-budget-engine.cpp
)

set (test_flex_budget_engine_INCLUDE_DIRS
    ${CMAKE_SOURCE_DIR}/gnucash/gnome
)

set (test_flex_budget_engine_LIBS
    gtest
    gtest_main
)

gnc_add_test (test-flex-budget-engine
    "${test_flex_budget_engine_SOURCES}"
    test_flex_budget_engine_INCLUDE_DIRS
    test_flex_budget_engine_LIBS
)

set (test_forecast_engine_SOURCES
    gtest-forecast-engine.cpp
    ${CMAKE_SOURCE_DIR}/gnucash/gnome/gnc-forecast-engine.cpp
)

set (test_forecast_engine_INCLUDE_DIRS
    ${CMAKE_SOURCE_DIR}/gnucash/gnome
)

set (test_forecast_engine_LIBS
    gtest
    gtest_main
)

gnc_add_test (test-forecast-engine
    "${test_forecast_engine_SOURCES}"
    test_forecast_engine_INCLUDE_DIRS
    test_forecast_engine_LIBS
)


set_dist_list(test_gnome_DIST
  CMakeLists.txt
  test-invoice-report-builtin-default.cpp
  ${test_gnome_scheme_SOURCES}
  ${test_gnome_SOURCES}
  ${test_assistant-stock-transaction_SOURCES}
  gtest-retirement-engine.cpp
  gtest-smart-rules-engine.cpp

  gtest-dashboard-engine.cpp
  gtest-investment-engine.cpp
  gtest-flex-budget-engine.cpp
  gtest-forecast-engine.cpp

)
