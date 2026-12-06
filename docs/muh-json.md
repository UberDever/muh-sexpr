# muh-json

Use `github.com/UberDever/muh-sexpr/muhjson` to encode one JSON value as a
muh-sexpr document. `Marshal(v)` accepts `nil`, `bool`, `string`, `json.Number`,
`[]any`, and `map[string]any`. `Unmarshal(data)` returns those same types and
preserves number spellings such as `1.20e+3`.

| JSON | muh-json |
| --- | --- |
| `null`, `true`, `false`, `42` | `:null`, `:true`, `:false`, `:42` |
| `"true"`, `"42"`, `":true"` | `true`, `42`, `[5B]:true` |
| `""`, `"two words"` | `[0B]`, `[9B]two words` |
| `[]`, `[1,"x"]` | `a()`, `a(:1 x)` |
| `{}`, `{":port":443}` | `o()`, `o(:port :443)` |

In a value position, a symbol starting with `:` must contain `true`, `false`,
`null`, or a JSON number after the colon. All other symbols and all framed
chunks decode as UTF-8 strings. For example, `:42` is a number, while
`[3B]:42` and `["]:42"` both represent the string `":42"`. A chunk's sigil has no effect on its string value.

Arrays use the `a` sigil and objects use `o`. An object alternates keys and
values. Every key is a UTF-8 string, including a symbol such as `:true`.
The encoder sorts keys. On decode, the last occurrence of a key wins. Nil maps
and slices encode as `:null`.

The encoder writes strings as symbols when they fit the symbol grammar, use
up to 64 bytes, and preserve the string's meaning in context. Other strings
use length-prefixed chunks. [Wire format](format.md)
