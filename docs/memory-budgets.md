# Import memory budgets

A budget (`epub/memory_budget.h`) sets how much memory an import gives to the package reader, the XML parser, and the table of a book's style rules.
A large book can need more memory than any of these three has.
A device with PSRAM has far more memory to spare, so it gets a larger budget than a device without PSRAM.
A book that is too big for the smaller budget may import completely with the larger one.
[Limits](limits.md) lists what the reader sees past each limit.

| Budget | Devices | Package reader | XML parser | Table of rules |
|---|---|---|---|---|
| `kBudgetWithoutPsram` | X4, X3 | 24 KB | 24 KB | 24 KB |
| `kBudgetWithPsram` | Every other device | 128 KB | 64 KB | 64 KB |

## What the budgets leave out

- **The package reader also gets the chapter importer's working memory** (`ChapterImporter::kWorkBytes`), about 26 KB on any device.
  The importer can lend this memory, because no chapter uses it until the importer has read the package and created the bundle.
  The budget and the lent memory together hold the package of nearly every book, even without PSRAM ([A book](limits.md#a-book)).
- **The package reader and the table of rules share one piece of memory**, because the importer never uses both at once ([Importing a book](book-importer.md)).
  It is as large as the larger of their two budgets.
- **The XML parser repairs a chapter's mistakes with part of its own budget**, and expat gets the rest ([Repairs](xml.md#repairs)).
- **The table of rules can use one byte less than its larger budget**, because it stores positions in 16 bits (`CssRules::kMaxBytes`).
  A book with more rules than the table holds still imports completely if the table can hold the rules that each chapter uses ([Importing a chapter](chapter-import.md#more-rules-than-the-table-has-room-for)).

With PSRAM, every region is larger than 16 KB.
The heap serves any request above that size from PSRAM (`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL`), so the regions use none of the chip's internal memory.

The book check does not use these budgets, and sets its own sizes.

## Which budget a device gets

The budget depends on the memory that a device has, not on its name or its chip.
Some ESP32-S3s are sold without PSRAM, and PSRAM can fail to start.
`BudgetForPsram()` returns the larger budget if the heap serves ordinary requests from at least `kLeastPsramBytes` of PSRAM.
That is 2 MB, the least that any ESP32-S3 with PSRAM has, and the larger budget is an eighth of it.

- **On a device**, `hw::HeapPsramBytes()` returns the PSRAM that the chip found at startup.
  It returns zero in a build whose heap serves PSRAM only to code that requests PSRAM explicitly (without `CONFIG_SPIRAM_USE_MALLOC`).
  A new board with PSRAM gets the larger budget once its build configures PSRAM as the other boards' builds do.
- **In the desktop application**, the amount is the PSRAM of the simulated device (`heapPsramBytes` in `hw/desktop/device_profile.h`).
- **In `bn-bundle` and `bn-epub`**, the amount is the PSRAM of the device that `BN_DEVICE` names (`tools/support/device_budget.h`).
  For an unknown name, the tools assume no PSRAM.

With `BN_DEVICE`, `bn-bundle` rejects what that device rejects, and `bn-epub` gives its package reader as much memory as the device's importer does, the lent memory included:

```
BN_DEVICE=x4 ./build/host/tools/bundle/bn-bundle make book.epub book.bundle
BN_DEVICE=t5 ./build/host/tools/epub/bn-epub info book.epub
```

Without `BN_DEVICE`, both tools give the package reader as much memory as any book needs, and `bn-bundle` gives the parser and the table of rules the smaller budget.
`bn-epub` always parses with the smaller budget, and has no table of rules.

## Tests

- `tests/unit/epub/memory_budget_test.cpp` checks which budget each amount of PSRAM selects.
- `tests/unit/checks/setup_test.cpp` checks that the import check gets the budget for the PSRAM that the application's services report.
- `tests/unit/checks/import_check_test.cpp` checks that the import check rejects a book whose package is too big for an importer without PSRAM, and imports all of the same book with the larger budget.
- `tests/e2e/epub_tool.py` and `tests/e2e/bundle_tool.py` check that the tools use the budget of each device that `BN_DEVICE` can name.
