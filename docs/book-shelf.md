# The book viewer's books

`reader::BookShelf` (`reader/book_shelf.h`) holds the [book viewer](book-viewer.md)'s books: it lists the bundles in the card's `/pages`, opens the one the viewer asks for, and keeps where each was left.

## What it does

- **The books** are the files of the folder, in the order of their names, 64 at the most; a name that begins with a dot is passed over, as the `._` files a Mac writes beside each file it copies to a card are, and so is one that ends in `.epub`, which is a book's, beside its bundle for its pictures.
- **A book is opened** a step at a time ([The file a book is imported into](bundle.md)), whatever was open closed first.
  A file that cannot be opened, or is no bundle, is said to be so, and the viewer shows an empty page and a line says why.
  Once it is open, its count of chapters and its own language are read from its bundle, a language that cannot be read being taken as none named.
- **Its bundle is closed for something else to write to it**, and opened again after, a step at a time, the place kept or read staying as it is: the viewer does so while a chapter is imported into it.
- **Where each book was left** is kept on the card, in the folder's `.places`, a file for each book of the bundle's name ([Where a book was left](place-file.md)); the folder's name begins with a dot, so it is no book.
  It is read as the book is opened: a place of the same EPUB as the bundle, and of a chapter the bundle has, is where the book is opened, and a line says where, and whether the bundle was made under other text rules than the place; otherwise the book is opened from its start, and a line says why.
- **The place of a page shown is kept**, and saved when the viewer says ([Where a book was left](book-viewer.md#where-a-book-was-left)), but only if it is not the place saved already, or read as the book was opened.
  A line says it was saved and how long saving took, or why it could not be; the folder is then made again, and saving tried again for the next place kept.
  Opening another book forgets a place kept and not saved, which the viewer saves before it opens one.

## Its limits

- **Memory**: the shelf is about 10 KB on the device, a part of the viewer, most of it the two pages a bundle's file and its records are read through, and about 0.6 KB the file of a book's place is read and saved through; the names of the books are on the heap, a name of 255 bytes at the most for each of 64 books at the most.
- **Flash**: about 12 KB, as compiled for the device, and about 1 KB for the file of a book's place.
- **What a book can do to it**: nothing worse than not being opened.
  A file that is no bundle is not opened, and a place that cannot be read, or is not one of the book's, is passed over.

## Checked

Its unit tests write bundles and files onto a simulated card: the books listed in the order of their names, with the hidden files, the EPUBs, the folder of places and a folder passed over; a book opened, its chapters and its language read, and another opened after it; a file that is no bundle not opened; a place kept and saved once, not saved again while it is the same, and read back by a shelf at the next start, which does not save it again either; a place saved in a chapter past the book's last not used; and a place kept forgotten when another book is opened.
When the viewer saves a place, and the book opened where it was left, are checked through the book viewer's tests ([A book on the panel](book-viewer.md#checked)).
