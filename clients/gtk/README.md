# SDSMAN for GNOME

The System Deployment Services Manager of DISMTools for GNOME, with GTK 4 and libadwaita. It does over the REST interface of the server what the Windows program does.

## Build

It needs a C++20 compiler, CMake 3.20, GTK 4.18, libadwaita 1.7, libsoup 3.4, json-glib, libsecret and MIT Kerberos, or later versions of them. On Debian 13 and Ubuntu 26.04:

```sh
sudo apt install build-essential cmake pkg-config libgtk-4-dev libadwaita-1-dev libsoup-3.0-dev libjson-glib-dev libsecret-1-dev libkrb5-dev
```

```sh
cmake -S clients/gtk -B clients/gtk/build -DCMAKE_BUILD_TYPE=Release && cmake --build clients/gtk/build -j4
```

`clients/gtk/build/sdsman-gtk` runs from there. `cmake --install clients/gtk/build` installs it with its icon and its menu entry. The CMake project at the top of the repository builds it too.

When it runs, it uses these if they are installed:

| Package | For |
| --- | --- |
| `glib-networking` | HTTPS |
| `gss-ntlmssp` | Signing in as another account with NTLM, where there is no Kerberos |
| `gnome-keyring`, or another Secret Service | Remembering the password |
| `7zip` | Driver packs |
| `innoextract` | The driver packs of Lenovo, which are setup programs |

## Signing in

- **With a user name and password** that the server checks.
- **With my Kerberos ticket**, the one `kinit` or the sign-in to the computer got. This replaces the Windows sign-in.
- **As another Windows user**, with Kerberos or NTLM. It uses a credential of its own for the typed account, and fails instead of falling back to the ticket of somebody else.

A certificate that the system does not trust is shown with its thumbprints. Trusting it is for that exact certificate; checking is never turned off.

The password can be kept in the keyring of the desktop. This replaces Windows Hello.

Administrators can do everything. Readers see the same pages without the actions that change something.

## What it has

- **Pages**: overview, settings, jobs, multicast, image groups, the images of each group, driver packages, driver groups and a page for each, computers, pending devices and client logs. The lists have sorting and, where the original does, search, filters and multiple selection.
- **Images**: adding, replacing, copying, moving, exporting, properties, filters, permissions.
- **Drivers**: adding, groups with filters, and driver packs, from a file or from the catalogs of Dell, HP and Lenovo. Deleting a group can delete its packages as well.
- **Computers**: adding, properties, deleting, unattend files; approving and rejecting pending devices.
- **Multicast and jobs**: new transmissions, their clients, the progress and properties of a job.
- **Migration from WDS**, in the main menu.
- Uploads and downloads show their progress and can be cancelled. Files can be dropped where one is chosen.
- Pages refresh when something changes on the server. When the connection is lost the page stays, and the program tries again.
- The languages of the original, the picture of the account, and light and dark, which follow the system unless one is chosen.

## Preferences

They are in `~/.config/sds-manager-gtk/preferences.json`, and never have passwords in them. Pictures of accounts are in `~/.local/share/sds-manager-gtk`. One preference has no place in the program:

| Key | |
| --- | --- |
| `idleLockMinutes` | Locks the session after this many minutes without input: 10 unless set, 0 for never. |

`GTK_THEME` is ignored, because it turns off the style of libadwaita.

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

`language/*.ini` are the files of the Windows program. `language/gtk.ini` has the texts that only this program needs. Those translations have not been reviewed by native speakers.

## Tests

`-DSDSMAN_GTK_TESTS=ON` builds a program that uses the window like a person would, and saves pictures of it. `run.sh` starts it with a mock server, several at a time:

```sh
LIMIT=110 clients/gtk/tests/run.sh clients/gtk/build /tmp/sdsman-pictures
```

It needs `xvfb`, `dbus-x11`, `openssl`, `gnome-keyring`, `python3`, and the packages above. Names of scenarios after the folders run only those. The mock server and the NTLM proxy build on those in `../motif/tests` and `../qt/tests`.

What the tests cannot show, and has not been tried: signing in to a real server, Kerberos with a real domain, a real installer or catalog of a manufacturer, dropping files.
