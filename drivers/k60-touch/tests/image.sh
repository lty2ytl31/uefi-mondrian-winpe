#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# For a marked VM only. No PnP registration, device IDs or hardware paths.
set -euo pipefail
o=$(realpath "$1"); k=$(realpath "$2"); dst=$(realpath -m "$3"); lib=$(realpath "$4")
mkdir "$dst"
build(){
    local name=$1;shift
    lld-link /driver /subsystem:native,10.0 /machine:arm64 /entry:FxDriverEntry \
        /nodefaultlib /dynamicbase /nxcompat /release /timestamp:0 /opt:ref /opt:icf \
        "/out:$dst/$name.tmp" "/libpath:$lib" "/libpath:$o" \
        "$o"/{driver,protocol,power}.obj wdfdriverentry.lib wdfldr.lib ntoskrnl.lib \
        hal.lib bufferoverflowfastfailk.lib "$@"
    osslsigncode sign -certs "$k/test.pem" -key "$k/test.key" -h sha256 \
        -in "$dst/$name.tmp" -out "$dst/K60Vm$name.sys"
    osslsigncode verify -CAfile "$k/test.pem" -in "$dst/K60Vm$name.sys" >/dev/null
}
build Base
build Imp /section:.impcall,R
build Data /section:.data,RW
build All /tsaware:no /section:.impcall,R /section:.data,RW /section:INIT,ERD /filealign:4096
build Merge /merge:.impcall=.rdata
build NoTs /tsaware:no
build Align /filealign:4096
build Read /section:.text,ERP /section:.rdata,RP /section:.data,RWP \
     /section:.pdata,RP /section:.impcall,RD /section:INIT,ERD /tsaware:no
