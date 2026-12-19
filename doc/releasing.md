# Release preparation and publication

For each release, create a preparation PR with synchronized version metadata
and a ChangeLog entry based on the published tag and merged changes. The
preparation PR does not publish a tag or release. Merging and publication are
separate maintainer actions. The 3.1.4 preparation was
[PR #60](https://github.com/cybergarage/mupnp/pull/60).

Version sources follow the 3.1.3 release: `configure.ac` / committed `configure`,
`include/mupnp/version.h`, the Doxygen version in `include/mupnp/upnp.h`, and
`idf_component.yml`. `mupnp.pc` and source archive names derive from Autotools
`VERSION`. CMake and the legacy Objective-C bundle have no synchronized release
version in the preceding release and keep their existing build conventions.

The committed configure script uses Autoconf 2.71. For a version-only update,
keep its generated version strings synchronized without unrelated generator
changes. Do not create backup or staging copies of the checkout. The current
`version.h.gen` script is legacy; check the resulting quoted `MUPNP_VER` value
rather than assuming regeneration produces a usable C string macro.

Before publishing:

1. Confirm the preparation PR has merged and includes the intended source
   changes. Fetch `master` and identify the exact merged commit containing
   the complete release metadata.
2. Verify the merged commit's CI (Autotools build/check/coverage, ESP-IDF,
   platform matrix and gateway fixtures) and Sonar result. PR-head validation
   alone is not merged-commit validation. Re-run any missing required checks.
3. Confirm both spellings of the new version (for example, `3.2.0` and `v3.2.0`) are still unused as remote tags/releases.
   The established tag spelling has no `v` prefix.
4. After publication is authorized, create an annotated release tag at that
   verified merged commit and push that tag only. Do not tag a PR-head commit
   or whichever commit happens to be local HEAD.
5. Create the GitHub Release from the existing tag, using the new release section of
   `ChangeLog` as the release notes. The previous 3.1.3 release used the title
   `3.1.3`, target `master`, and no uploaded assets; GitHub provides source
   archives automatically. Follow the same convention with the version as the title.
6. Verify the remote tag resolves to the intended commit, the release and source
   links are accessible, and the source metadata reports the intended version.

Publishing to the ESP Component Registry is outside this procedure. The existing
license-metadata review caveat in [the ESP-IDF guide](espidf.md) remains. No new
physical-device or ESP32 hardware validation is implied by a source release.
