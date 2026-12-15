#include "epub/import_reason.h"

#include <gtest/gtest.h>

namespace {

using bn::epub::ImportReason;

TEST(ImportReason, NamesEachReason) {
  EXPECT_STREQ(bn::epub::ImportReasonName(ImportReason::kNone), "none");
  EXPECT_STREQ(bn::epub::ImportReasonName(ImportReason::kNoFile), "no file");
  EXPECT_STREQ(bn::epub::ImportReasonName(ImportReason::kUnreadable), "unreadable");
  EXPECT_STREQ(bn::epub::ImportReasonName(ImportReason::kNotXml), "not XML");
  EXPECT_STREQ(bn::epub::ImportReasonName(ImportReason::kNoMemory), "no memory");
}

}  // namespace
