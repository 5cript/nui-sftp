# Shared by the scripts of the IIS test VM. Source, don't run.

VM_SCRIPTS="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
VM_DIRECTORY="${NUI_SFTP_IIS_VM_DIRECTORY:-${XDG_CACHE_HOME:-${HOME}/.cache}/nui-sftp-iis-test-vm}"
IMAGE="${VM_DIRECTORY}/iis.qcow2"
# Two lines about the image: the hash of the scripts that made it and the day its evaluation ends.
IMAGE_INFO="${VM_DIRECTORY}/iis.info"
SSH_KEY="${VM_DIRECTORY}/id_ed25519"
FTP_USER=ftptest
FTP_PASSWORD=Ftp-test-1
SSH_OPTIONS=(
    -i "${SSH_KEY}" -o IdentitiesOnly=yes -o BatchMode=yes -o ConnectTimeout=2
    -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR
)

log() { printf '==> %s\n' "$*"; }
fail() { printf 'error: %s\n' "$*" >&2; exit 1; }
# Exit status 2: this machine lacks something, as opposed to something being broken.
unavailable() { printf 'not available: %s\n' "$*" >&2; exit 2; }

require_commands() {
    local command
    [[ "$(uname -sm)" == "Linux x86_64" ]] || unavailable "the IIS test VM needs Linux on x86-64"
    for command in "$@"; do
        command -v "${command}" >/dev/null 2>&1 || unavailable "${command} is not installed"
    done
    [[ -r /dev/kvm && -w /dev/kvm ]] || unavailable "no access to /dev/kvm, is virtualization on and are you in its group?"
}

# Of the scripts that decide what is inside the image.
scripts_hash() {
    cat "${VM_SCRIPTS}/autounattend.xml.in" "${VM_SCRIPTS}/provision.ps1" | sha256sum | cut -d' ' -f1
}

image_info() {
    sed -n "s/^$1=//p" "${IMAGE_INFO}" 2>/dev/null
}

require_image() {
    local build="build it with ${VM_SCRIPTS}/build-image.sh --accept-license"
    local expires
    [[ -f "${IMAGE}" && -f "${IMAGE_INFO}" ]] || unavailable "there is no IIS image, ${build}"
    [[ "$(image_info scripts)" == "$(scripts_hash)" ]] || unavailable "the IIS image is older than its scripts, ${build}"
    expires="$(image_info expires)"
    [[ "$(date +%F)" < "${expires}" ]] || unavailable "the evaluation in the IIS image ended on ${expires}, ${build}"
}

# The devices are ones that Windows Server has drivers for. A classic BIOS needs no firmware file and no TPM.
machine_arguments() {
    local memory="$1" cpus="$2"
    MACHINE_ARGUMENTS=(
        -nodefaults -machine q35,accel=kvm
        -cpu host,hv-relaxed,hv-vapic,hv-spinlocks=0x1fff,hv-time,hv-vpindex,hv-synic,hv-stimer
        -smp "${cpus},sockets=1" -m "${memory}"
        -rtc base=utc -vga std -display none
    )
}
