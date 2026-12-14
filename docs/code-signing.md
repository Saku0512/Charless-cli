# Code signing policy

Charless compiles numeric `.63` programs into native executables on Windows x64 and Linux x86-64. This policy applies to the Windows installer published through [GitHub Releases](https://github.com/Saku0512/Charless-cli/releases).

## Signing status and scope

The project is preparing its application to SignPath Foundation. The following attribution applies only to releases signed through the Foundation after approval.

> Free code signing provided by [SignPath.io](https://signpath.io/), certificate by [SignPath Foundation](https://signpath.org/).

Only `Charless-Setup.exe` is submitted for Authenticode signing. It contains the Charless compiler and an unsigned copy of [flat assembler](https://github.com/tgrysztar/fasm) built from pinned upstream sources. The Foundation signature does not apply separately to the bundled executables or to programs compiled by users. The `Charless-Setup` artifact on GitHub Actions is an unsigned development build.

## Team and approval

| Role | Responsible maintainer | Responsibility |
| --- | --- | --- |
| Author / committer | [Saku0512](https://github.com/Saku0512) | Maintain the source, dependencies and build workflow. |
| Reviewer | [Saku0512](https://github.com/Saku0512) | Review every proposed change from non-committers before merging, including CI changes. |
| Approver | [Saku0512](https://github.com/Saku0512) | Manually approve each signing request after checking its source commit, build, test results, installer name and version. |

All team members must use multi-factor authentication on GitHub and SignPath. The CI account may submit signing requests but must not approve them. The approver must reject requests with an unexpected repository, revision, workflow, artifact or version.

The [build workflow](../.github/workflows/native.yml) tests the installer on Windows. After signing, it checks the expected publisher, signature and timestamp, regenerates the SHA-256 file and tests the installer again. Stable releases require a release tag and verified signature. Release candidates marked `-rc.N` are explicitly unsigned preview builds. They are tested separately and published as GitHub prereleases only, without using a Foundation certificate. See the [release procedure](release.md).

## Privacy policy

The Charless compiler, bundled assembler and offline setup run locally. They do not send source files, input, binaries, analytics or crash reports to a server. Programs written by users are outside this policy.

When explicitly invoked, `install.bat` downloads the Windows installer and checksum from GitHub. `install.sh` downloads the source archive from GitHub. Building the Windows setup from source also downloads the pinned assembler source from GitHub. These requests are subject to the [GitHub Privacy Statement](https://docs.github.com/en/site-policy/privacy-policies/github-general-privacy-statement). Windows may contact certificate validation services to verify signatures.

## Installation and removal

Windows setup installs per user, adds the installation directory to the user PATH and registers an uninstaller. Remove Charless from Windows Settings under Installed apps. See [installation and removal instructions](../README.md#インストール) for both platforms.
