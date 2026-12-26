add_executable(ShelfCheckInScheduleTest
  ShelfCheckInScheduleTest.cpp
)

target_include_directories(ShelfCheckInScheduleTest PRIVATE
  ${REPO_ROOT}/src/util
)

target_link_libraries(ShelfCheckInScheduleTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(ShelfCheckInScheduleTest)
