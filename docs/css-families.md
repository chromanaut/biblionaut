# Font family classes

A book can name any typeface in `font-family`, and the device has only a few.
The family class tells the book viewer what kind of face the book requests.
So the viewer can keep the book's contrasts, such as a sans-serif passage in serif text, without the book's typefaces.

`epub/css.h` defines the class as `CssFamilyClass`, and `CssReader` reports one of five classes for every `font-family` value that names a family ([Style sheets](css.md)):

| Class | Typefaces |
|---|---|
| `serif` | Faces with serifs |
| `sans` | Faces without serifs |
| `mono` | Faces whose letters all have the same width |
| `script` | Handwriting, and faces that imitate it |
| `other` | Every other face: symbols, display faces, and unknown names |

The enum's sixth value, `kUnset`, means that the book names no family.

The viewer chooses a built-in face by this class ([The face setting](face-setting.md)).
For text that the book sets apart, such as a heading, it can also use [a font of the book](fonts.md#the-font-for-each-word), which it finds by the family key (below).

## The class of a value

A value has the class of its first name that has one, because a reading system uses the first font in the list that is available to it.
`"Courier New", serif` is therefore `mono`.
If no name has a class, the value is `other`.

A name has a class in one of two cases:

- **It is a generic family keyword of CSS**: `serif`, `sans-serif`, `monospace`, `cursive`, `fantasy` (which is `other`), `ui-serif`, `ui-sans-serif`, `ui-monospace`, `system-ui`, or `math`.
- **It contains a known name.**
  The known names are the faces that books name most often, and the faces that a computer or a reading device is likely to have.
  They also include the words for each class, such as `sans` and `mono`.

Books write the name of one face in many ways, such as `Palatino`, `"Palatino LT Std"`, and `PalatinoLTStd-Medium`.
So `CssNextFamily()` converts each name to lowercase, and `CssClassOfFamily()` ignores the spaces, digits, and punctuation between the letters.
A known name matches anywhere among the letters: `garamond` matches `AGaramondPro-Italic-0855`.

Three rules prevent wrong matches:

- **The longest known name wins.**
  Of two with equal lengths, the one that is later in the book's name wins.
  So `Ubuntu` is `sans` and `Ubuntu Mono` is `mono`, and `Century Schoolbook` is `serif` and `Century Gothic` is `sans`.
- **Some short names match only as a whole word.**
  `arial` matches `Arial`, `Arial-R`, and `Arial Narrow`, but not `Material Icons`.
- **The name of a foundry, a company that makes typefaces, has no class, and hides any known name inside it.**
  `Monotype Corsiva` is `script` because of `corsiva`, and not `mono`.
  `Monotype Sorts` has no class.

## Limits

`CssClassOfFamilies()` reads the first `kCssMostFamilyName` bytes of each name, and the first `kCssMostFamilyLetters` letters among them.
It finds a whole-word name only among the first 16 words.
It recognizes only ASCII letters, so a name in another alphabet has no class.
The time for a value is proportional to its length times the number of known names.

## The class and the key in the table

The [rules table](css-cascade.md) stores the class of a value in one byte, and does not store the names.
It also stores the family key (`CssFamilyKey()`), a hash of the first name in four bytes, by which the viewer finds a font of the book.
Two names can have the same key.
The key is 0, and needs no space, if the first name is `serif`, `sans-serif`, `monospace`, `cursive`, `fantasy`, or `system-ui`, or has 128 bytes or more.

## Looking at the classes

`bn-css family` prints the class of each name in a value, and then the class of the value:

```
./build/host/tools/css/bn-css family '"Shift Light", "Courier New", serif'
```

```
N shift light: -
N courier new: mono name
N serif: serif keyword
class mono
```

An `N` line shows the name's class and what decided it, `keyword` or `name`, or `-` for an unknown name.

`bn-css family --names` prints every known name after its class.
It prints `word` after a name that matches only as a whole word, and `nothing` as the class of a foundry's name:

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
...
```

`bn-css book` counts the `font-family` values in a book's sheets, by what decided their class and by class.
With `--dropped`, it also prints each value in which no name has a class.
For the IDPF sample `israelsailing.epub`, which is in `corpus/`, it prints this (without the lines for what `CssReader` skipped):

```
ok cc2dddb0     36    108      9 OEBPS/default.css
css_families=32 css_families_keyword=0 css_families_name=31 css_families_unclassed=1 css_families_serif=31 css_families_sans=0 css_families_mono=0 css_families_script=0 css_families_other=1
css_sheets=1 css_failed=0 css_bytes=5463 css_rules=36 css_declarations=108 css_dropped=9
css_table_bytes=1549 css_table_names=36 css_table_nodes=0 css_table_rules=36 css_table_selectors=36 css_table_left_out=0 css_table_sheets_left_out=0
unclassed 1 family: time new romans
```

`tools/check-books.py --css-report` adds up those counts over a folder of books, and lists the values in which no name has a class.
For `corpus/`:

```
Family classes: 61 font-family values in the sheets of 20 books:
  classified by a keyword 22 (36.1%), by a known name 38 (62.3%), by nothing 1 (1.6%) in 1 books
  their classes: serif 37, sans 6, mono 17, script 0, other 1
  the values that nothing classified, the 1 of 1 in the most books:
           1  in    1 books  time new romans
```

## Tests

```
./build/host/tests/epub_tests --gtest_filter='CssFamilyClass.*'
ctest --preset host -R e2e.CssTool
```

The unit tests (`tests/unit/epub/css_families_test.cpp`) classify names in the many forms that books use, and each known name by itself.
`tests/e2e/css_tool.py` compares `bn-css` with a second classifier in Python (`tests/e2e/reference/css.py`), which shares only the list of known names with it.
`tools/check-books.py` makes the same comparison for the sheets of real books.
The fuzz target `css` checks that `CssReader` reports the class of the first name that has one.
