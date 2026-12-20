| Check | SE rule | Expected | Measured | Result |
|---|---|---|---|---|
| `body-size` | `p (body text keeps its size)` | 28 px | 18 px | **fail** |
| `indent-after-heading` | `hgroup + p { text-indent: 0 }` | x = 24 (no indent) | x = 24 | pass |
| `indent-body` | `p { text-indent: 1em }` | x >= 46 (indent) | x = 24 | **fail** |
| `indent-after-hr` | `hr + p { text-indent: 0 }` | x = 24 (no indent) | x = 24 | pass |
| `heading-centered` | `h2 { text-align: center }` | centered | x = 232 | pass |
| `heading-bold` | `h2 (bold by default)` | bold | bold | pass |
| `subtitle-centered` | `h2, hgroup { text-align: center }` | centered | line starts at x = 24 | **fail** |
| `subtitle-size` | `hgroup > h2 + p { font-size: 1.17em }` | about 33 px (1.17 em) | 18 px | **fail** |
| `subtitle-small-caps` | `hgroup { font-variant: small-caps }` | small caps | no small-caps support in the engine | **fail** |
| `b-regular-weight` | `b { font-weight: normal }` | regular weight | regular | pass |
| `b-small-caps` | `b { font-variant: small-caps }` | small caps | no small-caps support in the engine | **fail** |
| `i-italic` | `<i> (italic by default)` | italic | upright | **fail** |
| `i-em-upright` | `i > em { font-style: normal }` | upright | upright | pass |
| `verse-no-blank-line` | `span + br { display: none }` | line two follows line one directly | gap 22 px (body line 22 px) | pass |
| `verse-hanging-indent` | `p > span { padding-left: 1em; text-indent: -1em }` | wrapped part indented 1 em | line x = 24, continuation x = 24 | **fail** |
| `verse-regular-weight` | `hgroup > p.first-child { font-weight: bold } (hgroup only)` | regular weight | bold | **fail** |
| `blockquote-upright` | `blockquote (no font-style in SE CSS)` | upright | italic | **fail** |
| `blockquote-indent` | `blockquote { margin-left: 2.5em }` | x >= 80 | x = 24 | **fail** |
| `indent-after-salutation` | `.z3998-salutation + p { text-indent: 0 }` | same x as the salutation | x = 24, salutation x = 24 | pass |
| `signature-right` | `footer { text-align: right }` | right-aligned | line starts at x = 24 | **fail** |
| `titlepage-hidden` | `titlepage h1, p { position: absolute; left: -999em }` | title text hidden | shown | **fail** |

21 checks, 8 passed, 13 failed.
