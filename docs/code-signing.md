# Code signing policy

Charless compiles numeric `.63` programs into native executables on Windows x64 and Linux x86-64. This policy applies to the Windows installer published through [GitHub Releases](https://github.com/Saku0512/Charless-cli/releases).

## Signing status and scope

Windows installers for stable releases and release candidates are currently **unsigned**. Windows may warn that the publisher is unknown. The bundled compiler, assembler and programs compiled by users do not receive an Authenticode signature from this project.

The [build workflow](../.github/workflows/native.yml) tests installation, compilation and removal on Windows. It compares the installer and SHA-256 file with the tested copies before and after publishing them. The maintainer is [Saku0512](https://github.com/Saku0512).

Download both files from the same release and follow the [checksum instructions](../README.md#windows-x64). A matching checksum confirms that the file matches the supplied digest. It cannot authenticate the publisher or protect against replacement of both files. Stop if verification fails. See the [release procedure](release.md).

## Privacy policy

The Charless compiler, bundled assembler and offline setup run locally. They do not send source files, input, binaries, analytics or crash reports to a server. Programs written by users are outside this policy.

When explicitly invoked, `install.bat` downloads the Windows installer and checksum from GitHub. `install.sh` downloads the source archive from GitHub. Building the Windows setup from source also downloads the pinned assembler source from GitHub. These requests are subject to the [GitHub Privacy Statement](https://docs.github.com/en/site-policy/privacy-policies/github-general-privacy-statement).

## Installation and removal

Windows setup installs per user, adds the installation directory to the user PATH and registers an uninstaller. Remove Charless from Windows Settings under Installed apps. See [installation and removal instructions](../README.md#インストール) for both platforms.
