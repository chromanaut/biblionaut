#pragma once

// The partition check: a firmware that checks the fonts partition
// (partitions.csv) at start, and times reading it (docs/fonts.md, The partition
// check).
//
//   tools/idf -DBN_PARTITION_CHECK=ON build flash
//
// Flashing this firmware overwrites the fonts partition with a pattern
// (partition_pattern.py). Flash the fonts image again afterward.
//
// Before the application starts, the check logs to the console:
//
//   - the size that the flash chip reports, and the size that the build assumes;
//   - the partitions in the table;
//   - how much of the fonts partition the processor can map at once;
//   - the time to map and to unmap a window of the partition;
//   - the speed of reading the whole partition, and whether its words are right;
//   - the time of a small read if the cache seldom holds the bytes, and if it
//     nearly always does.
//
// A build without BN_PARTITION_CHECK does not compile partition_check.cpp, and
// RunPartitionCheck() does nothing.

namespace bn::firmware {

#ifdef BN_PARTITION_CHECK

void RunPartitionCheck() noexcept;

#else

inline void RunPartitionCheck() noexcept {}

#endif

}  // namespace bn::firmware
