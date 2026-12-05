# muh-json

Use `github.com/UberDever/muh-sexpr/muhjson` to encode one JSON value as a muh-sexpr document.
`Marshal(v)` accepts `nil`, `bool`, `json.Number`, `string`, `[]any`, and
`map[string]any`. `Unmarshal(data)` returns those same types and preserves
number spellings such as `1.20e+3`.

| JSON | muh-json |
| --- | --- |
| `null`, `true`, `42` | `null`, `true`, `42` |
| `""`, `"42"`, `":env"` | `:`, `:42`, `::env` |
| `[]`, `[1,"x"]` | `a()`, `a(1 :x)` |
| `{}`, `{"port":443}` | `o()`, `o(port 443)` |

Arrays use the `a` sigil and objects use `o`. An object alternates UTF-8 keys
and values. The encoder sorts keys. On decode, the last occurrence of a key
wins. Nil maps and slices encode as `null`.

The encoder uses symbols for eligible keys and values up to 64 bytes.
A string written as a symbol starts with one `:`, which distinguishes `:true`
from the boolean `true`. A framed string instead carries the `s` sigil and its
payload is the exact string. For example, `s{two words}` and `s[1B]}` encode
`"two words"` and `"}"`. Long fields and fields containing braces use
length-prefixed chunks. Keys are always untagged.

The decoder recognizes documents from earlier encoders. An untagged root
group selects the earlier grammar throughout that document, including the
empty first chunk that marked an object. [Wire format](format.md)
