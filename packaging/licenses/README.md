# Fallback license texts

License files for bundled dependencies whose package ships none: Homebrew's
wxwidgets and boost kegs, some MSYS2 packages, and all Alpine packages. Each
folder is named after the Homebrew formula, the MSYS2 package without its
prefix, or the Alpine source package. The packaging scripts copy a folder into a
package's `licenses/` only when the package's own copy is missing, and fail when
there is none.

- `wxwidgets/` also has the texts of the libraries that Homebrew's wxWidgets
  builds in from its own source: NanoSVG, Scintilla and Lexilla.
- `binutils/` is for libbfd, and `gettext/` for libintl.
- `libpsl/` has the MPL-2.0 for the public suffix list that libpsl builds in.
