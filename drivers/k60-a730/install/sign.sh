#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Private host-only test identity. Never place the key in package/ or git.
set -euo pipefail
umask 077
work=$(realpath "${1:?usage: bash install/sign.sh WORK}")
cd "$(dirname "$0")"
j="$work/pe-install"
out="$j/package"
key="$j/keys/test.key"
pem="$j/keys/test.pem"
mkdir -p "$j/keys"
chmod 700 "$j/keys"
if [[ ! -e $key && ! -e $pem ]]; then
    openssl req -x509 -newkey rsa:3072 -nodes -sha256 -days 730 -subj '/CN=K60 Local Driver Test Only' \
        -addext 'basicConstraints=critical,CA:FALSE' -addext 'extendedKeyUsage=codeSigning' \
        -addext 'keyUsage=critical,digitalSignature' -keyout "$key" -out "$pem" 2>"$j/logs/keygen.log"
fi
[[ -s $key && -s $pem ]]
chmod 600 "$key"
openssl x509 -in "$pem" -outform DER -out "$out/K60Test.cer"
sign_file() {
    local input=$1 final=$2
    rm -f "$final.new"
    osslsigncode sign -certs "$pem" -key "$key" -h sha256 -in "$input" -out "$final.new"
    osslsigncode verify -CAfile "$pem" -in "$final.new"
    mv "$final.new" "$final"
}
sign_file "$j/build/driver.sys" "$out/K60A730.sys"
sign_file "$j/build/board.sys" "$out/K60Board.sys"
python3 catalog.py "$out" "$j/build/unsigned.cat"
sign_file "$j/build/unsigned.cat" "$out/K60A730.cat"
osslsigncode verify -CAfile "$pem" -catalog "$out/K60A730.cat" -in "$out/K60A730.sys"
osslsigncode verify -CAfile "$pem" -catalog "$out/K60A730.cat" -in "$out/K60Board.sys"
(cd "$out"; sha256sum K60A730.{inf,sys,cat} K60Board.sys K60Test.cer) > "$j/checks/driver.sha256"
