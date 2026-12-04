// Package muhsexpr reads and writes documents made of nested groups and byte
// chunks. Applications choose how to represent numbers, text, and binary data.
//
// Use [NewCursor] for a single pass or [Parse] for a tree. Both return chunk
// slices backed by the input. Copy a chunk to retain it independently.
//
// Use [NewEncoder] to write to an [io.Writer]. Check [Encoder.Finish] after
// the last element, then flush any buffer supplied by the caller.
package muhsexpr
