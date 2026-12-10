# muh-sexpr format

A document is a sequence of groups and byte chunks. Groups contain elements in order.
The syntax uses ASCII bytes. Any ASCII-preserving encoding is valid. UTF-8 is recommended.

| Form | Meaning |
| --- | --- |
| `(...)` | Group, closed by the matching `)`. |
| `symbol` | Plain byte chunk. |
| `[n]payload` | Chunk containing the next `n` bytes. |
| `[S]payloadS` | Chunk ending at the first exact match for `S`. The closing sentinel is consumed and excluded from the payload. |
| `{payload}` | Chunk ending at the matching `}`. Nested braces balance and remain in the payload. |

**Headers.** The first `]` ends the header. Its contents must be nonempty and contain no ASCII whitespace.
A header consisting entirely of ASCII digits specifies a decimal byte count. Leading zeros are allowed. Every other valid header is a literal sentinel, including `[3E]`, `[123B]` and `["]`.
A subparser reads any chunk as an independent document, ending at its last byte.

**Symbols.** A symbol consumes consecutive bytes up to ASCII whitespace, one of `()[]{}#`, or the end of the span.
`{}` and `[0]` are empty chunks.

**Sigils.** At an element boundary, a byte from `!` through `~` excluding `()[]{}#` tags the element if immediately followed by `(`, `{`, or `[` in the same span.
Thus `k()` is a tagged group and `k ()` starts with a symbol.
A group or framed chunk may carry one sigil. Symbols cannot carry sigils.

**Whitespace and comments.** Between elements, skip space and bytes `0x09`–`0x0D`.
A `#` there starts a comment through LF or the end of the span.

## Examples

**Route configuration.** The braced path contains literal braces. The reply includes its newline, parentheses, and literal `#`.

```text
r(
  path {/well/{id}}
  methods (GET HEAD)
  reply [END]Water level: low.
Check gauge #2 (north wall).END
) # end of route
```

**Sensor log.** Each byte chunk contains a record. A subparser sees its group and fields.

```text
l(
  r[14](17 [3])#] ok)
  [17]r(18 [0] offline)
)
```
