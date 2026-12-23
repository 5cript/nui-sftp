#!/bin/bash
# Starts an IIS FTP server in a throwaway VM and keeps it until Ctrl+C. Nothing of it is left afterwards.
#
#   run.sh [ADDRESS]        ADDRESS is one of 127.0.0.0/8, default 127.0.0.1
set -Eeuo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/lib.sh"
scripts="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
address="${1:-127.0.0.1}"
readyWait=90

SSH_OPTIONS=(-i "${SSH_KEY}" -o IdentitiesOnly=yes -o BatchMode=yes -o ConnectTimeout=2
             -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR)
guest() { ssh "${SSH_OPTIONS[@]}" -p 10022 "Administrator@${address}" "$@"; }

"${scripts}/start-vm.sh" "${address}" &
qemu=$!
trap 'kill "${qemu}" 2>/dev/null || true; wait "${qemu}" 2>/dev/null || true' EXIT
until guest 'exit 0' 2>/dev/null; do
    kill -0 "${qemu}" 2>/dev/null || fail "the VM ended"
    ((SECONDS < readyWait)) || fail "no ssh after ${readyWait} s"
    sleep 0.2
done
log "Windows is up after ${SECONDS} s"

scp -q "${SSH_OPTIONS[@]}" -P 10022 "${scripts}"/../{sites.ps1,fixtures.ps1,workspace.cmd} "Administrator@${address}:C:/nui-sftp-iis/"
guest 'powershell -NoProfile -ExecutionPolicy Bypass -Command "& C:\nui-sftp-iis\fixtures.ps1; & C:\nui-sftp-iis\sites.ps1"' \
    || fail "setting up the sites failed"
guest 'C:\nui-sftp-iis\workspace.cmd manual' || fail "preparing the workspace failed"

cat <<INFO
==> IIS FTP is ready after ${SECONDS} s, user ftptest, password Ftp-test-1, files in /workspaces/manual
    ${address}:10021   plain and explicit TLS
    ${address}:10990   implicit TLS
    ${address}:12100   at most 3 connections, short timeouts
    ${address}:12101   keeps partial uploads, rename replaces
    Ctrl+C ends it
INFO
wait "${qemu}"
