#!/bin/sh
# Copyright (c) 2026 QuanuX
# SPDX-License-Identifier: AGPL-3.0-only
# Native database acceptance. Use a short absolute TMPDIR for the Unix socket.
set -eu
umask 077
test "$#" -eq 1 || { echo "Usage: $0 PATH_TO_HIVE_FLATFILE" >&2; exit 2; }
tool=$1
test -x "$tool" || { echo "Expected an executable converter" >&2; exit 2; }
for app in duckdb pg_ctl initdb psql; do command -v "$app" >/dev/null; done
dir=$(mktemp -d "${TMPDIR:-/tmp}/XXXXXX")
cluster=$dir/db
cleanup() {
    rc=$?
    trap - EXIT
    trap '' HUP INT TERM
    if test -f "$cluster/postmaster.pid"; then
        pg_ctl -D "$cluster" -s -w -t 30 -m fast stop || {
            echo "Failed to stop disposable PostgreSQL. Retained $dir." >&2
            exit 1
        }
    fi
    rm -rf -- "$dir"
    exit "$rc"
}
trap cleanup EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM
export LC_ALL=C HOME="$dir" TMPDIR="$dir"
export XDG_CONFIG_HOME="$dir" XDG_CACHE_HOME="$dir"
case "$dir" in
    /*) ;;
    *) echo "Choose an absolute TMPDIR for PostgreSQL." >&2; exit 2 ;;
esac
if test "${#dir}" -gt 88; then
    echo 'Choose a shorter TMPDIR for the Unix socket.' >&2
    exit 2
fi
# Keep client-specific connection variables and personal startup files out.
pg() {
    env -i PATH="$PATH" HOME="$dir" TMPDIR="$dir" LC_ALL=C PGCONNECT_TIMEOUT=5 \
        psql -XqAt -v ON_ERROR_STOP=1 -h "$dir" -p 5432 -U quote_test -d postgres "$@"
}
initdb -D "$cluster" --no-locale -E UTF8 -U quote_test \
    --auth-local=trust --auth-host=scram-sha-256 > "$dir/init.log"
socket_dir=$(printf '%s' "$dir" | sed "s/'/''/g")
cat >> "$cluster/postgresql.conf" <<EOF
listen_addresses = ''
unix_socket_directories = '$socket_dir'
unix_socket_permissions = 0700
port = 5432
EOF
pg_ctl -D "$cluster" -s -l "$dir/pg.log" -w -t 45 start || {
    tail -n 12 "$dir/pg.log" >&2
    exit 1
}
test "$(pg -c "SELECT (inet_server_addr() IS NULL AND current_setting('listen_addresses') = '')::int;")" = 1
duckdb --version
pg -c 'SHOW server_version;'

# The source oracle is made from the strings before any SQL or decimal parse.
# The first two fields differ only by trailing zeros. The second pair differs
# below IEEE 754 precision and the largest price exceeds any 64-bit integer.
{
    printf '%s\n' 100.000125 100.0001250000 8.123456789012345678901 8.123456789012345678902 \
        +00100.00012300 -0.0000 000.000 -0001.23450 00000000007 0 .005 1. -.25 +.0150 001.2300e-004 -0E+27 1e200000 \
        123456789012345678901234567890123456789.0000000000000000000010
    printf '0.%04094d70\n' 0
    printf '%s\n' '\N'
} > "$dir/source"
awk '{ printf "%d|%d|%s\n",NR,NR+1,($0=="\\N" ? "<NULL>" : $0) }' "$dir/source" > "$dir/expected"
for sep in comma tab; do
    case "$sep" in
        comma) delim=, ;;
        tab) delim=$(printf '\t') ;;
    esac
    printf 'ticker%sprice\r\n' "$delim" > "$dir/input"
    i=0
    while IFS= read -r value; do
        i=$((i + 1))
        if test "$value" = '\N' || test "$((i % 2))" = 0; then
            printf 'TEST%s%s\r\n' "$delim" "$value"
        else
            printf 'TEST%s"%s"\r\n' "$delim" "$value"
        fi
    done < "$dir/source" >> "$dir/input"
    table=prices_$sep
    for db in duckdb postgres; do
        "$tool" "$db" "$dir/input" --table "$table" --delimiter "$sep" --null '\N' \
            --skip ticker --column 'price=price:decimal?' > "$dir/load.sql"
        # Commit the script and use a second client to read persisted bytes.
        query="SELECT arrival_seq, source_line, coalesce(price, '<NULL>') FROM $table ORDER BY arrival_seq;"
        case "$db" in
            postgres)
                pg -f "$dir/load.sql" > "$dir/status"
                test "$(pg -c "SELECT pg_typeof(price) FROM $table LIMIT 1;")" = text
                pg -F '|' -c "$query" > "$dir/actual"
                ;;
            duckdb)
                duck() {
                    duckdb -init /dev/null -batch -bail -noheader -list "$dir/quotes.duckdb" "$@"
                }
                duck < "$dir/load.sql" > "$dir/status"
                test "$(duck -c "SELECT typeof(price) FROM $table LIMIT 1;")" = VARCHAR
                duck -c "$query" > "$dir/actual"
                ;;
        esac
        cmp "$dir/expected" "$dir/actual"
        echo "$db $sep: $i quotes and nulls survived commit and reopen byte for byte"
    done
done
# A malformed final row must fail before any executable SQL reaches stdout.
for db in postgres duckdb; do
    for invalid in '0.1.2' '1 2' '1e' '1e+' '.e2' '+' '.' ' 1' '1 ' '--9' NaN Infinity '1.00x' '"\N"' '""'; do
        printf 'price\n100.00005\n%s\n' "$invalid" > "$dir/bad"
        if "$tool" "$db" "$dir/bad" --table invalid_feed --delimiter comma --null '\N' \
                --column 'price=price:decimal?' > "$dir/rejected" 2> "$dir/error"; then
            echo "Unexpected success for $invalid" >&2
            exit 1
        fi
        test ! -s "$dir/rejected"
        grep -q 'line 3: price' "$dir/error"
    done
    echo "$db: rejected malformed inputs with no partial SQL"
done
