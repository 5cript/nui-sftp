#!/bin/bash
# Becomes the QEMU process of one throwaway VM: the image is only read, everything the guest writes is gone at the end.
# The ports of the guest are on ADDRESS, one of 127.0.0.0/10, so runs with different addresses do not meet. The sites
# after the first are on addresses made from it, see site_address in lib.sh.
# Ends with status 2 when this machine lacks something, an image for example.
#
#   start-vm.sh ADDRESS [--child-of PID]
#
# --child-of   does nothing when PID is not its parent, for a parent that died before it could take the VM with it
#
# On every address: 10021 FTP, 10990 implicit TLS, 20000-20099 passive data connections
# On ADDRESS alone: 10022 ssh, 12100-12115 for sites made by hand (2100-2115)
set -Eeuo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/lib.sh"

address="${1:?usage: start-vm.sh ADDRESS [--child-of PID]}"
[[ "${2:-}" != --child-of || "${PPID}" == "${3:-}" ]] || fail "the process that wanted the VM is gone"
require_commands qemu-system-x86_64
require_image

forwards=""
forward() { forwards+=",hostfwd=tcp:$1:$3-$2:$4"; }
forward "${address}" 10.0.2.15 10022 22
for ((port = 2100; port <= 2115; ++port)); do forward "${address}" 10.0.2.15 "1${port}" "${port}"; done
for site in "${!SITES[@]}"; do
    hostAddress="$(site_address "${address}" "${site}")"
    guestAddress="10.0.2.$((15 + site))"
    forward "${hostAddress}" "${guestAddress}" 10021 21
    forward "${hostAddress}" "${guestAddress}" 10990 990
    for ((port = 20000; port <= 20099; ++port)); do forward "${hostAddress}" "${guestAddress}" "${port}" "${port}"; done
done

# For what the guest writes. QEMU deletes its file there right after opening it, one killed in between leaves it.
export TMPDIR="${VM_DIRECTORY}/writes"
mkdir -p "${TMPDIR}"
find "${TMPDIR}" -name 'vl.*' -mmin +1 -delete || true

# restrict: the guest reaches neither the internet nor the host's network, only the forwarded ports work.
machine_arguments "${MEMORY_MB:-2048}" "${CPUS:-4}"
exec qemu-system-x86_64 "${MACHINE_ARGUMENTS[@]}" \
    -drive "file=${IMAGE},format=qcow2,if=none,id=disk,snapshot=on" \
    -device ide-hd,bus=ide.2,drive=disk,bootindex=0 \
    -netdev "user,id=network,restrict=on${forwards}" -device e1000e,netdev=network \
    -serial none ${MONITOR:+-monitor "unix:${MONITOR},server=on,wait=off"}
