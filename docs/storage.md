# Storage

## Prepare an SD card

Use a writable FAT card.
Cards up to 32 GB typically ship with FAT, while larger cards often use exFAT, which the firmware cannot read.
Back up the contents before reformatting a card as FAT32.

Create `/books` at the root of the card and copy EPUB files directly into it.
The [book viewer](book-viewer.md#files-on-the-card) creates `/.biblionaut` for its own files, including reading positions and settings.
Leave room for the books it imports and the pictures it caches.
For desktop simulation, set `BN_STORAGE` to a directory with the same layout.

## File access

Five parts of `core` handle file access.

- `core/storage.h` is the bare interface that a hardware port implements: open, read and write at an offset, sync, the few calls that work on names, and directory listing.
  Every call except `Close()` and `CloseDirectory()` returns a `StorageStatus` that reports how it ended, and every port accepts the same paths, which are the paths an SD card can hold.
  A caller opens a file in one of three modes: to read it (`kRead`), to write a new, empty file (`kCreate`), or to read, overwrite, and append to the file as it is (`kUpdate`).
  `kUpdate` lets a file grow over many sessions without being rewritten each time.
  On every port a file has either one writer or any number of readers, never both, because FatFS allows nothing else.
  At most eight things can be open at once (`Storage::kMaxOpen`), and a directory that is being listed counts as one of them.
  At most two of the eight can be directories.
  Once a write or a sync of an open file has failed, the caller closes the file and opens it again before it tries again, because storage may refuse every later call on that open file although the card works again.
  What the caller wrote since the last sync that succeeded may be lost, so the caller writes it again.
  A failed read finishes nothing, and the caller can read again at once.
  Code that only reads a file need not know of failed writes, because storage keeps such a file open after the card rejects a write ([below](#writes-that-the-card-rejects)).
  `Stat()` and the listing report a file's size and the time it was last written (`FileInfo::modified`: FAT's date and time on a card, seconds on the desktop).
  Code that derives something from a file, such as a picture in the cache, uses them to detect that what it derived is out of date.
  `MakeDirectory()` creates a directory only where its parent exists; `MakeDirectories()` also creates each missing directory above it, and makes one call when the parent exists.
- `core/block_file.h` declares `BlockFile`, the class that code uses to read and write files.
  It keeps its own position and buffer, requests whole blocks from storage at multiples of the block size, and counts its requests (`sd_reads`, `sd_read_bytes`, `sd_seeks`, `sd_writes`, `sd_write_bytes`, `sd_syncs`).
  It does not buffer writes, and a write discards the buffered block only where the write overlaps it, so a file that code reads in one place and writes in another keeps the block it read.
  It is also a `ByteSource`, so a parser can read a file without knowing that it is one.
  It counts the reads that storage has failed since the file was opened (`FailedReads()`), and does not count a read that ends early because the file is shorter than the caller expected.
  So a caller can distinguish a card that failed a read from a file that is damaged.
  `Failed()` returns whether storage has failed a call on the file since it was opened, and `Reopen()` closes the file and opens it again for what it was open for, without emptying a file that it created and without resetting that count.
  `BlockFile` never opens a file again by itself: only the code that tries again knows what it has to read or write once more.
- `core/byte_store.h` declares `ByteStore`, bytes that a reader reads at any offset, in any order, as often as it needs (`ReadAt()`), where a `ByteSource` yields its bytes once, in order.
  `FileByteStore` is an open file of the storage, read with one call of the storage for each read and no buffer of its own, and it counts its reads; `MemoryByteStore` is a span of bytes.
  `ByteStoreSource` is a `ByteSource` over a store, from its start to its end, for a reader that needs no more than that.
  The JPEG reader reads a progressive picture's scans through a `ByteStore`, each from its own offset ([JPEG](pictures.md#jpeg)).
- `core/file_replacement.h` writes a file so that nobody ever finds it half written, even if the power fails part way through.
  An SD card cannot replace one file with another in a single operation, so a replacement needs several, and `RecoverReplacement()` completes or undoes any replacement that was interrupted.
- `core/slot_file.h` saves a small record that changes from time to time, such as where a book was left ([Where a book was left](place-file.md)) or the reader's settings ([The reader's settings](settings.md)), so that a power loss while it is being saved loses that change and no other.
  The file holds two slots of 512 bytes, each in its own sector, so that writing one cannot touch the other, and saving writes the record over the slot that is not the newer whole one, with the next sequence number, and syncs.
  A slot begins with four bytes that mark the kind of file and the version of its format, holds its sequence number at offset 8, and ends with a CRC-32 of the 508 bytes before it; the record has the rest.
  Reading uses the whole slot with the later number; sequence numbers wrap around from the largest value to 0, and one number is later than another if it is less than half the range of numbers ahead of it, so they never run out.
  Saving changes one sector of the file instead of replacing the file, which would change the folder several times.
  Reading reads each slot once, one sector each, and saving reads them and then writes one sector and syncs once; each opens the file and closes it again.
  `SlotFile` occupies 644 bytes on the device, a slot to read into and a small buffer for the file, and 958 bytes of flash (measured with the firmware compiler).

On a device, ESP-IDF's SD driver and FatFS drive the card, and the firmware calls FatFS directly (`hw/esp32/sd_storage.cpp`).
The card is on an SPI bus that each board wires in its own way (`hw/esp32/card_bus.h`): the X4 and the X3 share the bus with the panel, the T5, the PaperS3, and the Eegoread A4 each have a bus for the card alone, and the cards of the Metalio E-Ink 4 Plus and the Metalio E-Ink 4 are wired for SDMMC, whose wires the firmware drives as an SPI bus.
`OwnCardBus`, in the same header, sets up a bus that a card has to itself, and the T5, the PaperS3, the Metalio E-Ink 4 Plus, the Eegoread A4, and the Metalio E-Ink 4 give it their pins.

When the firmware starts the card, before it mounts the card's file system, it logs to the console which card it is.
It reads this from the card's identification register, as the SD specification lays it out: the manufacturer's number and its OEM's two letters, the product's name and revision, the card's serial number, the year and month of manufacture, and its size.
`bn-trace` keeps that line with the other console lines, so a capture records which card a run used.
This matters because only the serial number distinguishes two cards of one model, and a card's response time depends as much on the card as on the device.

The driver transfers whole sectors directly between the card and the caller's memory only if that memory starts at an address that is a multiple of four.
Otherwise it allocates a buffer as large as those sectors from the heap, copies through it, and frees it.
That is an allocation that no code in this project requested, at a moment that no code here chose.
FatFS passes the driver the whole sectors of a read or a write at the position where they fall in the caller's memory.
So the copy happens when a read or write starts part way through a sector, at a position in the file that is not a multiple of four, and continues over one or more whole sectors.
The metrics count these copies (`sd_reads_copied`, `sd_writes_copied`) and report the size of the last one and of the largest one (`sd_copied_bytes`).
A `BlockFile` requests whole blocks, and the picture cache reads and writes whole sectors through its own memory ([The picture cache](picture-cache.md)).

FAT stores a file as a chain of clusters.
To seek to a position in a file, FatFS follows the chain to that position, reading the card's allocation table as it goes, and it starts from the beginning of the file if the position is behind the current one.
The larger the file, the longer that takes.
On an X4, a seek from the start of a 353 MB book to its end took 67 ms.
So when the firmware opens a large file for reading, it provides FatFS with a table, which FatFS fills with a map of the file's fragments (contiguous runs of clusters).
FatFS then seeks by the map without reading the allocation table, so a seek in that book costs the same as in a small file: 3.5 ms, including the 4 KB read at the new position.
Building the map follows the chain once, so the cost falls on the moment the firmware opens the file (62 ms for that book).
Here a file is large if its chain is longer than one sector of the card's allocation table holds, which is 128 clusters (4 MB where a cluster is 32 KB).
Following a shorter chain takes one read of the table however it is done, so the firmware opens such a file without a map.
A table has room for a file in 63 fragments, and occupies half a kilobyte.
There are four tables for the eight files that can be open.
Four are enough, because a map is for a large file that is read from positions all over it, which is a book, and the other files open beside a book are small or are being written.
FatFS cannot extend a file that has a map, so the firmware provides no map for a file that is opened for writing.
A file in more than 63 fragments, and a file opened while all four tables are in use, gets no map and is only slower.
The metrics report how many files received a map (`sd_maps`), how many had too many fragments for one (`sd_maps_refused`), how many found no table free (`sd_maps_none_free`), the largest number of items that any file's map needed (`sd_map_items`, two for each fragment and two more), and the card's cluster size (`sd_cluster_bytes`).

The driver clocks the card at 20 MHz, its own default (`sd_clock_khz` in the metrics reports the clock it set), although the firmware clocks an X4's panel on the same wires at 40 MHz.
A card may be clocked faster only after the host switches it to high speed, and the X4's 16 GB card offers no high speed over these wires.
When the host queries which speeds it supports, the card lists only the default speed, and when the host commands it to switch, it rejects the command.
So the firmware does not command any card to switch.

On the desktop the card is a folder (`hw/desktop/folder_storage.h`), the one that the `BN_STORAGE` environment variable names.
Without that variable there is no card.
Where that is cheap, the folder behaves as a card does:

- it rejects the same paths;
- only eight files can be open at once (a directory that is being listed counts as one, and only two can be directories);
- a file that is open for writing cannot be opened again, and an open file cannot be opened for writing;
- an open file cannot be removed or renamed;
- a rename does not replace an existing file.

After a write that failed, the folder goes on accepting calls on the open file, which a device does not.
The storage that the unit tests use (`tests/support/storage_fakes.h`) refuses them, so a test finds code that writes again without opening the file again.
After a failed write or sync, unless the card was full, it also fails every other open file with anything unsynced and every directory listing, as a device does ([below](#writes-that-the-card-rejects)).
A test can use `FakeStorage::onRead` to advance its clock for selected reads, for example the directory of a saved page index.

The application initializes storage at start and reports whether that succeeded (`storage_ok` in the metrics, `reader/storage_start` in the trace).
A firmware with no build switch does nothing else with storage.
The checks and the viewers that a build switch adds read and write the card through the same storage.
On a device the trace also reports what the firmware found, and, if it found nothing usable, why:

```
hw/sd_card megabytes=30436          the card's size
hw/sd_file_system kind=3            1: FAT12, 2: FAT16, 3: FAT32
hw/sd_start status=0  312.5 ms      0: ready, 1: no card, 8: a card that cannot be used
hw/sd_card_error code=263           the card did not answer
hw/sd_card_restarted answered=1     so it was told to stop a transfer and started again, and answered
hw/sd_mount_error code=13           no file system FatFS knows: exFAT, most likely
```

A card keeps its power when the processor resets, whether from a crash, the watchdog, or flashing.
A reset in the middle of a transfer can leave the card waiting in that transfer.
The card then ignores the command that starts card initialization (CMD0), and the firmware never finds it again until it loses power, which on a device means removing it.
If the firmware first sends it the command to stop the transfer (CMD12, after some clock cycles with the card selected), it responds as a card should.
So when the first attempt to start a card fails within half a second, the firmware sends that command and starts the card once more (`hw/sd_card_restarted`: 1 if the card then answered, and 0 if not, as for an empty slot).
The firmware does not retry a start that took longer to fail, so that a start that fails slowly is not repeated past the watchdog's five seconds.

A card that someone takes out and puts back has lost its power, and with it everything the firmware told it at the start, so it answers nothing until the firmware starts it again.
The driver uses no line that reports whether a card is in the slot, so the firmware learns that a card has gone only when it asks.
Code asks by starting storage again (`Storage::Start()`), which it may do at any time.
When storage is already started, `Start()` asks the card for its status (CMD13), twice if the first answer is bad.
If the card answers, `Start()` changes nothing.
If it does not, the firmware gives up the card and its file system and looks for a card afresh (`hw/sd_card_lost` in the trace, with the driver's error code).
A file or a directory listing that was open then fails every later call, because what FatFS holds for it describes a card that has gone, or that has changed since.
Its owner closes it as usual, which frees its place among the eight.
Storage also gives up the card and starts it again after the card rejects a write, but keeps most open files ([below](#writes-that-the-card-rejects)).
The checks start storage again at each press of Power, and the book viewer does whenever the menu closes on a note that shows no page of a book ([The book viewer](book-viewer.md)).

Whenever ESP-IDF's driver removes its device from the bus, it leaves the card's select line an input that nothing pulls either way.
So when the firmware fails to start a card, or gives one up, it drives the line high itself.
Otherwise a card that is in the slot but not in use, such as one formatted as exFAT, would be selected or not as the line happens to float, while on an X4 or an X3 the panel's data passes on the wires that the card shares.

### Writes that the card rejects

ESP-IDF's driver waits at most one second (`kCardWaitMs`, `hw/esp32/card_writes.h`) at each point where a command waits for the card: for each block that it reads, and for the end of the card's busy signal after each block that it writes.
The SD specification (Physical Layer Simplified Specification, version 6.00, section 4.6.2.2) lets a card stay busy for 250 ms, and an SDXC card for 500 ms, and strongly recommends that a host allow more than 500 ms.
ESP-IDF's own limit for a write is five seconds, which is the watchdog's too.
The limit applies to each block, so a write of several blocks takes longer in total if the card is slow at every one of them.

A write has failed if the write command fails, or if the card reports an error when the driver asks for its status afterward.
The driver then sends no further command until the firmware has started the card again (`WriteGate`, in the same header), because neither ESP-IDF's driver nor FatFS stops by itself:

- After a failed write of several blocks, ESP-IDF's driver asks the card how many it wrote, and reports the write as successful if the card answers.
- ESP-IDF's driver asks for the card's status twice after a write and ignores the first answer, but a card reports an error only once.
- FatFS keeps a sector of its tables that it could not write in its only buffer, and writes it again before it reads any other sector, so a card that rejects every write could no longer be read.
- FatFS ignores a failed write of the second allocation table.

The call that wrote reports `failed`.
What a file held at its last successful `Sync()` is still on the card, except where the write that failed was replacing it.
So what happens to each file that was open depends on whether the card holds all of it:

- A file with nothing unsynced, which includes every file open for reading, goes on as if nothing had happened.
- A file that was created or written since its last successful `Sync()` fails every later call, because only the code that wrote it can write the rest again.
- A directory listing fails every later call too.

The next call that can succeed (on a file that goes on, or one that names a path) mounts the card again before it does its work, and so does `Start()`.
Straight after the mount, before any other call, storage lets each file with nothing unsynced go on.
A mount makes FatFS refuse every file that was open, because it gives the volume another number and clears the files' locks.
What FatFS holds of the file itself (its first cluster, its size, and its map) stays true, so `f_resume()`, which the project's patch adds to FatFS (`app/firmware/fatfs.patch`), gives the file the volume's new number and its lock.
It does not compile with FatFS's dynamic buffers (`CONFIG_FATFS_USE_DYN_BUFFERS`), because a mount then moves the sector buffer that an open file points into.
It reads nothing from the card, and storage keeps nothing more in memory for it.
If the card that answers is not the one that rejected the write, by its identification register, every file fails.
In the trace this is `hw/sd_card_lost code=259`, followed by the lines of a start.
A card that rejects every write can therefore still be read.
If the mount fails, every call reports `absent` until some code starts storage again, so the calls of one turn do not each wait for the card.

If FatFS cannot write what is left of a file when the firmware closes it, FatFS keeps the file open, rejects every later opening of it, and loses one of its eight places.
Only a mount makes FatFS forget such a file, so storage mounts the card again after a close that failed too.

Starting a card resets it, and a reset may destroy what the card holds while the card is still writing (section 7.2.4 of the specification).
So after a rejected write the firmware first tells the card to stop (CMD12), and waits up to one second for the card's busy signal to end.
If the card is still busy then, the firmware does not reset it, and the mount fails.
A turn of the application's loop in which a write fails therefore waits for the card twice at most.

### A full card

FatFS writes less than it was given when the card is full, and storage reports `no space`.
When a directory must grow to hold one more name and the card has no room for that, FatFS returns an error (`FR_DENIED`) that it also returns for other refusals.
Storage reports it as `no space` where nothing else can cause it, which is when it makes a directory or renames something, and when it creates a file whose name does not exist yet.
For every other call, such as creating a file over a read-only one or removing a directory that is not empty, storage reports `failed`.

### Cards sharing the display bus

Some cards stop returning data after a particular strip of pixels passes on the SPI bus with the card deselected.
The same card can work in a reader whose display uses different wires.
On boards whose `CardBus` names a panel select line (the X4 and X3), the firmware checks this before each fresh mount.
It reads sector zero twice, compares the checksums, clocks the known 960-byte strip at 20 MHz with both select lines high, then reads the sector again.
The check sends no write command and uses no files.
An incomplete check prevents the mount.
The test covers one observed failure and cannot establish that every card that passes is reliable.

If the contents differ, the firmware blocks card access for the rest of the boot (`hw/sd_blocked reason=2`).
From the first read after the strip onward, a read timeout or CRC error followed by a successful status command (CMD13) also blocks access (`reason=1`).
A missing card fails the status command too and remains retryable.
Once blocked, the driver refuses further commands, including pending writes and attempts to start storage again.
The [book viewer](book-viewer.md) shows "Memory card incompatible" using the firmware fonts.
Replace the card and restart the reader.
Changes that had not yet reached the card may be lost.

## Creating and growing directories

FatFS clears a whole cluster when it creates a directory or extends a full one.
With the long filename buffer on the stack, ESP-IDF's FatFS writes one sector at a time.
The firmware keeps names on the stack and changes only how FatFS clears a cluster.
It requests up to 4 KiB of internal DMA memory for this operation and writes up to eight 512-byte sectors per command.
A one-sector cluster or a failed allocation uses the existing sector buffer.
FatFS frees the temporary buffer even if a write fails.
The change leaves the disk format and the order of metadata updates intact.

At trace level 3, `hw/sd_make_directory` times each call to `f_mkdir`, including a call that finds the directory already present.
Each `hw/sd_write_blocks` span times a single SD write command (CMD24 or CMD25) and records its sector count.
These spans include writes to filesystem metadata that happen outside `hw/sd_write`.
A file creation that extends a directory can issue the same series of commands without a call to `f_mkdir`.
Count the commands within the operation and avoid adding their durations to that of the enclosing span.

After a firmware build, run `tools/check-fatfs.py` with the build directory as its optional argument.
It finds the patched `ff.c` in the firmware's compile commands and compiles its `dir_clear` function on the host with AddressSanitizer and UndefinedBehaviorSanitizer.
A simulated disk checks the sector ranges, batch sizes, and zeroed bytes for every FAT cluster size from 1 to 128 sectors.
The test also forces allocation failure, a failed flush, and a failure at each write in turn, then checks the result and buffer cleanup.
It needs no card and sets no timing thresholds.

The same command then tests the card's driver.
It compiles `hw/esp32/sd_storage.cpp`, the whole of the patched `ff.c`, and ESP-IDF's SD commands on the host, with the same sanitizers, over a simulated card that answers single commands (`tests/firmware/card_storage.cpp`).
The simulated card refuses the data of a write, accepts it and then reports an error, or stays busy.
The test makes a book's file as an importer does and fails each write of it in turn, once or from then on, on a FAT16 and a FAT32 card, with and without the panel on the card's bus.
It then checks that everything that storage reported as synced is on the card.
It also checks the waits against a simulated clock, and fills the card.
It simulates the card's answers only, so the timing of a real card and the wires remain untested.

### X4 measurements

One optimized firmware (`-O2`) ran three copies of FatFS in rotating order for six rounds on one FAT32 card with 32 KiB clusters.
The table gives median times in milliseconds and the peak bytes that FatFS requested from the heap during directory creation.
The command count covers just the writes that clear one cluster.
Each creation also issued five single-sector writes for metadata.

| FatFS configuration | Clear commands | Peak bytes | Create directory | Extend directory | Create and write 4 KiB | Open and read 4 KiB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Stack names, original | 64 | 0 | 110.72 | 243.20 | 16.64 | 5.22 |
| Heap names, original | 1 | 33,280 | 37.86 | 175.77 | 16.70 | 5.21 |
| Stack names, 4 KiB limit | 8 | 4,096 | 44.94 | 178.74 | 16.54 | 5.25 |

Each run created a new directory under the existing `/.biblionaut`, then created, wrote, synced, and closed a file there.
It opened, read, closed, and verified the file four times and removed it.
To force growth it created 49 empty files with distinct 255-character ASCII names.
The extension time covers creating and closing the 49th file, including the directory search.
The check then removed its files and directory.
A separate run forced allocation failure and verified that both operations completed with 64 single-sector writes to clear each cluster.

The 4 KiB limit saved about 66 ms per creation on this card.
The larger heap buffer saved another 7 ms but also required a 512-byte allocation on ordinary file opens.
With the 4 KiB limit the X4 book viewer image grew by 152 bytes and static RAM stayed at 75,227 bytes.
These are storage timings on one card, and the time to extend a directory also depends on its contents.

## The storage check

A firmware built with `-DBN_STORAGE_CHECK=ON` exercises the card (on the desktop, set `BN_STORAGE_CHECK`).
It runs at start, and again at each press of the Power button.
Each press first starts storage again, which finds a card that someone has put in, or taken out and put back, since the last run.
The check:

- writes a 256 KB file in 4 KB blocks, reads it back and checks every byte, and reads short pieces from all over it;
- reopens the file as it is, checks that a second open of it then fails, overwrites one block in the middle, appends one at the end, and reads those blocks and the blocks on either side of them back;
- opens eight different files at once and checks that storage rejects a ninth;
- replaces a small file twice, and removes the files it created (`checks/storage_check.h`).

It does a little work each turn, so the panel and the buttons keep working around it.
It removes its files one a turn, also after a failure, so a run ends about a dozen turns after the failure that it reports.
The loop pauses before each of its turns, so that a run lasts long enough for someone to use the panel and the buttons while the check uses the card.
The trace records each read, write, and sync of the card with its duration (`hw/sd_read`, `hw/sd_write`, `hw/sd_sync`), and the check reports its outcome in the trace and in the metrics:

```
reader/storage_check passed=1
reader/storage_check_failed step_and_status=307     step 3 (writing), status 7 (no space)
storage_check=1[1..1]
```

```
tools/idf --device x4 -DBN_STORAGE_CHECK=ON build flash
./build/host/tools/trace/bn-trace | tee card.log
tools/idf --device x4 -DBN_STORAGE_CHECK=OFF build flash     # back to the normal firmware
```

The check can be combined with `-DBN_PLANE_CHECK=ON`, to see whether using the card disturbs what the panel holds.
