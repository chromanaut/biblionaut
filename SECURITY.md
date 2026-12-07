# Security

Biblionaut reads files that anyone can create: EPUB books, the XML, style sheets and pictures inside them, and the files it keeps on the card.
If a file makes one of those readers access memory outside the memory it was given, run forever, or do anything its header says it does not do, that is a security fault.

Report a fault privately through GitHub's private vulnerability reporting: open the repository's Security tab and choose Report a vulnerability.
Please do not open a public pull request for it.

Only `main` is maintained: there are no releases yet.
A fault is fixed on `main`, and the input that found it is kept as a test ([Fuzzing](docs/fuzzing.md)).
