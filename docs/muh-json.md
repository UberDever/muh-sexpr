# muh-json

Use `github.com/UberDever/muh-sexpr/muhjson` to encode one JSON value as a muh-sexpr document.
`Marshal(v)` accepts `nil`, `bool`, `json.Number`, `string`, `[]any`, and
`map[string]any`. `Unmarshal(data)` returns those same types and preserves
number spellings such as `1.20e+3`.

| JSON | muh-json |
| --- | --- |
| `null`, `true`, `42` | `null`, `true`, `42` |
| `""`, `"42"`, `":env"` | `:`, `:42`, `::env` |
| `[]`, `[1,"x"]` | `()`, `(1 :x)` |
| `{}`, `{"port":443}` | `({})`, `({}port 443)` |

String values start with one `:`. An object starts with an empty chunk, then
alternates plain UTF-8 keys and values. The encoder sorts keys. On decode, the
last occurrence of a key wins. Nil maps and slices encode as `null`.

The encoder uses symbols for eligible keys and values up to 64 bytes, measured
before adding the string prefix. Other short fields use braced chunks when
possible. Longer fields and fields containing braces use length-prefixed chunks.
For example, the string `"}"` encodes as `[2B]:}`. [Wire format](format.md)
