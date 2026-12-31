# Security

Biblionaut reads files that anyone can create: EPUB books, the XML, style sheets, and pictures inside them, and the files it keeps on the card.
If a file makes one of those readers access memory outside the memory it was given, run forever, or do anything that its header states it does not do, that is a security fault.

Report a fault privately through GitHub's private vulnerability reporting: open the repository's Security tab and choose Report a vulnerability.
Please do not open a public pull request for it.

The project maintains only `main`, and publishes no releases.
The project fixes a fault on `main`, and keeps the input that found it as a test ([Fuzzing](docs/fuzzing.md)).
