#!/bin/bash
# Becomes the QEMU process of one throwaway VM: the image is only read, everything the guest writes is gone at the end.
# The ports of the guest are on ADDRESS, one of 127.0.0.0/8, so runs with different addresses do not meet.
# Ends with status 2 when this machine lacks something, an image for example.
#
#   start-vm.sh ADDRESS [--outlive-parent]
#
# --outlive-parent   by default the VM ends with the process that started it
#
# 10022 ssh, 10021 FTP, 10990 implicit TLS, 12100-12115 further sites (2100-2115), 20000-20099 passive data connections
set -Eeuo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/lib.sh"

address="${1:?usage: start-vm.sh ADDRESS [--outlive-parent]}"
require_commands qemu-system-x86_64
require_image

lifetime=(-run-with exit-with-parent=on)
[[ "${2:-}" != --outlive-parent ]] || lifetime=()

forwards=""
forward() { forwards+=",hostfwd=tcp:${address}:$1-:$2"; }
forward 10022 22
forward 10021 21
forward 10990 990
for ((port = 2100; port <= 2115; ++port)); do forward "1${port}" "${port}"; done
for ((port = 20000; port <= 20099; ++port)); do forward "${port}" "${port}"; done

# restrict: the guest reaches neither the internet nor the host's network, only the forwarded ports work.
machine_arguments "${MEMORY_MB:-2048}" "${CPUS:-4}"
exec qemu-system-x86_64 "${MACHINE_ARGUMENTS[@]}" "${lifetime[@]}" \
    -drive "file=${IMAGE},format=qcow2,if=none,id=disk,snapshot=on" \
    -device ide-hd,bus=ide.2,drive=disk,bootindex=0 \
    -netdev "user,id=network,restrict=on${forwards}" -device e1000e,netdev=network \
    -serial none ${MONITOR:+-monitor "unix:${MONITOR},server=on,wait=off"}
