# Fonts

- `C059-*.woff2`: C059, URW's version of Century Schoolbook (Roman, Italic, Bold, Bold Italic), the
  site's text face.
- `NimbusMonoPS-*.woff2`: Nimbus Mono PS, URW's version of Courier (Regular, Bold), for code.

Both are from the URW base35 font set, copyright (URW)++ Design & Development, release 20200910
(https://github.com/ArtifexSoftware/urw-base35-fonts). They are licensed under the GNU Affero General
Public License version 3 (`COPYING`) with the font exception in `LICENSE`.

These files are modified versions: subset to the characters the site uses and converted from OpenType
(CFF) to WOFF2 by `web/tools/make-fonts.sh`, which is their corresponding source together with the
upstream fonts linked above.
