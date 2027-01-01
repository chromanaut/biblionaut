# Security

Biblionaut reads files that anyone can create: EPUB books, with the XML, style sheets, and pictures inside them, and the files that it keeps on the card.
The code that reads a file has a security fault if the file can make it access memory outside its own, or run forever.
It also has one if the file can make it do anything that the code's header says it does not do.

Report a fault privately through GitHub: open the repository's **Security** tab and choose **Report a vulnerability**.
Please do not open a public pull request for it.

The project maintains only `main`, and publishes no releases.
It fixes a fault on `main`, and keeps the input that exposed the fault as a test ([Fuzzing](docs/fuzzing.md)).
