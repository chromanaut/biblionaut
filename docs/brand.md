# Name, logos, and colors

Use this guide when you put Biblionaut's name or logos on a page, an icon, or a picture.
The files are in [`docs/images/brand/`](images/brand/).

## The name

Write the name as **Biblionaut**, with one capital letter.
The tagline is *A voyager among books*.
In the banner, the name is in Noto Serif Bold and the tagline in Noto Serif Italic, from the family that the [book viewer](fonts.md) uses by default.
The banner stores both as outlines, so it looks the same on a computer without those fonts.

## The logos

| Logo | File | Use it for |
|---|---|---|
| <img src="images/brand/reader.svg" width="96" alt="An astronaut reading on a stack of books"> | `reader.svg` | Biblionaut as a whole, and anything about reading |
| <img src="images/brand/among-the-books.svg" width="96" alt="An astronaut standing among books on a shelf"> | `among-the-books.svg` | The library, and the books on the card |
| <img src="images/brand/lift-off.svg" width="96" alt="A rocket lifting off from an open book"> | `lift-off.svg` | Installing the firmware, devices, and development |

If there is room for only one logo, use `reader.svg`.

- **From 16 to 64 pixels**, as in an avatar or a favicon, use the version whose name ends in `-small.svg`.
  It has fewer and larger parts.
- **At the top of a page**, use the banner: `banner-light.svg` on a light background and `banner-dark.svg` on a dark one.
  The [README](../README.md) selects one with an HTML `<picture>` element, to match the theme of the person viewing it.

## Drawing another logo

The astronaut and the rainbow come from Chromanaut, the GitHub organization that Biblionaut belongs to.
To make a new logo match the others, follow these rules:

- Give the astronaut the same helmet, visor, and suit, and make it face the viewer.
- Use all six colors together, in order from red to violet.
- Give every shape the same heavy, dark outline with round corners.
- Give a square logo a Night background with a few four-pointed stars.

## Colors

| Name | Value | Where it appears |
|---|---|---|
| Red | `#e8413e` | The first book |
| Orange | `#f27b35` | The second book |
| Yellow | `#f8bc3a` | The third book |
| Green | `#549863` | The fourth book |
| Blue | `#2a66bf` | The fifth book |
| Violet | `#6c369a` | The sixth book |
| Night | `#05070f` | Backgrounds, outlines, and the name on a light page |
| Paper | `#f6f4ef` | The astronaut, pages, stars, and the name on a dark page |
| Cover | `#24384f` | The cover of the open book |

The light banner uses three different colors, so that its parts stand out from a white page.
The astronaut is pure white, the stars are Night, and the cover of the open book is a darker blue, `#162331`.
