# What a device gives an import

`epub/memory_budget.h` says how much memory an import gives each of the three readers a book can outgrow: the package reader, the XML parser and the table of a book's rules.
A device with PSRAM has far more to give than one without it, so there is a budget for each, and a book too big for one may be imported whole on the other.

| Budget | Devices | Package reader | XML parser | Table of rules |
|---|---|---|---|---|
| Without PSRAM | X4, X3 (ESP32-C3) | 24,576 | 24,576 | 24,576 |
| With PSRAM | T5 (ESP32-S3, 8 MB of PSRAM) | 131,072 | 65,536 | 65,536 |

- **Without PSRAM** holds the package of nearly every book; one whose manifest lists thousands of files wants more, and is refused on an X4 or an X3.
- **With PSRAM** gives each reader several times as much, and every region is larger than 16 KB, above which the heap of an ESP32 with PSRAM gives a request PSRAM by itself (`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL` in `app/firmware/sdkconfig.defaults.esp32s3`), so the three come out of PSRAM and leave the chip's own memory alone.
- **What is not in it**: what the chapter importer works in is the importer's own (`ChapterImporter::kWorkBytes`), and no book makes it more; and the book check keeps sizes of its own.

## Which budget a device gets

The budget goes by the memory a device has, not by its name or its chip: an ESP32-S3 can be sold without PSRAM, and PSRAM can fail to start.
`hw::HeapPsramBytes()` says how much PSRAM the heap gives an ordinary request, and `BudgetForPsram()` gives the larger budget for at least 2 MB (`kLeastPsramBytes`), the least an ESP32-S3 that has PSRAM is made with, of which the larger budget is an eighth.

- **On a device** it is what the chip found at start, and none in a build whose heap does not give `new` PSRAM by itself (`CONFIG_SPIRAM_USE_MALLOC`): there a request has to ask for PSRAM by name to be given any.
  A new board with PSRAM gets the larger budget with no change here, once its build sets PSRAM up as the S3's does.
- **In the desktop application** it is the PSRAM of the device simulated (`heapPsramBytes` in `hw/desktop/device_profile.h`): none on the X4 or the X3, and 8 MB on the T5 ([The panel and the buttons](panel-and-buttons.md)).
- **In `bn-bundle` and `bn-epub`** it is that of the device `BN_DEVICE` names, from a table of their own (`tools/support/device_budget.h`): the T5's 8 MB, and none on the X4, the X3 or a name not known, so that the desktop refuses what that device refuses:

```
BN_DEVICE=x4 ./build/host/tools/bundle/bn-bundle make book.epub book.bundle
BN_DEVICE=t5 ./build/host/tools/epub/bn-epub info book.epub
```

Without `BN_DEVICE`, each tool gives the package reader as much as any book wants (`bn-bundle` 1 MB, `bn-epub` 256 KB) and the parser and the table of rules what a device without PSRAM gives them, as it always has.

## The tests

- `tests/unit/epub/memory_budget_test.cpp`: which PSRAM gets which budget, and that the larger is an eighth of the least PSRAM at most.
- `tests/unit/reader/app_test.cpp`: the application gives the import check the budget of the PSRAM its services say the heap has.
- `tests/unit/reader/import_check_test.cpp`: a book whose package wants more than the budget without PSRAM gives is refused with it and imported whole with the larger.
- `tests/e2e/epub_tool.py` and `tests/e2e/bundle_tool.py`: the same of the tools, as `BN_DEVICE` names an X4, an X3 or a T5.
