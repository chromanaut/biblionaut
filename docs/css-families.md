# Font family classes

The family class describes the kind of face a book requests.
The reader can use the class to preserve contrast even when the book's font is unavailable.
`epub/css.h` defines the family class as `CssFamilyClass`, and every `font-family` value resolves to one of these five values:

| Class | What it is |
|---|---|
| `serif` | A face with serifs |
| `sans` | A face without serifs |
| `mono` | A face whose letters all have the same width |
| `script` | Handwriting, or a face drawn to imitate it |
| `other` | The value names something, but nothing known about it places it in one of the other classes: a picture face, a display face, or an unknown name |

The type's sixth value, `kUnset`, means that no family was named.

With the family class, the device keeps a book's typographic distinctions even though it cannot keep the book's typefaces: a passage that the book puts in a different class of face from the surrounding text still stands apart.
The face setting, which lays out a book's text in the faces of a fonts image, chooses a face by family class ([The face setting](face-setting.md)).

**A value's class is the class of the first of its names that has one**, just as a reading system uses the first face in the list that it has.
`"Courier New", serif` is `mono`.
The classifier skips a name that has no class and tries the next, and a value in which no name has a class is `other`.

**A name has a class in one of two ways.**

- It is one of CSS's generic family keywords: `serif`, `sans-serif`, `monospace`, `cursive`, `fantasy` (which is `other`), and the newer `ui-serif`, `ui-sans-serif`, `ui-monospace`, `system-ui`, and `math`.
- It contains a known name.
  Books write one face's name in many ways (`Palatino`, `"Palatino LT Std"`, `PalatinoLTStd-Medium`).
  So the classifier lowercases a name and ignores the spaces, digits, and punctuation between its letters, and a known name matches wherever it appears among those letters: `garamond` matches `AGaramondPro-Italic-0855`.
  The words for a class match the same way (`sans` in `DejaVuSans`, `mono` in `FreeFontMono`).

Three rules keep that matching from going wrong:

- **The longest name found wins**, and of two names of equal length, the one found later in the name wins.
  So `Ubuntu` is `sans` and `Ubuntu Mono` is `mono`, `Century Schoolbook` is `serif` and `Century Gothic` is `sans`, and `Sans Serif` is `sans`.
- **A short name matches only as a whole word.**
  `arial` matches `Arial`, `Arial-R`, and `Arial Narrow`, but not `Aerial` or `Material Icons`.
- **A foundry's name has no class, and hides any known name inside it.**
  The classifier does not match `mono` in `Monotype Corsiva`, which is `script` because of `corsiva`, and `Monotype Sorts` has no class at all.

**The known names** number 229: the faces that books name most often, the faces that a computer or a reading device is likely to have, and the words for each class.
A name that is not among them has no class, and nothing else happens: the value gets its class from its other names, or is `other`.

**The classifier reads** the first 128 bytes of each name, the first 64 letters among those bytes, and, for whole-word matches, the first 16 words.
Only Latin letters count as letters, so a name in another alphabet has no class.
The work for a value is proportional to its length times the number of known names, and a declaration in a sheet is at most 512 bytes.

**Where the class is stored.**
The CSS reader reports a `font-family` declaration with its names and its family class.
The table stores the class in one byte.
When the first family is a name shorter than 128 bytes, `CssFamilyKey` also stores a four-byte key derived from the normalized name.
Generic families use key zero and take no extra space.
The key is a matching hint within a book and two names can collide.
The cascade returns the class and key for an element, whether they come from a rule or from the element's own `style` attribute ([The rules table and the cascade](css-cascade.md)).

`bn-css family` prints the class of a value, name by name:

```
./build/host/tools/css/bn-css family '"Shift Light", "Courier New", serif'
```

```
N shift light: -
N courier new: mono name
N serif: serif keyword
class mono
```

Each name line (`N`) shows the name's class and what decided it, `keyword` or `name`, or `-` if nothing did.
The last line shows the value's class.
`bn-css family --names` prints every known name after its class.
It prints `word` after a name that matches only as a whole word, and `nothing` as the class of a foundry's name.
The list begins:

```
serif academyengraved
sans agencyfb
sans akzidenz
serif albertus
serif alegreya
sans alegreyasans
sans andika
mono anonymous
serif antiqua
sans antonio
serif archer
sans arial word
sans arialmt
```

`bn-css book` counts the `font-family` values in a book's sheets.
It reports how many there are, how many a keyword classified, how many a known name classified, how many nothing classified, and how many have each class.
With `--dropped`, it also names each value that nothing classified.
This is its output for the IDPF sample `israelsailing.epub`, which is in `corpus/`, without the three lines about what `CssReader` skipped:

```
ok cc2dddb0     36    108      9 OEBPS/default.css
css_families=32 css_families_keyword=0 css_families_name=31 css_families_unclassed=1 css_families_serif=31 css_families_sans=0 css_families_mono=0 css_families_script=0 css_families_other=1
css_sheets=1 css_failed=0 css_bytes=5463 css_rules=36 css_declarations=108 css_dropped=9
css_table_bytes=1549 css_table_names=36 css_table_nodes=0 css_table_rules=36 css_table_selectors=36 css_table_left_out=0 css_table_sheets_left_out=0
unclassed 1 family: time new romans
```

`tools/check-books.py --css-report` totals those counts over a folder of books, and lists the values that nothing classified.
For `corpus/`:

```
Family classes: 61 font-family values in the sheets of 20 books:
  classified by a keyword 22 (36.1%), by a known name 38 (62.3%), by nothing 1 (1.6%) in 1 books
  their classes: serif 37, sans 6, mono 17, script 0, other 1
  the values that nothing classified, the 1 of 1 in the most books:
           1  in    1 books  time new romans
```

**How it is tested.**
The unit tests check the class of names written in every way that books write them, and check that every known name is found on its own.
An end-to-end test (`tests/e2e/css_tool.py`) compares them with a second computation of the classes, in Python, by a different method (`tests/e2e/reference/css.py`).
That computation reads the known names from the tool, which are a list of facts, and shares nothing else with the tool.
The two must agree on 1,500 random values built from known names, from unknown names, and from strings that are not names at all, and on the counts of a book's values.
`tools/check-books.py` compares the two on the sheets of real books.
The CSS reader's fuzz target classifies each value one name at a time, and checks that `CssReader` reports the class of the first name that has one.
