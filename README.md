# SDSMAN-Linux
DISMTools System Deployment Services Manager clients for Linux, for various desktop environments and window toolkits.

| Client | Folder |
| --- | --- |
| Motif (MaXX and other X11 desktops) | [clients/motif](clients/motif/README.md) |
| GTK (GNOME) | [clients/gtk](clients/gtk/README.md) |
| Qt (KDE) | [clients/qt](clients/qt/README.md) |

This builds every client that is there; `-DSDSMAN_BUILD_GTK=OFF`, `_QT` and `_MOTIF` leave one out. What each one needs is in its folder.

```sh
cmake -B build && cmake --build build -j
```
