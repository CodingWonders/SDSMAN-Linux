# SDSMAN for Motif

The System Deployment Services Manager of DISMTools as a Motif program. It looks at home on the [MaXX Interactive Desktop](https://docs.maxxinteractive.com), and runs on any X11 desktop.

It does over the REST interface of the server what the Windows program does: image groups and images, drivers and driver groups, driver packs, computers, pending devices, client logs, multicast, jobs, server settings, and the migration from WDS. Pages refresh by themselves when something changes on the server.

## Build

It needs a C++20 compiler (C++23 for the MaXXvue controls), CMake 3.20 and the development files of Motif, Xt, Xft, Fontconfig, libxml2, libpng, libcurl (the OpenSSL one) and OpenSSL. On Debian and Ubuntu:

```sh
sudo apt install build-essential cmake libmotif-dev libxt-dev libxft-dev libfontconfig-dev libxml2-dev libpng-dev libcurl4-openssl-dev libssl-dev
```

```sh
cmake -S clients/motif -B build/motif && cmake --build build/motif -j
```

`build/motif/sdsman-motif` runs from there. `cmake --install build/motif` installs it.

| Option | |
| --- | --- |
| `SDSMAN_MAXXVUE` | Builds the module with the drop pocket and the File Finder of MaXXvue. On when MaXX is found. |
| `MAXX_HOME` | Where MaXX is: `/opt/MaXX` unless set. |

## Programs it uses when they are there

| Program | For |
| --- | --- |
| `secret-tool` | Remembering the password in the keyring |
| `kinit`, `klist` | Signing in with Kerberos |
| `7z` or `7zz`, `cabextract`, `innoextract` | Opening driver packs |
| `magick` or `convert` | Account pictures that are not PNG |
| `xdg-open` | Links and shares |

## On MaXX

- Colors come from the scheme, so there is no color mode in the Tools menu.
- Text is in the Helvetica of X11 and code in the Screen font of SGI, smoothed or not as the desktop says. Characters that these lack, such as Chinese ones, use another font. Without the X11 fonts (`xfonts-100dpi`, `xfonts-75dpi`), it uses the font of the system.
- Files can be dropped on the drop pockets.
- Progress is shown with the percent-done scale, in the accent color of the desktop.

## Settings

They are in `~/.config/sdsman-motif/preferences.json`. Passwords are never written there. Two of them have no place in the program:

| Key | |
| --- | --- |
| `idleLockMinutes` | Locks the session after this many minutes without input: 10 unless set, 0 for never. |
| `font` | Such as `"Sans 11"`, instead of the font of the desktop. On MaXX only the size counts. |

## What it leaves out

Some things only make sense on the Windows server itself, and are done there: setting up and updating the server, its DHCP role, .NET, starting its services, moving the deployment root, making boot images, cleaning the staging folder, and who is in the Windows groups. Certificates that the system does not trust are accepted by their thumbprint, not through a certificate store. Items of the tree cannot be dragged.

## Tests

`tests/mock_server.py` stands in for a server, to try things without touching a real one. The accounts are `admin`, `reader` and `nobody`, with their name as the password.

```sh
python3 clients/motif/tests/mock_server.py --wds
```

```sh
build/motif/sdsman-motif --server http://localhost:8350
```
