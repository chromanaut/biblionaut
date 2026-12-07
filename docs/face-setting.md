# A book's blocks in an image's faces

The pager ([A chapter in pages, on a device](chapter-pager.md)) knows nothing of lengths or faces: whoever makes one gives it something to ask what a block's record comes to on a page.
`layout/face_setting.h` is the answer for a page set in the faces of a fonts image ([Fonts](fonts.md)).
`FaceSetting` takes what the reader chose, says how wide and how high each block's lines are and where they stand, and gives each run of its text one of the measure's style numbers, and the number its face.
`bn-pages --fonts` ([A chapter in pages](pages.md)) sets a chapter with it, and the book viewer ([A book on the panel](book-viewer.md)) shows one.

## What it does

- **The reader chooses** serif or sans, a size in pixels, and the page: how wide its text is and how high, and how much room the panel has beside it.
  The book's body class comes with them.
- **A run's words are broken by the hyphenator of its language**, and a heading's never.
  Whoever opens a chapter works out which hyphenator each of its languages and the book's has, if any, and tells the setting (`HyphenateIn()`); a run in a language no hyphenator is of is given none ([Where a word may be broken](hyphenation.md), "Which text a table is for").
  A setting told nothing of a chapter has no hyphenator for any language, and choosing again leaves what it was told as it was.
- **Sizes are the image's.**
  The steps that text is set at are the sizes at which the image has a regular face in the role the reader chose (serif or sans), the 16 smallest if there are more.
  The reader's size is the step nearest what was asked for.
  A run's text is wanted at the reader's size, by what its block's record says its size is of that, by what the run's style says its size is of the block's; and it is set at the nearest step, the smaller of two that are as near.
  So a footnote wanted smaller than the lowest step is set at the lowest, and a heading wanted larger than the top one at the top.
- **A book's own fonts are never drawn with.**
  From the face that a book names for a run, the setting keeps only the difference between one family class and another ([Font family classes](css-families.md)):

  | The book's body | The reader chose | Text in no face named, or a serif | Text in a sans |
  |---|---|---|---|
  | serif | serif | serif | sans |
  | serif | sans | sans | serif |
  | sans | sans | serif | sans |
  | sans | serif | sans | serif |

  The body class is the family class that most of the book's text is in (`BodyClassOf()`: sans where more of the text is in a sans face than in a serif face and in no named face together, headings left out).
  It is not known until every chapter is imported, and until then all of this text is in the role the reader chose.
  Text in a monospace face is in the monospace face.
  Text in a face drawn to imitate handwriting is in the role the reader chose, with italic and upright swapped.
  Text in a face that nothing is known about is in the role the reader chose.
- **A run is bold or italic as its style specifies**, in the nearest style that the image has for the run's role at that step: where there is no bold italic, the bold.
- **A run the book sets in small capitals is in its face's small capitals**, where the fonts image has them ([Fonts](fonts.md)): its small letters a to z drawn and measured as the face's small capitals of them, its capitals, figures and other letters as they are written.
  A face without them, as a monospace face and IBM Plex are, has the run's small letters as they are written, and never the fallback face's small capitals.
  So its lines and pages are those its small capitals come to, which are wider than its small letters.
- **A run the book sets with old-style figures has its face's old-style figures**, where the fonts image has them: its figures 0 to 9 drawn and measured as the face's old-style figures of them, as small capitals are, and as they are written in a face without them, as a monospace face is.
  Where the image has no face of the run's role at that step at all, the setting uses the role the reader chose.
  The face's fallback is the image's fallback face at the same step, so `FaceMeasure` has a fallback for each of its numbers.
- **A block is set in eight faces at the most**, which is how many numbers the measure has and how many styles one word may be in.
  A run whose face has a number takes it, where the face stands where the run does (below); another is given a number no run of the block has taken yet, the one used least lately, so that the faces most of a book is in keep theirs from block to block.
  A run that would be the block's ninth face is set in the block's own, which is the face of text of the block that says nothing of how it is set, and counted (`RunsGivenUp()`).
- **A face is held when a number is first given it** (`draw::FontImage::Hold()`), as an image that is read a face at a time wants.
  A run whose face cannot be held is set in the block's own face and counted (`RunsNotHeld()`); if that cannot be held either, in whatever face was used last; and with no face at all its text takes no room and is not drawn.
  Nothing here gives a face up: whoever has the image does, between one page and the next, and says so (`Forget()`).
- **Lengths come to whole pixels.**
  An em is the reader's size.
  A pixel as a book writes one is a sixteenth of the reader's size: a book that asks for 16 pixels is asking for the size text is read in, whatever that is on the panel.
  A percentage is of how wide the page's text is.
  The three are added and put to the nearest pixel.
- **A block's lines** are as wide as the page's text less its margins, and its first line less its indent as well, each held as below.
- **A row of a table** that the pager sets side by side ([A chapter in pages, on a device](chapter-pager.md)) has half the reader's size between its columns, and none of them may be narrower than twice the reader's size, or the table is set in order.
  A character of a block in a cell is as wide as the advances of `etaoinshrdlu`, the letters most used in English, on the average, in the reader's face at the block's size, or half that size where the face has none of them: what the pager makes the widths of a table's columns of, from the characters their cells have.
- **A line is as high as its block says**: a multiple of the step its own text is set at, or a length, held as below.
  Where the block specifies nothing, or `line-height: normal`, the line height is the distance from one baseline to the next in the regular face of the role the reader chose at that step, so that a paragraph that the book sets in the other family class has lines as far apart as the rest.
- **The space above a block and the space after it** are the lengths its record gives, never less than nothing, and held as below.
- **A block that is a picture** has lines as high as the picture, made smaller to fit the page's width and held to its height; as high as the document declares it where its size is not known; and 100 pixels where neither is said.

- **Where a block's lines stand**, for whoever draws them.
  A line begins as far from the left edge of the page's text as the block's margin to the left comes to, and the first line as much further on as its indent, or back, as far as the edge; in a block read from right to left the indent is at the first line's right, and its left is where the rest begin.
  Lines stand to the left, to the right, in the middle or spread to both sides as the block's record says; where it says the side lines start from, or nothing, that is the left, and the right in a block read from right to left.
- **How lines are justified is the reader's to choose** (`ReadingChoices::justification`): as the book says; ragged, where a block the book spreads to both sides stands at the side lines start from instead; or justified, where a block that stands at that side, by the book's word or for want of one, is spread to both sides.
  Under all three a block the book sets in the middle, at the right or at the end stays so, and a heading is never spread for the reader, since a heading of two lines spread to both sides gapes.
  Where lines break is the same whichever is chosen: only what is left over on a line is spread, so a change of it changes no page.
- **A line's baseline** is where the regular face of the role the reader chose, at the block's step, would put it in a line of that height: the face's ascent below the line's top, plus half of the amount by which the line is taller than the face's ascent and descent together, with any odd pixel below.
  Where a line is lower than the face is high, that is less than nothing, and letters stand above their line's top by half of what is lacking.
- **Raised and lowered text** stands above the baseline by a third of its block's step and a pixel, or below it by a fifth of the step and a pixel, each third or fifth to the nearest pixel: at a step of 30, 11 pixels up or 7 down.
  Text said to be both, as text lowered inside text that is raised is, stands as far as the two come to together.
  Those are the amounts Blink, Chromium's engine, moves `vertical-align: super` and `sub` by, of the size of the text the run is inside; here they are of the block's step, since a run's record does not say what it is inside.
  The run is set at whatever step its own size comes to.
  Its number is of its face, of where it stands (`FaceMeasure::SetRise()`), of whether it is in small capitals (`FaceMeasure::SetSmallCapitals()`) and of whether it has old-style figures (`FaceMeasure::SetOldstyleFigures()`), so raised text, and text in small capitals or with old-style figures, has a number of its own even where it comes to the same face as the text beside it, and is never kerned or joined with that.
  Lines are as high and as far apart as they would be without it; the line placer tells whoever draws a glyph how far up it stands ([Where a line's glyphs go](line-placer.md)).

What it does not do: small capitals the fonts image does not have, made up of a smaller size's capitals as a browser makes them; a block narrower than its place that stands in the middle of it; or the order of text read from right to left.
A heading's words are not broken: a line of a heading ends only where a word does, but for a word wider than the line, which is broken as any such word is.

## A book's spacing on a small page

A book's style sheets are written for screens wider and higher than a reader's page.
At text of 30 pixels, a quotation that a browser sets in by 40 pixels a side is in by 75 of the panel's on each side of the X4's 432, and quotations or lists one inside another leave a few words a line.
A chapter that opens 10 ems down opens 300 pixels down at that size, two fifths of the X4's page.
And lines three times their text apart, or closer than its letters are high, are as the book set them for a face of its own choosing.
So a block's record is held to what a small page can give, by limits the reader chooses (`ReadingChoices::spacing`, a `layout::SpacingLimits` in `layout/chapter_pager.h`).
Every setting holds a book's spacing by the same arithmetic there (`HeldSides()`, `HeldSpace()`, `HeldLineHeight()`), the made-up rules ([A chapter in pages](pages.md)) as well, each given its limits as it is made or chosen.

- **Each margin** is between nothing and its limit, a share of the page's text width.
  A block's margins are those of every block it is inside added up, so blocks one inside another are held together: a list three deep stands no further in than one whose margin is at the limit.
  A margin less than nothing is nothing, and takes no width from the other side.
- **The first line's indent** is held to a limit of its own, either way, and taken from the margin as held, on the side lines start from (the right, in a block read from right to left).
  So a paragraph in a quotation whose margin is at its limit keeps its indent, and an indent that hangs out goes back as far as the edge of the page's text at the most.
- **The space above a block, and the space after it**, are each held to a share of the page's text height.
- **A line** is no closer to the next, nor further from it, than its limits, multiples of the step the block's text is set at; where the least is further apart than the most, the least.
  A record that says lines are nothing apart says `line-height: normal`, as the importer writes it, and its lines are as far apart as the reader's face has them, as where the record says nothing; neither is held.
  A picture's line is as high as the picture, as above, and is not held.
- **Whatever the limits**, no line is narrower than a tenth of the page's text: the margin at the left, and the first line's on the side it starts from, are kept as far as that allows.

The limits are the reader's to change, and each can be switched off (`kNoSpacingLimit`, and 0 for the least a line may be; `kNoSpacingLimits` switches every one off).
Their defaults are choices, which nothing in the code counts on:

| Limit | By default |
|---|---|
| A margin, each side | 15% of the page's text width |
| An indent, either way | 10% of it |
| The space above a block, and below it | a quarter of the page's text height |
| How close lines are | the size their text is set at, so that they do not overlap |
| How far apart | twice that size |

Nothing else of a book's is held here: text is set at the image's sizes, a picture is held to the page, a table too narrow for its columns is set in order, a width the book gives text is passed over, and the book's own page margins are left out as it is imported ([Computed element styles](element-styles.md)).

## A list's marker

The first block of an item of a list has in its record the marker that stands before it, which the importer took from the book's `list-style-type` or an `ol`'s `type`, and the item's number.
`Marker()` says what it comes to and where it goes, and the book viewer draws it ([A book on the panel](book-viewer.md)); `bn-pages lines` prints its text ([A chapter in pages](pages.md)).

- **Its text** (`layout/list_marker.h`, `MarkerText()`) is what CSS's predefined counter styles write (CSS Counter Styles Level 3): for `disc`, `circle` and `square` the characters •, ◦ and ▪; for `decimal` the number in figures, and for `decimal-leading-zero` in two figures at the least; for `lower-alpha` and `upper-alpha` letters from 1, z followed by aa; for `lower-roman` and `upper-roman` roman numerals from 1 to 3999; and figures where a style has no way to write the number, 0 in letters or 4000 in roman numerals.
  A number is followed by a full stop.
  A record with no marker, or one that is none of these, has none.
- **It stands outside the item**, as CSS has a marker by default: it ends a space of the block's own face before where the item's first line begins, or in a block read from right to left begins a space after where the line ends.
  So numbers of different lengths line up on their full stops.
  A marker wider than the room the block leaves to its left reaches past the page's text into the room the panel has beside it (`ReadingChoices::pageMargin`), and no further.
  Where that room is too little, the item's lines are moved in by what it lacks, all of them, from the left, or in a block read from right to left from the right, as far as leaves them a tenth of the page's text: so on a panel with a narrow margin the item's text moves in and its marker begins at the panel's edge.
  The setting works this out as the block's record is asked of (`MeasureBlock()`), measuring the marker in the block's own face, which it gives its number then, a step before the run that says nothing would; and where the lines of the block stand (`PlaceOf()`), its dropped capital and its marker are then as it moved them.
  A page that says nothing of the room beside it, as `bn-pages --fonts` sets, has room for any marker, and an item's lines stay where the book has them.
- **It is its text** in the block's own face, which is the face of text of the block that says nothing of how it is set: a number or letters, and a disc, a circle or a square where that face itself has the character.
  Noto Serif, Noto Sans, Noto Sans Mono and Courier Prime have the bullet; of them only Noto Sans Mono has ◦ and ▪.
- **A shape the face has no character for is drawn** (`draw/marker.h`, `PaintMarker()`), even where its fallback has the character, so that it is as large as the face's bullet and not as large as another font made it: in the box of the face's bullet, a disc or a circle as large as the bullet, the circle a ring a fifth of its width wide, and the square seven eighths of it, in its middle; each goes on as far as the bullet does.
  The fallback of the build's presets has ◦ and ▪ ([The presets](fonts.md#the-presets)): text that has them is set with its glyphs, and a list's marker is not.
  The edge of a disc or a circle is shaded: each pixel is inked as much as the shape covers of it, to the nearest third, found from sixteen points of it.
- **A face with no bullet** has the box of a disc half its x-height and a pixel across, its middle half the x-height above the baseline, with a quarter of its width on either side.

## A rule's line

A rule's record says whether the book shows it as a line or as space ([A document's blocks](document-blocks.md)), and the pager gives either an empty line of its own.
`Rule()` says where a line goes, and the book viewer draws it ([A book on the panel](book-viewer.md)).

- **It is drawn as a scene's break is**: across the middle of the rule's line, between the block's sides, with no first line's indent.
- **It is as wide as the book centres it**, where the rule has a width and margins that are `auto` to either side, and no wider than the block's lines; otherwise a quarter as wide as them, in their middle.
- **In a row of a table set side by side** the cell's columns, which the pager gives with the line, stand for the block's lines: the rule's line is a quarter as wide as they are, or as wide as the book centres it and no wider, in their middle.
- **It is a CSS pixel thick**: a sixteenth of the reader's size, to the nearest pixel, and a pixel at the least.
- **A rule the book shows as space** is its empty line, and nothing more.

## Lines under and through text

A run's style says whether the book underlines its text and whether it strikes it through ([A chapter's bytes](segment.md)).
`Lines()` says, of a run's number, where those lines go, and the book viewer draws them ([A book on the panel](book-viewer.md)).

- **They are the face's own**: where the fonts image says the face's font draws an underline and a strike-out ([Fonts](fonts.md)), the top of each in pixels from the baseline and how thick.
- **Where the image says nothing of one**, it is worked out from the face: an underline a tenth of its size below the baseline, a line through it at three fifths of its x-height, which is where the presets' fonts all put theirs, and each a CSS pixel thick, a sixteenth of the size, to the nearest pixel.
  An image made before there were lines in it has none, and neither has a face whose font says nothing of one.
- **Each is held** to a pixel thick at the least and a quarter of the size at the most, and to no further from the baseline than the size: the image is not trusted.

## A capital that is dropped

A capital that a block's record says is dropped ([A chapter in pages](chapter-pager.md)) is too large for any face of the image: one beside two lines of text is near three times the text's size, and one beside three near five.
So it is drawn from the image's outlines ([Fonts](fonts.md), "Outlines, for letters larger than text"), at whatever size it comes to.
`Dropped()` says what it comes to and where its glyphs go, and `MeasureDropped()`, which the pager asks, says the same to the pager.

- **How many lines it stands beside** is read from its size against its block's (`DroppedLines()`, which the made-up rules go by as well): under 1.8 times, it is a first letter set larger, and is not dropped; up to four times, two lines; over that, three.
  A book chose the size for its own face and the spacing of its own lines, which the reader's replace, so the size is a count of lines and not a size.
- **How large it is**: its capitals as high as the lines it stands beside less one, by the block's line height, and the text's capitals besides: those of the regular face of outlines in the role the reader chose, at the block's step.
  So its top is level with the tops of the first line's capitals, and it stands on the baseline of the last line beside it, whatever the size and the spacing of the lines.
- **Its face** is the face of outlines in its run's role nearest its style, found as a run's face is: an italic capital is in the italic, and a capital that the book sets in the other family class is in the other role.
- **How wide it is**: its ink begins at the side of the block lines start from, as a book's floated first letter does; each of its characters (three at the most, such as an opening quotation mark and a letter) is a whole pixel on from the one before by its advance; and the lines beside it, the block's first line among them, are as wide as its lines after them less as far as its ink goes and a space of a third of the block's step, in whole pixels: the first line loses its indent, the capital standing where it would have begun.
- **It is not dropped**, and is set in its line at the step its size comes to, the top one for most, where a character of it has no outline (a monospace face has none), its face of outlines cannot be held, its picture would be more than 255 pixels across or down, or the lines beside it would be narrower than a tenth of the page's text.

`Dropped()` asks nothing of the measure's numbers, so it can be asked at any time: by the pager as it sets the block, and by whoever draws the page, again.

## Its limits

- **Memory**: about 270 bytes on the device, 64 of them the hyphenator of each of the chapter's languages, and none of the caller's.
  The measure it sets the faces of is the caller's, and is about 0.8 KB there.
- **Flash**: about 10 KB, as compiled for the device, and about 1 KB of a list's marker's text (`layout/list_marker`) and about 0.3 KB of its shapes (`draw/marker`).
- **One call's work**: what a block or a run comes to looks at each step and each number once, and finding a face looks at each face of the image once, 1,024 at the most.
  Taking the reader's choices looks at each face once for each step kept.
  What a dropped capital comes to goes through the outline of each of its characters once, three at the most and 1,024 points each.
- **The pager's order is relied on.**
  A block's record is asked of before any of the block's runs, the run that says nothing first, and no other block's until the block has been set (the record of the block before may be asked of first, for the space after it).
  So the numbers a block's runs are given are the same each time the block is gone through from its start, which is how it is set and how whoever draws it reads it again.
- **What a book can do to it**: nothing but be set in the wrong face where a block has more than eight.
  In the 28 books of `corpus/`, set in the default image at 30 pixels, none has: `bn-pages walk` counts no run set in its block's own face for want of a number, in 53,355 blocks.

## Checked

Its unit tests give it images written for them, with a serif in four styles at three sizes, a sans in two and a monospace face at two of the sizes, each face drawing a letter at a width of its own, so that how wide text is measured says which face a run was given.
They hold it to each thing above: the steps and the nearest of them; an item whose marker would reach past the room beside the page moved in by what it lacks, from the left and from the right, and no further than leaves its lines a tenth of the page; each row of the table, and the body class from a book's counts; the nearest style and the kind that gives way; a number kept from block to block, the one used least lately given up, and a ninth face in a block; an image read a face at a time with room for one face, for none, and for a face without its fallback; lengths at their largest and below nothing; the hyphenator of a run's language given to it, none to a run in a language no hyphenator is of, and none to a heading's; the widths, heights, spaces and pictures of blocks; and each margin, an indent, a hanging indent, margins of blocks one inside another, the spaces and a line's height held to their limits, or to none, in a block read from either side, and a line height of nothing taken as normal.
For a dropped capital they add outlines of boxes to the image, and hold it to the lines its size says, its height against the lines' and the text's capitals, its ink and the space after it, the pen of each character, its face, each reason it is not dropped, and the measure's numbers left as they were.

`e2e.PagesInFaces` (`tests/e2e/pages_in_faces.py`) has `bn-pages --fonts` set chapters it makes up in an image `bn-font` makes of three real fonts, beside a second working-out in Python of the face each run is in, what each block comes to, and the pages ([A chapter in pages](pages.md)).

Its fuzz target (`fuzz_face_setting`, [Fuzzing](fuzzing.md)) asks about records and styles that say anything at all, in the pager's order, in four images, with a chapter's languages and two hyphenators' told it as tags of any bytes, on a page with room beside it for any marker, for none, or for 8 or 24 pixels, and holds every answer to a plain working-out of the rules; and asks what capitals of any bytes come to, in an image with outlines of a few of them, holding a capital dropped to the rules and to what is said of its lines, its ink and its glyphs.
