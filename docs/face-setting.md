# A book's blocks in an image's faces

The pager ([A chapter in pages, on a device](chapter-pager.md)) knows
nothing of lengths or faces: whoever makes one gives it something to ask
what a block's record comes to on a page. `layout/face_setting.h` is the
answer for a page set in the faces of a fonts image ([Fonts](fonts.md)).
`FaceSetting` takes what the reader chose, says how wide and how high each
block's lines are and where they stand, and gives each run of its text
one of the measure's style numbers, and the number its face. `bn-pages
--fonts` ([A chapter in pages](pages.md)) sets a chapter with it, and the
book viewer ([A book on the panel](book-viewer.md)) shows one.

## What it does

- **The reader chooses** serif or sans, a size in pixels, and the page:
  how wide its text is and how high. The book's body class comes with
  them, and what breaks words.
- **Sizes are the image's.** The sizes at which the image has a regular
  face of the kind the reader chose are the steps text is set at, the 16
  smallest if there are more. The reader's size is the step nearest what
  was asked for. A run's text is wanted at the reader's size, by what its
  block's record says its size is of that, by what the run's style says
  its size is of the block's; and it is set at the nearest step, the
  smaller of two that are as near. So a footnote wanted smaller than the
  lowest step is set at the lowest, and a heading wanted larger than the
  top one at the top.
- **A book's own fonts are never drawn with.** What is kept of the face a
  book names for a run is the difference between one kind and another:

  | The book's body | The reader chose | Text in no face named, or a serif | Text in a sans |
  |---|---|---|---|
  | serif | serif | serif | sans |
  | serif | sans | sans | serif |
  | sans | sans | serif | sans |
  | sans | serif | sans | serif |

  The body class is the kind most of the book's text is in
  (`BodyClassOf()`: sans where more of it is in a sans face than is in a
  serif one and in none named together, headings left out), and is not
  known until every chapter is imported; until then all of this text is
  in the kind the reader chose. Text in a monospace face is in the
  monospace face. Text in a face drawn after handwriting is in the
  reader's kind with its italic turned over. Text whose face nothing is
  known of is in the reader's kind.
- **A run is bold or italic as its style says**, in the nearest style the
  image has of the kind at that step: where there is no bold italic, the
  bold. Where the image has no face of the kind at the step at all, the
  reader's kind is taken. The face's fallback is the image's fallback
  face at the same step, so `FaceMeasure` has a fallback for each of its
  numbers.
- **A block is set in eight faces at the most**, which is how many
  numbers the measure has and how many styles one word may be in. A run
  whose face has a number takes it; another is given a number no run of
  the block has taken yet, the one used least lately, so that the faces
  most of a book is in keep theirs from block to block. A run that would
  be the block's ninth face is set in the block's own, which is the face
  of text of the block that says nothing of how it is set, and counted
  (`RunsGivenUp()`).
- **A face is held when a number is first given it**
  (`draw::FontImage::Hold()`), as an image that is read a face at a time
  wants. A run whose face cannot be held is set in the block's own face
  and counted (`RunsNotHeld()`); if that cannot be held either, in
  whatever face was used last; and with no face at all its text takes no
  room and is not drawn. Nothing here gives a face up: whoever has the
  image does, between one page and the next, and says so (`Forget()`).
- **Lengths come to whole pixels.** An em is the reader's size. A pixel
  as a book writes one is a sixteenth of the reader's size: a book that
  asks for 16 pixels is asking for the size text is read in, whatever
  that is on the panel. A percentage is of how wide the page's text is.
  The three are added and put to the nearest pixel.
- **A block's lines** are as wide as the page's text less its margins,
  and its first line less its indent as well; never wider than the
  page's text and never narrower than a tenth of it.
- **A line is as high as its block says**: a multiple of the step its own
  text is set at, or a length. Where the block says nothing it is what
  the regular face of the reader's kind gives from one baseline to the
  next at that step, so that a paragraph the book sets in the other kind
  of face has lines as far apart as the rest.
- **The space above a block and the space after it** are the lengths its
  record gives, and never less than nothing.
- **A block that is a picture** has lines as high as the picture, made
  smaller to fit the page's width and held to its height; as high as the
  document declares it where its size is not known; and 100 pixels where
  neither is said.

- **Where a block's lines stand**, for whoever draws them. A line begins
  as far from the left edge of the page's text as the block's margin to
  the left comes to, and the first line as much further on as its indent,
  or back, as far as the edge; in a block read from right to left the
  indent is at the first line's right, and its left is where the rest
  begin. Lines stand to the left, to the right, in the middle or spread
  to both sides as the block's record says; where it says the side lines
  start from, or nothing, that is the left, and the right in a block read
  from right to left. Nothing is spread to both sides that its book did
  not ask to be.
- **A line's baseline** is where the regular face of the reader's kind at
  the block's step would have it in a line that high: the face's ascent
  down from the line's top, and half of what the line is higher than the
  face's ascent and descent together, the odd pixel below. Where a book
  asks for lines lower than the face is high, that is less than nothing,
  and letters stand above their line's top by half of what is lacking.

What it does not do: small capitals; raised and lowered text, which is
set on the line at whatever step its size comes to; a list's marker; a
block narrower than its place that stands in the middle of it; the order
of text read from right to left; or a table of hyphenation for each
language, a run's words being broken by the one hyphenator it is given.

**It drops no capital.** Asked what a capital that a block's record says
is dropped comes to (`MeasureDropped()`), it says that the capital stands
beside no line, and the pager then sets it in its line with the rest, at
the step its size comes to, the top one for most. A capital beside two
lines of text is near three times the text's size and one beside three
near five, and an image has no face that large: its largest is a step
text is read at.

## Its limits

- **Memory**: 180 bytes on the device, and none of the caller's. The
  measure it sets the faces of is the caller's, and is 848 bytes there.
- **Flash**: 7.3 KB, as compiled for the device.
- **One call's work**: what a block or a run comes to looks at each step
  and each number once, and finding a face looks at each face of the
  image once, 1,024 at the most. Taking the reader's choices looks at
  each face once for each step kept.
- **The pager's order is relied on.** A block's record is asked of before
  any of the block's runs, the run that says nothing first, and no other
  block's until the block has been set (the record of the block before
  may be asked of first, for the space after it). So the numbers a
  block's runs are given are the same each time the block is gone
  through from its start, which is how it is set and how whoever draws
  it reads it again.
- **What a book can do to it**: nothing but be set in the wrong face
  where a block has more than eight. In the 28 books of `corpus/`, set
  in the default image at 30 pixels, none has: `bn-pages walk` counts no
  run set in its block's own face for want of a number, in 53,340
  blocks.

## Checked

Its unit tests give it images written for them, with a serif in four
styles at three sizes, a sans in two and a monospace face at two of the
sizes, each face drawing a letter at a width of its own, so that how
wide text is measured says which face a run was given. They hold it to
each thing above: the steps and the nearest of them; each row of the
table, and the body class from a book's counts; the nearest style and
the kind that gives way; a number kept from block to block, the one
used least lately given up, and a ninth face in a block; an image read
a face at a time with room for one face, for none, and for a face
without its fallback; lengths at their largest and below nothing; and
the widths, heights, spaces and pictures of blocks.

`e2e.PagesInFaces` (`tests/e2e/pages_in_faces.py`) has `bn-pages --fonts`
set chapters it makes up in an image `bn-font` makes of three real fonts,
beside a second working-out in Python of the face each run is in, what
each block comes to, and the pages ([A chapter in pages](pages.md)).

Its fuzz target (`fuzz_face_setting`, [Fuzzing](fuzzing.md)) asks about
records and styles that say anything at all, in the pager's order, in
four images, and holds every answer to a plain working-out of the rules.
