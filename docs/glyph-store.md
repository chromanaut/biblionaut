# The glyph store

`draw::GlyphStore` (`draw/glyph_store.h`) keeps glyphs that a device has drawn in NOR flash, so that the device draws each glyph once and reads it in place from then on.
It is for a device that draws glyphs from font files ([Drawing glyphs from font files on a device](render-check.md)).
The book viewer uses the final MiB of the [font partition](fonts.md#built-in-font-partition) for the store.
The desktop reads books through it (`bn-pages glyphs --store`, below), and its tests and its fuzz target run it over a flash in memory.

- [What flash allows](#what-flash-allows)
- [Keys and values](#keys-and-values)
- [Groups](#groups)
- [Finding and storing](#finding-and-storing)
- [Erasing](#erasing)
- [A loss of power](#a-loss-of-power)
- [Flash that holds anything](#flash-that-holds-anything)
- [The layout](#the-layout)
- [Reading a book through a store](#reading-a-book-through-a-store)
- [The tests](#the-tests)

## What flash allows

The store reaches its flash through `core::NorFlash` (`core/nor_flash.h`): the bytes, which the code reads in place, a write, and an erase of one 4,096-byte sector.
A write to NOR flash only clears bits: it stores a byte over an erased byte (0xFF), and over any other byte it stores the AND of the two.
Only an erase sets bits again, and it erases a whole sector.
On an X4, an erase stops the firmware for tens of milliseconds, and a write for well under one.

So the store writes only into erased room, and never needs an erase at the moment it stores a glyph.
An erase only gets room back, and the store's owner chooses when.

`core::MemoryNorFlash` is a flash over memory, for the desktop and the tests.
It is stricter than a device: it refuses, and counts, a write that would need a bit set back to 1, which a device would store as something other than what was written.
It can lose power after any number of written bytes, with the byte that was being written left partly written.

## Keys and values

A key (`GlyphKey`) is a font, a glyph of the font, the size it was drawn at in pixels per em, and the version of the rules that drew it.
The store compares all four, and knows nothing more about them: whoever draws glyphs chooses a number for each font, such as a checksum of its file.
A value is a run of bytes, at most 16,265.
`StoredGlyph` gives a value its form for a glyph: eight bytes of metrics, as a glyph of the fonts image has them, and then the picture, which is at most 255 pixels square.

The store never changes a value, and never removes one except by erasing its group.
A glyph that is drawn differently gets another key, by its font or by its rules, and the old value is never found again.

## Groups

The store divides its flash into groups of sectors, all the same size (`GlyphStoreShape`: 8 sectors unless the caller chooses another size, and at most 64).
It uses at most 128 groups, and leaves the rest of a larger flash alone.

A key's checksum selects its group.
The group after that one takes the key when its own group has no room, and the first group follows the last.
So a value is in one of two groups, and a full group does not stop its keys' glyphs from being stored.

A group begins with a header and a table of slots (508 unless the caller chooses another number, and at most 510, so that both fit in the group's first sector).
Its records follow, each appended after the last.
A group of 8 sectors has 28,688 bytes for its records.

## Finding and storing

`Find()` returns a key's value, which stays readable in place until its group is erased, or nothing.
In the key's group, it examines the slot that the key's checksum selects and the slots after it, until it meets the key's record or an erased slot.
It examines at most 32 slots (`kMostProbes`) in each of the key's two groups, and reads a record only for a slot that carries 16 bits of the key's checksum.
Before returning a value, the store checks the CRC-32 of the key, length, and value, reading the whole record in place.
A group with no header holds nothing, so a search there examines no slot.

`Put()` stores a value unless the key has one, in which case it changes nothing and returns `kPresent`.
It writes the record where the group's records end, and then the first erased slot that the search met.
A record that fits one write of 256 bytes takes two writes, and the first value of a group takes a third, for the group's header.
A longer record takes a write for every 256 bytes.
The store reads back everything that it writes, and returns `kFailed` if the flash does not hold it.

`Put()` returns `kAside` when it stored the value in the group after the key's own, and `kFull` when neither group can take it.
A group cannot take a value when it lacks room for the record, when the key's 32 slots are all written, or when it is neither erased nor a group of this layout.

The store finds where a group's records end by reading the group from its end for the last byte that is not erased, once for each group, at the first `Put()` into it.
It remembers the place, two bytes for each group, until a write to the group fails.
It remembers a group that takes nothing more in the same way.
So only one store uses a flash at a time.
`Open()` reads nothing.

On a device a store occupies 292 bytes of RAM, 256 of them for the ends of the groups, and its code about 3.7 KB of flash.

## Erasing

`EraseStep(group)` erases the first sector of a group that is not erased, at most one sector for each call, and returns `kMore` while another remains.
A sector that is already erased costs a read and no erase.

Erasing a group loses every glyph in it, and nothing else: a device draws such a glyph again when a page next needs it.
The values that other groups put aside into it are lost with it, and the values that it put aside stay in the group after it.
The store does not choose which group to erase or when.
Its owner erases the group of a key that `Put()` found no room for, or erases a group that is nearly full before that happens, at a moment when an erase delays nothing.

## A loss of power

A loss of power during any write leaves the store correct, with at most the room of one record lost.

- A header holds its 8 bytes and their complements, and a slot its 4 bytes and theirs.
  A write that was cut short cannot have completed both halves, because completing them needs every bit of one half or the other cleared.
  The store ignores a slot that is not whole, and a group whose header is not whole holds nothing until it is erased.
- A record has no slot until all of it is written and read back.
  A record that was cut short has no slot, so nothing finds it, and the next record follows its last written byte.
- A record ends in a zero byte, so its last byte is never an erased one, and the last byte that is not erased always marks where the records end.
- Erasing a group begins with its first sector, which holds its header and all of its slots.
  Once that sector is erased, the store finds nothing in the group.
  If the power fails during that first erase, the header and a slot may survive while part of a record in the same sector changes.
  With 508 slots, the first glyph's advance occupies the last two bytes of that sector.
  `Find()` and `Describe()` ignore records whose checksums fail, so `Put()` can append a replacement if there is room.

## Flash that holds anything

The store does not trust its flash, which may hold a fonts image, an older layout, or noise.
Whatever the flash holds, a search examines at most 32 slots in each of two groups, reads nothing outside the flash, and returns nothing or bytes that lie wholly inside one group.
The store never writes over bytes that are not erased.
A group with another header, or with none and bytes that are not erased, is unusable: `Put()` puts its keys' values aside, and `EraseStep()` makes it usable.
`Describe()` reports what a group holds: whether it is erased, open, or unusable, its slots written, its values, and its bytes used and free.

A false match would need a whole slot and a record with the requested key, a valid length, a matching CRC-32, and the end mark.

## The layout

A group, whose numbers are little-endian:

| Part | Bytes | Holds |
|---|---|---|
| Header | 16 | `BNGS`, the format (2), the sectors of a group, the slots of a group in two bytes, and the complement of each of those 8 bytes |
| A slot | 8 | 16 bits of the key's checksum, where the record begins in units of 4 bytes from the group's start, and the complement of each of those 4 bytes; all 0xFF until it is written |
| A record | 19 and the value | The key (font, glyph, size, and rules, 12 bytes), the value's length in two bytes, the value, a four-byte CRC-32 of everything before it in the record, and a zero byte |

Each record begins at a multiple of 4 bytes from the start of the group.
A key's group, slot, and tag come from two checksums.
The first is the CRC-32 of the key's 12 bytes as a record holds them, and its remainder on division by the number of groups is the key's group.
The second is the first carried on over one more byte, 0x5A.
Its low 16 bits are the key's tag, and the remainder of its high 16 bits on division by the number of slots is the slot at which a search for the key begins.
A search goes from each slot to the next, and from the last to the first.

A store opened with another shape than the one that wrote the flash finds every group unusable.

## Reading a book through a store

`bn-pages glyphs BUNDLE --fonts IMAGE --store FILE` draws every page of a book as a device does ([Pages](pages.md#counting-a-books-glyphs)), and looks up every glyph it places in a store.
It stores each glyph that the store lacks, with the picture and the metrics of the fonts image, and erases the glyph's group first if neither of its groups has room.
The font number in each key is the CRC-32 of the whole fonts image, including its pictures, continued over the face's zero-based index as four little-endian bytes.
Changing the image gives all its faces new keys, even when the roles, styles, and sizes stay the same.

`FILE` holds the flash's bytes.
For a new file, the tool starts with erased flash of 2,048 KiB unless given `--store-kb N`.
An existing file must be at most 16 MiB and have at least one open group of format 2.
Every other group must be open or erased, and any bytes beyond the groups must be erased.
The tool leaves unrecognized files alone, including stores of format 1.
It writes the file only after a successful run that stored at least one glyph.
After the pages' lines it prints what the store did:

```
$ bn-pages glyphs alice.bundle --fonts fonts.bnfn --table american_english.bnhy --device x4 --store store.bin
...
store: lookups 447982, slots examined 448077, at most 3 for a lookup
store: stored 232, 0 of them in the group after their own; groups erased 0, in 0 erases
store: wrote 32249 bytes in 518 writes; glyphs that differ from the image's 0
store: holds 232 glyphs in 53 of 64 groups; their records fill 29912 of 1836032 bytes
```

The lines give the lookups, one for each glyph placed, and the slots that they examined; the glyphs stored and how many went to the group after their own; the groups erased and the sector erases that took; the bytes and the writes; and what the store holds at the end.
The tool checks all eight bytes of metrics and the picture against the fonts image and fails on any difference.
Reading the book again stores nothing if all its glyphs are still in the store.

## The tests

`tests/unit/draw/glyph_store_test.cpp` covers the store, and `tests/unit/core/nor_flash_test.cpp` the flash in memory.
The store's tests cut the power after every number of bytes that a `Put()` writes, with the byte being written left in four different states, and check each time that a store opened afterward holds every earlier value, holds the new one whole or not at all, and can store it.
They interrupt the first sector's erase so that only the first glyph's advance changes, then reopen the store and replace the damaged glyph.
They write groups by hand from the layout, and check that the store finds a value in one, and finds nothing through a header or a slot without its complement, a slot that points into the table, a record without its end mark, and a record that runs past its group.
They store two keys that share a tag and a first slot, and give the store flash that drops any one of a `Put()`'s writes.
The fuzz target `glyph_store` ([Fuzzing](fuzzing.md)) sends the store requests over flash that is erased, or that holds the input's bytes.
`e2e.PagesInFaces` reads a book through a store with `bn-pages glyphs --store`, and checks the store's file with a second reader of the layout, written in Python (`tests/e2e/reference/glyph_store.py`).
It finds every glyph that the tool reports as new under its key, with a picture of the size reported, and nothing else in the store.
The test also switches font images in the same store, checks that altered metrics fail comparison even with a valid checksum, and verifies that unrelated files and older stores stay unchanged.
