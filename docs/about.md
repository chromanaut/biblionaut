# About

About (`settings/about.h`) identifies the build and the device, and credits other projects.
It is a list in the [settings beside the library](screens.md#the-settings-beside-the-library), so the reader can find the version and the serial number without opening a book.
It begins with these rows, and leaves out a row if the device does not report its value:

- **Version**: the release, such as `0.1.0-dev`.
- **Commit**: the short hash of the commit, such as `5e068ca`.
  The row adds "with changes" if a tracked file had uncommitted changes, and shows "unknown" for a build outside a Git checkout.
- **Device**: the maker and the model that the firmware detected, such as `Xteink X4` (`hw::DeviceName()`).
- **Serial number**: the MAC address that the chip's maker wrote into the chip (`hw::SerialNumber()`).
  The chip reports the same number over USB, where [`tools/device-port`](building.md#device-build) finds the device by it.
  The firmware does not log this number, because people share captures of the log.
- **Fonts**: the range of sizes, and an ID.
  The ID is the layout checksum of the [fonts image](fonts.md).
  The ID changes if a new fonts image can move text on a page, but not if only the glyphs' pixels differ.

The credits follow under two headings:

- **Included in Biblionaut**: projects whose code or tables ship in a firmware, each with its purpose, its license, and its copyright holder.
  Each row opens the project's [license text](#license-texts).
- **With thanks to**: projects from which Biblionaut uses only a method or a value, such as how to drive a panel.
  These rows show no license, because a license would imply that the firmware contains the project's code.

The credits are the same in every board's firmware.
They do not replace the notices that the licenses require.
They leave out the fonts, which the firmware cannot identify, and the copyright lines of single files.
Each firmware build writes the full notices in a file beside the firmware ([The notices](building.md#the-notices)).

`cmake/write_version.cmake` reads the commit at every build, and rewrites its header only if the version changed.
Only `settings/src/version.cpp` includes that header, so a new commit recompiles one file.
The [diagnostic stream](diagnostics.md), crash reports, and the power check report the version as one string, such as `0.1.0-dev+5e068ca.changed` (`settings/version.h`).

## License texts

The license text of an included project is a list of [prose](menus.md#prose): plain lines without a mark, which the reader pages through.
Back returns to the project's row.

A project can have several texts (`Acknowledgement::texts`), which its page shows in order.
The terms of all of picolibc's files would fill hundreds of pages.
So its page shows only the terms of picolibc and of newlib, which cover most of the files.
The last paragraph refers the reader to the notices beside the firmware.

The texts are in `third_party/licenses/about`, with one line for each paragraph.
`tools/firmware-notices.py --shown` writes them from the license files of the projects, and every firmware build fails if a text there differs from its source ([The notices](building.md#the-notices)).
The repository keeps the texts because the desktop application, which has no ESP-IDF, shows them too.
The build compiles the texts into the firmware.
It stores each different paragraph once (`settings/license_texts.h`), because several projects use the MIT License.

`LicensePage` (`settings/license_page.h`) makes the texts available to any menu with an About list.
The menu gives it a range of list numbers, one for each credit (`SettingsMenu::kLicenses`), and forwards the calls for those lists to `LicensePage`.
When the menu first draws a text, `LicensePage` breaks the whole text into lines, because the foot of the page shows the number of pages.
For the longest text, the Apache License, this takes at most about 0.4 seconds on an X4 (calculated).
`LicensePage` keeps only the position of each line, about 2 KB for the longest text, until the menu leaves the text.
If the device does not have enough free memory for all the lines, `LicensePage` cuts the text short, and `LogShown()` logs this.

## Tests

```
./build/host/tests/reader_tests --gtest_filter='About*:License*:SettingsScreen*'
```

- `tests/unit/reader/about_test.cpp` compares the credits with `THIRD_PARTY.md`.
- `tests/unit/reader/settings_screen_test.cpp` opens About and the license texts with buttons and with taps.
- `tests/unit/reader/license_page_test.cpp` and `tests/unit/reader/license_texts_test.cpp` test the license texts, and compare them with the files in `third_party/licenses/about`.
  `e2e.FirmwareNotices` compares the names of each project's texts with the table in `tools/firmware-notices.py`.
- `e2e.WriteVersion` runs the version script on a temporary repository.
