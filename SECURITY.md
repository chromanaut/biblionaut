# Security

Biblionaut reads files that anyone can make: EPUB books, the XML, style sheets and pictures inside them, and the files it keeps on the card.
A file that makes one of those readers go outside its memory, run without end, or do anything its header says it does not is a fault in its security.

Report one privately, through GitHub's private vulnerability reporting: the repository's Security tab, then Report a vulnerability.
Please do not open a public pull request for it.

Only `main` is looked after: there are no releases yet.
A fault is mended there, and the input that found it is kept as a test ([Fuzzing](docs/fuzzing.md)).
