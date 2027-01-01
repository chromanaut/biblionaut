# Fuzzing

Biblionaut reads files that it cannot trust: a book can contain any bytes, and a card can return damaged data.
For any sequence of bytes, the code must return a status, and never crash, hang, or access memory outside its own.
A hand-written test covers only the faults that its author thought of.

Each piece of code that reads such bytes therefore has a *fuzz target* in `tests/fuzz/`.
A fuzz target is a function that receives some bytes, passes them to the code under test, and aborts the program if that code misbehaves.
LLVM's fuzzing engine, libFuzzer, calls the function with inputs that it generates.
The engine makes new inputs by changing the inputs that it has.
It keeps a new input that reaches code that no other input reached, and makes further inputs from it.

Many targets test code that parses a book's files.
Others test code that receives a book's text, such as the paragraph setter, which divides a paragraph into lines.
Others test code that reads the firmware's own data: its files on the card, and the fonts image and the glyph store in flash.
The `region_heap` target tests the heap from which the XML parser allocates.
[The targets](#the-targets) lists them all.

## The checks in a target

The sanitizers report an access outside the code's memory, and undefined behavior.
[The standard library's checks](checks.md#the-standard-librarys-checks) report an index past the end of an array inside an object, and a read of an empty `std::optional`.
A target must check everything else itself, with `BN_FUZZ_CHECK` (`tests/fuzz/fuzz_support.h`):

- **The promises of the header.**
  For example, the XML parser reports text only in whole characters, and the SVG tag reader reports nothing after it fails.
- **The bound on each call.**
  A target counts what a call reads, writes, or compares, and compares the count with the bound that the header states, such as `Inflater::MostInputFor()`.
  For example, the ZIP target allows up to 19 reads to open an archive and up to two per opening step.
  It compares incremental and complete searches and allows one extra step to read the local header when opening a file by name.
  Each search step and each open by name or position makes at most two storage reads.
  A directory walk examines at most `kRecordsPerFindStep` entries per step, and only the first can require storage reads.
  The `toc` target allows two reads to open the table of contents and five per step.
- **The same result from the same bytes.**
  Many targets read an input more than once, in pieces of different sizes or with different amounts of memory, and compare the results.
- **The correct result, if a second implementation can compute it.**
  The `inflate` target compares the inflater with zlib.
  Other targets use a simple implementation in `tests/support/`, such as `css_reference.h`, which shares as little code as possible with the code under test.

The comment at the top of each target's source file describes the layout of the input and lists what the target checks.
The first bytes of most inputs are choices, such as how much memory the code has and how large the pieces are, so the engine varies those too.

Some formats contain checksums or compressed data, and the code rejects nearly every changed copy of such a file at once.
The engine would then rarely reach the code that reads the contents.
The targets for these formats therefore make the checksums or the compressed data valid:

- `package`, `toc`, and `book_bundle` put the files in the input into a valid ZIP file.
- `png` corrects the checksums of the file's chunks, and can compress the pixels.
- `gif` compresses the pixels.

In each of these targets except `toc`, a bit of the input can also make the target use the file unchanged.
The targets for the firmware's own files on the card, such as `place_file`, correct the checksums in some inputs and leave them wrong in others.

## Running the targets

In an ordinary build, each target is a program that runs once through the inputs kept in `tests/fuzz/inputs/<target>/`.
CTest runs the program as `fuzz.<Target>`, in the builds with sanitizers and in those without.
If a fixed fault returns, the input that found it makes this test fail.
You can also run the program directly:

```
ctest --preset host -R '^fuzz'                              # every target, over its kept inputs
./build/host/tests/fuzz/fuzz_zip tests/fuzz/inputs/zip      # one target, over a folder or over files
```

These runs try no new inputs.
To look for new faults, run `tools/fuzz.py`, which builds the targets with the engine and runs them:

```
tools/fuzz.py                  # every target, a minute each
tools/fuzz.py --time 3600      # an hour each
tools/fuzz.py xml zip          # only these two
tools/fuzz.py --merge          # reduce the inputs that the engine has kept
```

Run it for a minute on the affected targets after a change to anything that a target is built from.
It needs the LLVM version in `tools/llvm-version`, because Apple's compiler does not include the engine.

The script keeps its files in `.fuzz/`, which git ignores:

- `corpus/<target>/` holds the inputs that the engine has kept.
  The next run starts from them, so the engine does not have to find them again.
- `found/<target>/<build>/` holds each input that made a target fail in that build.
- `logs/` holds the output of each run.

At the end, the script prints a summary with one line for each target in each build.
The line shows how many kept inputs the engine replayed, how many new inputs it tried and kept, and whether it found a fault.

The engine replays all kept inputs before it tries a new one.
If a run's time ends during the replay, the summary reports that the run tried nothing new.
The script then exits with 3, or with 1 if another run failed.
Give such a target more time, or reduce its inputs with `--merge`.

A merge reduces a target's inputs to a set that reaches the same code in both builds.
The merge of one target may take `MERGE_SECONDS` (in `tools/fuzz.py`), or the time that `--time` states.
If the merge fails or runs out of time, or an input makes the target fail, the script keeps all of that target's inputs and exits with 1.

The script waits for its turns in [the queue for heavy checks](checks.md#the-queue-for-heavy-checks).
It builds the targets in a turn that has the whole machine, and then runs them in a background turn.
A background turn delays no other check, but the engine tries far fewer inputs per minute there.
To try more inputs in the same time, start the script in an ordinary turn, where it does all of its work at normal priority:

```
tools/queued --cores 4 tools/fuzz.py --time 600 svg
```

## The two builds

`tools/fuzz.py` runs each target in two builds:

| Build | Folder | Sanitizers |
|---|---|---|
| `fuzz` | `build/fuzz` | AddressSanitizer and UndefinedBehaviorSanitizer |
| `fuzz-noasan` | `build/fuzz-noasan` | UndefinedBehaviorSanitizer |

The XML parser allocates from a heap, `core::RegionHeap`, whose layout depends on the build.
With AddressSanitizer, `RegionHeap` adds poisoned bytes after each allocation.
Without AddressSanitizer, the heap has the same layout as in the firmware, so the second build tests that layout.
An input can therefore fail in one build and pass in the other.

## Seeds and kept inputs

`tests/fuzz/inputs/<target>/` holds two kinds of input:

- **Seeds**, named `seed-*`, are the inputs from which the engine starts, such as a valid stream, a small book, or a drawing that uses many features.
  Without seeds, the engine takes a long time to assemble a valid file.
  It also takes a long time to assemble parts that must agree, such as an SVG `use` element that refers to another `use`.
- **Inputs that found a fault**, named `found-*`.
  A developer adds such an input after the fix.

`tests/fuzz/make_seeds.py` generates every seed from text written for the purpose, so no seed contains anything from a book.
It runs one module for each target, `tests/fuzz/seeds/<target>.py`, in the order of `targets.txt`.
The order matters because some modules make their seeds from those of an earlier target.

Run the script, and commit what it writes, after a change to how a target reads its input or to the version of a format.
Most modules for files on the card read the format's version from the header that declares it, such as `kBundleFormat`, so they need no change for a new version.
The other modules, such as `font`, `hyphenator`, and `picture_cache`, contain the version, so change it there by hand.
`e2e.FuzzSeeds` runs the script with `--check`, which writes nothing, and fails if the kept seeds differ from those that the script generates.

The script must therefore generate the same bytes on every system.
The compressed seeds are the exception, because they depend on Python's zlib.
Another implementation, such as zlib-ng, compresses the same data to other bytes.
If the script detects another implementation, it does not write the seeds of the targets that have compressed seeds, and `--check` compares only their names.
CTest then lists `e2e.FuzzSeeds` as skipped, unless the test finds a fault.
The comment on `SAMPLE` in `tests/fuzz/seeds/registry.py` explains how to change to another zlib.

## Adding a target

1. Write `tests/fuzz/<target>_fuzz.cpp`.
   Begin with a comment that describes the input and lists what the target checks.
2. Add a line at the end of `tests/fuzz/targets.txt`, which the build and the tools read.
   The comment in that file describes the columns.
   Do not insert the line higher up: it would move later targets into other groups, away from the inputs that the [workflow](#the-fuzz-workflow) keeps for them.
3. Write `tests/fuzz/seeds/<target>.py`, whose `make()` generates the seeds, and run `tests/fuzz/make_seeds.py`.
4. Add the target to [the table](#the-targets) below.
5. Run `tools/fuzz.py <target>`.

Limit the work that one input can cause.
The engine reports a timeout for an input that takes longer than `INPUT_TIMEOUT` (in `tools/fuzz.py`).
In a background turn, which has the machine's lowest priority, even an input with moderate work can reach that limit.
A few bytes can request a lot of work: one SVG arc can become thousands of lines.
In such a target, count the work and stop at a cap, so that the slowest input takes about 20 ms in the fuzzing build.

To find out whether a target notices a fault, put a fault into the code under test and run the target.
To see which code the inputs reach, build the targets with clang's source-based coverage (`-fprofile-instr-generate -fcoverage-mapping`) and run them over `.fuzz/corpus/`.

## Acting on a finding

Below the summary, the script prints the commands for steps 1 and 2 for each input that made a target fail.

1. Reproduce the failure in the build where it occurred.
   If the engine reported a timeout, first time the input at normal priority (`fuzz_<target> -runs=1 FILE`), because a slow input is not always a hang.
2. Reduce the input to a small one that still fails: `tools/fuzz.py --shrink FILE TARGET`.
   The script writes the result to `FILE.small`, and names the build in which that input fails.
3. Fix the fault.
4. Copy the small input to `tests/fuzz/inputs/<target>/found-<what it found>`, so that CTest runs it.

## The fuzz workflow

In a minute, the engine finds only faults that need small changes to the inputs that it starts from.
The workflow `.github/workflows/fuzz.yml` therefore runs `tools/fuzz.py` for longer, on GitHub's Linux machines:

| Started by | Time for each target in each build |
|---|---|
| A pull request that changes anything a target is built from | 5 minutes |
| Every night, for `main` | 30 minutes |
| `gh workflow run fuzz.yml -f seconds=3600 -f targets='svg png'` | as requested |

GitHub allows a merge before this workflow finishes, and after it fails, so check a pull request's run yourself before you merge.
Closing or merging a pull request cancels its run, and the next nightly run tests the merged code.
Before you consider a new parser finished, run its targets for an hour or more.

If a run finds a fault, the run fails and its summary names the input.
`gh run download` fetches the input and the logs.

The workflow divides the list of targets into groups of four, in the order of `targets.txt`.
It runs one job for each group that contains a requested target (`tools/fuzz.py --groups` prints the groups).
Unless the run is for a pull request, each job ends by merging the kept inputs of the targets that it ran, and saves the inputs of the whole group under the group's number.
Later runs, including those for pull requests, start from the inputs that a run for `main` saved.
If the merge of a target's inputs fails, the job keeps all of them, and only adds a warning to the run.

If a target's time ends while the engine replays the kept inputs, the result depends on what started the run.
A pull request's job passes with a warning, because the replay tests the changed code.
Any other job fails, because it tried nothing new.

The workflow's path filter lists the files that the targets are built from, so that other changes do not start the workflow.
If a target includes a file that the filter does not cover, `e2e.FuzzFilter` fails until you add the path.

## The targets

The table follows the order of `tests/fuzz/targets.txt`.

| Target | Code under test | Input |
|---|---|---|
| `inflate` | `core::Inflater` | A DEFLATE stream |
| `zip` | `epub::ZipArchive`, `ZipEntryReader`, `ZipBookFiles` | A ZIP file |
| `bundle` | `epub::Bundle`, `ContentsIndex` | A bundle (the file that holds an imported book) |
| `book_bundle` | `epub::BookBundler`, `ContentsIndex` | A package file and two tables of contents, or a ZIP file |
| `place_file` | `epub::PlaceFile` | The file that stores the place in a book |
| `settings_file` | `reader::SettingsFile` | The file that stores the settings |
| `page_index` | `reader::PageIndex` | The file that stores the page counts of chapters |
| `segment` | `epub::SegmentWriter`, `SegmentReader` | A description of a chapter, or a segment (a chapter's bytes in the bundle) |
| `xml` | `epub::XmlParser`, `XmlBatch`, `XmlTokenLimiter` | An XML document |
| `xml_repair` | `epub::XmlRepairer` | A chapter's XHTML |
| `package` | `epub::Package`, `BookPaths` | A `container.xml` and a package file, or a ZIP file |
| `toc` | `epub::TocReader` | One or both forms of a table of contents (nav and NCX) |
| `css` | `epub::CssReader` and the other parsers in `epub/css.h` | A style sheet |
| `css_rules` | `epub::CssRules`, `CssCascade`, `StyleStack`, `DocumentBlocks` | Style sheets, and a document's elements and text |
| `document_sheets` | `epub::DocumentSheets`, `SheetsDigest` | A book's documents and style sheets |
| `chapter_import` | `epub::ChapterImporter` | A document and its style sheets |
| `mark_composer` | `epub::MarkComposer` | Text with combining marks |
| `text_caser` | `epub::TextCaser` | Text |
| `region_heap` | `core::RegionHeap` | A sequence of valid and invalid requests |
| `hyphenator` | `layout::Hyphenator` | A language's patterns, and words |
| `paragraph` | `layout::ParagraphSetter` | A paragraph's text and styles |
| `face_measure` | `layout::FaceMeasure`, `GlyphRun` | Text |
| `face_setting` | `layout::FaceSetting`, `ChapterHyphenators` | Records of blocks and of text styles |
| `line_placer` | `layout::LinePlacer` | A line's text and styles |
| `list_marker` | `layout::MarkerText()`, `draw::PaintMarker()` | A list item's marker and number, and the size of a shape |
| `chapter_pager` | `layout::ChapterPager` | A description of a chapter, or a chapter's segment |
| `svg_tags` | `draw::SvgTagReader` | An SVG file |
| `svg_sheet` | `draw::SvgSheetReader`, `SvgDeclarationReader` | An SVG file's style sheet |
| `svg_values` | The parsers in `draw/svg_values.h`, `draw::ParseSvgTransform()` | An attribute's value |
| `svg_path` | `draw::SvgPathReader`, `PathFlattener`, `Filler` | Path data |
| `svg` | `draw::SvgRenderer`, `SpoolWriter` | An SVG file |
| `png` | `draw::PngReader` | A PNG file |
| `gif` | `draw::GifReader` | A GIF file |
| `jpeg` | `draw::JpegReader`, reading from a stream | A JPEG file |
| `jpeg_scans` | `draw::JpegReader`, reading a file at any offset | A JPEG file |
| `picture_size` | `draw::PictureSizes` | A picture of any kind |
| `scale` | `draw::Scaler` | Two sizes, and pixels |
| `picture_cache` | `draw::PictureCache` | A file of cached pictures |
| `picture_maker` | `draw::PictureMaker` | A PNG, a JPEG, or a GIF, and a size |
| `font` | `draw::FontImage`, `Face`, `OutlineFace` | A fonts image |
| `glyph_store` | `draw::GlyphStore` | The contents of the flash, and requests |
| `outline` | `draw::OutlineReader`, `LetterPainter` | A glyph's outline |
| `drawing_maker` | `draw::DrawingMaker` | An SVG file and a size |
| `library_index` | `reader::LibraryIndex`, `ReadingOrder` | The library's index file |
| `kerning_table` | `draw::KerningTable` | A built-in face's kerning table |
| `face_plan` | `draw::FacePlan` | A built-in face's characters, glyphs, and ligatures |
| `spool` | `draw::SpoolWriter` | A recording of a drawing |

## Limits of fuzzing

- **Time.**
  A target counts the work of a call, and does not measure how long the call takes.
- **Bounds that only a large input reaches.**
  `targets.txt` limits the length of an input, because the engine tries fewer long inputs in the same time.
  No input can therefore hold a ZIP directory with thousands of entries.
  The `svg` target also stops long before a drawing reaches `SvgRenderer::kMostReused`, which limits how many bytes `use` elements can make the renderer read again.
  Unit tests build files that reach these bounds.
- **Large drawings.**
  The SVG targets draw pictures of at most 160 pixels in each direction.
- **The work of `ZipArchive::Find()`**, which has no bound, because one call can search the whole directory.
- **The appearance of a drawing.**
  The SVG targets check that the renderer draws the same pixels however the target divides the work.
  The unit tests and the end-to-end tests check that the pixels are correct.

## Tests

- `e2e.FuzzSeeds` checks the seeds, and that `targets.txt` lists every target and allows the length of every kept input.
- `e2e.FuzzTool` tests `tools/fuzz.py` with simple programs in place of the compiler and the targets: the groups, the summary, and the merge.
- `e2e.FuzzFilter` compares the workflow's path filter with the files that the targets include.
