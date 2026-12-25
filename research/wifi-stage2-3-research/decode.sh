set -eo pipefail
source ../env.sh
llvm-objdump -d --no-show-raw-insn "$sys" |awk '/^14[0-9a-f]+:/ {sub(/ +\/\/.*/,"");sub(/ <.*/,""); print substr($0,4)}' > tmp/dis
