package syntax

func Space(b byte) bool { return b == ' ' || (b >= '\t' && b <= '\r') }
func SymbolByte(b byte) bool {
	switch b {
	case '(', ')', '[', ']', '{', '}', '#':
		return false
	default:
		return !Space(b)
	}
}
