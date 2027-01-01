# Finding books on a card

`checks::BookWalk` (`checks/book_walk.h`) finds the books on a card for the two checks that process all of them: the [book check](book-check.md) and the [import check](import-check.md).

A book is a file whose name ends in `.epub`, in any case, and does not begin with a dot.
For each book, the walk returns the path, the length, the modification time, and the file's position in the listing of its folder.

- **Folders.**
  The walk looks in `/books` and in each folder there, one level down.
  If `/books` does not exist or has no book, the walk logs that, and looks in the top directory and its folders instead.
  At the end, the walk logs how many folders it skipped because they are more than one level down.
- **Skipped folders.**
  The walk skips a folder whose name begins with a dot, because computers and other firmware keep such folders for themselves.
  It also skips a folder whose name is so long that the path has no space for a book's name.
- **Steps.**
  Each step makes at most one call to storage that opens a directory or reads one entry, so the check can stop after any step and let the application run.
  `Next()` returns what the next step does, which lets a check name its longest step.
- **Open directories.**
  The walk has at most two directories open: the one that it searches, and one folder in it.
- **Failures.**
  If storage fails, the walk ends and the check fails its run.
  `AddFailure()` adds the reason to the check's log line.

## Tests

```
./build/host/tests/checks_tests --gtest_filter='BookWalk.*'
```

The tests use storage in memory.
The tests of the two checks also run the walk.
