#!/usr/bin/env bash
# Self-contained acceptance for the pure-C Lattice interpreter and app.
# This is a development harness only; the interpreter never loads this script.
set -u

HERE="$(cd "$(dirname "$0")" && pwd)"
COMP="$(cd "$HERE/.." && pwd)"
ROOT="$(cd "$COMP/../.." && pwd)"
cd "$COMP" || exit 1

PASS=0
FAIL=0
TMP="$(mktemp -d "${TMPDIR:-/tmp}/lattice-c-test.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT INT TERM

check() {
  if [ "$2" = "$3" ]; then
    PASS=$((PASS + 1)); printf 'PASS  %s\n' "$1"
  else
    FAIL=$((FAIL + 1)); printf 'FAIL  %s\n      verwacht: %s\n      kreeg:    %s\n' "$1" "$2" "$3"
  fi
}

check_has() { if grep -Fq -- "$2" "$3"; then check "$1" yes yes; else check "$1" yes no; fi; }
check_lacks() { if grep -Fq -- "$2" "$3"; then check "$1" no yes; else check "$1" no no; fi; }

expect_error() {
  local name="$1" line="$2" message="$3" source="$4" code
  ./lattice-c eval "$source" >"$TMP/out" 2>"$TMP/err"
  code=$?
  check "$name exit" 1 "$code"
  check "$name bericht" "Lattice-fout [regel $line]: $message" "$(cat "$TMP/err")"
}

# --------------------------------------------------------------------------
# Build and application bundle
# --------------------------------------------------------------------------
make >"$TMP/build.log" 2>&1
check "make succeeds" 0 "$?"
check "make is warning-free" no "$(grep -Fq 'warning:' "$TMP/build.log" && echo yes || echo no)"
check "CLI exists" yes "$([ -x ./lattice-c ] && echo yes || echo no)"
check "app executable exists" yes "$([ -x './Lattice-C.app/Contents/MacOS/LatticeC' ] && echo yes || echo no)"
plutil -lint Lattice-C.app/Contents/Info.plist >/dev/null 2>&1
check "app Info.plist is valid" 0 "$?"
codesign --verify Lattice-C.app >/dev/null 2>&1
check "app code signature verifies" 0 "$?"
check_has "bundle executable is declared" '<string>LatticeC</string>' Lattice-C.app/Contents/Info.plist
app_files="$(find Lattice-C.app -type f -not -name '._*' | sort | tr '\n' ' ')"
check "app bundle only has native runtime files" yes \
  "$(printf '%s' "$app_files" | grep -Eq '\.(sh|js|html|py|rb|pl)$' && echo no || echo yes)"
check "no HTML/JS/CSS host files in the interpreter project" no \
  "$(find . -type f \( -name '*.html' -o -name '*.js' -o -name '*.css' \) | grep -q . && echo yes || echo no)"
check "no process-spawning runtime calls in C sources" no \
  "$(grep -Eq '(^|[^A-Za-z_])(system|popen|exec[lv]p?)[[:space:]]*\(' src/*.c && echo yes || echo no)"
./lattice-c --help >"$TMP/help"
check "--help exits 0" 0 "$?"
check_has "--help explains REPL" 'REPL' "$TMP/help"
check_has "--help says no host script needed" 'geen hostbestand of hostscript' "$TMP/help"
./lattice-c --version >"$TMP/version"
check "--version exits 0" 0 "$?"
check_has "--version names the C implementation" 'C11' "$TMP/version"
check "five embedded examples" 5 "$(./lattice-c examples | grep -Ec '^  [1-5]  .*\.lat$')"

# The native app checks real target/action delivery, the core run and both
# NSTextView results.  It exits immediately; a normal double-click does not.
LATTICE_C_SMOKE=1 ./Lattice-C.app/Contents/MacOS/LatticeC >"$TMP/app-smoke" 2>"$TMP/app-smoke.err"
check "native app smoke exits 0" 0 "$?"
check_has "native app smoke: all button paths work" 'default=ok run=ok next=ok help=ok clear=ok' "$TMP/app-smoke"
check "native app smoke wrote no stderr" "" "$(cat "$TMP/app-smoke.err")"

# --------------------------------------------------------------------------
# The five embedded examples (no source file is read by the executable)
# --------------------------------------------------------------------------
out="$(./lattice-c example 1)"
check "example 1 first and last line" "2 8 9|oplossingen=28" \
  "$(printf '%s\n' "$out" | sed -n '1p;$p' | tr '\n' '|' | sed 's/|$//')"
out="$(./lattice-c example 2)"
check "example 2 first and last line" "noord=1 midden=2 zuid=3|kleuringen=6" \
  "$(printf '%s\n' "$out" | sed -n '1p;$p' | tr '\n' '|' | sed 's/|$//')"
out="$(./lattice-c example 3)"
check "example 3 mini sudoku" "1 2 3 4
3 4 1 2
2 1 4 3
4 3 2 1
puzzels=1" "$out"
out="$(./lattice-c example 4)"
check "example 4 first and last line" "1+5+9 = 15|drietallen=8" \
  "$(printf '%s\n' "$out" | sed -n '1p;$p' | tr '\n' '|' | sed 's/|$//')"
out="$(cd "$ROOT" && "$COMP/lattice-c" run 示例/taalrondleiding.lat)"
check "language tour via run" "hallo lattice
5! = 120
som_even(10) = 30
lus=5
bestand=Lattice leest tekst uit een bestand." "$out"

# --------------------------------------------------------------------------
# Imperative core, functions, scopes, truth values, precedence
# --------------------------------------------------------------------------
out="$(./lattice-c eval 'stel x = 0
zolang x < 5 { x = x + 1 }
toon "x=" + tekst(x)')"
check "mutable variable + while" "x=5" "$out"

out="$(./lattice-c eval 'functie even(n) { als n == 0 { geef waar } anders { geef oneven(n - 1) } }
functie oneven(n) { als n == 0 { geef onwaar } anders { geef even(n - 1) } }
toon tekst(even(10)) + "/" + tekst(oneven(7))')"
check "mutual recursion through forward references" "waar/waar" "$out"

out="$(./lattice-c eval 'stel n = 4
als n < 2 { toon "klein" } anders als n == 4 { toon "vier" } anders { toon "groot" }')"
check "if / else-if / else" "vier" "$out"

out="$(./lattice-c eval 'functie groet(naam) { toon "hoi " + naam
geef 0 }
groet("lattice")
toon tekst(groet("c"))')"
check "function call as statement and return 0" "hoi lattice
hoi c
0" "$out"

out="$(./lattice-c eval 'toon tekst(1 + 2 * 3) + "/" + tekst((1 + 2) * 3)
toon tekst(waar of onwaar en onwaar) + "/" + tekst(niet 1 == 2)
toon "a" + waar + onwaar')"
check "precedence, short circuit and dynamic concatenation" "7/9
waar/waar
awaaronwaar" "$out"

out="$(./lattice-c eval 'stel x = 1
als waar { stel y = 2
toon tekst(x + y) }
toon "x=" + tekst(x)')"
check "block scope and outer variable reads" "3
x=1" "$out"

out="$(./lattice-c eval 'alle_verschillend(1, 2, 3)
toon "ok"')"
check "bare user/builtin call statement" "ok" "$out"

out="$(./lattice-c eval 'functie f(x) { toon "f=" + tekst(x)
geef x }
toon tekst(f(3))')"
check "function prints and returns" "f=3
3" "$out"

# --------------------------------------------------------------------------
# Constraint models, search snapshots, builtins, Unicode
# --------------------------------------------------------------------------
out="$(./lattice-c eval 'domein d = 1..4
variabele a in d
variabele b in d
beperking alle_verschillend(a, b)
beperking som(a, b) == 5
beperking a < b
oplossen { toon tekst(a) + "," + tekst(b) }')"
check "constraints, som and all-different" "1,4
2,3" "$out"

out="$(./lattice-c eval 'domein d = {3, 1, 2, 1}
variabele a in d
oplossen { toon tekst(a) }')"
check "set domain sorted and deduplicated" "1
2
3" "$out"

out="$(./lattice-c eval 'domein d = 1..2
variabele a in d
oplossen {
  toon "nummer=" + tekst(nummer) + " aantal=" + tekst(aantal) + " oplossingen=" + tekst(oplossingen)
}
toon "na=" + tekst(aantal) + "/" + tekst(oplossingen)')"
check "nummer/aantal inside solve and aantal after solve" "nummer=1 aantal=1 oplossingen=1
nummer=2 aantal=2 oplossingen=2
na=2/2" "$out"

out="$(./lattice-c eval 'domein d = 1..2
variabele a in d
stel totaal = 0
oplossen { toon tekst(nummer) + "/" + tekst(a) }')"
check "solve body sees its solution sequence" "1/1
2/2" "$out"

out="$(./lattice-c eval 'domein d = 2..3
variabele a in d
oplossen { toon "eerste=" + tekst(a) }
toon "aantal=" + tekst(aantal)')"
check "two separate solve blocks" "eerste=2
eerste=3
aantal=2" "$out"

out="$(./lattice-c eval 'domein één = 1..2
variabele café in één
beperking café >= 1
oplossen { toon "café=" + tekst(café) }
toon "oplossingen=" + tekst(oplossingen)')"
check "Unicode identifiers" "café=1
café=2
oplossingen=2" "$out"

printf 'domein d = 1..1\nvariabele cafe\xcc\x81 in d\nbeperking cafe\xcc\x81 == 1\noplossen { toon "ok" }\n' >"$TMP/combining.lat"
out="$(./lattice-c run "$TMP/combining.lat")"
check "combining-mark identifier" "ok" "$out"

out="$(./lattice-c eval 'functie klein(x) { als x < 3 { geef waar } anders { geef onwaar } }
domein d = 1..4
variabele a in d
beperking klein(a)
oplossen { toon tekst(a) }')"
check "user function and control flow inside a constraint" "1
2" "$out"

# --------------------------------------------------------------------------
# File input and language errors
# --------------------------------------------------------------------------
printf 'regel-een\nregel-twee' >"$TMP/lees.txt"
out="$(./lattice-c eval "laat inhoud = lees(\"$TMP/lees.txt\")
toon inhoud")"
check "lees reads a UTF-8 file" "regel-een
regel-twee" "$out"

./lattice-c eval 'toon lees("'"$TMP"'/ontbreekt.txt")' >"$TMP/out" 2>"$TMP/err"
check "missing file exits 1" 1 "$?"
check_has "missing file reports kan bestand" 'kan bestand' "$TMP/err"

expect_error "immutable binding" 2 "kan 'x' niet toewijzen; het is een onveranderlijke binding (gebruik 'stel')" 'laat x = 1
x = 2
toon tekst(x)'
expect_error "geef outside function" 1 "'geef' is alleen toegestaan binnen een functie" 'geef 1'
expect_error "function arity" 4 "functie 'dubbel' verwacht 1 argumenten, maar kreeg 2" 'functie dubbel(x) {
  geef x * 2
}
toon tekst(dubbel(1, 2))'
expect_error "function without geef" 4 "functie 'zonder' eindigde zonder 'geef'" 'functie zonder() {
  toon "x"
}
zonder()'
expect_error "recursion limit" 2 "recursielimiet overschreden (1000 aanroepen)" 'functie diep(n) {
  geef diep(n + 1)
}
toon tekst(diep(0))'
expect_error "loop limit" 2 "luslimiet overschreden (1000000 herhalingen)" 'stel i = 0
zolang waar {
  i = i + 1
}'
expect_error "undefined constraint variable" 3 "onbekende variabele 'b'" 'domein d = 1..3
variabele a in d
beperking b == 1
oplossen { toon tekst(a) }'
expect_error "empty domain" 1 "domein 'd' is leeg" 'domein d = 5..1
variabele a in d
oplossen { toon tekst(a) }'
expect_error "non-boolean constraint" 3 "beperking moet booleaans zijn, maar deze expressie is een geheel getal" 'domein d = 1..3
variabele a in d
beperking a + 1
oplossen { toon tekst(a) }'
expect_error "division by zero in constraint" 3 "deling door nul" 'domein d = 1..3
variabele a in d
beperking 10 / (a - a) == 0
oplossen { toon tekst(a) }'
expect_error "duplicate variable" 4 "variabele 'a' is al gedeclareerd" 'domein d = 1..3
variabele a in d
variabele b in d
variabele a in d
oplossen { toon tekst(a) }'
expect_error "undefined domain" 2 "onbekend domein 'missing'" 'domein d = 1..3
variabele a in missing
oplossen { toon tekst(a) }'
expect_error "unknown function" 3 "onbekende functie 'product'; beschikbaar zijn alle_verschillend, som, tekst en lees" 'domein d = 1..3
variabele a in d
beperking product(a, a) == 4
oplossen { toon tekst(a) }'
expect_error "nested solve" 4 "oplosblokken kunnen niet worden genest" 'domein d = 1..2
variabele a in d
oplossen {
  oplossen { toon tekst(a) }
}'
expect_error "old English keyword is not syntax" 1 "verwacht '=' of '(' na 'domain'; een losse expressie is geen instructie (top-level verwacht 'domein', 'variabele', 'beperking' of 'functie')" 'domain d = 1..2
var a in d
solve { print str(a) }'

./lattice-c eval 'domein groot = 1..2000
variabele a in groot
variabele b in groot
variabele c in groot
variabele d in groot
variabele e in groot
oplossen { }' >"$TMP/out" 2>"$TMP/err"
check "search limit exits 1" 1 "$?"
check_has "search limit message" 'zoeklimiet overschreden (10000000 toewijzingen onderzocht)' "$TMP/err"

# --------------------------------------------------------------------------
# CLI stdin and REPL interaction
# --------------------------------------------------------------------------
out="$(printf 'toon 2 + 2\n' | ./lattice-c)"
check "bare lattice-c reads piped stdin as one program" "4" "$out"

out="$(printf 'toon 1 + 2\n\n.help\n.example 1\n.clear\ntoon 9\n\n.quit\n' | ./lattice-c repl)"
check "REPL blank-line submission" yes "$(printf '%s\n' "$out" | grep -q '^3$' && echo yes || echo no)"
check "REPL .help" yes "$(printf '%s\n' "$out" | grep -Fq 'SYNTAX REFERENCE' && echo yes || echo no)"
check "REPL .example" yes "$(printf '%s\n' "$out" | grep -Fq '2 8 9' && echo yes || echo no)"
check "REPL .clear then next submission" yes "$(printf '%s\n' "$out" | grep -q '^9$' && echo yes || echo no)"

out="$(printf 'stel i = 0\nstel s = 0\nzolang i < 4 {\ni = i + 1\ns = s + i\n}\ntoon tekst(s)\n\n.quit\n' | ./lattice-c repl)"
check "REPL keeps multi-line braces together" "10" "$(printf '%s\n' "$out" | tail -n 1)"

out="$(printf 'toon 1 +\n2\n\n.quit\n' | ./lattice-c repl)"
check "REPL waits until blank line, not every balanced brace" "3" "$(printf '%s\n' "$out" | tail -n 1)"

out="$(printf 'toon 8\n.run\n.quit\n' | ./lattice-c repl)"
check "REPL .run command" yes "$(printf '%s\n' "$out" | grep -q '^8$' && echo yes || echo no)"

printf 'domein d = 1..2\n' >"$TMP/bestand.lat"
out="$(./lattice-c run "$TMP/bestand.lat")"
check "run accepts a file without solve statements" "" "$out"
./lattice-c run "$TMP/nonexistent.lat" >"$TMP/out" 2>"$TMP/err"
check "run missing file exits 1" 1 "$?"
check_has "run missing file message" 'kan' "$TMP/err"

echo "----"
echo "$PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
