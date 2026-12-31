#!/bin/sh
# Copyright (c) 2026 QuanuX
# SPDX-License-Identifier: AGPL-3.0-only
set -eu
umask 077
tool=$1
dir=$(mktemp -d)
trap 'rm -rf -- "$dir"' EXIT
printf 'symbol\treceived\tprice\texchange\r\n"X\tY"\t10.2\t99.10\t7\r\nX\t10.3\t0.01\t6\r\n' > "$dir/market.tsv"
ticks() {
    "$tool" ticks "$dir/market.tsv" --delimiter tab --null '\N' --skip symbol \
        --column price=value:scaled:2 --column exchange=exchange_ns:ns --column received=ingress_ns:us "$@"
}
ticks >"$dir/mapped"
printf '1,10200,7,9910\n2,10300,6,1\n' | cmp - "$dir/mapped"
if test "$#" = 2; then
    hive=$2
    "$hive" create "$dir/market.hive" 530 1 400
    "$hive" append "$dir/market.hive" 400 empty 37 "$dir/mapped"
    "$hive" verify "$dir/market.hive"
    "$hive" scan "$dir/market.hive" >"$dir/replay"
    cmp "$dir/replay" "$dir/mapped"
    echo 'Flatfile to native HiveDB tick round trip passed'
    exit 0
fi
ticks --first-seq 42 >"$dir/next"
printf '42,10200,7,9910\n43,10300,6,1\n' | cmp - "$dir/next"

reject() {
    if "$@" >"$dir/rejected" 2>"$dir/error"; then echo 'accepted invalid input' >&2; exit 1; fi
    test ! -s "$dir/rejected"
    grep -q '^hive-flatfile:' "$dir/error"
}
reject ticks --first-seq 0
reject ticks --table ticks
reject ticks --delimiter comma
reject ticks --skip symbol
reject "$tool" ticks "$dir/market.tsv" --delimiter tab --null NA --skip symbol \
    --column price=value:decimal --column exchange=exchange_ns:ns --column received=ingress_ns:us
grep -Fq 'integer ticks cannot preserve' "$dir/error"
for db in postgres duckdb; do
    "$tool" "$db" "$dir/market.tsv" --table quotes --delimiter tab --null NA \
        --skip symbol --skip exchange --skip received --column price=px:decimal > "$dir/exact"
    grep -Fq '"px" TEXT NOT NULL' "$dir/exact"
    grep -Fq "39392e3130" "$dir/exact"
done
printf 'bad\t10.4\t100.001\t8\n' >>"$dir/market.tsv"
reject ticks
grep -Fq 'line 4: value' "$dir/error"

printf 'ts,note\n1,"a,\nb"\n2,"b'\''c"\n' >"$dir/quotes.csv"
sql() {
    "$tool" postgres "$dir/quotes.csv" --delimiter comma --null NA --column ts=ts:ms "$@"
}
reject sql --table 't; DROP TABLE t' --column note=note:text
reject sql --table data --column 'note=note;foo:text'
reject sql --table data --column note=ts:text
reject sql --table data --column note=arrival_seq:text
reject sql --table data --column note=label:bogus
reject sql --table data --column 'note=label:scaled:3' --null ''
reject sql --table data
sql --table data --column note=label:text >"$dir/output.sql"
grep -Fq '"arrival_seq" NUMERIC(20,0) PRIMARY KEY' "$dir/output.sql"
grep -Fq "(2,4,2000000,convert_from(decode('622763','hex'),'UTF8'))" "$dir/output.sql"
printf '3,bad"quote\n' >>"$dir/quotes.csv"
reject sql --table data --column note=label:text
grep -Fq 'line 5:' "$dir/error"
echo 'Flatfile CLI mapping, validation, quoting and arrival order passed'
