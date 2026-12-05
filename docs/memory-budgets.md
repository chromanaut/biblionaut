# What a device gives an import

`epub/memory_budget.h` says how much memory an import gives each of the three readers a book can outgrow: the package reader, the XML parser and the table of a book's rules.
A device without PSRAM has far less to give than one with it, so there is a budget for each kind of chip, and a book too big for one may be imported whole on the other.

| Budget | Devices | Package reader | XML parser | Table of rules |
|---|---|---|---|---|
| `c3` | X4, X3 (ESP32-C3, no PSRAM) | 24,576 | 24,576 | 24,576 |
| `s3` | T5 (ESP32-S3, 8 MB of PSRAM) | 131,072 | 65,536 | 65,536 |

- **The C3's** holds the package of nearly every book; one whose manifest lists thousands of files wants more, and is refused on an X4 or an X3.
- **The S3's** gives each reader several times the C3's, and comes from PSRAM: on the T5 a request of more than 16 KB is given PSRAM by itself (`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL` in `app/firmware/sdkconfig.defaults.esp32s3`).
- **Which device is which**: `BudgetOfDevice()` takes a device by the name `hw::DeviceFound()` gives it (`x4`, `x3`, `t5`), and gives a name it does not know the C3's, the least.
- **What is not in it**: what the chapter importer works in is the importer's own (`ChapterImporter::kWorkBytes`), and no book makes it more; and the book check keeps sizes of its own.

The import check takes its pieces at the budget of the device it is in ([Importing books on a device](import-check.md)), and the desktop's at that of the device it simulates (`BN_DEVICE`, [The panel and the buttons](panel-and-buttons.md)).
`bn-bundle` and `bn-epub` take the budget of the device `BN_DEVICE` names, so that the desktop refuses what that device refuses:

```
BN_DEVICE=x4 ./build/host/tools/bundle/bn-bundle make book.epub book.bundle
BN_DEVICE=t5 ./build/host/tools/epub/bn-epub info book.epub
```

Without it, each tool gives the package reader as much as any book wants (`bn-bundle` 1 MB, `bn-epub` 256 KB) and the parser and the table of rules what the C3 gives them, as it always has.

The unit tests (`tests/unit/epub/memory_budget_test.cpp`) say which device has which budget; the import check's (`tests/unit/reader/import_check_test.cpp`) import a book whose package wants more than the C3's budget, refused with it and imported whole with the S3's.
