add_executable(ShelfBriefNameTest
  ShelfBriefNameTest.cpp
)

target_include_directories(ShelfBriefNameTest PRIVATE
  ${REPO_ROOT}/src/util
)

target_link_libraries(ShelfBriefNameTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(ShelfBriefNameTest)
