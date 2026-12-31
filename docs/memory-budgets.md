# Import memory budgets

`epub/memory_budget.h` sets how much memory an import provides to each of the three readers that a book can outgrow: the package reader, the XML parser, and the table of a book's rules.
A device with PSRAM has far more memory to spare than a device without it, so each kind of device has its own budget.
A book that is too big for one budget may still import whole under the other.
A book with more rules than its table holds still imports whole under either, as long as the table holds the rules that each chapter can use ([Importing a chapter](chapter-import.md#more-rules-than-the-table-has-room-for)).

| Budget | Devices | Package reader | XML parser | Table of rules |
|---|---|---|---|---|
| Without PSRAM | X4, X3 (ESP32-C3) | 24,576 | 24,576 | 24,576 |
| With PSRAM | T5, PaperS3, Eegoread A4 and A4 Lite, Metalio E-Ink 4 (ESP32-S3, 8 MB of PSRAM); Metalio E-Ink 4 Plus (ESP32-S31, 16 MB) | 131,072 | 65,536 | 65,536 |

- **Without PSRAM**, the package reader also has the memory that the importer lends it (below), and the two hold the package of nearly every book.
  A book that lists more than about 3,100 files, or 2,112 where each of them is a chapter, needs more, and an X4 or an X3 rejects it.
- **With PSRAM** provides each reader with several times as much.
  The table of rules uses at most 65,535 bytes of its 65,536, because it stores places in 16 bits (`CssRules::kMaxBytes`).
  Every region is larger than 16 KB, and the heap of an ESP32 with PSRAM serves any request larger than 16 KB from PSRAM on its own (`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL` in `app/firmware/sdkconfig.defaults.esp32s3`).
  So the heap allocates all three regions in PSRAM, and they use none of the chip's internal memory.
- **The importer gives the package reader and the table of rules one piece**, as large as the larger of their two budgets, because it never uses both at once ([Importing a book](book-importer.md)).
  So without PSRAM the two take 24 KB together, and with PSRAM 128 KB.
- **The importer lends the package reader the chapter importer's working memory** besides its budget: 26,128 bytes, on any device (`ChapterImporter::kWorkBytes`).
  Until the importer has read a book's package and built its bundle, no chapter uses that memory.
  So the package reader has 50,704 bytes in all without PSRAM, and 157,200 with it.
- **The XML parser's budget holds the memory with which it repairs a chapter's mistakes**: 1,696 bytes, on any device, which leaves expat 22,880 bytes without PSRAM ([XML](xml.md#repairs)).
- **The budgets leave out** that working memory, because it belongs to the importer, and no book makes it larger.
  The book check also sets its own sizes.

## Which budget a device gets

A device's budget depends on the memory it has, not on its name or its chip: an ESP32-S3 can be sold without PSRAM, and PSRAM can fail to start.
`hw::HeapPsramBytes()` returns how much PSRAM the heap serves ordinary requests from.
`BudgetForPsram()` returns the larger budget when that amount is at least 2 MB (`kLeastPsramBytes`).
2 MB is the least PSRAM that any ESP32-S3 with PSRAM is made with, and the larger budget is an eighth of it.

- **On a device**, the amount is the PSRAM that the chip found at startup.
  It is zero in a build whose heap does not serve `new` from PSRAM on its own (`CONFIG_SPIRAM_USE_MALLOC`): in such a build, a request receives PSRAM only if it requests PSRAM explicitly.
  A new board with PSRAM receives the larger budget with no change to `BudgetForPsram()`, once its build configures PSRAM as the S3's build does.
- **In the desktop application**, the amount is the PSRAM of the simulated device (`heapPsramBytes` in `hw/desktop/device_profile.h`): none on the X4 or the X3, and 8 MB on the T5, both A4 models and the Metalio E-Ink 4 ([The panel and the buttons](panel-and-buttons.md)).
- **In `bn-bundle` and `bn-epub`**, the amount is the PSRAM of the device that `BN_DEVICE` names, which the tools look up in their own table (`tools/support/device_budget.h`).
  The T5, both A4 models and the Metalio E-Ink 4 have 8 MB, and the X4, the X3, and any unknown name have none.
  So `bn-bundle` rejects what that device rejects, and `bn-epub` provides its package reader with as much memory as the device's importer does, the lent memory included:

```
BN_DEVICE=x4 ./build/host/tools/bundle/bn-bundle make book.epub book.bundle
BN_DEVICE=t5 ./build/host/tools/epub/bn-epub info book.epub
```

Without `BN_DEVICE`, each tool provides the package reader with as much memory as any book needs (`bn-bundle` 1 MB, `bn-epub` 256 KB).
`bn-bundle` provides the parser and the table of rules with the amounts that the budget without PSRAM sets for them.
`bn-epub` provides its XML parser with the 24 KB that the budget without PSRAM sets for it, whether `BN_DEVICE` is set or not, and has no table of rules.

## The tests

- `tests/unit/epub/memory_budget_test.cpp` checks which budget each amount of PSRAM selects, and that the larger budget is at most an eighth of the least PSRAM.
- `tests/unit/checks/setup_test.cpp` checks that the function that sets up the import check (`CheckImport()`) gives the check the budget for the amount of PSRAM that the application's services report for the heap.
- `tests/unit/checks/import_check_test.cpp` checks that the import check rejects a book whose package needs more memory than an importer without PSRAM has for it, and imports the same book whole under the larger budget.
- `tests/e2e/epub_tool.py` and `tests/e2e/bundle_tool.py` check the same behavior of the tools, with `BN_DEVICE` naming an X4, an X3, a T5, either A4 model or a Metalio E-Ink 4.
