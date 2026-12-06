package syntax

func Space(b byte) bool { return b == ' ' || (b >= '\t' && b <= '\r') }
func SymbolByte(b byte) bool {
	switch b {
	case '(', ')', '[', ']', '#':
		return false
	default:
		return !Space(b)
	}
}

// SigilByte reports whether b can prefix the encoding of a group or chunk.
func SigilByte(b byte) bool {
	return b >= '!' && b <= '~' && b != '{' && b != '}' && SymbolByte(b)
}
