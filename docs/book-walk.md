# The walk over the books on a card

`checks::BookWalk` (`checks/book_walk.h`) finds the books on a card for the checks that work through all of them: the [book check](book-check.md) and the [import check](import-check.md).

## What it does

- **What a book is**: a file whose name ends in `.epub`, in any case, and does not begin with a dot.
  A Mac writes a `._` file beside each file it copies to a card.
- **Where it looks**: in `/books` and in each folder in it, one level down and no further, in the order in which storage lists them.
  If there is no `/books`, or no book in it, the walk looks in the top directory and its folders instead.
- **What it skips**: a folder whose name begins with a dot, since computers and other firmware keep such folders for themselves, and a folder whose name leaves no room in a path for a book's name.
  Storage skips any name that would make a path too long.
- **For each book**, it returns the path, the length, the time that the card records for the file, and the file's position in the listing of its folder.
  Opening a file means reading past the names listed before it, so the book check reports the position beside the time that opening took.
- **What it logs**, in the name of the check that uses it: that it looks in the top directory, and why; and, at the end, how many folders it skipped because they are inside a folder.
- **When storage fails**, the walk is over, and `AddFailure()` adds what failed to the check's own line.
  The check then fails its run.

## Its limits

- **A step** makes one call to storage that opens a directory or reads one entry of it, and no more than one that closes a directory.
  `Next()` returns which of these the next step does, so that a check can name its longest step.
- **Open directories**: two at most, the one it looks in and one folder in it.
  It closes them at the end of each listing, in `Close()`, and when it is destroyed.

## Tests

Its unit tests run it over storage in memory.
They check that:

- it finds the books in `/books` and its folders with their paths, lengths, times, and positions, and skips everything that is not a book;
- it looks in the top directory where there is no `/books`, or no book in it, and logs which;
- it looks one level down and no further, and logs how many folders it skipped for that;
- each step makes at most one call that opens a directory or reads an entry, and `Next()` returns which;
- a directory that cannot be listed, and a listing that stops, end the walk, and `AddFailure()` names them;
- it begins again in `/books` with nothing kept of the run before, and closes its directories when it is begun again, closed, or destroyed partway.

The tests of the two checks run it as a device does.
