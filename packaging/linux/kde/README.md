# KDE folder and Trash context action

Build the optional Qt 6 Widgets/KF6 KIO helper before running the Linux installer:

```sh
cmake -S packaging/linux/kde -B target/kde
cmake --build target/kde
sudo packaging/linux/install.sh
```

The installer places `everywhere-search-in` in `/usr/local/bin` and its service menu in `/usr/local/share/kio/servicemenus`. `KDE_HELPER` can select a different built helper. The uninstaller removes both files. KDE discovers the top-level **Search in Everywhere** action for one local directory, the Trash root, or a directory inside Trash. It opens a new search tab using the existing GUI command line.

The selected Trash folder is resolved with `KIO::mostLocalUrl`. The Trash root searches the user's home Trash files and currently present owned per-volume Trash stores. It excludes `.trashinfo` metadata. Reinvoke the action after mounting another volume. Search results retain local backing names; a virtual Trash browsing view and restore commands are separate features.

Folder scope uses exact case and directory boundaries. Spaces, Unicode, quotes and entity-like text are preserved. Symlinks resolve to their target. Unsupported remote URLs and unavailable folders produce an error. No shell interprets the URL or query.

The live test needs an installed service monitoring the checkout:

```sh
python3 packaging/linux/kde/test_kde_context.py
QT_QPA_PLATFORM=offscreen target/kde/everywhere-search-in --print-query trash:/
```

The test creates and removes its own workspace fixtures and checks real search results. Its launch check substitutes a disposable executable, so it does not change an existing search window. The separate audit used a newly created KIO Trash fixture, searched it, restored it and removed it; no existing Trash items were changed.

KDE's actual `KFileItemActions` service loader recognizes the action for all three contexts. The freedesktop `desktop-file-validate` utility rejects the KDE-specific `Type=Service`/MimeType/Actions combination, including the same combination in KDE's bundled service menus. This is not an application launcher desktop entry.

Reference: [KDE service-menu documentation](https://develop.kde.org/docs/apps/dolphin/service-menus/). GNOME/Nautilus, Windows Explorer and Dolphin's separate Places sidebar menu are not verified by this integration.
