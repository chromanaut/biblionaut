#include "epub/memory_budget.h"

#include <gtest/gtest.h>

namespace {

using bn::epub::BudgetForPsram;
using bn::epub::kBudgetWithoutPsram;
using bn::epub::kBudgetWithPsram;
using bn::epub::kLeastPsramBytes;

TEST(MemoryBudget, ReturnsTheLargerBudgetForADeviceWithPsram) {
  EXPECT_EQ(&BudgetForPsram(kLeastPsramBytes), &kBudgetWithPsram);
  EXPECT_EQ(&BudgetForPsram(8388608), &kBudgetWithPsram);
}

TEST(MemoryBudget, ReturnsTheSmallerBudgetWithoutEnoughPsram) {
  EXPECT_EQ(&BudgetForPsram(0), &kBudgetWithoutPsram);
  EXPECT_EQ(&BudgetForPsram(kLeastPsramBytes - 1), &kBudgetWithoutPsram);
}

TEST(MemoryBudget, AllotsADeviceWithPsramMoreForEveryRegion) {
  EXPECT_GT(kBudgetWithPsram.packageBytes, kBudgetWithoutPsram.packageBytes);
  EXPECT_GT(kBudgetWithPsram.xmlBytes, kBudgetWithoutPsram.xmlBytes);
  EXPECT_GT(kBudgetWithPsram.rulesBytes, kBudgetWithoutPsram.rulesBytes);
}

TEST(MemoryBudget, KeepsTheLargerBudgetToAFractionOfTheLeastPsram) {
  const std::size_t whole = kBudgetWithPsram.packageBytes + kBudgetWithPsram.xmlBytes + kBudgetWithPsram.rulesBytes;
  EXPECT_LE(whole * 8, kLeastPsramBytes);
}

}  // namespace
