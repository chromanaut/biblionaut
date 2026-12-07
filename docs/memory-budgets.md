# Import memory budgets

`epub/memory_budget.h` sets how much memory an import gives each of the three readers that a book can outgrow: the package reader, the XML parser and the table of a book's rules.
A device with PSRAM has far more memory to give than a device without it, so each kind of device has its own budget.
A book that is too big for one budget may still import whole under the other.

| Budget | Devices | Package reader | XML parser | Table of rules |
|---|---|---|---|---|
| Without PSRAM | X4, X3 (ESP32-C3) | 24,576 | 24,576 | 24,576 |
| With PSRAM | T5 (ESP32-S3, 8 MB of PSRAM) | 131,072 | 65,536 | 65,536 |

- **Without PSRAM** holds the package of nearly every book.
  A book whose manifest lists thousands of files needs more, and an X4 or an X3 rejects it.
- **With PSRAM** gives each reader several times as much.
  Every region is larger than 16 KB, and the heap of an ESP32 with PSRAM serves any request larger than 16 KB from PSRAM on its own (`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL` in `app/firmware/sdkconfig.defaults.esp32s3`).
  So the heap allocates all three regions in PSRAM, and they use none of the chip's internal memory.
- **What the budgets leave out**: the chapter importer's working memory belongs to the importer (`ChapterImporter::kWorkBytes`), and no book makes it larger.
  The book check also sets its own sizes.

## Which budget a device gets

A device gets its budget from the memory it has, not from its name or its chip: an ESP32-S3 can be sold without PSRAM, and PSRAM can fail to start.
`hw::HeapPsramBytes()` returns how much PSRAM the heap gives an ordinary request.
`BudgetForPsram()` returns the larger budget when that amount is at least 2 MB (`kLeastPsramBytes`).
2 MB is the least PSRAM that any ESP32-S3 with PSRAM is made with, and the larger budget is an eighth of it.

- **On a device**, the amount is the PSRAM that the chip found at startup.
  It is zero in a build whose heap does not serve `new` from PSRAM on its own (`CONFIG_SPIRAM_USE_MALLOC`): in such a build, a request gets PSRAM only if it asks for PSRAM explicitly.
  A new board with PSRAM gets the larger budget with no change to `BudgetForPsram()`, once its build configures PSRAM as the S3's build does.
- **In the desktop application**, the amount is the PSRAM of the simulated device (`heapPsramBytes` in `hw/desktop/device_profile.h`): none on the X4 or the X3, and 8 MB on the T5 ([The panel and the buttons](panel-and-buttons.md)).
- **In `bn-bundle` and `bn-epub`**, the amount is the PSRAM of the device that `BN_DEVICE` names, which the tools look up in their own table (`tools/support/device_budget.h`).
  The T5 has 8 MB, and the X4, the X3 and any unknown name have none.
  So `bn-bundle` rejects what that device rejects, and `bn-epub` gives its package reader the region that the device's budget gives it:

```
BN_DEVICE=x4 ./build/host/tools/bundle/bn-bundle make book.epub book.bundle
BN_DEVICE=t5 ./build/host/tools/epub/bn-epub info book.epub
```

Without `BN_DEVICE`, each tool gives the package reader as much memory as any book needs (`bn-bundle` 1 MB, `bn-epub` 256 KB).
`bn-bundle` gives the parser and the table of rules the amounts that a device without PSRAM gives them.
`bn-epub` gives its XML parser a fixed 16 KB whether `BN_DEVICE` is set or not, and has no table of rules.

## The tests

- `tests/unit/epub/memory_budget_test.cpp` checks which amount of PSRAM gets which budget, and that the larger budget is at most an eighth of the least PSRAM.
- `tests/unit/reader/app_test.cpp` checks that the application gives the import check the budget for the amount of PSRAM that the application's services report for the heap.
- `tests/unit/reader/import_check_test.cpp` checks that the import check rejects a book whose package needs more than the budget without PSRAM, and imports the same book whole under the larger budget.
- `tests/e2e/epub_tool.py` and `tests/e2e/bundle_tool.py` check the same behavior of the tools, with `BN_DEVICE` naming an X4, an X3 or a T5.
