#!/usr/bin/env bash
# Content and build gate for the paper. Exit 0 = pass.
set -u
cd "$(dirname "$0")"
UE_SPEC_TXT="${UE_SPEC_TXT:-$HOME/Downloads/UE-Specification-1.1.txt}"
rc=0
fail() { echo "FAIL $1: $2"; rc=1; }

check_build() {
	if ! make -s all >build.out 2>&1; then
		fail check_build "make failed (see paper/build.out)"
		return 1
	fi
}

check_undefined() {
	[ -f main.log ] || { fail check_undefined "no main.log"; return; }
	local u
	u=$(grep -E "(Reference|Citation).*undefined|There were undefined" main.log | sort -u)
	[ -z "$u" ] || fail check_undefined "$u"
}

check_forbidden() {
	local hits
	hits=$(grep -rInwE 'LA|LC|CUF|XGW|IDC 7|jumbo' main.tex macros.tex sections figs tables 2>/dev/null)
	[ -z "$hits" ] || fail check_forbidden "$hits"
}

check_spec_refs() {
	[ -f "$UE_SPEC_TXT" ] || { fail check_spec_refs "spec text not found: $UE_SPEC_TXT"; return; }
	local s
	for s in $(grep -rhoE '\\uespec\{[0-9.]+\}' main.tex sections figs tables 2>/dev/null |
		sed -E 's/.*\{([0-9.]+)\}/\1/' | sort -u); do
		grep -qE "^\f?${s//./\\.} " "$UE_SPEC_TXT" || fail check_spec_refs "UE 1.1 §$s not a spec heading"
	done
}

check_bib_verified() {
	awk '
		/^@[a-zA-Z]+\{/ { if (key != "" && !ok) print key; key=$0; ok=0; next }
		/^[ \t]*verified[ \t]*=/ { ok=1 }
		END { if (key != "" && !ok) print key }
	' refs.bib >bib.unverified
	[ ! -s bib.unverified ] || fail check_bib_verified "$(tr '\n' ' ' <bib.unverified)"
	rm -f bib.unverified
}

check_ascii_names() {
	local bad
	bad=$(find . -name '*[! -~]*' -not -path './arxiv-build/*')
	[ -z "$bad" ] || fail check_ascii_names "$bad"
}

if check_build; then
	check_undefined
fi
check_forbidden
check_spec_refs
check_bib_verified
check_ascii_names
n=$(grep -rhoE '\\pending(fig)?\{' main.tex sections figs tables 2>/dev/null | wc -l | tr -d ' ')
echo "PENDING: $n"
exit $rc
