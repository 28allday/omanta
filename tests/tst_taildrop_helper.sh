#!/bin/sh
set -eu
helper=$1
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT HUP INT TERM
export OMANTA_HELPER_TEST_DIR="$scratch"
cat > "$scratch/tailscale" <<'MOCK'
#!/bin/sh
if [ "$1 $2 $3" = "file cp --targets" ]; then
    [ -e "$OMANTA_HELPER_TEST_DIR/down" ] && { echo "Tailscale is stopped."; exit 1; }
    [ -e "$OMANTA_HELPER_TEST_DIR/alone" ] && { printf '100.64.0.9\tasleep\toffline; last seen 2h ago\n'; exit 0; }
    printf '100.64.0.1\tstudio\n100.64.0.2\tasleep\toffline; last seen 2h ago\n100.64.0.3\tAttic\n'
    exit 0
fi
[ -e "$OMANTA_HELPER_TEST_DIR/refuse" ] && { echo "no such peer" >&2; exit 1; }
: > "$OMANTA_HELPER_TEST_DIR/args"
for arg in "$@"; do printf '%s\n' "$arg" >> "$OMANTA_HELPER_TEST_DIR/args"; done
MOCK
cat > "$scratch/gum" <<'MOCK'
#!/bin/sh
cat > "$OMANTA_HELPER_TEST_DIR/offered"
printf '%s\n' "$*" > "$OMANTA_HELPER_TEST_DIR/gum-args"
[ -e "$OMANTA_HELPER_TEST_DIR/escape" ] && exit 130
cat "$OMANTA_HELPER_TEST_DIR/pick"
MOCK
chmod +x "$scratch/tailscale" "$scratch/gum"
export PATH="$scratch:$PATH"

# Only machines that are online are offered, by name; the chosen one gets
# every file in one send, awkward names whole, after a `--`.
echo studio > "$scratch/pick"
sh "$helper" '/tmp/ordinary file.txt' '/tmp/a "quoted" name' '/tmp/-dash' >/dev/null
printf '%s\n' Attic studio > "$scratch/expected"
cmp "$scratch/offered" "$scratch/expected"
grep -q '3 files' "$scratch/gum-args"
printf '%s\n' file cp -- '/tmp/ordinary file.txt' '/tmp/a "quoted" name' '/tmp/-dash' 'studio:' \
    > "$scratch/expected"
cmp "$scratch/args" "$scratch/expected"

# One file is named in the question.
sh "$helper" '/tmp/report.pdf' >/dev/null
grep -q 'report.pdf' "$scratch/gum-args"

# No selection is a usage error and asks nothing.
rm "$scratch/args" "$scratch/offered"
status=0
sh "$helper" 2>/dev/null || status=$?
[ "$status" -eq 2 ]
[ ! -e "$scratch/offered" ]

# Leaving the list sends nothing.
: > "$scratch/escape"
status=0
sh "$helper" '/tmp/report.pdf' >/dev/null 2>&1 || status=$?
[ "$status" -eq 130 ]
[ ! -e "$scratch/args" ]
rm "$scratch/escape"

# A name that was never offered is not sent to.
echo 'studio: --evil' > "$scratch/pick"
status=0
sh "$helper" '/tmp/report.pdf' >/dev/null 2>&1 || status=$?
[ "$status" -eq 1 ]
[ ! -e "$scratch/args" ]
echo studio > "$scratch/pick"

# A send tailscale refuses fails, in tailscale's words.
: > "$scratch/refuse"
status=0
sh "$helper" '/tmp/report.pdf' >/dev/null 2>"$scratch/err" || status=$?
[ "$status" -eq 1 ]
grep -q 'no such peer' "$scratch/err"
rm "$scratch/refuse"

# Nobody online, or Tailscale stopped: said plainly, nothing asked.
rm -f "$scratch/offered"
: > "$scratch/alone"
status=0
sh "$helper" '/tmp/report.pdf' 2>"$scratch/err" || status=$?
[ "$status" -eq 1 ]
grep -q 'online' "$scratch/err"
rm "$scratch/alone"
: > "$scratch/down"
status=0
sh "$helper" '/tmp/report.pdf' 2>"$scratch/err" || status=$?
[ "$status" -eq 1 ]
grep -q 'stopped' "$scratch/err"
[ ! -e "$scratch/offered" ]
