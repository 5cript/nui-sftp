# Shared by the scripts of the IIS test VM. Source, don't run.

VM_SCRIPTS="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
VM_DIRECTORY="${NUI_SFTP_IIS_VM_DIRECTORY:-${XDG_CACHE_HOME:-${HOME}/.cache}/nui-sftp-iis-test-vm}"
IMAGE="${VM_DIRECTORY}/iis.qcow2"
# Two lines about the image: the hash of the scripts that made it and the day its evaluation ends.
IMAGE_INFO="${VM_DIRECTORY}/iis.info"
SSH_KEY="${VM_DIRECTORY}/id_ed25519"
# In the order of their addresses, sites.ps1 creates them.
SITES=(default limits keep)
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

# The command that installs what has the program $1.
install_command() {
    local package="$1"
    [[ "$1" != setpriv ]] || package=util-linux
    if command -v pacman >/dev/null 2>&1; then
        case "$1" in qemu-*) package=qemu-base ;; ssh | scp) package=openssh ;; xorriso) package=libisoburn ;; esac
        echo "sudo pacman -S ${package}"
    elif command -v apt-get >/dev/null 2>&1; then
        case "$1" in qemu-img) package=qemu-utils ;; qemu-*) package=qemu-system-x86 ;; ssh | scp) package=openssh-client ;; esac
        echo "sudo apt-get install ${package}"
    elif command -v dnf >/dev/null 2>&1; then
        case "$1" in qemu-system-*) package=qemu-system-x86 ;; ssh | scp) package=openssh-clients ;; esac
        echo "sudo dnf install ${package}"
    else
        echo "the package manager of your distribution"
    fi
}

require_commands() {
    local command module=kvm_intel
    [[ "$(uname -sm)" == "Linux x86_64" ]] || unavailable "the IIS test VM needs Linux on x86-64"
    for command in "$@"; do
        command -v "${command}" >/dev/null 2>&1 \
            || unavailable "${command} is not installed, get it with $(install_command "${command}")"
    done
    if [[ ! -e /dev/kvm ]]; then
        ! grep -q AuthenticAMD /proc/cpuinfo || module=kvm_amd
        unavailable "there is no /dev/kvm, turn on virtualization in the firmware and run sudo modprobe ${module}"
    fi
    [[ -r /dev/kvm && -w /dev/kvm ]] \
        || unavailable "no access to /dev/kvm, run sudo usermod -aG kvm \"\$USER\" and log in again"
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

# Of site number $2 of the VM at address $1. IIS speaks implicit TLS on port 990 alone, so every site has an address of
# its own. The first has that of the VM, whose second number is below 64, each further one adds 64 to it.
site_address() {
    local -a numbers
    IFS=. read -ra numbers <<< "$1"
    echo "127.$((numbers[1] + 64 * $2)).${numbers[2]}.${numbers[3]}"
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
