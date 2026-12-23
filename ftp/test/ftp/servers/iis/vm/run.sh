#!/bin/bash
# Starts an IIS FTP server in a throwaway VM. Nothing of it is left afterwards.
#
#   run.sh [ADDRESS] [--background]
#
# ADDRESS        one of 127.0.0.0/8, default 127.0.0.1. Every running VM needs its own
# --background   returns once the server is ready and prints how to stop it, instead of keeping it until Ctrl+C
set -Eeuo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/lib.sh"
readyWait=90

address=127.0.0.1
background=no
for argument in "$@"; do
    case "${argument}" in
        --background) background=yes ;;
        127.*) address="${argument}" ;;
        *) fail "unknown argument ${argument}, see the head of $0" ;;
    esac
done
require_commands qemu-system-x86_64 ssh scp
require_image
# Asked first: the VM that has the address would answer in place of ours.
! (exec 3<> "/dev/tcp/${address}/10022") 2>/dev/null || fail "${address} is in use by another VM, pass another address"

guest() { ssh "${SSH_OPTIONS[@]}" -p 10022 "Administrator@${address}" "$@"; }

if [[ "${background}" == yes ]]; then
    output="${VM_DIRECTORY}/run-${address}.log"
    setsid "${VM_SCRIPTS}/start-vm.sh" "${address}" --outlive-parent > "${output}" 2>&1 < /dev/null &
else
    "${VM_SCRIPTS}/start-vm.sh" "${address}" &
fi
qemu=$!
trap 'kill "${qemu}" 2>/dev/null || true; wait "${qemu}" 2>/dev/null || true' EXIT

until guest 'exit 0' 2>/dev/null; do
    kill -0 "${qemu}" 2>/dev/null || fail "the VM ended${output:+, see ${output}}"
    ((SECONDS < readyWait)) || fail "Windows did not answer within ${readyWait} s"
    sleep 0.2
done

scp -q "${SSH_OPTIONS[@]}" -P 10022 "${VM_SCRIPTS}"/../{sites.ps1,fixtures.ps1,workspace.cmd} \
    "Administrator@${address}:C:/nui-sftp-iis/" || fail "copying the scripts to the guest failed"
guest 'powershell -NoProfile -ExecutionPolicy Bypass -Command "& C:\nui-sftp-iis\fixtures.ps1; & C:\nui-sftp-iis\sites.ps1"' \
    || fail "setting up the sites failed"
guest 'C:\nui-sftp-iis\workspace.cmd manual' || fail "preparing the workspace failed"

cat <<INFO
==> IIS FTP is ready after ${SECONDS} s, user ${FTP_USER}, password ${FTP_PASSWORD}, files in /workspaces/manual
    ${address}:10021   plain and explicit TLS
    ${address}:10990   implicit TLS
    ${address}:12100   at most 3 connections, short timeouts
    ${address}:12101   keeps partial uploads, rename replaces
INFO
if [[ "${background}" == yes ]]; then
    trap - EXIT
    echo "    stop it with: kill ${qemu}"
else
    echo "    Ctrl+C ends it"
    wait "${qemu}"
fi
