# The shelf importer

`reader::ShelfImporter` (`books/shelf_importer.h`) brings the book that the [book shelf](book-shelf.md) has open up to date for the [book viewer](book-viewer.md), a step at a time.
It imports a chapter that has not been imported yet into the book's bundle, or makes the bundle of a book that has none that the viewer can use, from the book's EPUB, with the [book importer](book-importer.md).
The viewer decides when to import, frees and allocates its own memory around the import, and shows the notes; the shelf importer does the work, logs it, and leaves the shelf's bundle readable afterward.

## What it does

- **A chapter**: the importer opens the EPUB that the shelf listed for the book, if the EPUB has the length that the bundle records and its ZIP directory has the checksum that the bundle records ([Importing a book](book-importer.md)).
  The importer checks the bundle's import rules before opening the EPUB.
  If the shelf could not find the EPUB when it opened the book and kept a bundle made under other rules, the importer leaves that bundle unchanged even if it now finds the EPUB.
  Where the shelf has already checked the EPUB's directory since the book was chosen, the importer compares only the length.
  That is safe only if the caller has not started storage again since the shelf's check: a card that someone takes out and puts back answers nothing until storage starts again ([Storage](storage.md)), and the viewer starts storage again only before it opens a book.
  The importer then adds the chapter to the bundle that the shelf has open, through the shelf's own file, which the shelf opens for update meanwhile, so that neither of them reads the bundle's header and its chapters' records again.
  The step before the shelf lends the file returns `kLending`, and for an import at the press the viewer has the [page finder](page-finder.md) stop reading the bundle.
- **Reading the bundle meanwhile**: the importer changes the bundle's records only while it commits a chapter (`Committing()`), and nothing else may read the bundle then.
  Before the commit, it writes the chapter's segment after everything committed, which the bundle does not count until the commit, so whatever else reads the bundle through the shelf's file between the importer's steps reads nothing that the importer writes.
  The viewer's finder does this while the viewer imports chapters ahead ([Importing ahead](book-viewer.md#importing-ahead)).
- **The start of a chapter**: at the press, the viewer asks for only as much of the chapter as the page needs (`WantedStart`), and the importer commits [the chapter's start](chapter-import.md#the-start-of-a-chapter) where the chapter is long enough.
  The viewer then has the whole chapter imported ahead, as any other chapter that has not been imported.
  `StopAfter()` does the same for a chapter that is being imported ahead when the press reaches it.
  It ignores a request for an id, because the importer may already have passed the id.
- After a successful commit the shelf importer passes the chapter index, record and document size to the viewer's [book progress](book-progress.md) calculation.
  This updates the estimate without reading the spine again.
- **A run of chapters**: once a chapter is imported, `ImportNext()` imports another with the same EPUB open and the same file lent, so that a run of chapters opens the EPUB once.
  The viewer imports its chapters ahead in such runs, and imports one chapter at a time at the press.
- **A bundle**: for a book whose bundle the viewer cannot use (`BookShelf::ToBeMade()`), the importer finds the EPUB that the shelf listed, opens it, reads its package, and makes the bundle at the shelf's path for it, in `/.biblionaut/bundles`, which it creates if it is missing ([Books without a usable bundle](book-viewer.md#books-without-a-usable-bundle)).
  The bundle records the viewer as its maker, and the time that the card records for the EPUB.
- **The importer's memory**: the viewer allocates the importer (`Allocate()`), because it may have to free memory of its own first ([The book viewer](book-viewer.md#its-limits)).
  A chapter's import needs the importer from its first step.
  Making a bundle needs it once the EPUB has been found, and a step returns `kNeedsImporter` until the viewer has allocated it.
- **After a whole chapter commits**, the importer can [save the locations of contents entries](contents-places.md) in a separate file.
  An interruption or failure at this point leaves the commit intact.
- **The end of the work** (`End()`): it frees the importer and gives the shelf its file back.
  The bundle is as the shelf read it unless a commit is under way or failed, since the bundle does not count a segment until the commit.
  So after a chapter's import, or an import that failed or was abandoned before its commit, the shelf opens the file for reading again and reads the bundle as before.
  After a commit that failed, which closes the bundle ([The bundle](bundle.md)), or one that the viewer abandoned partway, the bundle may be in the middle of a commit, so the shelf closes it, and `End()` returns true: the viewer has the shelf open the bundle again.
  `End()` also removes a bundle that the importer began to make and did not finish, so that nothing mistakes it for a finished one.
- **Why it failed** (`Why()`): the EPUB is not on the card, the bundle was made under other import rules, there is no memory for the importer, the card failed to read the book, the card is full, the book is too large for the importer's memory, or the import failed for another reason.
  The EPUB is not on the card where the card has no file at its path, or has another file there, which has another length, another directory, or no ZIP directory.
  The card failed to read the book where it failed a read as the importer opened the EPUB, or two reads during a chapter, or where there is no card.
  The importer keeps the two apart because the viewer imports nothing more ahead from a book whose EPUB is missing ([The chooser of chapters to import ahead](import-ahead-chooser.md)), while a read that failed may succeed the next time.
  The importer finds a full card and a book too large for its memory from what the book importer reports where the import failed.
  The viewer passes its own reason, no memory for the importer, to `Fail()`.
- **What it logs**, in the viewer's voice: the EPUB that it imports a chapter or makes a bundle from, each chapter or chapter's start imported and how long it took, the bundle made, an unfinished bundle removed, and why it failed.
  The viewer logs why it imports, and what it does once the import is over.

## Its limits

- **A step** does one step of the book importer, or looks for the EPUB on the card, and makes the calls that begin the book importer's work, which the book importer bounds itself ([Importing a book](book-importer.md)).
  Only the step that imports a chapter passes a deadline on to the [book importer](book-importer.md).
  The viewer can ask whether the importer is waiting for a job and whether the worker will wake it.
  A step that returns `kLending` or `kNeedsImporter` does no more, so that the viewer can act before the next step, which it makes in the same turn of the loop.
- **Memory**: the shelf importer occupies 256 bytes on the device, as part of the viewer.
  Without PSRAM the [book importer](book-importer.md) needs about 150 KB plus the paths and picture-size reader.
  It uses the [reader workspace](import-memory.md) when the screen switcher has reserved it and individual heap allocations otherwise.
- **Flash**: about 7.5 KB, as compiled for the device.
- **What a book can do to it**: make an import fail, and nothing worse; the shelf's bundle keeps every chapter that the importer committed ([The bundle](bundle.md)).

## Tests

Its unit tests make a bundle with the book importer from an EPUB that they write, open it with the shelf, and step the shelf importer as the viewer does.
They check that:

- it imports a chapter into the shelf's bundle, which the shelf then reads through its own file, as before;
- it imports a run of chapters with the EPUB opened once, and the shelf reads the bundle through the file it lent between the chapters;
- it imports the start of a long chapter, also where the card fails a read of the EPUB, and then the whole chapter;
- it stops the import of a whole chapter after its start when the viewer asks for that, before or after it has opened the EPUB;
- the shelf reads the bundle as before where an import is abandoned after the importer wrote part of the chapter and before its commit, and the chapter can then be imported again;
- nothing can read the bundle while the importer commits a chapter, and the shelf closes the bundle, and opens it again, where a commit is abandoned partway;
- it fails for an EPUB that is no longer on the card or whose place another file of the same length has taken, and for the viewer's own reason, and logs why;
- it fails for the card, and not for a missing EPUB, with the card failing each read of the EPUB in turn as the importer opens it, and where there is no card;
- it makes the bundle of a book that has none once the importer is allocated, and the shelf then opens the book;
- it removes a bundle that it began to make and did not finish.

The book viewer's tests, which import chapters and make bundles through it, check the rest of what it does ([The book viewer](book-viewer.md#tests)).
