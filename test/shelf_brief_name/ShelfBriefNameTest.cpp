#include <ShelfBriefName.h>
#include <gtest/gtest.h>

namespace {

TEST(ShelfBriefName, ReadsTheDateBeforeTheExtension) {
  char date[ShelfBriefName::kDateLength + 1];
  ASSERT_TRUE(ShelfBriefName::date("shelf - Morning Brief 2026-12-22.epub", date));
  EXPECT_STREQ(date, "2026-12-22");
  ASSERT_TRUE(ShelfBriefName::date("shelf - Daily 2027-01-03.EPUB", date));
  EXPECT_STREQ(date, "2027-01-03");
  ASSERT_TRUE(ShelfBriefName::date("2026-12-22.epub", date));
  EXPECT_STREQ(date, "2026-12-22");
}

TEST(ShelfBriefName, RejectsNamesWithoutATrailingDate) {
  char date[ShelfBriefName::kDateLength + 1];
  EXPECT_FALSE(ShelfBriefName::date(nullptr, date));
  EXPECT_FALSE(ShelfBriefName::date("", date));
  EXPECT_FALSE(ShelfBriefName::date(".epub", date));
  EXPECT_FALSE(ShelfBriefName::date("Morning Brief.epub", date));
  EXPECT_FALSE(ShelfBriefName::date("Morning Brief 2026-12-22.txt", date));
  EXPECT_FALSE(ShelfBriefName::date("Morning Brief 2026-12-22 (1).epub", date));
  EXPECT_FALSE(ShelfBriefName::date("Morning Brief 2026/12/22.epub", date));
  EXPECT_FALSE(ShelfBriefName::date("Morning Brief 2026-1a-22.epub", date));
}

TEST(ShelfBriefName, OrdersByDateThenName) {
  EXPECT_TRUE(ShelfBriefName::newer("2026-12-22", "a", "2026-12-21", "z"));
  EXPECT_FALSE(ShelfBriefName::newer("2026-12-21", "z", "2026-12-22", "a"));
  EXPECT_TRUE(ShelfBriefName::newer("2027-01-01", "a", "2026-12-31", "a"));
  EXPECT_TRUE(ShelfBriefName::newer("2026-12-22", "b", "2026-12-22", "a"));
  EXPECT_FALSE(ShelfBriefName::newer("2026-12-22", "a", "2026-12-22", "a"));
}

TEST(ShelfBriefName, KeepCountFollowsTheSettingOrder) {
  EXPECT_EQ(ShelfBriefName::keepCount(0), 3);
  EXPECT_EQ(ShelfBriefName::keepCount(1), 7);
  EXPECT_EQ(ShelfBriefName::keepCount(2), 14);
  EXPECT_EQ(ShelfBriefName::keepCount(3), 30);
  EXPECT_EQ(ShelfBriefName::keepCount(4), 0);
  EXPECT_EQ(ShelfBriefName::keepCount(200), 7);  // a corrupt value falls back to the default
}

}  // namespace
