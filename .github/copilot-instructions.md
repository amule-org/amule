# Translation catalogs

- When changing translatable application strings, regenerate and commit
  `po/amule.pot` with `scripts/update-po.sh`. Application language catalogs
  are updated separately by Weblate.
- When changing English man-page masters, regenerate and commit
  `docs/man/po/manpages.pot` and the `manpages-*.po` catalogs with
  `scripts/update-manpages-po.sh`.
- Run the repository's catalog drift checks before opening or updating a PR.
