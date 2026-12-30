# SDSMAN for KDE Plasma

The System Deployment Services Manager of DISMTools as a Qt 6 program for KDE Plasma. It runs on other desktops too.

It does over the REST interface of the server what the Windows program does: image groups and images, drivers and driver groups, driver packs, computers, pending devices, client logs, multicast, jobs, server settings, and the migration from WDS.

## Build

It needs a C++20 compiler, CMake 3.20 and Qt 6.8 or later. Two things are optional: the Kerberos library, and the Breeze icons of KDE Frameworks 6 for desktops that do not have them. On Debian and Ubuntu:

```sh
sudo apt install build-essential cmake pkg-config qt6-base-dev qt6-svg-plugins qt6-translations-l10n libkrb5-dev libkf6breezeicons-dev
```

```sh
cmake -S clients/qt -B build/qt && cmake --build build/qt -j
```

`build/qt/sdsman-qt` runs from there. `cmake --install build/qt` installs it. `--server host[:port]` fills in the address of the server.

| Option | |
| --- | --- |
| `SDSMAN_QT_KERBEROS` | Signs in with Kerberos. On when the library is found. |
| `SDSMAN_QT_BREEZE_ICONS` | Brings the Breeze icons. On when they are found. |
| `SDSMAN_QT_TESTS` | Builds the tests. Off. |

## Programs it uses when they are there

| Program | For |
| --- | --- |
| `kinit` | Getting the Kerberos ticket to sign in with |
| `7z`, `7zz` or `7za` | Opening driver packs |
| `cabextract` | Opening the packs that are CAB files; 7-Zip does it otherwise |
| `innoextract` | Opening the packs that are setup programs, such as those of Lenovo |

## Signing in

- **With a password** that the server checks.
- **With the Kerberos ticket** of the desktop session.
- **As another Windows user**, with Kerberos or NTLM. It never falls back to the ticket of somebody else.

A certificate that the system does not trust is shown with its thumbprints. Trusting it applies to that certificate on that server only; when the server shows another one, the question comes again.

The password can be kept in KWallet or another keyring that has the Secret Service. This replaces Windows Hello.

## While it runs

- Pages refresh by themselves when something changes on the server. When the server cannot say what changed, they are read again now and then.
- When the connection is lost, the page stays, and the program tries again.
- The session is locked after 10 minutes without input. An open dialog counts as input, because locking would lose what was typed in it.
- Server settings that were not saved are asked about before leaving the page, signing out or closing.
- Deleting a driver group can also delete the packages in it, with a warning about those that other groups use.
- Files can be dropped where one is chosen.
- The language and the color mode change at once, without signing in again.

## Settings

They are in `~/.config/sdsman-qt/preferences.json`. Passwords are never written there. One of them has no place in the program:

| Key | |
| --- | --- |
| `idleLockMinutes` | Locks the session after this many minutes without input: 10 unless set, 0 for never. |

## What it leaves out

These administer the Windows computer that runs the server, and are done there:

- setting up the server (`/preparesrv`) and updating it
- installing the .NET runtime
- its DHCP role
- its certificate store
- moving the deployment root
- making DTPE boot images
- who is in the Windows security groups
- starting its services

## Languages

`language/*.ini` are the files of the Windows program, unchanged. `language/extra/*.ini` has the texts that only this program needs, and replaces some that speak of Windows.

## Tests

They need `-DSDSMAN_QT_TESTS=ON`.

- `ctest --test-dir build/qt` runs `sdsman-qt-unittest`. It needs no server and no display.
- `sdsman-qt-uitest SCENARIO HOST:PORT FOLDER [LANGUAGE]` uses the program as a user does, saves pictures in the folder, and reports texts that are cut off. Without arguments it lists the scenarios. Only run it against the stand-in server, because it creates and deletes things. Two scenarios are meant for a real one: `stranger` tries the certificate question and one refused sign-in, and `signedin` waits for you to sign in, looks at every page, and only changes two groups that it makes itself.

```sh
python3 clients/motif/tests/mock_server.py --port 18350
```

```sh
XDG_CONFIG_HOME=/tmp/sdsman-test QT_QPA_PLATFORM=offscreen build/qt/sdsman-qt-uitest tour 127.0.0.1:18350 /tmp/sdsman-pictures de-DE
```

| Scenario | Needs |
| --- | --- |
| `migration` | the server with `--wds` |
| `https` | the server with `--tls` and a PEM file of a self-signed certificate |
| `account` | `tests/ntlm_proxy.py` in front of the server |
| `lost` | no server; it starts the one in the variable `MOCK_SERVER` |
| `idle` | more than two minutes |
| `wallet` | a D-Bus session of its own (`dbus-run-session`) with a keyring of its own |
