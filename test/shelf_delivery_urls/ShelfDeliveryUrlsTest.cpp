#include <gtest/gtest.h>

#include "ShelfDeliveryUrls.h"

using namespace ShelfDeliveryUrls;

TEST(ShelfDeliveryUrls, FeedUrlAppendsToTheCatalogRoot) {
  EXPECT_EQ(feedUrl("http://shelf.local:8080/opds"), "http://shelf.local:8080/opds/deliveries");
  EXPECT_EQ(feedUrl("http://shelf.local:8080/opds/"), "http://shelf.local:8080/opds/deliveries");
  EXPECT_EQ(feedUrl("https://node.tailnet.ts.net/opds//"), "https://node.tailnet.ts.net/opds/deliveries");
}

TEST(ShelfDeliveryUrls, ParseIdAcceptsOnlyDeliveryIds) {
  uint32_t id = 0;
  EXPECT_TRUE(parseId("urn:shelf:delivery:12", id));
  EXPECT_EQ(id, 12u);

  id = 7;
  EXPECT_FALSE(parseId("urn:shelf:book:abc", id));
  EXPECT_FALSE(parseId("urn:shelf:delivery:", id));
  EXPECT_FALSE(parseId("urn:shelf:delivery:0", id));
  EXPECT_FALSE(parseId("urn:shelf:delivery:12a", id));
  EXPECT_FALSE(parseId("urn:shelf:delivery:-3", id));
  EXPECT_FALSE(parseId("urn:shelf:delivery:12345678901", id));
  EXPECT_FALSE(parseId("xurn:shelf:delivery:1", id));
  EXPECT_EQ(id, 7u) << "a rejected id must leave the output alone";
}

TEST(ShelfDeliveryUrls, AckUrlReplacesTheExtension) {
  std::string out;
  ASSERT_TRUE(ackUrl("http://shelf.local:8080/opds/deliveries/12.epub", 12, out));
  EXPECT_EQ(out, "http://shelf.local:8080/opds/deliveries/12/ack");

  // Behind a proxy prefix the ack follows the download, not a fixed root.
  ASSERT_TRUE(ackUrl("https://h/books/opds/deliveries/3.epub", 3, out));
  EXPECT_EQ(out, "https://h/books/opds/deliveries/3/ack");
}

TEST(ShelfDeliveryUrls, AckUrlRefusesADownloadForAnotherDelivery) {
  std::string out = "unchanged";
  EXPECT_FALSE(ackUrl("http://h/opds/deliveries/12.epub", 2, out));    // suffix match only
  EXPECT_FALSE(ackUrl("http://h/opds/deliveries/112.epub", 12, out));  // must be the whole segment
  EXPECT_FALSE(ackUrl("http://h/opds/book/abc.epub", 12, out));
  EXPECT_FALSE(ackUrl("http://h/opds/deliveries/12.pdf", 12, out));
  EXPECT_FALSE(ackUrl("12.epub", 12, out));
  EXPECT_EQ(out, "unchanged");
}
