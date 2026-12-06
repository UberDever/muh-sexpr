# muh-sexpr format

### 1. Data model

A document is a sequence of **elements**.

An element is exactly one of:

* a **group**
* a **byte chunk**

The format is purely structural. Any higher-level meaning is external.

---

### 2. Encoding rules

Document encoding may be any encoding that preserves ASCII bytes. UTF-8 is recommended.

A bracket header extends to the first `]`. Its contents must be nonempty and
contain no ASCII whitespace. One or more ASCII decimal digits followed by a
single uppercase `B` or `E` form a sized header. Every other valid header
specifies a sentinel, including `[123]`, `[9x]`, and `[9xB]`.

All numeric sizes are measured in **encoded bytes**.

---

### 3. Elements

#### 3.1 General group

```text
(
    ...
)
```

Contains child elements until the first unmatched `)` at same nesting level.

`(` and `)` are not part of the group contents.

Example:

```text
(
    key1
    value
)
```

---

#### 3.2 Sized element

```text
[nE]encoded-payload
```

`n` is the number of payload bytes immediately following the header.
The span must contain exactly one complete element. Whitespace and comments
around that element count toward `n`. The wrapper preserves the element’s type
and adds no level of nesting. A cursor can skip the declared span without
examining its contents. Only parsing the span validates the enclosed element.

Example:

```text
[10E][6B]Hello!
```

---

#### 3.3 Sized byte chunk

```text
[nB]payload
```

`n` is the number of payload bytes immediately following the header.

Example:

```text
[6B]Hello!
```

#### 3.4 Sentinel byte chunk

```text
[S]payloadS
```

`S` follows the sentinel header rules above and may contain non-ASCII bytes.
For example, `[123]fox123` yields the three bytes `fox`, and `["]two words"`
uses a double quote as its sentinel.

Payload continues until the first exact occurrence of `S`. That closing sentinel is not part of the payload.

Example:

```text
[EOF]
hello
world
EOF
```

#### 3.5 Symbol

A symbol is a nonempty string written without delimiters. It may contain any
byte permitted in a string except ASCII whitespace and the bytes `(`, `)`,
`[`, `]`, and `#`. Consecutive permitted bytes form one symbol within the
current sized element or document. Both braces are ordinary symbol bytes.
For example,
`{fox}` is a five-byte symbol, and `{}` is a two-byte symbol.

Symbols, sized byte chunks, and sentinel byte chunks all yield byte chunks.
For example, `fox`, `[3B]fox`, and `[END]foxEND` have the same three payload
bytes. A framed chunk can be empty, as in `[0B]` or `[END]END`.

#### 3.6 Sigils

A sigil is an optional one-byte tag on a group or chunk. It may appear
immediately before the element or before any `[nE]` wrapper enclosing that
element. Each resulting node may carry at most one sigil. A symbol always decodes to an untagged byte chunk.

At the start of an element, a byte from `!` through `~` (ASCII), excluding
`()[]{}#`, is a sigil if the next byte is `(` or `[` within the same span.
Thus `k()` is a group tagged `k`, while `k ()` is the symbol `k` followed by
an untagged group. In `key()`, the entire word is one symbol. In `{()`, the
brace is a symbol followed by an untagged group.

* `k[3B]fox` and `k[END]foxEND` yield the same tagged chunk.
* `k[7E][3B]fox` and `[8E]k[3B]fox` also yield that chunk. Each length
  counts exactly the bytes after its own header.
* `g(k[3B]fox)` tags two separate nodes. `g[8E]k[3B]fox` is invalid because
  both sigils would tag the same node. `k[3E]fox` is invalid because the
  enclosed element is a symbol.

---

### 4. Whitespace and comments

ASCII whitespace is ignored between elements. Inside a sized element it counts toward the declared length. Whitespace inside a byte chunk is payload.

A comment starts with `#` and continues until LF or CRLF. Comments are recognized only between complete elements.

Note that any `#` inside payload or header is not part of the comment.

---

### 5. Example

```text
# top-level sequence
[6B]Hello!
(
    key1
    value
    [EOF]
line 1
line 2
EOF
    [9E][5B]bytes
)
```

This encodes:

* one sized byte chunk: `Hello!`
* one general group containing:

  * `key1`
  * `value`
  * one sentinel byte chunk with `\nline 1\nline 2\n`
  * one sized element containing one sized chunk `bytes`

More sophisticated example:

```text
# manifest
(
    manifest
    (version u32/le [4B]....)
    [655E](
        app
        (name utf8 [17B]Acme Payments API)
        (entrypoint utf8 /app/bin/server)
        (
            args
            (utf8 --listen=0.0.0.0)
            (utf8 --log-level=info)
            (utf8 --workers=4)
        )
        (
            env
            (pair (key utf8 APP_ENV) (value utf8 production))
            (pair (key utf8 DATABASE_URL) (value utf8
                postgres://app@db.internal:5432/payments))
            (pair (key utf8 REDIS_URL) (value utf8
                redis://cache.internal:6379/0))
        )
        (ports (u16/le [2B]..) (u16/le [2B]..))
        (features (metrics bool true) (debug bool false)))# <-- sized element ends here
    (
        assets
        (banner.txt bytes [BANNER]
Acme Payments API
build: 2026-04-11
region: eu-west
BANNER
        )
        (icon.mime utf8 image/svg+xml)
        (icon.data bytes [SVG]
<svg viewBox="0 0 16 16" xmlns="http://www.w3.org/2000/svg">
  <rect x="1" y="1" width="14" height="14"/>
</svg>
SVG
        )
    )
    (
        healthcheck
        (kind utf8 http)
        (interval_sec u32/le [4B]....)
        (timeout_sec u32/le [4B]....)
    )
    (
        important-functions
        [23B]int foo() { return 0; }
    )
)
```
