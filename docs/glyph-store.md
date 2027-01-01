# The glyph store

`draw::GlyphStore` (`draw/glyph_store.h`) caches drawn glyphs in NOR flash.
A device draws each glyph from its font file once, and then reads the bitmap in place ([Drawing glyphs from font files on a device](render-check.md)).
The book viewer keeps its store in the last MiB of the [font partition](fonts.md#built-in-font-partition).
On the desktop, `bn-pages glyphs --store` reads a book through a store in a file.

- [Limits of NOR flash](#limits-of-nor-flash)
- [Keys and values](#keys-and-values)
- [Groups](#groups)
- [Finding and storing](#finding-and-storing)
- [Erasing](#erasing)
- [A loss of power](#a-loss-of-power)
- [Untrusted flash](#untrusted-flash)
- [The layout](#the-layout)
- [Reading a book through a store](#reading-a-book-through-a-store)
- [The tests](#the-tests)

## Limits of NOR flash

A write to NOR flash only clears bits, and an erase sets every bit of a 4,096-byte sector.
On an X4, an erase stops the firmware for tens of milliseconds, and a write stops it for less than one.
The store therefore writes only into erased bytes, and `Put()` never erases.
The store's owner decides when to erase.

The store reaches its flash through `core::NorFlash` (`core/nor_flash.h`).
Tests and desktop tools use `core::MemoryNorFlash`, which refuses and counts every write that would set a bit.
It can also simulate a loss of power after any number of written bytes.

## Keys and values

A key (`GlyphKey`) holds a font, a glyph number, a size in pixels per em, and the version of the drawing rules.
The caller chooses the number for each font, such as a checksum of the font file.
A value is a run of bytes, at most `kMostValueBytes` long.
`StoredGlyph` defines the value for a glyph: eight bytes of metrics and then the bitmap.

The store never changes a value, and only an erase removes one.
When you change how glyphs are drawn, change the version of the rules, so that searches miss the old bitmaps.

## Groups

The store divides its flash into groups of sectors of equal size (`GlyphStoreShape`).
It uses at most `kMostGroups` groups and ignores the rest of a larger flash.

A key's checksum selects the key's own group.
If that group has no room, the store uses the next group, and the first group follows the last.
A value is therefore in one of two groups.

A group begins with a header and a table of slots, which fit in its first sector.
Each slot points to a record, and the store appends the records after the table.

## Finding and storing

`Find()` starts at the slot that the key's checksum selects, and examines the slots in order until it finds the key's record or an erased slot.
It examines at most `kMostProbes` slots in each of the two groups.
It reads a record only if the slot has the same 16-bit tag as the key, and it checks the record's CRC-32 before it returns the value.

`Put()` searches in the same way and changes nothing if the key already has a value.
Otherwise it writes the record in pieces of at most `kWriteBytes`, and then the slot.
It reads back every write, and returns `kFailed` if the flash does not hold the bytes.
For the first value of an erased group, it also writes the header.

`Put()` returns `kFull` when neither group has room.
A group has no room if the record does not fit, if the search met no erased slot, or if the group is neither erased nor in this layout.

To find where a group's records end, the store scans the group backward for the last written byte.
It scans each group at the first `Put()` into the group and remembers the result until a write to the group fails.
Only one store may therefore use a flash at a time.

## Erasing

`EraseStep(group)` erases at most one sector per call, and returns `kMore` while another sector remains to erase.
It skips sectors that are already erased.
An erase loses every value in the group, including values that the previous group's keys put there.
The device draws such a glyph again when a page needs it.

The book viewer's firmware never erases, because the panel can still be reading bitmaps of the previous page from the group.
When the store is full, the viewer keeps new bitmaps in RAM and [on the card](render-check.md#reusing-glyphs-from-the-sd-card).
`bn-pages --store` erases the key's group when `Put()` returns `kFull`.

## A loss of power

A loss of power during a write never damages a stored value.
It wastes at most the space of one record, or a whole empty group if it interrupts the group's header:

- The header and each slot end with the complement of their first half, and an interrupted write cannot complete both halves.
  The store ignores an incomplete slot.
  It treats a group with an incomplete header as unusable until the owner erases the group.
- `Put()` writes the slot only after it has written and read back the record.
  If the power fails during the record, no slot points to it, and the next record follows its last written byte.
- A record ends in a zero byte, so the last written byte always marks the end of the records.
- `EraseStep()` erases the first sector first, and with it the header and every slot.
  If the power fails during that erase, a slot can survive although its record has changed.
  The CRC-32 rejects that record.

## Untrusted flash

The flash may hold anything, such as a fonts image, another layout, or noise.
A search never reads outside the group, and returns either nothing or bytes that lie within it.
The store writes only over erased bytes.
`Describe()` reports whether a group is erased, open, or unusable, and how much it holds.

## The layout

All numbers are little-endian.
A group holds:

| Part | Bytes | Contents |
|---|---|---|
| Header | 16 | `BNGS`, the format (2), the sectors per group, the slots per group in two bytes, and the complement of those 8 bytes |
| Slot | 8 | The key's 16-bit tag, the record's offset in the group in units of 4 bytes, and the complement of those 4 bytes; all 0xFF until the store writes it |
| Record | 19 and the value | The key (font, glyph, size, and rules, 12 bytes), the value's length in two bytes, the value, the CRC-32 of all the preceding bytes of the record, and a zero byte |

Each record begins at a multiple of 4 bytes from the start of the group.

Two checksums place a key:

- The CRC-32 of the key's 12 bytes, modulo the number of groups, is the key's group.
- The same CRC-32, continued over the byte 0x5A, gives the tag in its low 16 bits.
  Its high 16 bits, modulo the number of slots, give the slot where a search begins.

If the owner opens the store with another shape, every group that is not erased is unusable.

## Reading a book through a store

`bn-pages glyphs BUNDLE --fonts IMAGE --store FILE` lays out every page of a book ([Pages](pages.md#counting-a-books-glyphs)) and looks up each glyph on the pages in a store.
If the store lacks a glyph, the tool stores the bitmap and the metrics from the raster fonts image.
If neither group has room, it first erases the glyph's own group.
Each key's font number is the CRC-32 of the whole image, continued over the face's index as four little-endian bytes, so a changed image gives every face new keys.

`FILE` holds the flash's bytes.
The tool creates a new file as erased flash of 2,048 KiB, or of the size that `--store-kb N` gives.
It rejects an existing file that is larger than 16 MiB.
It accepts a file only if each group is open or erased, at least one group is open, and any bytes after the groups are erased.
It therefore never overwrites an unrelated file.
It writes the file only after a successful run that stored a glyph.

```
$ bn-pages glyphs alice.bundle --fonts fonts.bnfn --table american_english.bnhy --device x4 --store store.bin
...
store: lookups 447982, slots examined 448077, at most 3 for a lookup
store: stored 232, 0 of them in the group after their own; groups erased 0, in 0 erases
store: wrote 32249 bytes in 518 writes; glyphs that differ from the image's 0
store: holds 232 glyphs in 53 of 64 groups; their records fill 29912 of 1836032 bytes
```

The tool looks up each placed glyph once.
It compares the metrics and the bitmap that the store returns with the fonts image, and fails if they differ.
A second run over the same book stores nothing if the store still holds all its glyphs.

## The tests

`tests/unit/draw/glyph_store_test.cpp` cuts the power after every byte of a `Put()`, and checks groups that it writes by hand from the layout above.
The fuzz target `glyph_store` ([Fuzzing](fuzzing.md)) sends requests to a store over erased flash and over the input's bytes.
`e2e.PagesInFaces` compares a store that `bn-pages` wrote with a second reader of the layout, `tests/e2e/reference/glyph_store.py`.
