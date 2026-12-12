# Building FGDBuilder

| | Windows | Linux |
|---|---|---|
| Compiler | MinGW-w64 (MSYS2) | GCC with C++17 |
| Qt | Qt 6 (Core + Gui + Widgets + Network) | Qt 6 (Core + Gui + Widgets + Network) |
| Libraries | libarchive | libarchive |
| Build tools | qmake | qmake |

libarchive (BSD-2-Clause) unpacks the downloaded updates. The project links it with `-larchive`, so the library and its headers must be installed.

---

## Windows (MSYS2 UCRT64)

Run these commands in the MSYS2 UCRT64 shell.

```bash
pacman -S mingw-w64-ucrt-x86_64-toolchain mingw-w64-ucrt-x86_64-make mingw-w64-ucrt-x86_64-qt6-base mingw-w64-ucrt-x86_64-libarchive
qmake6 fgdbuilder.pro
mingw32-make
```

---

## Linux

Debian and Ubuntu:

```bash
sudo apt install qt6-base-dev qmake6 build-essential libarchive-dev
```

Then build:

```bash
qmake6 fgdbuilder.pro
make
```
