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

Five headers in `core` handle file access:

- **`core/storage.h`** declares `Storage`, the interface that each hardware port implements.
  Code calls it directly to start storage, and to work with names and directories.
- **`core/block_file.h`** declares `BlockFile`, an open file with a position and a buffer.
  `BufferedAt()` returns the bytes in the buffer at a file offset without moving the position or reading storage.
  Use this view before the next read, write, or close.
  Code reads and writes files through it, and a parser can use it as a `ByteSource`.
- **`core/byte_store.h`** declares `ByteStore`, for code that reads the same bytes at several offsets.
  The JPEG decoder uses it to read the scans of a [progressive JPEG](pictures.md#jpeg) side by side.
- **`core/file_replacement.h`** replaces a whole file so that, after a power loss, its recovery function restores either the old contents or the new ones.
- **`core/slot_file.h`** saves a small record with a similar guarantee, but with fewer writes and no recovery step ([Slot files](#slot-files)).

Every port follows the same rules, which are those of an SD card and FatFS:

- Storage accepts only the paths that an SD card's file system can hold (`IsStoragePath()`).
- At most eight files and directory listings can be open at the same time (`Storage::kMaxOpen`), of which two can be listings.
- A file has either one writer or any number of readers.
- Use `kUpdateOrCreate` to keep an existing file or create a missing one in a single open.
  Use `kUpdate` to require an existing file, and `kCreate` to start with an empty file.
- A rename does not replace an existing file.
- Written data is safe only after a successful `Sync()`.

Storage reports when a file was last written (`FileInfo::modified`).
Code that derives data from a file, such as the [library's index](library-index.md), uses this time and the file's size to detect that the data is out of date.

### Failed reads and writes

After a failed read, the caller can read again immediately.
After a failed write or sync, storage may reject every later call on that open file, even if the card works again.
To retry, the caller opens the file again and repeats everything that it wrote since the last successful sync, because the card may have lost that data.
`BlockFile::Reopen()` opens the file again without emptying it, but only the caller knows what to write, so `BlockFile` never retries by itself.

Code that only reads a file can ignore failed writes, because storage keeps such a file open ([Writes that the card rejects](#writes-that-the-card-rejects)).

`BlockFile::FailedReads()` counts the reads that storage failed, and not the reads that ended early because the file is too short.
The caller can therefore distinguish a card that failed from a file that is damaged.

### Slot files

A slot file holds a small record that changes from time to time, such as the [place in a book](place-file.md) or the [settings](settings.md).
It has two slots of 512 bytes, and `core/slot_file.h` shows their layout.
Each slot has its own sector, because a card writes whole sectors, and a power loss during a write can leave anything in the sector.
A checksum in the slot detects this.
A slot is *whole* if its checksum matches, and its kind and version are the expected ones.

- **To save**, `SlotFile` finds the newer whole slot, writes the record over the other slot with the next sequence number, and syncs.
  A power loss can damage only the slot that it writes, so the previous record survives.
- **To read**, `SlotFile` uses the whole slot with the later sequence number.
  Sequence numbers wrap around from the largest value to 0.
  One number is later than another if it is ahead by less than half of the range.

A save changes one sector of the file.
Replacing the file instead would change its directory several times.

## The card on a device

ESP-IDF's SD driver and FatFS drive the card, and the firmware calls FatFS directly (`hw/esp32/sd_storage.cpp`).
The card is always on an SPI bus, which each board sets up (`hw/esp32/card_bus.h`).
The X4 and the X3 share this bus with the panel.
On the other boards, the card has its own bus (`OwnCardBus`).
The two Metalio boards wire the card for SDMMC, and the firmware uses those wires as an SPI bus.

The driver runs the card at 20 MHz (`sd_clock_khz` in the metrics), although the firmware drives the X4's panel on the same wires at 40 MHz.
A card must switch to high speed before the host can use a faster clock, and the 16 GB card that was tested in an X4 rejects that command over SPI.
So the firmware never requests high speed.

### Copies in the driver

The driver transfers whole sectors directly between the card and the caller's memory only if that memory starts at a multiple of four.
Otherwise it allocates a buffer from the heap, copies the sectors through it, and frees it.
FatFS passes the whole sectors of a read or a write to the driver at their position in the caller's memory.
So aligned memory is not enough.
If the offset in the file is not a multiple of four, the driver still copies the whole sectors of the call.
To avoid copies, use aligned memory, and start reads and writes at a multiple of the sector size.
The metrics count these copies (`sd_reads_copied`, `sd_writes_copied`) and report their size (`sd_copied_bytes`).

### Maps of large files

FAT stores a file as a chain of clusters.
To seek, FatFS follows the chain and reads the card's allocation table, and it starts at the beginning of the file if the target is before the current position.
In a book of 350 MB, a seek from the start to the end took an X4 67 ms.

So when the firmware opens a large file for reading, it gives FatFS a table to fill with a map of the file's fragments, which are its contiguous runs of clusters.
FatFS can then seek without reading the allocation table, and a seek in that book takes 3.5 ms, including a read of 4 KB.
FatFS follows the chain once to build the map, which took 62 ms for that book.

A file gets a map only if all of these are true:

- Its chain has more than 128 clusters, which is what one sector of a FAT32 allocation table holds.
  FatFS can follow a shorter chain with about one read of the table, and building a map would cost that read each time the file is opened.
- It is open for reading only, because FatFS cannot extend a file that has a map.
- One of the `kMaxMapped` tables is free.
  There are fewer tables than files that can be open, because normally only a book is both large and read at many offsets.
- It has at most 63 fragments, which is what a table of half a kilobyte holds.

Any other file works without a map, but seeks in it can be slower.
The metrics count the maps (`sd_maps`), the files with too many fragments (`sd_maps_refused`), and the files for which no table was free (`sd_maps_none_free`).
They also report the size that a map needed (`sd_map_items`) and the card's cluster size (`sd_cluster_bytes`).

### Starting the card

The application starts storage when it starts, and reports the result (`storage_ok` in the metrics, `reader/storage_start` in the trace).
The trace also shows what the firmware found:

```
hw/sd_card megabytes=30436          the card's size
hw/sd_file_system kind=3            1: FAT12, 2: FAT16, 3: FAT32
hw/sd_start status=0  312.5 ms      0: ready, 1: no card, 8: a card that cannot be used
hw/sd_card_error code=263           the card did not answer
hw/sd_card_restarted answered=1     the firmware stopped a transfer and started the card again, and it answered
hw/sd_mount_error code=13           no file system that FatFS supports, such as exFAT
```

The firmware also logs the contents of the card's identification register to the console: the manufacturer, the product, the serial number, and the date of manufacture.
A capture therefore records which card a run used.
This matters because response times depend on the card as well as on the device, and only the serial number distinguishes two cards of the same model.

**After a reset**, a card may still be in the middle of a transfer, because it keeps its power when the processor resets.
It then ignores the command that starts its initialization (CMD0), and would otherwise need to be removed and inserted again.
So if the first attempt fails within half a second, the firmware sends the command that stops a transfer (CMD12), and starts the card once more.
It does not retry a slower failure, because two slow attempts could exceed the watchdog's five seconds.

**If someone removes the card**, the firmware gets no signal, and a card that is inserted again does not answer until the firmware initializes it.
Code calls `Storage::Start()` again to look for a card.
If storage is already started, `Start()` requests the card's status (CMD13), and repeats the request once if it fails.
If the card answers, `Start()` changes nothing.
Otherwise the firmware unmounts the card, records `hw/sd_card_lost` with the driver's error, and starts from the beginning.
Every file and listing that was open then fails all later calls, because FatFS's data about it describes a card that is gone or has changed.
The checks call `Start()` at each press of Power, and the [book viewer](book-viewer.md) calls it when the reader closes the menu on a note that shows no page of a book.

**The select line must stay high** while the firmware does not use the card.
ESP-IDF's driver leaves the line floating when it removes its device from the bus, so the firmware then drives the line high itself.
Otherwise a card that could not be mounted might be selected while the panel's data is on the shared wires of an X4 or an X3.

At [trace level 3](turn-timing.md#slices-and-jobs), the card and desktop ports time calls to `Stat`, `Open`, and `Close` after acquiring the storage lock, including calls that fail.
The spans are `hw/sd_stat`, `hw/sd_open`, and `hw/sd_close`.
The open span records the mode (0 for reading, 1 for creating, 2 for updating, or 3 for updating or creating) and omits the path.
When FatFS builds a map, `hw/sd_map` measures that part of the open.

### Writes that the card rejects

The driver waits at most `kCardWaitMs` (`hw/esp32/card_writes.h`), one second, for each block that it reads and for the end of the card's busy signal after each block that it writes.
The SD specification (Physical Layer Simplified Specification, version 6.00, section 4.6.2.2) lets a card stay busy for 250 ms, and an SDXC card for 500 ms, and strongly recommends that a host allow more than 500 ms.
ESP-IDF's own limit for a write is five seconds, which is also the watchdog's.
The limit applies to each block, so a write of several blocks can take longer.

A write has failed if the write command fails, or if the card then reports an error in its status.
`WriteGate`, in the same header, then blocks every command until the firmware has started the card again.
Without it, ESP-IDF's driver and FatFS would continue, and could lose the error or the access to the card.
The comment on `WriteGate` lists how.

After a rejected write, the card still has what each file held at its last successful `Sync()`, except where the rejected write was overwriting it.
So each open file continues or fails as follows:

- A file without unsynced data, which includes every file that is open for reading, continues to work.
- A file that was created or written since its last successful `Sync()` fails every later call, because only its writer can write that data again.
- A directory listing fails every later call.

Storage mounts the card again at the start of the next call that can succeed: `Start()`, a call that names a path, or a call on a file that continues.
Mounting makes FatFS reject every file that was open.
So storage calls `f_resume()` for each file that continues, before any other call.
The project's patch adds this function to FatFS (`app/firmware/fatfs.patch`).
It makes the open file valid again without reading the card.

Storage compares the card's identification register before and after it mounts the card again.
If someone has inserted a different card, every open file fails.
The trace shows a rejected write as `hw/sd_card_lost code=259`, followed by the lines of a start.

Because of this recovery, the firmware can still read a card that rejects every write.
If the mount fails, every other call fails immediately until code calls `Start()`, so the calls of one turn do not each wait for the card.

Storage also mounts the card again if FatFS cannot write the rest of a file when the firmware closes it.
Otherwise FatFS would keep the file open, reject every attempt to open it again, and lose one of its eight places.

**Do not reset a card that is still writing**, because this can destroy its contents (section 7.2.4 of the specification), and starting a card resets it.
So after a rejected write, the firmware first sends the stop command (CMD12) and waits up to `kCardWaitMs` for the end of the busy signal.
If the card is still busy, the firmware does not reset it, and the mount fails.
A turn of the application's loop in which a write fails therefore waits for the card at most twice.

### A full card

If the card is full, FatFS writes fewer bytes than requested, and storage returns `kNoSpace`.
If a directory has to grow for a new name and the card has no space, FatFS returns `FR_DENIED`, which it also returns for other errors.
For this error, storage returns `kNoSpace` only if a full card is the only possible cause:

- when it creates a directory or renames something;
- when it creates a file whose name does not exist yet.

For every other call, such as removing a directory that is not empty, storage returns `kFailed`.

### Cards sharing the display bus

Some cards stop returning data after a particular strip of pixels passes on the SPI bus, even though the card is not selected.
The same card can work in a device whose panel uses different wires.

On boards whose `CardBus` names a panel select line (the X4 and the X3), the firmware checks for this before each mount (`hw/esp32/card_compatibility.h`).
It reads sector 0 twice and compares the checksums.
With both select lines high, it then sends a known strip of 960 bytes at 20 MHz, and reads the sector again.
The check writes nothing to the card.
The check reproduces only one known failure, so a card that passes can still be unreliable.

The firmware blocks the card until the device restarts in two cases:

- The contents of the sector differ (`hw/sd_blocked reason=2`).
- At any time after the strip, a read times out or has a CRC error, and the card then answers a status command (CMD13) (`reason=1`).
  If the card is missing, the status command fails too, and the firmware can look for a card again.

If the check cannot finish for another reason, the mount fails, and code can retry it.

Once the card is blocked, the driver rejects every command, including pending writes and attempts to start storage again.
Data that had not reached the card may be lost.
The [book viewer](book-viewer.md) then shows "Memory card incompatible", using the firmware's built-in fonts.
Replace the card and restart the device.

## Creating and growing directories

FatFS clears a whole cluster when it creates a directory or extends a full one.
This firmware keeps long file names on the stack, and ESP-IDF's FatFS then clears the cluster one sector at a time.
The project's patch makes FatFS write up to eight sectors with each command, from a temporary DMA buffer of up to 4 KiB in internal memory.
If a cluster is a single sector or the allocation fails, FatFS uses its own sector buffer as before.
The patch does not change the format on the card or the order in which FatFS updates its tables.

On an X4, with a FAT32 card with 32 KiB clusters, FatFS creates a directory in about 110 ms without the patch and 45 ms with it.
ESP-IDF's alternative keeps long file names on the heap and clears a cluster with one command.
On the same card it takes 38 ms, but needs a buffer of 32 KiB, and another allocation each time it opens a file.

At trace level 3, `hw/sd_make_directory` times each call to `f_mkdir`, and `hw/sd_write_blocks` times each write command (CMD24 or CMD25) and records its number of sectors.
The commands include the writes to FatFS's tables, which `hw/sd_write` does not show.
They run inside other spans, so do not add their durations to those.

After a firmware build, run `tools/check-fatfs.py`, with the build directory as an optional argument.
It needs no card, and runs two tests on the host, with AddressSanitizer and UndefinedBehaviorSanitizer:

- **Clearing a cluster**: the test runs the patched function on a simulated disk, for every cluster size from 1 to 128 sectors.
  It also makes the allocation and each write fail.
- **The card's driver**: the test runs `hw/esp32/sd_storage.cpp`, the patched FatFS, and ESP-IDF's SD commands on a simulated card (`tests/firmware/card_storage.cpp`).
  It rejects writes in the ways that a card can, and checks that everything that storage reported as synced is on the card.

These tests do not cover the timing of a real card or the wires.

## The desktop

On the desktop, the card is the folder that `BN_STORAGE` names (`hw/desktop/folder_storage.h`).
Without that variable, the desktop behaves like a device without a card.
The folder follows the rules in [File access](#file-access), but is more forgiving than a card in two cases:

- It accepts calls on an open file after a failed write.
- It treats upper and lower case as different if the computer's file system does.

Unit tests use `FakeStorage` (`tests/support/storage_fakes.h`), which rejects those calls as a device does.
It can also fail chosen calls and simulate a power loss.

## The storage check

A firmware built with `-DBN_STORAGE_CHECK=ON` tests the card (on the desktop, set `BN_STORAGE_CHECK`).
It runs at start, and again at each press of Power, which also looks for a card that someone has inserted.
The check (`checks/storage_check.h`) writes, reads, changes, and replaces files in a separate folder, opens as many files as storage allows, and removes everything it created.

The check does a little work in each turn of the loop, and the loop pauses between turns.
You can therefore use the panel and the buttons while the check uses the card.
The trace records the duration of each read, write, and sync (`hw/sd_read`, `hw/sd_write`, `hw/sd_sync`).
The check reports its result in the trace and the metrics:

```
reader/storage_check passed=1
reader/storage_check_failed step_and_status=307     step 3 (writing), status 7 (no space)
storage_check=1[1..1]
```

To run it on an X4:

```
tools/idf --device x4 -DBN_STORAGE_CHECK=ON build flash
./build/host/tools/trace/bn-trace | tee card.log
tools/idf --device x4 -DBN_STORAGE_CHECK=OFF build flash     # back to the normal firmware
```

Add `-DBN_PLANE_CHECK=ON` to see whether using the card disturbs what the panel holds.

## Tests

```
./build/host/tests/core_tests --gtest_filter='Storage*:MakeDirectories.*:BlockFile.*:*ByteStore*:FileReplacement.*:SlotFile.*'
./build/host/tests/hw_tests --gtest_filter='FolderStorage.*:Card*:WriteGate.*'
```
