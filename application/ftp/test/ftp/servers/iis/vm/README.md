# IIS FTP test server

IIS FTP on Windows Server 2025 Core in a small QEMU VM, for trying and testing the FTP client against it. The VM starts
from an image that is never written to. Whatever happens in it is gone when it ends.

Needs Linux on x86-64 with KVM, QEMU, `xorriso`, `curl` and ssh. No root, no libvirt, no network setup.

## Once: build the image

```bash
application/ftp/test/ftp/servers/iis/vm/build-image.sh --accept-license
```

Downloads the evaluation of Windows Server from Microsoft (6 GB), installs it without any input, tries the result and
puts it in place. Takes about 10 minutes and 10 GB in `~/.cache/nui-sftp-iis-test-vm` (4 GB of them the image), plus
about 12 GB while it builds. `NUI_SFTP_IIS_VM_DIRECTORY` names another directory.

`--accept-license` says that you accept
[Microsoft's terms of the evaluation](https://www.microsoft.com/evalcenter/evaluate-windows-server-2025). It runs for
180 days. After that, and after a change of `provision.ps1` or `autounattend.xml.in`, the scripts ask for a new build.
The downloaded ISO is used again.

## Test the FTP client against it

```bash
cmake --build build/clang_debug --target ftp-iis-test
```

Or with a filter or a debugger, the VM starts and ends with the test binary:

```bash
NUI_SFTP_FTP_TEST_SERVERS=iis build/clang_debug/test/nui-sftp-ftp-test --gtest_filter='Conformance/Metadata*'
```

The tests skip when this machine lacks something and say how to get it. A VM that does not come up fails them and leaves
its log in `test/logs` of the build directory.

## Start a server

```bash
application/ftp/test/ftp/servers/iis/vm/run.sh
```

It is ready after 10 to 30 seconds, prints its addresses and the login, and runs until Ctrl+C. With `--background` it
returns once the server is ready. Several can run at once, each on an address of its own: `run.sh 127.0.0.2`.

Port 10021 is plain FTP and explicit TLS, 10990 implicit TLS. IIS speaks implicit TLS on one port only, so every site has
an address of its own:

| Address | Site |
|---|---|
| 127.0.0.1 | IIS' own settings |
| 127.64.0.1 | At most 3 connections, short timeouts |
| 127.128.0.1 | Keeps partial uploads, a rename replaces an existing file |

Use EPSV. PASV names an address inside the VM.

## Files

- `sites.ps1`, `fixtures.ps1`, `workspace.cmd` in the directory above: sites, test files and the reset between tests.
  They are copied into the VM at every start, a change needs no new image.
- `autounattend.xml.in`, `provision.ps1`: the unattended installation and what makes it the test image.
- `build-image.sh`, `run.sh`, `start-vm.sh`, `lib.sh`: run on the host. They end with status 2 when the machine lacks
  something, such as the image, and with 1 when something is broken.

## Inside the VM

```bash
ssh -i ~/.cache/nui-sftp-iis-test-vm/id_ed25519 -p 10022 Administrator@127.0.0.1
```

The guest has no internet access, and only this machine reaches it. For more sites use the guest's ports 2100 to 2115,
they are 12100 to 12115 outside. After a restart of the guest, start IIS again with `Start-Service ftpsvc`.
