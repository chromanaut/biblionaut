<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/brand/banner-dark.svg">
    <img src="docs/images/brand/banner-light.svg" width="720" alt="Biblionaut: A voyager among books">
  </picture>
</p>

<p align="center">
  Biblionaut is open-source firmware for reading EPUB books on small e-ink devices.
  It runs on the Xteink X4, the X3, and <a href="#device-support">several others</a>.
  Copy your books to an SD card and start reading, with no account, no network, and no conversion.
</p>

<p align="center">
  <a href="#try-it-on-your-desktop"><b>Try it on your desktop</b></a> ·
  <a href="docs/building.md#install-the-reader-on-an-x4-or-x3"><b>Install on an X4 or X3</b></a> ·
  <a href="#build-and-test"><b>Build and test</b></a> ·
  <a href="docs/README.md"><b>Documentation</b></a>
</p>

<p align="center">
  <img src="docs/images/alice.png" width="240" alt="Opening page of Down the Rabbit-Hole with an illustrated initial A">
  <img src="docs/images/text.png" width="240" alt="Text menu with typeface, size, and alignment controls and a live sample paragraph">
  <br>
  <sub><a href="docs/drawn-pages.md#readme-previews">X4 previews</a> of <i>Alice’s Adventures in Wonderland</i> and the Text menu.</sub>
</p>

## What it does

<table>
  <tr>
    <td width="128" align="center"><img src="docs/images/brand/reader.svg" width="104" alt="An astronaut reading on a stack of books"></td>
    <td>
      <b>Reading</b>
      <ul>
        <li>Choose the typeface, size, alignment, and margins, and see a sample paragraph change as you do.</li>
        <li>Read evenly spaced lines. Biblionaut chooses the line breaks of a whole paragraph at once, and hyphenates American English.</li>
        <li>See a book's illustrations and drop caps in black, white, and two grays.</li>
        <li><a href="docs/book-viewer.md#read-a-footnote">Open a footnote</a> from the menu, then return to the same passage.</li>
        <li>Keep your place when you change the type, open another book, or turn the device off.</li>
      </ul>
    </td>
  </tr>
  <tr>
    <td width="128" align="center"><img src="docs/images/brand/among-the-books.svg" width="104" alt="An astronaut standing among books on a shelf"></td>
    <td>
      <b>Your library</b>
      <ul>
        <li>Browse your books by cover, title, and author, and see how much of each you have read.</li>
        <li>Continue your current book with one press.</li>
        <li>Open a new book without waiting for all of it: Biblionaut prepares each chapter when you reach it, and works ahead while you read.</li>
        <li>See how long you have read and how many books you have finished.</li>
      </ul>
    </td>
  </tr>
  <tr>
    <td width="128" align="center"><img src="docs/images/brand/lift-off.svg" width="104" alt="A rocket lifting off from an open book"></td>
    <td>
      <b>Your device</b>
      <ul>
        <li>Turn pages with the buttons, or by touch where the device has a touch screen.</li>
        <li>Install the same firmware on an X4 or an X3. It detects which one it is running on.</li>
        <li>Try the reader on your computer first, with a simulated e-ink screen and buttons.</li>
      </ul>
    </td>
  </tr>
</table>

### What to know first

Biblionaut is in development, and there is no ready-made download yet.
To install it, you build the firmware and its fonts yourself.

- It reads EPUB 2 and EPUB 3 books with reflowable text, and no other format.
- It has no wireless features, so you copy books to the card with a computer.
- The reader supports Arabic and Hebrew, with [limits on mixed-direction lines](docs/limits.md#text-and-fonts).
  The default fonts omit Chinese, Japanese, and Korean.
- It leaves out some SVG illustrations, and the text inside others.

[Reading limits](docs/limits.md#the-limits-that-show-most) has the details.

## Try it on your desktop

**On Windows**, follow the [native Windows walkthrough](docs/building.md#on-windows) to install the tools, build the reader, and open *Alice* without WSL.

**On macOS or Linux**, install Git and the [host build tools](docs/building.md#host-build).
Linux also needs the [SDL build dependencies](docs/panel-and-buttons.md#a-window-on-the-desktop).
If you already have a checkout, start in its root and skip the first two commands.
The first build downloads dependencies and builds the simulator and fonts in `build/demo`.

```sh
git clone https://github.com/chromanaut/biblionaut.git
cd biblionaut
cmake --preset host-release -B build/demo -DBN_DESKTOP_WINDOW=ON -DBN_BUILD_TESTS=OFF
cmake --build build/demo --target biblionaut-desktop raster-fonts
mkdir -p build/demo-card/books
cp corpus/gutenberg/pg28885-images-3.epub build/demo-card/books/Alice.epub
```

The folder `build/demo-card` acts as the SD card and now holds the [illustrated edition of *Alice*](corpus/README.md#from-project-gutenberg).
Run this command from the repository root each time you want to read.

```sh
BN_STORAGE=build/demo-card BN_BOOK=build/demo/fonts/fonts.bnfn \
  ./build/demo/app/desktop/biblionaut-desktop --window
```

The simulated X4 takes a few seconds to refresh.
Press **Return** to open *Alice* in the library.
From the cover, press **Right** twice to reach “Down the Rabbit-Hole”.
Use **Down / Up** for pages, **Right / Left** for chapters, **Return** for the menu, and **Esc** to go back.

To try another book, copy its EPUB directly into `build/demo-card/books/` and restart the reader.
The reader remembers your place, so choose **Books** from the menu to return to the library.
Keep `build/demo-card` if you clean out the build directory and want to save your books and reading positions.
See [the book viewer](docs/book-viewer.md) for controls and troubleshooting.

## Device support

| Device | What to check before building |
|---|---|
| [Xteink X4](docs/devices.md#the-x4) | The original ESP32-C3 model only. The X4 Classic and Pro need different firmware. |
| [Xteink X3](docs/devices.md#the-x3) | Shares the X4 firmware. Supports the UC8253 panel controller, but lacks sleep support. |
| [LilyGo T5 S3 Pro Lite](docs/t5.md) | Enable the panel with `-DBN_T5_PANEL=ON`. |
| [M5Stack PaperS3](docs/papers3.md) | Enable the panel with `-DBN_PAPERS3_PANEL=ON`. |
| [Metalio E-Ink 4 Plus](docs/metalio4plus.md) | Enable the panel with `-DBN_METALIO4PLUS_PANEL=ON`. Without a front light, add `-DBN_METALIO4PLUS_LIGHT=OFF`. |
| [Eegoread A4 and A4 Lite](docs/eegoreada4.md) | Both support single-finger touch. The A4 also has brightness and warmth controls. |
| [Metalio E-Ink 4](docs/metalio4.md) | The firmware drives the panel, card, keys, touch, and battery. |

**The default firmware shows a test pattern.**
Reading books requires a build with `-DBN_BOOK_VIEWER=ON`, the [version 7 font partition](docs/fonts.md#built-in-font-partition), and EPUBs in `/books` on a FAT-formatted card.
Follow the [X4 and X3 installation guide](docs/building.md#install-the-reader-on-an-x4-or-x3) or check the [other board instructions](docs/building.md#other-boards) and [device comparison](docs/devices.md) first.

## Build and test

For development, the [host build](docs/building.md#host-build) includes the command-line tools and tests.
It runs without a display or a connected reader.
On Windows, use the [Native Tools Command Prompt](docs/building.md#on-windows) for your processor.

```sh
cmake --preset host
cmake --build --preset host
ctest --preset host
```

The X4 and X3 have only a few hundred kilobytes of RAM.
The parsers and layout engine work in small buffers supplied by the caller.
The reader splits long operations into short steps so the buttons stay responsive.
The desktop runs the same parsers, layout engine, and screens.
Tests compare [rendered pages](docs/drawn-pages.md) and track [the work of importing and laying out real books](docs/costs.md).

Start with the [source tree](docs/architecture.md#source-tree), [how a book reaches the screen](docs/architecture.md#how-a-book-is-read), or [local checks](docs/checks.md#run-checks-locally).

## Documentation

The [documentation index](docs/README.md) lists every guide: [reading](docs/README.md#reading), [the library](docs/README.md#the-library), and [devices and development](docs/README.md#devices-and-development).
The [brand guide](docs/brand.md) has the logos and their colors.

## License and security

Biblionaut uses the [MIT license](LICENSE).
[Third-party components](THIRD_PARTY.md) and [books in the test corpus](corpus/README.md) have their own terms.

Please [report security vulnerabilities privately](SECURITY.md).
