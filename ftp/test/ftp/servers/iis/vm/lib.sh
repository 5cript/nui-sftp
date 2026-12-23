# Shared by the scripts of the IIS test VM. Source, don't run.

VM_DIRECTORY="${NUI_SFTP_IIS_VM_DIRECTORY:-${XDG_CACHE_HOME:-${HOME}/.cache}/nui-sftp-iis-test-vm}"
IMAGE="${VM_DIRECTORY}/iis.qcow2"
SSH_KEY="${VM_DIRECTORY}/id_ed25519"

log() { printf '==> %s\n' "$*"; }
fail() { printf 'error: %s\n' "$*" >&2; exit 1; }

require_commands() {
    local command
    for command in "$@"; do
        command -v "${command}" >/dev/null 2>&1 || fail "${command} is not installed"
    done
    [[ -r /dev/kvm && -w /dev/kvm ]] || fail "no access to /dev/kvm"
}

# The devices are ones that Windows Server has drivers for. Its BIOS boot needs no firmware file and no TPM.
machine_arguments() {
    local memory="$1" cpus="$2"
    MACHINE_ARGUMENTS=(
        -nodefaults -machine q35,accel=kvm
        -cpu host,hv-relaxed,hv-vapic,hv-spinlocks=0x1fff,hv-time,hv-vpindex,hv-synic,hv-stimer
        -smp "${cpus},sockets=1" -m "${memory}"
        -rtc base=utc -vga std -display none
    )
}
