#include "epub/memory_budget.h"

#include <gtest/gtest.h>

namespace {

using bn::epub::BudgetOfDevice;
using bn::epub::kC3Budget;
using bn::epub::kS3Budget;

TEST(MemoryBudget, GivesEachDeviceTheBudgetOfItsChip) {
  EXPECT_EQ(BudgetOfDevice("x4").name, "c3");
  EXPECT_EQ(BudgetOfDevice("x3").name, "c3");
  EXPECT_EQ(BudgetOfDevice("t5").name, "s3");
}

TEST(MemoryBudget, GivesADeviceItDoesNotKnowTheLeast) {
  EXPECT_EQ(BudgetOfDevice("").name, "c3");
  EXPECT_EQ(BudgetOfDevice("T5").name, "c3");
  EXPECT_EQ(BudgetOfDevice("a reader").name, "c3");
}

TEST(MemoryBudget, GivesAChipWithPsramMoreOfEveryRegion) {
  EXPECT_GT(kS3Budget.packageBytes, kC3Budget.packageBytes);
  EXPECT_GT(kS3Budget.xmlBytes, kC3Budget.xmlBytes);
  EXPECT_GT(kS3Budget.rulesBytes, kC3Budget.rulesBytes);
}

}  // namespace
