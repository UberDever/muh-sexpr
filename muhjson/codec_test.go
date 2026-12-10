package muhjson

import (
	"encoding/json"
	"reflect"
	"strings"
	"testing"
)

func TestMapping(t *testing.T) {
	for wire, want := range map[string]any{
		"a(42 true false null)":              []any{"42", "true", "false", "null"},
		"a(:1.00e+40 :true :false :null)":    []any{json.Number("1.00e+40"), true, false, nil},
		"a([5B]:true [5B]:null [END]:42END)": []any{":true", ":null", ":42"},
		`["]:42"`:                            ":42",
		"a(s[5B]:true q[5B]:null)":           []any{":true", ":null"},
		"o(k[3B]:42 :true)":                  map[string]any{":42": true},
		"a(:null {:null})":                   []any{nil, ":null"},
		"o(:null :42 :false true)":           map[string]any{":null": json.Number("42"), ":false": "true"},
		"o([0B][0B]a :false a :true)":        map[string]any{"": "", "a": true},
		"a(a()o())":                          []any{[]any{}, map[string]any{}},
	} {
		got, err := Unmarshal([]byte(wire))
		if err != nil || !reflect.DeepEqual(got, want) {
			t.Fatalf("%q: %#v, %v", wire, got, err)
		}
	}
	for _, wire := range []string{"", ":", ":NaN", ":01", ":1.", ":yes", "::true", "::", "a(:1 2", "true false", "()", "({})", "q()", "o(x)", "o(a() 1)", "{\xff}", "o({\xff} 42)"} {
		if _, err := Unmarshal([]byte(wire)); err == nil {
			t.Errorf("accepted %q", wire)
		}
	}
	for _, v := range []any{json.Number(""), json.Number("true"), "\xff", map[string]any{"\xff": nil}} {
		if _, err := Marshal(v); err == nil {
			t.Errorf("accepted %#v", v)
		}
	}
}

func TestEncoding(t *testing.T) {
	longNumber := strings.Repeat("9", 100)
	for _, tc := range []struct {
		value any
		wire  string
	}{
		{map[string]any{"k": "value", "n": json.Number("123")}, "o(k value n :123)"},
		{[]any{nil, true, false, json.Number("1.20e+3"), "", "雪"}, "a(:null :true :false :1.20e+3 [0B]雪)"},
		{map[string]any{"": "a#b", "two words": ":"}, "o([0B][3B]a#b [9B]two words [1B]:)"},
		{map[string]any{"o": map[string]any{}, "s": "two words"}, "o(o o()s [9B]two words)"},
		{[]any{"a", []any{}, json.Number("0"), map[string]any{}}, "a(a a():0 o())"},
		{strings.Repeat("x", 64), strings.Repeat("x", 64)},
		{strings.Repeat("x", 65), "[65B]" + strings.Repeat("x", 65)},
		{json.Number(longNumber), ":" + longNumber},
		{":true", "[5B]:true"},
		{"雪 雪", "[7B]雪 雪"},
		{map[string]any{":true": "null"}, "o(:true null)"},
	} {
		data, err := Marshal(tc.value)
		if err != nil || string(data) != tc.wire {
			t.Fatalf("Marshal(%v) = %q, %v; want %q", tc.value, data, err, tc.wire)
		}
		got, err := Unmarshal(data)
		if err != nil || !reflect.DeepEqual(got, tc.value) {
			t.Fatalf("Unmarshal(%q) = %#v, %v", data, got, err)
		}
	}
}
