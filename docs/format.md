# muh-sexpr wire format

A document is a sequence of groups and byte chunks. Groups contain elements in order.
The syntax uses ASCII bytes. Any ASCII-preserving encoding is valid. UTF-8 is recommended.

| Form | Meaning |
| --- | --- |
| `(...)` | Group, closed by the matching `)`. |
| `symbol` | Untagged byte chunk. |
| `[nB]payload` | Chunk containing the next `n` bytes. |
| `[S]payloadS` | Chunk ending at the first exact match for `S`. The closing sentinel is consumed and excluded from the payload. |
| `[nE]element` | The next `n` bytes encode exactly one element, including any surrounding whitespace and comments. The wrapper yields that element. |

**Headers.** The first `]` ends the header. Its contents must be nonempty and contain no ASCII whitespace.
Decimal ASCII digits followed by `B` or `E` specify a byte count. Every other valid header is a literal sentinel, including `[123]` and `["]`.
All reads stay within the enclosing span. A reader can skip a sized element by length.

**Symbols.** A symbol consumes consecutive bytes up to ASCII whitespace, one of `()[]#`, or the end of the span.
Braces are ordinary bytes. `{}` is a two-byte symbol. `[0B]` is an empty chunk.

**Sigils.** At an element boundary, a byte from `!` through `~` excluding `()[]{}#` tags the element if immediately followed by `(` or `[` in the same span.
Thus `k()` is a tagged group and `k ()` starts with a symbol.
A group or framed chunk may carry one sigil, inside or outside its sized wrappers.
`k[7E][3B]fox` and `[8E]k[3B]fox` yield the same tagged chunk. Symbols cannot carry sigils.

**Whitespace and comments.** Between elements, skip space and bytes `0x09`–`0x0D`.
A `#` there starts a comment through LF or the end of the span.

## Examples

**Route configuration.** The path is one symbol. The reply includes its newline, parentheses, and literal `#`.

```text
r(
  path /well/{id}
  methods (GET HEAD)
  reply [END]Water level: low.
Check gauge #2 (north wall).END
) # end of route
```

**Sensor log.** Each sized span holds one record tagged `r`. The first sample is the three bytes `)#]`; the second is empty. The second span counts the sigil inside it.

```text
l(
  r[15E](17 [3B])#] ok)
  [18E]r(18 [0B] offline)
)
```
