#!/bin/bash
# Builds the image of the IIS test VM without any input: downloads the Windows Server evaluation ISO, installs it with
# IIS FTP and shrinks the result. The image goes to ~/.cache/nui-sftp-iis-test-vm or $NUI_SFTP_IIS_VM_DIRECTORY.
#
#   build-image.sh --accept-license [--iso FILE]
#
# --accept-license   you accept Microsoft's terms of the Windows Server evaluation (180 days)
# --iso FILE         takes this ISO instead of downloading one
set -Eeuo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/lib.sh"

isoUrl='https://go.microsoft.com/fwlink/?linkid=2293312&clcid=0x409&culture=en-us&country=us'
isoHash=d0ef4502e350e3c6c53c15b1b3020d38a5ded011bf04998e950720ac8579b23d
isoPage='https://www.microsoft.com/evalcenter/download-windows-server-2025'
edition="${EDITION:-Windows Server 2025 SERVERSTANDARDCORE}"
installMinutes=60

accepted=no
iso="${VM_DIRECTORY}/windows-server.iso"
while (($# > 0)); do
    case "$1" in
        --accept-license) accepted=yes ;;
        --iso) iso="$(realpath -- "${2:?--iso needs a file}")"; shift ;;
        *) fail "unknown argument $1" ;;
    esac
    shift
done
[[ "${accepted}" == yes ]] || fail "read the terms at ${isoPage}, then run this again with --accept-license"
require_commands qemu-system-x86_64 qemu-img xorriso ssh-keygen curl flock

mkdir -p "${VM_DIRECTORY}"
exec 9> "${VM_DIRECTORY}/build.lock"
flock -n 9 || fail "another build is running"

if [[ ! -f "${iso}" ]]; then
    log "downloading the Windows Server evaluation (6 GB)"
    curl -fL --retry 5 -C - -o "${iso}.part" "${isoUrl}" \
        || fail "download failed, get the ISO from ${isoPage} and pass it with --iso"
    sha256sum --quiet -c <<< "${isoHash}  ${iso}.part" \
        || fail "${iso}.part is not the ISO this script knows. Delete it to try again, or pass an ISO you trust with --iso"
    mv "${iso}.part" "${iso}"
fi

work="${VM_DIRECTORY}/build"
rm -rf "${work}"
mkdir -p "${work}/media"
# The answer file holds the password of the administrator.
chmod 700 "${work}"
# The scripts as they are now, not as somebody edits them during the build.
hash="$(scripts_hash)"
[[ -f "${SSH_KEY}" ]] || ssh-keygen -q -t ed25519 -N '' -C nui-sftp-iis-test-vm -f "${SSH_KEY}"

# Nobody needs this password again, ssh uses the key. The suffix satisfies the password rules of Windows.
password="$(od -An -N16 -tx1 /dev/urandom | tr -d ' \n')-Aa1"
sed -e "s/@ADMINISTRATOR_PASSWORD@/${password}/g" -e "s/@EDITION@/${edition}/" \
    "${VM_SCRIPTS}/autounattend.xml.in" > "${work}/media/autounattend.xml"
cp "${VM_SCRIPTS}/provision.ps1" "${work}/media/"
cp "${SSH_KEY}.pub" "${work}/media/authorized_keys"
echo "${FTP_PASSWORD}" > "${work}/media/ftp-password"
xorriso -as mkisofs -quiet -o "${work}/media.iso" -V NUIIIS -J -r "${work}/media" 2>/dev/null

log "installing Windows, no input needed"
qemu-img create -q -f qcow2 "${work}/disk.qcow2" 32G
machine_arguments 4096 "${CPUS:-4}"
qemu-system-x86_64 "${MACHINE_ARGUMENTS[@]}" \
    -drive "file=${work}/disk.qcow2,format=qcow2,if=none,id=disk,discard=unmap,detect-zeroes=unmap,cache=unsafe" \
    -device ide-hd,bus=ide.2,drive=disk,bootindex=0 \
    -drive "file=${iso},format=raw,if=none,id=installer,media=cdrom,readonly=on" \
    -device ide-cd,bus=ide.0,drive=installer,bootindex=1 \
    -drive "file=${work}/media.iso,format=raw,if=none,id=media,media=cdrom,readonly=on" \
    -device ide-cd,bus=ide.1,drive=media \
    -netdev user,id=network -device e1000e,netdev=network \
    -serial "file:${work}/serial.log" -monitor "unix:${work}/monitor.sock,server=on,wait=off" &
qemu=$!
trap 'kill "${qemu}" 2>/dev/null || true' EXIT

begin=${SECONDS}
shown=0
while kill -0 "${qemu}" 2>/dev/null; do
    ((SECONDS - begin < installMinutes * 60)) || fail "not done after ${installMinutes} min, see ${work}"
    sleep 2
    lines="$(wc -l < "${work}/serial.log" 2>/dev/null || echo 0)"
    if ((lines > shown)); then
        sed -n "$((shown + 1)),${lines}p" "${work}/serial.log" | tr -d '\r'
        shown="${lines}"
    fi
done
wait "${qemu}" || fail "QEMU ended with an error, see ${work}"
trap - EXIT
tr -d '\r' < "${work}/serial.log" | grep -qx 'provision: done' || fail "the installation did not finish, see ${work}/serial.log"
log "installed after $((SECONDS - begin)) s, compressing"

# A directory like the real one, so that run.sh can try the image before it replaces the one in use.
new="${work}/new"
mkdir "${new}"
cp "${SSH_KEY}" "${new}/"
qemu-img convert -c -O qcow2 -o compression_type=zstd "${work}/disk.qcow2" "${new}/iis.qcow2"
chmod 444 "${new}/iis.qcow2"
{
    echo "scripts=${hash}"
    tr -d '\r' < "${work}/serial.log" | grep -E '^expires=[0-9]{4}-[0-9]{2}-[0-9]{2}$'
} > "${new}/iis.info" || fail "the guest did not say when its evaluation ends, see ${work}/serial.log"

log "trying the image"
address="127.$((RANDOM % 254 + 1)).$((RANDOM % 254 + 1)).$((RANDOM % 253 + 1))"
tried="$(NUI_SFTP_IIS_VM_DIRECTORY="${new}" "${VM_SCRIPTS}/run.sh" "${address}" --background)" \
    || fail "the new image does not work, see ${work}. The old one is still in place"
qemu="$(sed -n 's/.*stop it with: kill //p' <<< "${tried}")"
trap 'kill "${qemu}" 2>/dev/null || true' EXIT
for tls in "" "--ssl-reqd --insecure"; do
    # shellcheck disable=SC2086
    text="$(curl -sS ${tls} --max-time 20 --user "${FTP_USER}:${FTP_PASSWORD}" \
        "ftp://${address}:10021/workspaces/manual/plain.txt")" && [[ "${text}" == "plain text" ]] \
        || fail "FTP does not work in the new image, see ${work}. The old one is still in place"
done
kill "${qemu}"
trap - EXIT

# Without its info an image counts as missing, so a stop in between leaves nothing half done.
rm -f "${IMAGE_INFO}"
mv -f "${new}/iis.qcow2" "${IMAGE}"
mv "${new}/iis.info" "${IMAGE_INFO}"
[[ "${KEEP_BUILD:-}" == 1 ]] || rm -rf "${work}"
log "done after ${SECONDS} s: ${IMAGE}, $(du -h "${IMAGE}" | cut -f1), usable until $(image_info expires)"
