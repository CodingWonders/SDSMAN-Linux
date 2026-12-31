# To do in the clients

Changes that one client already has and the others should get.

| Change | Motif | GTK | Qt |
| --- | --- | --- | --- |
| Option to delete the driver packages of a driver group with it | done | open | done |
| Driver packs with empty files | done | to check | done |
| Time of the idle lock only in the preferences (`idleLockMinutes`), not in the menus | done | to check | done |

## Deleting the driver packages with their driver group

This is not in the original SDSMAN, which always keeps the packages.

- The question before deleting one or more driver groups has a check box, *Also delete the driver packages in it (N)*. It is off at first, and cannot be used when the groups have no packages.
- While it is off, the text says that the packages are kept. While it is on, it warns when some of the packages are also in groups that are not being deleted, and names those groups: the packages go from there too.
- The packages are read with `GET api/driver-groups/{name}/packages`; one that is in several of the chosen groups counts once.
- The packages are deleted first (`DELETE api/drivers/{id}`), then the groups (`DELETE api/driver-groups/{name}`). When a package cannot be deleted, the groups stay, so that it can be tried again. A package that is already gone (404) is no problem.

## Driver packs with empty files

From the original SDSMAN (`UnpackArchive` in `Services/DriverPackFiles.vb`).

- Older versions of the Driver Pack Creator wrote empty files as compressed files without data. 7-Zip ends with "Data Error" on those, and the whole pack is refused.
- Read the directory of the ZIP file, and give 7-Zip a list of the files with 0 bytes packed and unpacked to leave out: `-spd -scsUTF-8 -x@list`. Then create those files.
- Names that lead out of the folder are left to 7-Zip. Links from the archive are deleted before the empty files are created, so that none is written elsewhere.
