#!/bin/sh
# Copyright (c) 2026 QuanuX
# SPDX-License-Identifier: AGPL-3.0-only
set -eu
umask 077
tool=$1
hive=$2
dir=$(mktemp -d)
trap 'rm -rf -- "$dir"' EXIT
store=$dir/quotes
"$hive" record-create "$store" 101 7 370
printf '%s\n' '100.005700' '100.005700031' '100.0057' '.000007' '+00100.0100' \
    '1.000100000000005678901234567890' '1.230E-015' '-0.000' > "$dir/prices"
awk 'BEGIN{printf "0.";for(i=0;i<4096;i++)printf "7";print "00"}' >> "$dir/prices"
awk 'BEGIN{print "px,instrument,receive,exchange"}
     {printf "\"%s\",XYZ,%d,%d\n",$0,1000+NR,999-NR}' "$dir/prices" > "$dir/feed"
send() {
    "$tool" records "$dir/feed" --store "$store" --file-id 370 --delimiter comma --null '\N' \
        --column receive=ingress_ns:ns --column 'exchange=exchange_ns:ns?' \
        --column 'px=price:decimal?' --column instrument=symbol:text "$@"
}
first() { send --parent empty --request-id 41 "$@"; }
reject() {
    if "$@" > "$dir/rejected" 2> "$dir/error"; then echo 'unexpected success' >&2; exit 1; fi
    test ! -s "$dir/rejected"
}
reject send --parent empty
reject send --request-id 41
reject first --first-seq 1
reject first --temporary
reject first --file-id 100
printf 'receive,px\n1,100.005700\n' > "$dir/projection"
reject "$tool" records "$dir/projection" --store "$store" --file-id 370 --parent empty --request-id 41 \
    --delimiter comma --null NA --column receive=ingress_ns:ns --column px=price:scaled:6
grep -q 'record fields require decimal or text' "$dir/error"
"$hive" record-verify "$store" | grep -q 'records=0 '
first > "$dir/commit"
first > "$dir/retry"
cmp "$dir/commit" "$dir/retry"
grep -q 'first_seq=1 last_seq=9 ' "$dir/commit"
root=$(sed -n 's/.* root=//p' "$dir/commit")
"$hive" record-verify "$store" > "$dir/before"
grep -q "records=9 generation=1 root=$root" "$dir/before"
i=0
while IFS= read -r price; do
    i=$((i+1))
    "$hive" record-read "$store" "$i" 1 > "$dir/read"
    printf '%s' "$price" | cmp - "$dir/read"
done < "$dir/prices"
test "$("$hive" record-read "$store" 1 2)" = XYZ
# Only the spelling changes. An identical request ID must not hide it.
sed '2s/100.005700/100.00570/' "$dir/feed" > "$dir/changed"
mv "$dir/changed" "$dir/feed"
reject first
grep -q 'changed record retry' "$dir/error"
reject send --parent empty --request-id 42
printf '1e+,XYZ,1010,990\n' >> "$dir/feed"
reject send --parent "$root" --request-id 42
grep -q 'line 11: price' "$dir/error"
"$hive" record-verify "$store" > "$dir/after"
cmp "$dir/before" "$dir/after"
printf 'px,instrument,receive,exchange\n\\N,"",1010,\\N\n100.00570,XYZ,1011,990\n' > "$dir/feed"
send --parent "$root" --request-id 42 > "$dir/next"
reject "$hive" record-read "$store" 10 1
"$hive" record-read "$store" 10 2 > "$dir/empty"
test ! -s "$dir/empty"
test "$("$hive" record-read "$store" 11 1)" = 100.00570
"$hive" record-verify "$store" | grep -q 'records=11 generation=2 '
echo 'Exact decimal record replay, null, empty, retry and conflict checks passed'
