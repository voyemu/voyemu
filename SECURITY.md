# Security policy

English | [Русский](SECURITY.ru.md)

## Supported versions

Security fixes go into the latest release.

## Reporting a vulnerability

Report vulnerabilities privately by email to i@voyemu.com. Do not open a public issue for a vulnerability.

Describe the affected version, host operating system, profile, steps to reproduce and the observed impact. Do not attach OEM firmware files, prepared machine disks, access tokens or other secrets.

## Scope

Voyemu is a local tool. The QNX frame gRPC endpoint listens on `127.0.0.1` and requires the token for the current cluster generation from its discovery file. The Voyemu API runs as a local process through `voyemu test`. Android uses outbound NAT by default (`--network=yes`). Ordinary NAT does not guarantee isolation from the host or LAN. Use `--network=no` for an offline launch, or `network: false` in `session.start` or `test.run.start`. The choice lasts for that session only.

Behavior of OEM applications inside a guest is outside the scope of this policy.
