# enci

A minimal, clean-room Windows `nc` (netcat) alternative for TCP listening, connecting, and stdio/process relay, written in C using only documented Win32 and Winsock2 APIs.

No packing, no obfuscation: inspect the source, build it yourself, hash it, and allowlist it.

## Features

- **TCP Listener (`-l -p <port>`)**: Accepts a single incoming TCP connection and relays stdin/stdout over the socket.
- **TCP Client (`<host> <port>`)**: Connects to a remote host and port with optional connect timeout (`-w`).
- **Process Execution (`-e <cmd>`)**: Spawns a child process with anonymous pipes bridging its stdin, stdout, and stderr to the socket.
- **Clean Half-Close Handling**: Properly relays bidirectional streams and drains buffered output on EOF.
- **x64 & x86 Builds**: Compiles cleanly at `/W4` with MSVC into standalone `enci64.exe` and `enci32.exe` binaries.

## Usage

```text
usage: enci [-l] [-v] [-w secs] [-e cmd] <host> <port>
       enci -l -p <port> [-v] [-e cmd]
```

### Options

| Flag | Description |
| --- | --- |
| `-l` | Listen mode (accepts one connection, then exits) |
| `-p <port>` | Port to listen on (required in listen mode) |
| `-e <cmd>` | Execute `<cmd>` with the socket relayed to its stdin/stdout/stderr (quote the command if it includes arguments) |
| `-w <secs>` | Connect timeout in seconds (client mode) |
| `-v` | Enable verbose logging to `stderr` |

## Examples

### Start a TCP listener

```powershell
enci64.exe -l -p 4444 -v
```

### Connect to a listener

```powershell
enci64.exe 127.0.0.1 4444
```

### Connect with a 5-second timeout

```powershell
enci64.exe -w 5 192.168.1.10 4444
```

### Execute a command over a connection

```powershell
# Listener running cmd.exe for the incoming connection
enci64.exe -l -p 4444 -e cmd.exe

# Or connect out and attach a command
enci64.exe 127.0.0.1 4444 -e "cmd.exe /k echo connected"
```

### Transfer a file over TCP

On the receiving (listener) side:

```powershell
enci64.exe -l -p 4444 > received.bin
```

On the sending side:

```cmd
enci64.exe 127.0.0.1 4444 < payload.bin
```

## Building from Source

Requires Microsoft Visual Studio (MSVC) with Windows SDK (`ws2_32.lib`).

### Using `build.bat`

```cmd
build.bat
```

This builds both `enci64.exe` (x64) and `enci32.exe` (x86) in the project root.

> **Note:** Update the `VCVARS` path in `build.bat` if your Visual Studio installation is in a different location.

### Manual MSVC Commands

```cmd
:: x64
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" x64
cl /nologo /O2 /W4 enci.c /Fe:enci64.exe ws2_32.lib

:: x86
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" x86
cl /nologo /O2 /W4 enci.c /Fe:enci32.exe ws2_32.lib
```

## Releases / Pre-built Binaries

Pre-built release artifacts are packaged in the `release/` directory (and attached to GitHub Releases):

- `enci64.exe` — 64-bit Windows binary (x64)
- `enci32.exe` — 32-bit Windows binary (x86)
- `enci-windows.zip` — Archive containing `enci64.exe`, `enci32.exe`, and `README.md`
- `SHA256SUMS.txt` — SHA-256 checksums for verifying the release binaries and archive

Verify checksums on Windows PowerShell:

```powershell
Get-FileHash enci64.exe, enci32.exe, enci-windows.zip -Algorithm SHA256
```

## Responsible Use

This utility is intended for legitimate network diagnostics, authorized administration, and security testing on systems you own or have explicit permission to test.
