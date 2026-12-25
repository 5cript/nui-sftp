#!/bin/bash
# Starts an IIS FTP server in a throwaway VM. Nothing of it is left afterwards.
#
#   run.sh [ADDRESS] [--background | --for-tests]
#
# ADDRESS        one of 127.0.0.0/10, default 127.0.0.1. Every running VM needs its own
# --background   returns once the server is ready and prints how to stop it, instead of keeping it until Ctrl+C
# --for-tests    takes an address no other run has. Prints "site NAME ADDRESS" for every site, then "ready". From then on
#                each line of its input is the name of a workspace: it wipes all workspaces, makes that one and prints
#                "workspace NAME STATUS", 0 is success. The VM ends with the input
set -Eeuo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/lib.sh"
readyWait=90

address=127.0.0.1
mode=foreground
for argument in "$@"; do
    case "${argument}" in
        --background) mode=background ;;
        --for-tests)
            mode=tests
            # A process id has at most 22 bits.
            address="127.$(($$ >> 16)).$(($$ >> 8 & 255)).$(($$ & 255))"
            ;;
        127.*) address="${argument}" ;;
        *) fail "unknown argument ${argument}, see the head of $0" ;;
    esac
done
[[ "${address}" =~ ^127\.([0-9]|[1-5][0-9]|6[0-3])\.[0-9]+\.[0-9]+$ ]] || fail "${address} is not in 127.0.0.0/10"
require_commands qemu-system-x86_64 ssh scp setpriv
require_image
# Asked first: the VM that has the address would answer in place of ours.
! (exec 3<> "/dev/tcp/${address}/10022") 2>/dev/null || fail "${address} is in use by another VM, pass another address"

guest() { ssh "${SSH_OPTIONS[@]}" -p 10022 "Administrator@${address}" "$@"; }

if [[ "${mode}" == background ]]; then
    output="${VM_DIRECTORY}/run-${address}.log"
    setsid "${VM_SCRIPTS}/start-vm.sh" "${address}" > "${output}" 2>&1 < /dev/null &
else
    # The signal comes with the death of this script, whatever kills it, and stays through every exec up to QEMU.
    setpriv --pdeathsig KILL "${VM_SCRIPTS}/start-vm.sh" "${address}" --child-of $$ &
fi
qemu=$!
trap 'kill "${qemu}" 2>/dev/null || true; wait "${qemu}" 2>/dev/null || true' EXIT

until guest 'exit 0' 2>/dev/null < /dev/null; do
    if ! kill -0 "${qemu}" 2>/dev/null; then
        status=0
        wait "${qemu}" || status=$?
        ((status != 2)) || exit 2
        fail "the VM ended${output:+, see ${output}}"
    fi
    ((SECONDS < readyWait)) || fail "Windows did not answer within ${readyWait} s"
    sleep 0.2
done

scp -q "${SSH_OPTIONS[@]}" -P 10022 "${VM_SCRIPTS}"/../{sites.ps1,fixtures.ps1,workspace.cmd} \
    "Administrator@${address}:C:/nui-sftp-iis/" || fail "copying the scripts to the guest failed"
guest 'powershell -NoProfile -ExecutionPolicy Bypass -Command "& C:\nui-sftp-iis\fixtures.ps1; & C:\nui-sftp-iis\sites.ps1"' \
    < /dev/null || fail "setting up the sites failed"

if [[ "${mode}" == tests ]]; then
    for site in "${!SITES[@]}"; do
        echo "site ${SITES[site]} $(site_address "${address}" "${site}")"
    done
    echo ready
    # The cat is for a caller whose socket is both input and output: ssh would make it non-blocking for read as well.
    while read -r name; do
        printf 'call C:\\nui-sftp-iis\\workspace.cmd %s < nul\r\necho.& echo workspace %s %%errorlevel%%\r\n' "${name}" "${name}"
    done | guest 'cmd /q' 2>&1 | cat
    exit
fi

guest 'C:\nui-sftp-iis\workspace.cmd manual' < /dev/null || fail "preparing the workspace failed"

cat <<INFO
==> IIS FTP is ready after ${SECONDS} s, user ${FTP_USER}, password ${FTP_PASSWORD}, files in /workspaces/manual
    Port 10021 is plain and explicit TLS, 10990 implicit TLS, on
    ${address}   IIS' own settings
    $(site_address "${address}" 1)   at most 3 connections, short timeouts
    $(site_address "${address}" 2)   keeps partial uploads, rename replaces
INFO
if [[ "${mode}" == background ]]; then
    trap - EXIT
    echo "    stop it with: kill ${qemu}"
else
    echo "    Ctrl+C ends it"
    wait "${qemu}"
fi
