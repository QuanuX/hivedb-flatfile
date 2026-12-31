#!/bin/sh
# Copyright (c) 2026 QuanuX
# SPDX-License-Identifier: AGPL-3.0-only
set -eu
umask 077
tool=$1
target=$2
dir=$(mktemp -d)
trap 'rm -rf -- "$dir"' EXIT
cat > "$dir/input.csv" <<'ROWS'
ts,exchange,price,seq,message,empty,packet
1.001,900,10.05,18446744073709551615,"one,
two's ""quoted""",,00fF
1.002,800,-0.02,0,"\N",\N,""
1.003,790,0,1,"'); DROP TABLE ticks; --",x,\N
ROWS
"$tool" "$target" "$dir/input.csv" --table ticks --temporary --delimiter comma --null '\N' \
    --column ts=ingress_ns:us --column exchange=exchange_ns:ns --column price=value:scaled:2 \
    --column seq=counter:u64 --column 'message=note:text?' --column 'empty=optional:text?' \
    --column 'packet=payload:hex?' >"$dir/import.sql"
case "$target" in
    postgres) blob="decode('00ff','hex')" ;;
    duckdb) blob="unhex('00ff')" ;;
    *) exit 2 ;;
esac
cat >>"$dir/import.sql" <<EOSQL
SELECT CASE WHEN COUNT(*)=3 AND
  COUNT(*) FILTER (WHERE arrival_seq=1 AND source_line=2 AND ingress_ns=1001 AND exchange_ns=900
    AND value=1005 AND counter=18446744073709551615 AND note='one,' || chr(10) || 'two''s "quoted"'
    AND optional='' AND payload=$blob)=1 AND
  COUNT(*) FILTER (WHERE arrival_seq=2 AND source_line=4 AND ingress_ns=1002 AND exchange_ns=800
    AND value=-2 AND counter=0 AND note=chr(92) || 'N' AND optional IS NULL
    AND octet_length(payload)=0)=1 AND
  COUNT(*) FILTER (WHERE arrival_seq=3 AND source_line=5 AND ingress_ns=1003 AND exchange_ns=790
    AND value=0 AND counter=1 AND note=chr(39) || '); DROP TABLE ticks; --'
    AND optional='x' AND payload IS NULL)=1
  THEN 'roundtrip-ok' ELSE 'roundtrip-failed' END FROM ticks;
EOSQL
case "$target" in
    postgres) "${PSQL:-psql}" -XqAt -v ON_ERROR_STOP=1 -f "$dir/import.sql" >"$dir/result" ;;
    duckdb) "${DUCKDB:-duckdb}" -batch -bail -noheader -list :memory: <"$dir/import.sql" >"$dir/result" ;;
esac
grep -Fxq 'roundtrip-ok' "$dir/result"
echo "$target typed flat-file SQL round trip passed"
