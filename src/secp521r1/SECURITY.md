# Security Policy

> **Note (`libsecp521r1` / `p521/`):** This repository is a research fork of
> `bitcoin-core/secp256k1` adding a NIST P-521 (`secp521r1`) implementation under
> `p521/`. **Do NOT send security reports for `p521/` code to
> `secp256k1-security@bitcoincore.org`.** Report `p521/` security vulnerabilities
> privately via GitHub Security Advisories on the `rbitcoin-org/libsecp521r1`
> repository (do not open public issues for undisclosed vulnerabilities).

## Reporting a Vulnerability in Upstream `libsecp256k1`

To report security issues affecting unmodified upstream `libsecp256k1` code
outside `p521/`, send an email to secp256k1-security@bitcoincore.org (not for
support).

The following keys may be used to communicate sensitive information to developers:

| Name                 | Fingerprint                                        |
|----------------------|----------------------------------------------------|
| Pieter Wuille        | 133E AC17 9436 F14A 5CF1  B794 860F EB80 4E66 9320 |
| Tim Ruffing          | 09E0 3F87 1092 E40E 106E  902B 33BC 86AB 80FF 5516 |
| Sebastian Falbesoner | 6A8F 9C26 6528 E25A EB1D  7731 C237 1D91 CB71 6EA7 |

You can import a key by running the following command with that individual’s fingerprint: `gpg --keyserver hkps://keys.openpgp.org --recv-keys "<fingerprint>"` Ensure that you put quotes around fingerprints containing spaces.
