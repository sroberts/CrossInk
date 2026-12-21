add_executable(ShelfDeliveryUrlsTest
  ShelfDeliveryUrlsTest.cpp
)

target_include_directories(ShelfDeliveryUrlsTest PRIVATE
  ${REPO_ROOT}/src/util
)

target_link_libraries(ShelfDeliveryUrlsTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(ShelfDeliveryUrlsTest)
